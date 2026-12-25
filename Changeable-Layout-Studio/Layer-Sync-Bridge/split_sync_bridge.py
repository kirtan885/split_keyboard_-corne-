"""Sync QMK layers/one-shot state via Raw HID and serve Keyboard Studio REST API.
Cross-platform support: Windows, macOS, and Linux (hidapi + Linux /dev/hidraw fallback).
"""
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer
import io
import json
import logging
from logging.handlers import RotatingFileHandler
import mimetypes
import os
from pathlib import Path
import queue
import struct
import sys
import tempfile
import threading
import time
from urllib.parse import unquote, urlparse
import zipfile

if sys.platform == "win32":
    import ctypes
    from ctypes import wintypes
else:
    import fcntl

try:
    import hid
except ImportError:
    hid = None

VENDOR_ID = 0xFEED
LEFT_PID = 0x4B36
RIGHT_PID = 0x4B38
USAGE_PAGE = 0xFF60
USAGE = 0x61
API_HOST = "127.0.0.1"
API_PORT = 8765

STUDIO_REQ_MAGIC = 0xAA
STUDIO_RSP_MAGIC = 0xAB
CMD_GET_INFO = 0x01
CMD_GET_LAYER = 0x02
CMD_SET_KEY = 0x03
CMD_GET_CFG = 0x04
CMD_SET_CFG = 0x05
CMD_CAL_JOYSTICK = 0x06
CMD_RESET_DEFAULTS = 0x07
CMD_GET_EXT = 0x08
CMD_SET_EXT = 0x09

FLAG_SYNC_EN = 1 << 0
FLAG_COMBO_EN = 1 << 1
FLAG_INV_X = 1 << 2
FLAG_INV_Y = 1 << 3
FLAG_RGB_EN = 1 << 4
FLAG_OLED_EN = 1 << 5
CURVE_SHIFT = 6

CFG_STRUCT = struct.Struct("<HHHHBBBBB15s")
EXT_CFG_STRUCT = struct.Struct("<4BBBBB")

LOGGER = logging.getLogger("split_sync")


def acquire_single_instance():
    if sys.platform == "win32":
        kernel = ctypes.WinDLL("kernel32", use_last_error=True)
        kernel.CreateMutexW.argtypes = (wintypes.LPVOID, wintypes.BOOL, wintypes.LPCWSTR)
        kernel.CreateMutexW.restype = wintypes.HANDLE
        handle = kernel.CreateMutexW(None, False, "Local\\KirtanSplitSyncBridge")
        if not handle:
            raise ctypes.WinError(ctypes.get_last_error())
        if ctypes.get_last_error() == 183:
            return None
        return handle

    lock_path = Path(tempfile.gettempdir()) / "kirtan_split_sync.lock"
    fh = open(lock_path, "a+", encoding="utf-8")
    try:
        fcntl.flock(fh.fileno(), fcntl.LOCK_EX | fcntl.LOCK_NB)
    except OSError:
        fh.close()
        return None
    fh.seek(0)
    fh.truncate()
    fh.write(str(os.getpid()))
    fh.flush()
    return fh


class _LinuxHidrawDevice:
    """Zero-dependency Linux /dev/hidraw wrapper matching hidapi's open/read/write interface."""

    def __init__(self, dev_path):
        self.fd = os.open(dev_path, os.O_RDWR | os.O_NONBLOCK)

    def read(self, size=32):
        try:
            data = os.read(self.fd, max(64, size))
        except BlockingIOError:
            return []
        if not data:
            return []
        # hidraw unnumbered report descriptors omit Report ID 0x00; strip only if 33 bytes
        if len(data) == 33 and data[0] == 0:
            data = data[1:]
        return list(data[:size])

    def write(self, data):
        buf = bytes(data)
        return os.write(self.fd, buf)

    def close(self):
        if self.fd is not None:
            try:
                os.close(self.fd)
            finally:
                self.fd = None


def _open_linux_hidraw(pid):
    sysfs_dir = Path("/sys/class/hidraw")
    if not sysfs_dir.exists():
        return None
    target_id = f":{VENDOR_ID:08X}:{pid:08X}"
    for node in sorted(sysfs_dir.iterdir()):
        uevent = node / "device" / "uevent"
        rdesc_path = node / "device" / "report_descriptor"
        try:
            uev_txt = uevent.read_text(encoding="utf-8", errors="ignore").upper()
            if f"{VENDOR_ID:04X}:{pid:04X}" not in uev_txt and target_id not in uev_txt:
                continue
            rdesc = rdesc_path.read_bytes()
            # QMK Raw HID descriptor starts with Usage Page (0xFF60: 06 60 FF) & Usage (0x61: 09 61)
            if b"\x06\x60\xff\x09\x61" not in rdesc and b"\x06\x60\xff\x0a\x61\x00" not in rdesc:
                continue
            return _LinuxHidrawDevice(f"/dev/{node.name}")
        except Exception:
            continue
    return None


def open_raw_hid(pid):
    if sys.platform.startswith("linux"):
        # Prefer direct /dev/hidraw matching the QMK Raw HID report descriptor
        # (hidapi's libusb backend on Linux reports usage_page=0, usage=0).
        dev = _open_linux_hidraw(pid)
        if dev is not None:
            return dev
    if hid is not None:
        matches = [
            d for d in hid.enumerate(VENDOR_ID, pid)
            if d["usage_page"] == USAGE_PAGE and d["usage"] == USAGE
        ]
        if not matches:
            return None
        dev = hid.device()
        dev.open_path(matches[0]["path"])
        dev.set_nonblocking(1)
        return dev
    if sys.platform.startswith("linux"):
        return None
    raise RuntimeError("Python 'hidapi' package is not installed. Run: pip install hidapi")


def send_packet(dev, pkt):
    if dev is None:
        return False
    padded = bytes(pkt[:32]).ljust(32, b"\0")
    written = dev.write(b"\0" + padded)
    if written < 32:
        raise OSError(f"HID write returned {written}")
    return True


def close_quietly(dev):
    if dev is not None:
        try:
            dev.close()
        except Exception:
            pass


def rgb_to_hex(r, g, b):
    return f"#{r:02x}{g:02x}{b:02x}"


def hex_to_rgb(value, fallback=(0, 0, 200)):
    if isinstance(value, (list, tuple)) and len(value) == 3:
        return tuple(max(0, min(255, int(c))) for c in value)
    if isinstance(value, str):
        s = value.strip().lstrip("#")
        if len(s) == 6:
            try:
                return int(s[0:2], 16), int(s[2:4], 16), int(s[4:6], 16)
            except ValueError:
                pass
    return fallback


def unpack_cfg(raw_bytes):
    (
        tapping_term,
        mouse_speed_pct,
        joy_x_center,
        joy_y_center,
        flags,
        joy_deadzone,
        joy_throttle_ms,
        joy_click_btn,
        rgb_brightness,
        rgb_blob,
    ) = CFG_STRUCT.unpack(raw_bytes[:28])
    colors = [
        rgb_to_hex(rgb_blob[i * 3], rgb_blob[i * 3 + 1], rgb_blob[i * 3 + 2])
        for i in range(5)
    ]
    return {
        "tapping_term": tapping_term,
        "mouse_speed_pct": mouse_speed_pct,
        "joy_x_center": joy_x_center,
        "joy_y_center": joy_y_center,
        "sync_enabled": bool(flags & FLAG_SYNC_EN),
        "combo_enabled": bool(flags & FLAG_COMBO_EN),
        "joy_invert_x": bool(flags & FLAG_INV_X),
        "joy_invert_y": bool(flags & FLAG_INV_Y),
        "rgb_enabled": bool(flags & FLAG_RGB_EN),
        "oled_enabled": bool(flags & FLAG_OLED_EN),
        "mouse_curve": (flags >> CURVE_SHIFT) & 0x03,
        "joy_deadzone": joy_deadzone,
        "joy_throttle_ms": joy_throttle_ms,
        "joy_click_btn": joy_click_btn,
        "rgb_brightness": rgb_brightness,
        "rgb_colors": colors,
    }


def pack_cfg(cfg):
    flags = 0
    if cfg.get("sync_enabled", True):
        flags |= FLAG_SYNC_EN
    if cfg.get("combo_enabled", True):
        flags |= FLAG_COMBO_EN
    if cfg.get("joy_invert_x", True):
        flags |= FLAG_INV_X
    if cfg.get("joy_invert_y", False):
        flags |= FLAG_INV_Y
    if cfg.get("rgb_enabled", True):
        flags |= FLAG_RGB_EN
    if cfg.get("oled_enabled", True):
        flags |= FLAG_OLED_EN
    flags |= (int(cfg.get("mouse_curve", 0)) & 0x03) << CURVE_SHIFT

    colors = cfg.get("rgb_colors") or ["#0000c8", "#00c8c8", "#c88c00", "#c800c8", "#00dc00"]
    rgb_bytes = bytearray()
    for i in range(5):
        c = hex_to_rgb(colors[i] if i < len(colors) else "#0000c8")
        rgb_bytes.extend(c)

    return CFG_STRUCT.pack(
        max(50, min(600, int(cfg.get("tapping_term", 200)))),
        max(10, min(400, int(cfg.get("mouse_speed_pct", 100)))),
        max(0, min(1023, int(cfg.get("joy_x_center", 512)))),
        max(0, min(1023, int(cfg.get("joy_y_center", 502)))),
        flags,
        max(2, min(80, int(cfg.get("joy_deadzone", 14)))),
        max(2, min(30, int(cfg.get("joy_throttle_ms", 8)))),
        max(0, min(3, int(cfg.get("joy_click_btn", 0)))),
        max(0, min(100, int(cfg.get("rgb_brightness", 12)))),
        bytes(rgb_bytes[:15]),
    )


def default_ext_cfg():
    return {
        "joy_layer_modes": [0, 0, 0, 1],
        "scroll_speed_pct": 100,
        "arrow_deadzone": 150,
        "arrow_click_mode": 0,
    }


def unpack_ext_cfg(raw_bytes):
    m0, m1, m2, m3, scroll_spd, arrow_dz, arrow_clk, _ = EXT_CFG_STRUCT.unpack(raw_bytes[:8])
    return {
        "joy_layer_modes": [
            m0 if m0 <= 3 else 0,
            m1 if m1 <= 3 else 0,
            m2 if m2 <= 3 else 0,
            m3 if m3 <= 3 else 1,
        ],
        "scroll_speed_pct": scroll_spd,
        "arrow_deadzone": arrow_dz,
        "arrow_click_mode": arrow_clk,
    }


def pack_ext_cfg(cfg):
    modes = cfg.get("joy_layer_modes") or [0, 0, 0, 1]
    vals = [max(0, min(3, int(modes[i] if i < len(modes) else (1 if i == 3 else 0)))) for i in range(4)]
    return EXT_CFG_STRUCT.pack(
        vals[0],
        vals[1],
        vals[2],
        vals[3],
        max(20, min(250, int(cfg.get("scroll_speed_pct", 100)))),
        max(50, min(350, int(cfg.get("arrow_deadzone", 150)))),
        max(0, min(2, int(cfg.get("arrow_click_mode", 0)))),
        0,
    )


class BridgeRuntime:
    def __init__(self):
        self.tx_queue = queue.Queue()
        self.rpc_lock = threading.Lock()
        self.pending = {}
        self.seq_counter = 1
        self.connected = {"left": False, "right": False}

    def next_seq(self):
        with self.rpc_lock:
            seq = self.seq_counter
            self.seq_counter = (self.seq_counter % 250) + 1
            return seq

    def call_rpc(self, side, cmd, payload=b"", timeout=0.6):
        if side not in ("left", "right"):
            raise ValueError("Invalid side; use 'left' or 'right'")
        if not self.connected[side]:
            raise ConnectionError(f"{side.title()} half is not connected")
        seq = self.next_seq()
        ev = threading.Event()
        key = (side, cmd, seq)
        with self.rpc_lock:
            self.pending[key] = [ev, None]
        pkt = bytes([STUDIO_REQ_MAGIC, cmd, seq]) + payload
        self.tx_queue.put((side, pkt, key))
        if not ev.wait(timeout):
            with self.rpc_lock:
                self.pending.pop(key, None)
            raise TimeoutError(f"{side} half did not reply to command 0x{cmd:02X}")
        with self.rpc_lock:
            entry = self.pending.pop(key, None)
        if entry is None or entry[1] is None:
            raise OSError(f"{side} half disconnected during command 0x{cmd:02X}")
        return entry[1]

    def resolve_reply(self, side, raw):
        if len(raw) < 3 or raw[0] != STUDIO_RSP_MAGIC:
            return False
        key = (side, raw[1], raw[2])
        with self.rpc_lock:
            entry = self.pending.get(key)
            if entry is not None:
                entry[1] = bytes(raw)
                entry[0].set()
        return True

    def fail_pending(self, side, key=None):
        with self.rpc_lock:
            keys = [key] if key else [k for k in self.pending if k[0] == side]
            for k in keys:
                entry = self.pending.get(k)
                if entry is not None:
                    entry[1] = None
                    entry[0].set()

    def get_info(self, side):
        if not self.connected[side]:
            return {
                "connected": False,
                "studio_ready": False,
                "vid": f"0x{VENDOR_ID:04X}",
                "pid": f"0x{(LEFT_PID if side == 'left' else RIGHT_PID):04X}",
            }
        try:
            rsp = self.call_rpc(side, CMD_GET_INFO, timeout=0.25)
        except TimeoutError:
            return {
                "connected": True,
                "studio_ready": False,
                "vid": f"0x{VENDOR_ID:04X}",
                "pid": f"0x{(LEFT_PID if side == 'left' else RIGHT_PID):04X}",
                "error": "Flash updated Studio UF2 on this half to enable live editing.",
            }
        info = {
            "connected": True,
            "studio_ready": True,
            "vid": f"0x{VENDOR_ID:04X}",
            "pid": f"0x{(LEFT_PID if side == 'left' else RIGHT_PID):04X}",
            "side": "left" if rsp[3] == 0 else "right",
            "rows": rsp[4],
            "cols": rsp[5],
            "layers": rsp[6],
            "protocol_version": rsp[7],
            "active_layers_mask": rsp[8],
            "features": rsp[9],
        }
        if side == "right":
            info["joystick"] = {
                "raw_x": rsp[10] | (rsp[11] << 8),
                "raw_y": rsp[12] | (rsp[13] << 8),
                "sw": bool(rsp[14]),
                "mode": rsp[15] if rsp[15] <= 3 else 0,
            }
        return info

    def get_layer(self, side, layer):
        rows_data = [[0] * 6 for _ in range(4)]
        vals = []
        for chunk in (0, 1):
            rsp = self.call_rpc(side, CMD_GET_LAYER, bytes([layer, chunk]))
            cnt = min(12, rsp[5])
            for i in range(cnt):
                vals.append(rsp[6 + i * 2] | (rsp[6 + i * 2 + 1] << 8))
        for idx, kc in enumerate(vals[:24]):
            rows_data[idx // 6][idx % 6] = kc
        return rows_data

    def get_all_layers(self, side):
        return [self.get_layer(side, layer) for layer in range(4)]

    def set_key(self, side, layer, row, col, keycode):
        kc = int(keycode, 16) if isinstance(keycode, str) and keycode.startswith("0x") else int(keycode)
        rsp = self.call_rpc(side, CMD_SET_KEY, bytes([layer, row, col, kc & 0xFF, (kc >> 8) & 0xFF]))
        return bool(rsp[3])

    def get_config(self, side):
        rsp = self.call_rpc(side, CMD_GET_CFG)
        cfg = unpack_cfg(rsp[4:32])
        if side == "right":
            try:
                er = self.call_rpc(side, CMD_GET_EXT, timeout=0.3)
                if er[3] == EXT_CFG_STRUCT.size:
                    cfg.update(unpack_ext_cfg(er[4:12]))
                else:
                    cfg.update(default_ext_cfg())
            except Exception:
                cfg.update(default_ext_cfg())
        return cfg

    def set_config(self, side, patch):
        current = self.get_config(side)
        current.update(patch)
        packed = pack_cfg(current)
        rsp = self.call_rpc(side, CMD_SET_CFG, bytes([len(packed)]) + packed)
        if not rsp[3]:
            raise RuntimeError(f"Failed to apply config to {side}")
        ext_keys = {"joy_layer_modes", "scroll_speed_pct", "arrow_deadzone", "arrow_click_mode"}
        if side == "right" and any(k in patch for k in ext_keys):
            epacked = pack_ext_cfg(current)
            ersp = self.call_rpc(side, CMD_SET_EXT, bytes([len(epacked)]) + epacked)
            if not ersp[3]:
                raise RuntimeError("Flash updated right Studio UF2 for per-layer joystick modes")
        return self.get_config(side)

    def calibrate_joystick(self):
        rsp = self.call_rpc("right", CMD_CAL_JOYSTICK)
        return {
            "ok": bool(rsp[3]),
            "x_center": rsp[4] | (rsp[5] << 8),
            "y_center": rsp[6] | (rsp[7] << 8),
        }

    def reset_defaults(self, side):
        rsp = self.call_rpc(side, CMD_RESET_DEFAULTS, timeout=1.5)
        return bool(rsp[3])


RUNTIME = BridgeRuntime()
BRIDGE_DIR = Path(__file__).resolve().parent
STUDIO_HTML_PATH = BRIDGE_DIR.parent / "Keyboard-Studio.html"
REPO_ROOT = BRIDGE_DIR.parent.parent
SAVED_LAYOUTS_PATH = Path(__file__).resolve().with_name("saved_layouts.json")
LAYOUTS_LOCK = threading.Lock()

SKIP_DIRS = {".git", "__pycache__", ".venv", "qmk_firmware"}
SKIP_NAMES = {"saved_layouts.json", "Thumbs.db", "desktop.ini"}
ALLOWED_EXTS = {".uf2", ".apk", ".exe", ".py", ".bat", ".sh", ".command", ".zip", ".html", ".txt", ".md", ".json", ".c", ".h", ".xml", ".java", ".mk"}


def is_downloadable_file(p: Path) -> bool:
    if not p.is_file():
        return False
    if p.name in SKIP_NAMES or ".log" in p.name.lower() and p.name.endswith((".log", ".log.1", ".log.2")):
        return False
    try:
        rel = p.resolve().relative_to(REPO_ROOT.resolve())
    except ValueError:
        return False
    if any(part in SKIP_DIRS for part in rel.parts):
        return False
    return (p.suffix.lower() in ALLOWED_EXTS) or (p.name == "rules.mk")


def list_repo_files():
    items = []
    root = REPO_ROOT.resolve()
    for p in sorted(root.rglob("*")):
        if is_downloadable_file(p):
            rel = p.relative_to(root).as_posix()
            items.append({
                "path": rel,
                "name": p.name,
                "size": p.stat().st_size,
                "ext": p.suffix.lower() or p.name,
                "top": rel.split("/", 1)[0],
            })
    return items


def load_saved_layouts():
    with LAYOUTS_LOCK:
        if not SAVED_LAYOUTS_PATH.exists():
            return []
        try:
            data = json.loads(SAVED_LAYOUTS_PATH.read_text(encoding="utf-8"))
            return data if isinstance(data, list) else []
        except Exception:
            return []


def write_saved_layouts(items):
    with LAYOUTS_LOCK:
        SAVED_LAYOUTS_PATH.write_text(json.dumps(items, indent=2), encoding="utf-8")


def make_http_handler():
    class StudioHandler(BaseHTTPRequestHandler):
        def log_message(self, format, *args):
            return

        def send_cors(self):
            self.send_header("Access-Control-Allow-Origin", "*")
            self.send_header("Access-Control-Allow-Methods", "GET, POST, DELETE, OPTIONS")
            self.send_header("Access-Control-Allow-Headers", "Content-Type")
            self.send_header("Cache-Control", "no-store")

        def send_json(self, code, obj):
            body = json.dumps(obj, indent=2).encode("utf-8")
            self.send_response(code)
            self.send_cors()
            self.send_header("Content-Type", "application/json; charset=utf-8")
            self.send_header("Content-Length", str(len(body)))
            self.end_headers()
            self.wfile.write(body)

        def read_json(self):
            length = int(self.headers.get("Content-Length", "0") or 0)
            if length == 0:
                return {}
            raw = self.rfile.read(length)
            return json.loads(raw.decode("utf-8"))

        def do_OPTIONS(self):
            self.send_response(204)
            self.send_cors()
            self.end_headers()

        def do_GET(self):
            path = urlparse(self.path).path
            try:
                if path in ("/", "/Keyboard-Studio.html"):
                    if not STUDIO_HTML_PATH.exists():
                        self.send_json(404, {"error": f"{STUDIO_HTML_PATH} not found"})
                        return
                    html = STUDIO_HTML_PATH.read_bytes()
                    self.send_response(200)
                    self.send_cors()
                    self.send_header("Content-Type", "text/html; charset=utf-8")
                    self.send_header("Content-Length", str(len(html)))
                    self.end_headers()
                    self.wfile.write(html)
                    return

                if path == "/api":
                    self.send_json(200, {
                        "name": "Kirtan Split Corne Studio API",
                        "base_url": f"http://{API_HOST}:{API_PORT}",
                        "endpoints": [
                            "GET /api/status",
                            "GET /api/config",
                            "GET /api/config/{left|right}",
                            "POST /api/config",
                            "POST /api/config/{left|right}",
                            "GET /api/keymap/{left|right}/{layer}",
                            "POST /api/keymap/{left|right}/{layer}/{row}/{col}",
                            "POST /api/keymap/{left|right}",
                            "POST /api/mouse/calibrate",
                            "POST /api/reset/{left|right|both}",
                            "GET /api/export",
                            "POST /api/import",
                            "GET /api/layouts",
                            "POST /api/layouts",
                            "DELETE /api/layouts/{id}",
                            "GET /api/files",
                            "GET /downloads/{relpath}",
                            "GET /downloads-zip/{folder}",
                        ],
                    })
                    return

                if path == "/api/files":
                    self.send_json(200, {
                        "repo": "https://github.com/kirtan885/split_keyboard_-corne-",
                        "files": list_repo_files(),
                    })
                    return

                if path.startswith("/downloads/"):
                    rel = unquote(path[len("/downloads/"):]).lstrip("/")
                    target = (REPO_ROOT / rel).resolve()
                    if not is_downloadable_file(target):
                        self.send_json(404, {"error": f"Download not found: {rel}"})
                        return
                    data = target.read_bytes()
                    ctype = mimetypes.guess_type(target.name)[0] or "application/octet-stream"
                    self.send_response(200)
                    self.send_cors()
                    self.send_header("Content-Type", ctype)
                    self.send_header("Content-Disposition", f'attachment; filename="{target.name}"')
                    self.send_header("Content-Length", str(len(data)))
                    self.end_headers()
                    self.wfile.write(data)
                    return

                if path.startswith("/downloads-zip/"):
                    folder = unquote(path[len("/downloads-zip/"):]).strip("/")
                    if not folder or "/" in folder or folder in SKIP_DIRS:
                        self.send_json(404, {"error": f"Invalid archive folder: {folder}"})
                        return
                    target_dir = (REPO_ROOT / folder).resolve()
                    if not target_dir.is_dir() or target_dir.parent != REPO_ROOT.resolve():
                        self.send_json(404, {"error": f"Folder not found: {folder}"})
                        return
                    buf = io.BytesIO()
                    with zipfile.ZipFile(buf, "w", zipfile.ZIP_DEFLATED) as zf:
                        for f in sorted(target_dir.rglob("*")):
                            if is_downloadable_file(f):
                                zf.write(f, f.relative_to(REPO_ROOT.resolve()).as_posix())
                    data = buf.getvalue()
                    self.send_response(200)
                    self.send_cors()
                    self.send_header("Content-Type", "application/zip")
                    self.send_header("Content-Disposition", f'attachment; filename="{folder}.zip"')
                    self.send_header("Content-Length", str(len(data)))
                    self.end_headers()
                    self.wfile.write(data)
                    return

                if path == "/api/layouts":
                    self.send_json(200, {"layouts": load_saved_layouts()})
                    return

                if path == "/api/status":
                    self.send_json(200, {
                        "bridge": {"host": API_HOST, "port": API_PORT, "protocol_version": 3},
                        "left": RUNTIME.get_info("left"),
                        "right": RUNTIME.get_info("right"),
                    })
                    return

                if path == "/api/config":
                    res = {}
                    for side in ("left", "right"):
                        info = RUNTIME.get_info(side)
                        if info.get("studio_ready"):
                            res[side] = RUNTIME.get_config(side)
                    self.send_json(200, res)
                    return

                parts = [p for p in path.split("/") if p]
                if len(parts) == 3 and parts[:2] == ["api", "config"] and parts[2] in ("left", "right"):
                    self.send_json(200, RUNTIME.get_config(parts[2]))
                    return

                if len(parts) == 4 and parts[:2] == ["api", "keymap"] and parts[2] in ("left", "right"):
                    layer = int(parts[3])
                    self.send_json(200, {"side": parts[2], "layer": layer, "matrix": RUNTIME.get_layer(parts[2], layer)})
                    return

                if path == "/api/export":
                    bundle = {"version": 3, "halves": {}}
                    for side in ("left", "right"):
                        info = RUNTIME.get_info(side)
                        if info.get("studio_ready"):
                            bundle["halves"][side] = {
                                "config": RUNTIME.get_config(side),
                                "layers": RUNTIME.get_all_layers(side),
                            }
                    self.send_json(200, bundle)
                    return

                self.send_json(404, {"error": f"Unknown GET endpoint: {path}"})
            except ConnectionError as exc:
                self.send_json(503, {"error": str(exc)})
            except TimeoutError as exc:
                self.send_json(504, {"error": str(exc)})
            except Exception as exc:
                self.send_json(400, {"error": str(exc)})

        def do_POST(self):
            path = urlparse(self.path).path
            parts = [p for p in path.split("/") if p]
            try:
                body = self.read_json()

                if path == "/api/config":
                    out = {}
                    for side in ("left", "right"):
                        if RUNTIME.connected[side]:
                            patch = body[side] if side in body and isinstance(body[side], dict) else body
                            out[side] = RUNTIME.set_config(side, patch)
                    self.send_json(200, out)
                    return

                if len(parts) == 3 and parts[:2] == ["api", "config"] and parts[2] in ("left", "right"):
                    self.send_json(200, RUNTIME.set_config(parts[2], body))
                    return

                if len(parts) == 6 and parts[:2] == ["api", "keymap"] and parts[2] in ("left", "right"):
                    side = parts[2]
                    layer, row, col = int(parts[3]), int(parts[4]), int(parts[5])
                    ok = RUNTIME.set_key(side, layer, row, col, body["keycode"])
                    self.send_json(200, {"ok": ok, "side": side, "layer": layer, "row": row, "col": col, "keycode": body["keycode"]})
                    return

                if len(parts) == 3 and parts[:2] == ["api", "keymap"] and parts[2] in ("left", "right"):
                    side = parts[2]
                    layers = body["layers"]
                    for li, mat in enumerate(layers[:4]):
                        for r in range(4):
                            for c in range(6):
                                RUNTIME.set_key(side, li, r, c, mat[r][c])
                    self.send_json(200, {"ok": True, "side": side})
                    return

                if path == "/api/mouse/calibrate":
                    self.send_json(200, RUNTIME.calibrate_joystick())
                    return

                if len(parts) == 3 and parts[:2] == ["api", "reset"]:
                    target = parts[2]
                    sides = ["left", "right"] if target == "both" else [target]
                    out = {s: RUNTIME.reset_defaults(s) for s in sides if RUNTIME.connected.get(s)}
                    self.send_json(200, {"ok": True, "reset": out})
                    return

                if path == "/api/import":
                    halves = body.get("halves", body)
                    applied = []
                    for side in ("left", "right"):
                        if side in halves and RUNTIME.connected[side]:
                            data = halves[side]
                            if "config" in data:
                                RUNTIME.set_config(side, data["config"])
                            if "layers" in data:
                                for li, mat in enumerate(data["layers"][:4]):
                                    for r in range(4):
                                        for c in range(6):
                                            RUNTIME.set_key(side, li, r, c, mat[r][c])
                            applied.append(side)
                    self.send_json(200, {"ok": True, "applied": applied})
                    return

                if path == "/api/layouts":
                    name = str(body.get("name", "")).strip()
                    if not name:
                        raise ValueError("Layout name is required")
                    layout_id = str(body.get("id") or f"custom-{int(time.time() * 1000)}")
                    entry = {
                        "id": layout_id,
                        "name": name,
                        "notes": str(body.get("notes", "")).strip(),
                        "halves": body.get("halves", {}),
                        "saved_at": time.strftime("%Y-%m-%d %H:%M:%S"),
                    }
                    items = [x for x in load_saved_layouts() if x.get("id") != layout_id]
                    items.append(entry)
                    write_saved_layouts(items)
                    self.send_json(200, {"ok": True, "layout": entry, "layouts": items})
                    return

                self.send_json(404, {"error": f"Unknown POST endpoint: {path}"})
            except ConnectionError as exc:
                self.send_json(503, {"error": str(exc)})
            except TimeoutError as exc:
                self.send_json(504, {"error": str(exc)})
            except Exception as exc:
                self.send_json(400, {"error": str(exc)})

        def do_DELETE(self):
            path = urlparse(self.path).path
            parts = [p for p in path.split("/") if p]
            try:
                if len(parts) == 3 and parts[:2] == ["api", "layouts"]:
                    target_id = parts[2]
                    items = [x for x in load_saved_layouts() if x.get("id") != target_id]
                    write_saved_layouts(items)
                    self.send_json(200, {"ok": True, "layouts": items})
                    return
                self.send_json(404, {"error": f"Unknown DELETE endpoint: {path}"})
            except Exception as exc:
                self.send_json(400, {"error": str(exc)})

    return StudioHandler


def start_api_server():
    try:
        ThreadingHTTPServer.allow_reuse_address = True
        server = ThreadingHTTPServer((API_HOST, API_PORT), make_http_handler())
        thread = threading.Thread(target=server.serve_forever, daemon=True)
        thread.start()
        LOGGER.info("Keyboard Studio API listening on http://%s:%d", API_HOST, API_PORT)
        return server
    except OSError as exc:
        LOGGER.warning("Could not bind REST API port %d: %s", API_PORT, exc)
        return None


def main():
    start_api_server()
    devices = {"left": None, "right": None}
    last_layer = {
        "left": bytes([ord("L"), 0]).ljust(32, b"\0"),
        "right": bytes([ord("L"), 0]).ljust(32, b"\0"),
    }
    last_scan = 0.0

    LOGGER.info("Split sync bridge started (left=0x%04X, right=0x%04X)", LEFT_PID, RIGHT_PID)

    while True:
        now = time.monotonic()
        if (devices["left"] is None or devices["right"] is None) and (now - last_scan >= 0.5):
            last_scan = now
            for side, pid in (("left", LEFT_PID), ("right", RIGHT_PID)):
                if devices[side] is None:
                    other = "right" if side == "left" else "left"
                    try:
                        dev = open_raw_hid(pid)
                        if dev is not None:
                            devices[side] = dev
                            RUNTIME.connected[side] = True
                            LOGGER.info("Connected %s half (0x%04X)", side.title(), pid)
                            send_packet(dev, b"R")
                            send_packet(dev, last_layer[other])
                    except Exception as exc:
                        close_quietly(devices[side])
                        devices[side] = None
                        RUNTIME.connected[side] = False
                        LOGGER.debug("%s open failed: %s", side, exc)

        # Drain outbound Studio RPC requests in the same thread owning the HID handles.
        while True:
            try:
                side, pkt, key = RUNTIME.tx_queue.get_nowait()
            except queue.Empty:
                break
            dev = devices.get(side)
            if dev is None:
                RUNTIME.fail_pending(side, key)
                continue
            try:
                send_packet(dev, pkt)
            except Exception as exc:
                LOGGER.info("%s half disconnected: %s", side.title(), exc)
                close_quietly(dev)
                devices[side] = None
                RUNTIME.connected[side] = False
                RUNTIME.fail_pending(side)

        for side in ("left", "right"):
            other = "right" if side == "left" else "left"
            dev = devices[side]
            if dev is None:
                continue
            try:
                while True:
                    raw = dev.read(32)
                    if not raw:
                        break
                    if RUNTIME.resolve_reply(side, raw):
                        continue
                    if raw[0] in (ord("L"), ord("K")):
                        pkt = bytes(raw).ljust(32, b"\0")
                        if raw[0] == ord("L"):
                            last_layer[side] = pkt
                        if devices[other] is not None:
                            try:
                                send_packet(devices[other], pkt)
                            except Exception as exc:
                                LOGGER.info("%s half disconnected: %s", other.title(), exc)
                                close_quietly(devices[other])
                                devices[other] = None
                                RUNTIME.connected[other] = False
                                RUNTIME.fail_pending(other)
            except Exception as exc:
                LOGGER.info("%s half disconnected: %s", side.title(), exc)
                close_quietly(dev)
                devices[side] = None
                RUNTIME.connected[side] = False
                RUNTIME.fail_pending(side)
                if devices[other] is not None:
                    try:
                        last_layer[side] = bytes([ord("L"), 0]).ljust(32, b"\0")
                        send_packet(devices[other], last_layer[side])
                    except Exception:
                        close_quietly(devices[other])
                        devices[other] = None
                        RUNTIME.connected[other] = False
                        RUNTIME.fail_pending(other)

        time.sleep(0.002 if (devices["left"] is not None or devices["right"] is not None) else 0.05)


if __name__ == "__main__":
    log_path = Path(__file__).with_name("split_sync.log")
    logging.basicConfig(
        level=logging.INFO,
        format="%(asctime)s %(levelname)s %(message)s",
        handlers=[
            RotatingFileHandler(log_path, maxBytes=262144, backupCount=2, encoding="utf-8"),
            logging.StreamHandler(),
        ],
    )
    mutex = acquire_single_instance()
    if mutex is not None:
        main()
