/*
 * Kirtan-Split-Sync — Zero-dependency standalone Windows tray & Raw HID sync bridge.
 * Syncs layer state ('L'), one-shot consume ('K'), and resync ('R') between
 * Kirtan Left Corne (0xFEED:0x4B36) and Right Corne (0xFEED:0x4B38) halves.
 *
 * Build (MSYS2 MinGW64):
 *   x86_64-w64-mingw32-gcc -O2 -Wall -Wextra -mwindows -static -s \
 *       kirtan_split_sync.c -o Kirtan-Split-Sync.exe \
 *       -lhid -lsetupapi -luser32 -lshell32 -lgdi32 -ladvapi32 -lws2_32
 */

#ifndef UNICODE
#define UNICODE
#endif
#ifndef _UNICODE
#define _UNICODE
#endif
#define WIN32_LEAN_AND_MEAN

#include <winsock2.h>
#include <windows.h>
#include <setupapi.h>
#include <hidsdi.h>
#include <hidpi.h>
#include <shellapi.h>
#include <dbt.h>

#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#define VENDOR_ID         0xFEED
#define LEFT_PID          0x4B36
#define RIGHT_PID         0x4B38
#define TARGET_USAGE_PAGE 0xFF60
#define TARGET_USAGE      0x0061
#define STUDIO_RSP_MAGIC  0xAB

#define MUTEX_NAME        L"Local\\KirtanSplitSyncBridge"
#define RUN_REG_KEY       L"Software\\Microsoft\\Windows\\CurrentVersion\\Run"
#define RUN_REG_VALUE     L"KirtanSplitSync"
#define WM_APP_TRAY       (WM_APP + 1)
#define WM_APP_UPDATE_UI  (WM_APP + 2)

enum menu_ids {
    IDM_STATUS      = 1001,
    IDM_RESYNC      = 1002,
    IDM_PAUSE       = 1003,
    IDM_AUTOSTART   = 1004,
    IDM_OPEN_STUDIO = 1005,
    IDM_EXIT        = 1006,
};

typedef struct {
    uint16_t pid;
    const wchar_t *label;
    HANDLE handle;
    OVERLAPPED ov_read;
    OVERLAPPED ov_write;
    bool read_pending;
    USHORT in_len;
    USHORT out_len;
    BYTE read_buf[65];
    BYTE last_layer[32];
} SideState;

static SideState g_sides[2] = {
    { LEFT_PID,  L"Left",  INVALID_HANDLE_VALUE, {0}, {0}, false, 33, 33, {0}, {'L', 0} },
    { RIGHT_PID, L"Right", INVALID_HANDLE_VALUE, {0}, {0}, false, 33, 33, {0}, {'L', 0} },
};

static CRITICAL_SECTION g_lock;
static volatile bool g_paused = false;
static volatile LONG g_force_resync = 0;
static HANDLE g_stop_event = NULL;
static HANDLE g_wake_event = NULL;
static HANDLE g_mutex = NULL;
static HANDLE g_worker_thread = NULL;
static HWND g_hwnd = NULL;
static NOTIFYICONDATAW g_nid = {0};
static HICON g_icons[3] = {NULL, NULL, NULL}; /* 0=none/paused, 1=partial, 2=both */
static DWORD g_last_scan_ms = 0;

static void close_side(int idx) {
    SideState *s = &g_sides[idx];
    if (s->handle != INVALID_HANDLE_VALUE) {
        CancelIoEx(s->handle, NULL);
        CloseHandle(s->handle);
        s->handle = INVALID_HANDLE_VALUE;
    }
    s->read_pending = false;
    s->last_layer[0] = 'L';
    s->last_layer[1] = 0;
    memset(s->last_layer + 2, 0, sizeof(s->last_layer) - 2);
}

static bool send_raw_packet(int idx, const BYTE pkt32[32]) {
    SideState *s = &g_sides[idx];
    if (s->handle == INVALID_HANDLE_VALUE) {
        return true;
    }

    BYTE out_buf[65];
    memset(out_buf, 0, sizeof(out_buf));
    out_buf[0] = 0x00; /* HID Report ID 0 */
    memcpy(out_buf + 1, pkt32, 32);

    DWORD write_len = (s->out_len >= 33 && s->out_len <= 65) ? s->out_len : 33;
    HANDLE h_ev = s->ov_write.hEvent;
    memset(&s->ov_write, 0, sizeof(OVERLAPPED));
    s->ov_write.hEvent = h_ev;
    ResetEvent(h_ev);

    DWORD written = 0;
    BOOL ok = WriteFile(s->handle, out_buf, write_len, &written, &s->ov_write);
    if (!ok) {
        if (GetLastError() != ERROR_IO_PENDING) {
            return false;
        }
        if (WaitForSingleObject(h_ev, 100) != WAIT_OBJECT_0) {
            CancelIoEx(s->handle, &s->ov_write);
            return false;
        }
        if (!GetOverlappedResult(s->handle, &s->ov_write, &written, FALSE)) {
            return false;
        }
    }
    return written == write_len;
}

static bool start_async_read(int idx, int *disconnect_other_out) {
    SideState *s = &g_sides[idx];
    int other = 1 - idx;
    *disconnect_other_out = 0;

    for (int iter = 0; iter < 16; iter++) {
        if (s->handle == INVALID_HANDLE_VALUE) {
            return false;
        }
        HANDLE h_ev = s->ov_read.hEvent;
        memset(&s->ov_read, 0, sizeof(OVERLAPPED));
        s->ov_read.hEvent = h_ev;
        ResetEvent(h_ev);

        DWORD read_len = (s->in_len >= 32 && s->in_len <= 65) ? s->in_len : 33;
        DWORD bytes_read = 0;
        BOOL ok = ReadFile(s->handle, s->read_buf, read_len, &bytes_read, &s->ov_read);
        if (!ok) {
            DWORD err = GetLastError();
            if (err == ERROR_IO_PENDING) {
                s->read_pending = true;
                return true;
            }
            return false;
        }

        const BYTE *pkt = (read_len >= 33) ? (s->read_buf + 1) : s->read_buf;
        if (bytes_read >= (DWORD)((read_len >= 33) ? 33 : 32) && pkt[0] != STUDIO_RSP_MAGIC) {
            if (pkt[0] == 'L' || pkt[0] == 'K') {
                if (pkt[0] == 'L') {
                    memcpy(s->last_layer, pkt, 32);
                }
                if (!g_paused && g_sides[other].handle != INVALID_HANDLE_VALUE) {
                    if (!send_raw_packet(other, pkt)) {
                        *disconnect_other_out = 1;
                    }
                }
            }
        }
    }
    return start_async_read(idx, disconnect_other_out);
}

static HANDLE open_raw_hid(uint16_t pid, USHORT *out_in_len, USHORT *out_out_len) {
    GUID hid_guid;
    HidD_GetHidGuid(&hid_guid);

    HDEVINFO dev_info = SetupDiGetClassDevsW(&hid_guid, NULL, NULL, DIGCF_PRESENT | DIGCF_DEVICEINTERFACE);
    if (dev_info == INVALID_HANDLE_VALUE) {
        return INVALID_HANDLE_VALUE;
    }

    HANDLE found = INVALID_HANDLE_VALUE;
    SP_DEVICE_INTERFACE_DATA if_data;
    if_data.cbSize = sizeof(if_data);

    for (DWORD i = 0; SetupDiEnumDeviceInterfaces(dev_info, NULL, &hid_guid, i, &if_data); i++) {
        DWORD needed = 0;
        SetupDiGetDeviceInterfaceDetailW(dev_info, &if_data, NULL, 0, &needed, NULL);
        if (needed == 0 || needed > 4096) {
            continue;
        }

        PSP_DEVICE_INTERFACE_DETAIL_DATA_W detail = (PSP_DEVICE_INTERFACE_DETAIL_DATA_W)HeapAlloc(GetProcessHeap(), 0, needed);
        if (!detail) {
            continue;
        }
        detail->cbSize = sizeof(SP_DEVICE_INTERFACE_DETAIL_DATA_W);

        if (SetupDiGetDeviceInterfaceDetailW(dev_info, &if_data, detail, needed, NULL, NULL)) {
            HANDLE h = CreateFileW(
                detail->DevicePath,
                GENERIC_READ | GENERIC_WRITE,
                FILE_SHARE_READ | FILE_SHARE_WRITE,
                NULL,
                OPEN_EXISTING,
                FILE_FLAG_OVERLAPPED,
                NULL
            );
            if (h != INVALID_HANDLE_VALUE) {
                HIDD_ATTRIBUTES attr;
                attr.Size = sizeof(attr);
                if (HidD_GetAttributes(h, &attr) && attr.VendorID == VENDOR_ID && attr.ProductID == pid) {
                    PHIDP_PREPARSED_DATA ppd = NULL;
                    if (HidD_GetPreparsedData(h, &ppd) && ppd != NULL) {
                        HIDP_CAPS caps;
                        if (HidP_GetCaps(ppd, &caps) == HIDP_STATUS_SUCCESS &&
                            caps.UsagePage == TARGET_USAGE_PAGE &&
                            caps.Usage == TARGET_USAGE) {
                            *out_in_len = caps.InputReportByteLength;
                            *out_out_len = caps.OutputReportByteLength;
                            found = h;
                            HidD_FreePreparsedData(ppd);
                            HeapFree(GetProcessHeap(), 0, detail);
                            break;
                        }
                        HidD_FreePreparsedData(ppd);
                    }
                }
                CloseHandle(h);
            }
        }
        HeapFree(GetProcessHeap(), 0, detail);
    }

    SetupDiDestroyDeviceInfoList(dev_info);
    return found;
}

static void notify_ui(void) {
    if (g_hwnd) {
        PostMessageW(g_hwnd, WM_APP_UPDATE_UI, 0, 0);
    }
}

static void scan_and_connect(void) {
    bool changed = false;
    for (int i = 0; i < 2; i++) {
        if (g_sides[i].handle != INVALID_HANDLE_VALUE) {
            continue;
        }
        USHORT in_len = 33, out_len = 33;
        HANDLE h = open_raw_hid(g_sides[i].pid, &in_len, &out_len);
        if (h == INVALID_HANDLE_VALUE) {
            continue;
        }

        EnterCriticalSection(&g_lock);
        g_sides[i].handle = h;
        g_sides[i].in_len = in_len;
        g_sides[i].out_len = out_len;
        g_sides[i].read_pending = false;

        BYTE resync_pkt[32] = {'R'};
        int other = 1 - i;
        bool ok = send_raw_packet(i, resync_pkt);
        if (ok && g_sides[other].handle != INVALID_HANDLE_VALUE) {
            ok = send_raw_packet(i, g_sides[other].last_layer);
        }
        int dummy_other = 0;
        if (!ok || !start_async_read(i, &dummy_other)) {
            close_side(i);
        } else {
            changed = true;
        }
        LeaveCriticalSection(&g_lock);
    }
    if (changed) {
        notify_ui();
    }
}

static void send_resync_all(void) {
    bool changed = false;
    BYTE resync_pkt[32] = {'R'};
    EnterCriticalSection(&g_lock);
    for (int i = 0; i < 2; i++) {
        if (g_sides[i].handle != INVALID_HANDLE_VALUE) {
            if (!send_raw_packet(i, resync_pkt)) {
                close_side(i);
                changed = true;
            }
        }
    }
    if (g_sides[0].handle != INVALID_HANDLE_VALUE && g_sides[1].handle != INVALID_HANDLE_VALUE) {
        send_raw_packet(1, g_sides[0].last_layer);
        send_raw_packet(0, g_sides[1].last_layer);
    }
    LeaveCriticalSection(&g_lock);
    if (changed) {
        notify_ui();
    }
}

static void handle_completed_read(int idx) {
    SideState *s = &g_sides[idx];
    int other = 1 - idx;
    bool ui_dirty = false;

    EnterCriticalSection(&g_lock);
    DWORD bytes_read = 0;
    BOOL ok = GetOverlappedResult(s->handle, &s->ov_read, &bytes_read, FALSE);
    s->read_pending = false;

    if (!ok) {
        close_side(idx);
        ui_dirty = true;
        if (g_sides[other].handle != INVALID_HANDLE_VALUE) {
            BYTE clear_pkt[32] = {'L', 0};
            if (!send_raw_packet(other, clear_pkt)) {
                close_side(other);
            }
        }
    } else {
        DWORD read_len = (s->in_len >= 32 && s->in_len <= 65) ? s->in_len : 33;
        const BYTE *pkt = (read_len >= 33) ? (s->read_buf + 1) : s->read_buf;
        if (bytes_read >= (DWORD)((read_len >= 33) ? 33 : 32) && pkt[0] != STUDIO_RSP_MAGIC) {
            if (pkt[0] == 'L' || pkt[0] == 'K') {
                if (pkt[0] == 'L') {
                    memcpy(s->last_layer, pkt, 32);
                }
                if (!g_paused && g_sides[other].handle != INVALID_HANDLE_VALUE) {
                    if (!send_raw_packet(other, pkt)) {
                        close_side(other);
                        ui_dirty = true;
                    }
                }
            }
        }
        int disconnect_other = 0;
        if (!start_async_read(idx, &disconnect_other)) {
            close_side(idx);
            ui_dirty = true;
            if (g_sides[other].handle != INVALID_HANDLE_VALUE) {
                BYTE clear_pkt[32] = {'L', 0};
                send_raw_packet(other, clear_pkt);
            }
        } else if (disconnect_other) {
            close_side(other);
            ui_dirty = true;
        }
    }
    LeaveCriticalSection(&g_lock);

    if (ui_dirty) {
        notify_ui();
    }
}

static DWORD WINAPI sync_worker_proc(LPVOID param) {
    (void)param;
    scan_and_connect();
    g_last_scan_ms = GetTickCount();

    while (WaitForSingleObject(g_stop_event, 0) == WAIT_TIMEOUT) {
        if (InterlockedExchange(&g_force_resync, 0) != 0) {
            scan_and_connect();
            send_resync_all();
        }

        DWORD now = GetTickCount();
        bool need_scan = (g_sides[0].handle == INVALID_HANDLE_VALUE || g_sides[1].handle == INVALID_HANDLE_VALUE);
        if (need_scan && (now - g_last_scan_ms) >= 500) {
            g_last_scan_ms = now;
            scan_and_connect();
        }

        HANDLE wait_handles[4];
        int map_side[4];
        DWORD count = 0;
        wait_handles[count] = g_stop_event;
        map_side[count++] = -1;
        wait_handles[count] = g_wake_event;
        map_side[count++] = -2;

        EnterCriticalSection(&g_lock);
        for (int i = 0; i < 2; i++) {
            if (g_sides[i].handle != INVALID_HANDLE_VALUE && g_sides[i].read_pending) {
                wait_handles[count] = g_sides[i].ov_read.hEvent;
                map_side[count++] = i;
            }
        }
        LeaveCriticalSection(&g_lock);

        DWORD timeout = need_scan ? 250 : INFINITE;
        DWORD res = WaitForMultipleObjects(count, wait_handles, FALSE, timeout);
        if (res == WAIT_OBJECT_0) {
            break; /* Stop signaled */
        }
        if (res != WAIT_FAILED && res != WAIT_TIMEOUT && res < count) {
            int code = map_side[res];
            if (code == -2) {
                ResetEvent(g_wake_event);
                g_last_scan_ms = 0; /* force immediate scan */
            } else if (code == 0 || code == 1) {
                handle_completed_read(code);
            }
        }
    }

    EnterCriticalSection(&g_lock);
    close_side(0);
    close_side(1);
    LeaveCriticalSection(&g_lock);
    return 0;
}

static bool is_autostart_enabled(void) {
    HKEY hKey = NULL;
    if (RegOpenKeyExW(HKEY_CURRENT_USER, RUN_REG_KEY, 0, KEY_QUERY_VALUE, &hKey) != ERROR_SUCCESS) {
        return false;
    }
    DWORD type = 0, size = 0;
    LONG rc = RegQueryValueExW(hKey, RUN_REG_VALUE, NULL, &type, NULL, &size);
    RegCloseKey(hKey);
    return rc == ERROR_SUCCESS && (type == REG_SZ || type == REG_EXPAND_SZ) && size > 0;
}

static void toggle_autostart(void) {
    HKEY hKey = NULL;
    if (RegCreateKeyExW(HKEY_CURRENT_USER, RUN_REG_KEY, 0, NULL, 0, KEY_SET_VALUE | KEY_QUERY_VALUE, NULL, &hKey, NULL) != ERROR_SUCCESS) {
        return;
    }
    if (is_autostart_enabled()) {
        RegDeleteValueW(hKey, RUN_REG_VALUE);
    } else {
        wchar_t exe_path[MAX_PATH];
        GetModuleFileNameW(NULL, exe_path, MAX_PATH);
        wchar_t cmd[MAX_PATH + 32];
        _snwprintf(cmd, MAX_PATH + 32, L"\"%s\" --silent", exe_path);
        cmd[MAX_PATH + 31] = L'\0';
        RegSetValueExW(hKey, RUN_REG_VALUE, 0, REG_SZ, (const BYTE *)cmd, (DWORD)((wcslen(cmd) + 1) * sizeof(wchar_t)));
    }
    RegCloseKey(hKey);
}

static bool is_local_studio_up(void) {
    WSADATA wsa;
    if (WSAStartup(MAKEWORD(2, 2), &wsa) != 0) {
        return false;
    }
    SOCKET s = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
    bool up = false;
    if (s != INVALID_SOCKET) {
        struct sockaddr_in addr;
        memset(&addr, 0, sizeof(addr));
        addr.sin_family = AF_INET;
        addr.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
        addr.sin_port = htons(8765);
        if (connect(s, (struct sockaddr *)&addr, sizeof(addr)) == 0) {
            up = true;
        }
        closesocket(s);
    }
    WSACleanup();
    return up;
}

static void open_studio_ui(void) {
    if (is_local_studio_up()) {
        ShellExecuteW(NULL, L"open", L"http://127.0.0.1:8765/", NULL, NULL, SW_SHOWNORMAL);
        return;
    }
    wchar_t exe_dir[MAX_PATH];
    GetModuleFileNameW(NULL, exe_dir, MAX_PATH);
    wchar_t *slash = wcsrchr(exe_dir, L'\\');
    if (slash) {
        *slash = L'\0';
    }
    wchar_t html_path[MAX_PATH];
    _snwprintf(html_path, MAX_PATH, L"%s\\Keyboard-Studio.html", exe_dir);
    if (GetFileAttributesW(html_path) != INVALID_FILE_ATTRIBUTES) {
        ShellExecuteW(NULL, L"open", html_path, NULL, NULL, SW_SHOWNORMAL);
        return;
    }
    _snwprintf(html_path, MAX_PATH, L"%s\\..\\Keyboard-Studio.html", exe_dir);
    if (GetFileAttributesW(html_path) != INVALID_FILE_ATTRIBUTES) {
        ShellExecuteW(NULL, L"open", html_path, NULL, NULL, SW_SHOWNORMAL);
        return;
    }
    ShellExecuteW(NULL, L"open", L"https://github.com/kirtan885/split_keyboard_-corne-", NULL, NULL, SW_SHOWNORMAL);
}

static HICON create_status_icon(COLORREF accent) {
    BITMAPV5HEADER bi;
    memset(&bi, 0, sizeof(bi));
    bi.bV5Size = sizeof(bi);
    bi.bV5Width = 16;
    bi.bV5Height = -16;
    bi.bV5Planes = 1;
    bi.bV5BitCount = 32;
    bi.bV5Compression = BI_BITFIELDS;
    bi.bV5RedMask   = 0x00FF0000;
    bi.bV5GreenMask = 0x0000FF00;
    bi.bV5BlueMask  = 0x000000FF;
    bi.bV5AlphaMask = 0xFF000000;

    void *bits = NULL;
    HDC hdc = GetDC(NULL);
    HBITMAP hColor = CreateDIBSection(hdc, (BITMAPINFO *)&bi, DIB_RGB_COLORS, &bits, NULL, 0);
    ReleaseDC(NULL, hdc);
    HBITMAP hMask = CreateBitmap(16, 16, 1, 1, NULL);

    uint32_t *px = (uint32_t *)bits;
    uint32_t ac = (0xFFU << 24) | ((uint32_t)GetRValue(accent) << 16) | ((uint32_t)GetGValue(accent) << 8) | (uint32_t)GetBValue(accent);
    uint32_t bg = 0xFF141B26U;
    uint32_t bd = 0xFF334155U;

    for (int y = 0; y < 16; y++) {
        for (int x = 0; x < 16; x++) {
            uint32_t c = bg;
            if ((x == 0 || x == 15 || y == 0 || y == 15)) {
                c = ((x == 0 || x == 15) && (y == 0 || y == 15)) ? 0x00000000U : bd;
            } else if ((y >= 3 && y <= 12) && ((x >= 2 && x <= 6) || (x >= 9 && x <= 13))) {
                c = ac;
            }
            px[y * 16 + x] = c;
        }
    }

    ICONINFO ii;
    ii.fIcon = TRUE;
    ii.xHotspot = 0;
    ii.yHotspot = 0;
    ii.hbmMask = hMask;
    ii.hbmColor = hColor;
    HICON icon = CreateIconIndirect(&ii);
    DeleteObject(hColor);
    DeleteObject(hMask);
    return icon;
}

static void update_tray_ui(void) {
    bool l_ok = (g_sides[0].handle != INVALID_HANDLE_VALUE);
    bool r_ok = (g_sides[1].handle != INVALID_HANDLE_VALUE);
    int icon_idx = g_paused ? 0 : ((l_ok && r_ok) ? 2 : ((l_ok || r_ok) ? 1 : 0));

    g_nid.hIcon = g_icons[icon_idx];
    _snwprintf(
        g_nid.szTip,
        ARRAYSIZE(g_nid.szTip),
        L"Kirtan Split Sync: Left %s | Right %s%s",
        l_ok ? L"OK" : L"--",
        r_ok ? L"OK" : L"--",
        g_paused ? L" (Paused)" : L""
    );
    g_nid.szTip[ARRAYSIZE(g_nid.szTip) - 1] = L'\0';
    g_nid.uFlags = NIF_ICON | NIF_TIP;
    Shell_NotifyIconW(NIM_MODIFY, &g_nid);
}

static void show_tray_menu(HWND hwnd) {
    bool l_ok = (g_sides[0].handle != INVALID_HANDLE_VALUE);
    bool r_ok = (g_sides[1].handle != INVALID_HANDLE_VALUE);

    wchar_t status_lbl[96];
    _snwprintf(status_lbl, 96, L"Left (0x4B36): %s  |  Right (0x4B38): %s", l_ok ? L"Connected" : L"Waiting", r_ok ? L"Connected" : L"Waiting");

    HMENU menu = CreatePopupMenu();
    AppendMenuW(menu, MF_STRING | MF_GRAYED, IDM_STATUS, status_lbl);
    AppendMenuW(menu, MF_SEPARATOR, 0, NULL);
    AppendMenuW(menu, MF_STRING, IDM_RESYNC, L"Resync Halves Now");
    AppendMenuW(menu, MF_STRING | (g_paused ? MF_CHECKED : 0), IDM_PAUSE, L"Pause Layer Sync");
    AppendMenuW(menu, MF_STRING | (is_autostart_enabled() ? MF_CHECKED : 0), IDM_AUTOSTART, L"Auto-Start on Windows Login");
    AppendMenuW(menu, MF_SEPARATOR, 0, NULL);
    AppendMenuW(menu, MF_STRING, IDM_OPEN_STUDIO, L"Open Keyboard Studio");
    AppendMenuW(menu, MF_STRING, IDM_EXIT, L"Exit");

    POINT pt;
    GetCursorPos(&pt);
    SetForegroundWindow(hwnd);
    TrackPopupMenu(menu, TPM_RIGHTALIGN | TPM_BOTTOMALIGN | TPM_LEFTBUTTON, pt.x, pt.y, 0, hwnd, NULL);
    PostMessageW(hwnd, WM_NULL, 0, 0);
    DestroyMenu(menu);
}

static LRESULT CALLBACK wnd_proc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam) {
    switch (msg) {
        case WM_APP_TRAY:
            if (lParam == WM_RBUTTONUP || lParam == WM_CONTEXTMENU) {
                show_tray_menu(hwnd);
            } else if (lParam == WM_LBUTTONDBLCLK) {
                open_studio_ui();
            }
            return 0;

        case WM_APP_UPDATE_UI:
            update_tray_ui();
            return 0;

        case WM_DEVICECHANGE:
            SetEvent(g_wake_event);
            return TRUE;

        case WM_POWERBROADCAST:
            if (wParam == PBT_APMRESUMEAUTOMATIC || wParam == PBT_APMRESUMESUSPEND) {
                InterlockedExchange(&g_force_resync, 1);
                SetEvent(g_wake_event);
            }
            return TRUE;

        case WM_COMMAND:
            switch (LOWORD(wParam)) {
                case IDM_RESYNC:
                    InterlockedExchange(&g_force_resync, 1);
                    SetEvent(g_wake_event);
                    break;
                case IDM_PAUSE:
                    g_paused = !g_paused;
                    update_tray_ui();
                    break;
                case IDM_AUTOSTART:
                    toggle_autostart();
                    break;
                case IDM_OPEN_STUDIO:
                    open_studio_ui();
                    break;
                case IDM_EXIT:
                    DestroyWindow(hwnd);
                    break;
            }
            return 0;

        case WM_DESTROY:
            Shell_NotifyIconW(NIM_DELETE, &g_nid);
            PostQuitMessage(0);
            return 0;
    }
    return DefWindowProcW(hwnd, msg, wParam, lParam);
}

static int run_self_check(void) {
    char msg[160];
    USHORT in0 = 33, out0 = 33, in1 = 33, out1 = 33;
    HANDLE h0 = open_raw_hid(LEFT_PID, &in0, &out0);
    HANDLE h1 = open_raw_hid(RIGHT_PID, &in1, &out1);
    bool tx0 = false, tx1 = false;
    BYTE resync_pkt[32] = {'R'};
    if (h0 != INVALID_HANDLE_VALUE) {
        g_sides[0].handle = h0;
        g_sides[0].in_len = in0;
        g_sides[0].out_len = out0;
        tx0 = send_raw_packet(0, resync_pkt);
        CloseHandle(h0);
        g_sides[0].handle = INVALID_HANDLE_VALUE;
    }
    if (h1 != INVALID_HANDLE_VALUE) {
        g_sides[1].handle = h1;
        g_sides[1].in_len = in1;
        g_sides[1].out_len = out1;
        tx1 = send_raw_packet(1, resync_pkt);
        CloseHandle(h1);
        g_sides[1].handle = INVALID_HANDLE_VALUE;
    }
    int n = snprintf(
        msg,
        sizeof(msg),
        "LEFT=%s(tx=%d,in=%u,out=%u) RIGHT=%s(tx=%d,in=%u,out=%u)\r\n",
        (h0 != INVALID_HANDLE_VALUE) ? "OK" : "MISSING", tx0 ? 1 : 0, (unsigned)in0, (unsigned)out0,
        (h1 != INVALID_HANDLE_VALUE) ? "OK" : "MISSING", tx1 ? 1 : 0, (unsigned)in1, (unsigned)out1
    );
    DWORD written = 0;
    HANDLE out = GetStdHandle(STD_OUTPUT_HANDLE);
    if (out && out != INVALID_HANDLE_VALUE && n > 0) {
        WriteFile(out, msg, (DWORD)n, &written, NULL);
    }
    return (h0 != INVALID_HANDLE_VALUE && h1 != INVALID_HANDLE_VALUE && tx0 && tx1) ? 0 : 2;
}

int WINAPI wWinMain(HINSTANCE hInst, HINSTANCE hPrev, LPWSTR cmdLine, int nCmdShow) {
    (void)hPrev;
    (void)nCmdShow;

    if (cmdLine && wcsstr(cmdLine, L"--check") != NULL) {
        for (int i = 0; i < 2; i++) {
            g_sides[i].ov_write.hEvent = CreateEventW(NULL, TRUE, FALSE, NULL);
        }
        int rc = run_self_check();
        for (int i = 0; i < 2; i++) {
            CloseHandle(g_sides[i].ov_write.hEvent);
        }
        return rc;
    }

    bool silent = (cmdLine && wcsstr(cmdLine, L"--silent") != NULL);

    g_mutex = CreateMutexW(NULL, FALSE, MUTEX_NAME);
    if (!g_mutex) {
        return 1;
    }
    if (GetLastError() == ERROR_ALREADY_EXISTS) {
        CloseHandle(g_mutex);
        if (!silent) {
            MessageBoxW(
                NULL,
                L"Kirtan Split Sync is already running in the background!\nBoth halves will sync automatically over USB.",
                L"Kirtan Split Sync",
                MB_OK | MB_ICONINFORMATION
            );
        }
        return 0;
    }

    InitializeCriticalSection(&g_lock);
    g_stop_event = CreateEventW(NULL, TRUE, FALSE, NULL);
    g_wake_event = CreateEventW(NULL, TRUE, FALSE, NULL);
    for (int i = 0; i < 2; i++) {
        g_sides[i].ov_read.hEvent = CreateEventW(NULL, TRUE, FALSE, NULL);
        g_sides[i].ov_write.hEvent = CreateEventW(NULL, TRUE, FALSE, NULL);
    }

    g_icons[0] = create_status_icon(RGB(100, 116, 139)); /* Gray: disconnected / paused */
    g_icons[1] = create_status_icon(RGB(245, 158, 11));  /* Amber: 1 half connected */
    g_icons[2] = create_status_icon(RGB(16, 185, 129));  /* Emerald: both connected */

    WNDCLASSEXW wc = {0};
    wc.cbSize = sizeof(wc);
    wc.lpfnWndProc = wnd_proc;
    wc.hInstance = hInst;
    wc.lpszClassName = L"KirtanSplitSyncTrayWnd";
    RegisterClassExW(&wc);

    g_hwnd = CreateWindowExW(0, wc.lpszClassName, L"KirtanSplitSync", 0, 0, 0, 0, 0, NULL, NULL, hInst, NULL);

    /* Receive USB hotplug notifications even from hidden window. */
    GUID hid_guid;
    HidD_GetHidGuid(&hid_guid);
    DEV_BROADCAST_DEVICEINTERFACE_W dbi;
    memset(&dbi, 0, sizeof(dbi));
    dbi.dbcc_size = sizeof(dbi);
    dbi.dbcc_devicetype = DBT_DEVTYP_DEVICEINTERFACE;
    dbi.dbcc_classguid = hid_guid;
    HDEVNOTIFY dev_notify = RegisterDeviceNotificationW(g_hwnd, &dbi, DEVICE_NOTIFY_WINDOW_HANDLE);

    g_nid.cbSize = sizeof(g_nid);
    g_nid.hWnd = g_hwnd;
    g_nid.uID = 1;
    g_nid.uFlags = NIF_MESSAGE | NIF_ICON | NIF_TIP;
    g_nid.uCallbackMessage = WM_APP_TRAY;
    g_nid.hIcon = g_icons[0];
    wcscpy(g_nid.szTip, L"Kirtan Split Sync: Starting...");
    Shell_NotifyIconW(NIM_ADD, &g_nid);

    g_worker_thread = CreateThread(NULL, 0, sync_worker_proc, NULL, 0, NULL);

    MSG msg;
    while (GetMessageW(&msg, NULL, 0, 0) > 0) {
        TranslateMessage(&msg);
        DispatchMessageW(&msg);
    }

    SetEvent(g_stop_event);
    if (g_worker_thread) {
        WaitForSingleObject(g_worker_thread, 2000);
        CloseHandle(g_worker_thread);
    }
    if (dev_notify) {
        UnregisterDeviceNotification(dev_notify);
    }
    for (int i = 0; i < 3; i++) {
        if (g_icons[i]) DestroyIcon(g_icons[i]);
    }
    for (int i = 0; i < 2; i++) {
        CloseHandle(g_sides[i].ov_read.hEvent);
        CloseHandle(g_sides[i].ov_write.hEvent);
    }
    CloseHandle(g_stop_event);
    CloseHandle(g_wake_event);
    DeleteCriticalSection(&g_lock);
    CloseHandle(g_mutex);
    return 0;
}
