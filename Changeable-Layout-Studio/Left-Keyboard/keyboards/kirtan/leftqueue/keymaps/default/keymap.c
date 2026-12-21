// Copyright 2026 Kirtan
// SPDX-License-Identifier: GPL-2.0-or-later

#include QMK_KEYBOARD_H
#include "raw_hid.h"
#include "dynamic_keymap.h"
#include "eeconfig.h"
#include "symbols_image.h"
#include "spotify_frames.h"
#include <stdio.h>
#include <string.h>

enum layers { BASE, SYMBOLS, NAV, FN };
enum custom_keycodes { SYM_THUMB = SAFE_RANGE };

#define STUDIO_REQ_MAGIC 0xAA
#define STUDIO_RSP_MAGIC 0xAB
#define STUDIO_TX_SLOTS  4

#define STUDIO_FLAG_SYNC_EN   (1U << 0)
#define STUDIO_FLAG_COMBO_EN  (1U << 1)
#define STUDIO_FLAG_INV_X     (1U << 2)
#define STUDIO_FLAG_INV_Y     (1U << 3)
#define STUDIO_FLAG_RGB_EN    (1U << 4)
#define STUDIO_FLAG_OLED_EN   (1U << 5)

enum studio_cmds {
    CMD_GET_INFO       = 0x01,
    CMD_GET_LAYER      = 0x02,
    CMD_SET_KEY        = 0x03,
    CMD_GET_CFG        = 0x04,
    CMD_SET_CFG        = 0x05,
    CMD_CAL_JOYSTICK   = 0x06,
    CMD_RESET_DEFAULTS = 0x07,
};

typedef struct __attribute__((packed)) {
    uint16_t tapping_term;
    uint16_t mouse_speed_pct;
    uint16_t joy_x_center;
    uint16_t joy_y_center;
    uint8_t  flags;
    uint8_t  joy_deadzone;
    uint8_t  joy_throttle_ms;
    uint8_t  joy_click_btn;
    uint8_t  rgb_brightness;
    uint8_t  rgb_colors[5][3];
} studio_cfg_t;

_Static_assert(sizeof(studio_cfg_t) == 28, "studio_cfg_t must be 28 bytes");

static studio_cfg_t studio_cfg;
static uint8_t studio_tx_ring[STUDIO_TX_SLOTS][32];
static uint8_t studio_tx_head;
static uint8_t studio_tx_count;

const uint16_t PROGMEM keymaps[][MATRIX_ROWS][MATRIX_COLS] = {
    [BASE] = LAYOUT_ortho_4x6(
        KC_T,    KC_R,    KC_E,    KC_W,    KC_Q,    LT(NAV, KC_TAB),
        KC_G,    KC_F,    KC_D,    KC_S,    KC_A,    KC_LALT,
        KC_B,    KC_V,    KC_C,    KC_X,    KC_Z,    KC_LSFT,
        KC_NO,   KC_NO,   KC_NO,   SYM_THUMB, LGUI_T(KC_ENT), KC_LCTL
    ),
    [SYMBOLS] = LAYOUT_ortho_4x6(
        KC_PERC, KC_DLR,  KC_HASH, KC_AT,   KC_EXLM, KC_TRNS,
        KC_5,    KC_4,    KC_3,    KC_2,    KC_1,    KC_TRNS,
        KC_LCBR, KC_LBRC, KC_LABK, KC_PIPE, KC_EQL,  KC_TILD,
        KC_NO,   KC_NO,   KC_NO,   KC_TRNS, KC_TRNS, MO(FN)
    ),
    [NAV] = LAYOUT_ortho_4x6(
        KC_PGUP, KC_TRNS,             KC_TRNS,             KC_TRNS, KC_TRNS, KC_TRNS,
        KC_PGDN, LCTL(LGUI(KC_RGHT)), LCTL(LGUI(KC_LEFT)), KC_END,  KC_HOME, KC_TRNS,
        KC_TRNS, KC_TRNS,             KC_TRNS,             KC_TRNS, KC_TRNS, KC_TRNS,
        KC_NO,   KC_NO,               KC_NO,               KC_ENT,  LCTL_T(KC_ESC), KC_TRNS
    ),
    [FN] = LAYOUT_ortho_4x6(
        KC_F5,   KC_F4,   KC_F3,   KC_F2,   KC_F1,   KC_TRNS,
        KC_F11,  KC_MNXT, KC_MPRV, KC_MPLY, KC_TRNS, KC_TRNS,
        KC_CAPS, KC_TRNS, KC_TRNS, KC_TRNS, KC_TRNS, QK_BOOT,
        KC_NO,   KC_NO,   KC_NO,   KC_TRNS, KC_TRNS, KC_TRNS
    )
};

static const char *const key_labels[4][4][6] = {
    [BASE] = {
        {"T",   "R",   "E",   "W",   "Q",   "TAB"},
        {"G",   "F",   "D",   "S",   "A",   "ALT"},
        {"B",   "V",   "C",   "X",   "Z",   "SFT"},
        {"---", "---", "---", "SYM", "ENT", "CTL"}
    },
    [SYMBOLS] = {
        {"%",   "$",   "#",   "@",   "!",   "TAB"},
        {"5",   "4",   "3",   "2",   "1",   "ALT"},
        {"{",   "[",   "<",   "|",   "=",   "~"},
        {"---", "---", "---", "SYM", "ENT", "FN"}
    },
    [NAV] = {
        {"PGU", "---", "---", "---", "---", "NAV"},
        {"PGD", "D->", "D-<", "END", "HOM", "---"},
        {"---", "---", "---", "---", "---", "---"},
        {"---", "---", "---", "ENT", "ESC", "CTL"}
    },
    [FN] = {
        {"F5",  "F4",  "F3",  "F2",  "F1",  "---"},
        {"F11", "NXT", "PRV", "PLY", "---", "---"},
        {"CAP", "---", "---", "---", "---", "RST"},
        {"---", "---", "---", "SYM", "ENT", "FN"}
    }
};

static bool music_mode;
static bool queue_mode;
static uint8_t command_seq, pending_seq, pending_command;
static uint8_t command_buf[16], command_ids[16], command_head, command_count;
static char queue_lines[3][10];
static uint8_t queue_status, queue_index, queue_count;

static void queue_command(uint8_t c) {
    if (command_count == 16) return;
    uint8_t tail = (command_head + command_count) % 16;
    command_buf[tail] = c;
    command_ids[tail] = ++command_seq;
    command_count++;
    pending_command = command_buf[command_head];
    pending_seq = command_ids[command_head];
}

static bool thumb_down;
static bool thumb_interrupted;
static bool exit_thumb;
static uint32_t thumb_started;
static uint8_t sequence;
static uint32_t sequence_time;
static uint32_t suppressed;
static bool vol_up;
static bool vol_down;
static uint32_t vol_up_started, vol_down_started, vol_up_last, vol_down_last;

static void stop_music_volume_hold(void) {
    if (vol_up || vol_down) {
        vol_up = false;
        vol_down = false;
        host_consumer_send(0);
    }
}

static uint8_t local_layers;
static uint8_t remote_layers;
static bool remote_oneshot;
static uint8_t last_sent_sync = 0xFF;
static bool sync_dirty;
static bool key_consumed_dirty;
static bool usb_ready;

static char last_key_label[5] = "IDLE";
static uint32_t last_key_at;
static uint16_t last_key_seq;
static char music_action_label[6] = "";
static uint32_t music_action_at;

static void fill_default_studio_cfg(studio_cfg_t *cfg) {
    memset(cfg, 0, sizeof(*cfg));
    cfg->tapping_term    = TAPPING_TERM;
    cfg->mouse_speed_pct = 100;
    cfg->joy_x_center    = 512;
    cfg->joy_y_center    = 502;
    cfg->flags           = STUDIO_FLAG_SYNC_EN | STUDIO_FLAG_OLED_EN;
    cfg->joy_deadzone    = 14;
    cfg->joy_throttle_ms = 8;
    cfg->rgb_brightness  = 12;
}

static bool sanitize_studio_cfg(studio_cfg_t *cfg) {
    if (cfg->tapping_term == 0 && cfg->mouse_speed_pct == 0 && cfg->joy_x_center == 0 && cfg->joy_y_center == 0) {
        fill_default_studio_cfg(cfg);
        return true;
    }
    if (cfg->tapping_term < 50 || cfg->tapping_term > 600) {
        cfg->tapping_term = TAPPING_TERM;
        return true;
    }
    return false;
}

static void queue_studio_reply(const uint8_t *pkt) {
    if (studio_tx_count >= STUDIO_TX_SLOTS) return;
    uint8_t tail = (studio_tx_head + studio_tx_count) % STUDIO_TX_SLOTS;
    memcpy(studio_tx_ring[tail], pkt, 32);
    studio_tx_count++;
}

static uint8_t get_sync_payload(void) {
    return (local_layers & 0x0F) | (get_oneshot_mods() ? 0x80 : 0);
}

static uint8_t compute_combined_layers(void) {
    uint8_t combined = local_layers & 0x0F;
    if (studio_cfg.flags & STUDIO_FLAG_SYNC_EN) {
        combined |= (remote_layers & 0x0F);
    }
    if ((combined & (1U << SYMBOLS)) && (combined & (1U << NAV))) {
        combined |= (1U << FN);
    }
    return combined;
}

void eeconfig_init_user_datablock(void) {
    // Runs inside quantum_init()->eeconfig_prepare_datablocks() before keyboard_post_init_user.
    fill_default_studio_cfg(&studio_cfg);
    eeconfig_update_user_datablock(&studio_cfg, 0, sizeof(studio_cfg));
    dynamic_keymap_reset();
}

void eeconfig_init_user(void) {
    fill_default_studio_cfg(&studio_cfg);
    eeconfig_update_user_datablock(&studio_cfg, 0, sizeof(studio_cfg));
    dynamic_keymap_reset();
}

void keyboard_post_init_user(void) {
    usb_ready = true;
    if (!eeconfig_is_user_datablock_valid()) {
        eeconfig_init_user_datablock();
    } else {
        eeconfig_read_user_datablock(&studio_cfg, 0, sizeof(studio_cfg));
        if (sanitize_studio_cfg(&studio_cfg)) {
            eeconfig_update_user_datablock(&studio_cfg, 0, sizeof(studio_cfg));
        }
    }
    rgblight_disable_noeeprom();
}

#ifdef TAPPING_TERM_PER_KEY
uint16_t get_tapping_term(uint16_t keycode, keyrecord_t *record) {
    (void)keycode;
    (void)record;
    return studio_cfg.tapping_term ? studio_cfg.tapping_term : TAPPING_TERM;
}
#endif

oled_rotation_t oled_init_user(oled_rotation_t rotation) {
    (void)rotation;
    return OLED_ROTATION_180;
}

layer_state_t layer_state_set_user(layer_state_t state) {
    (void)state;
    sync_dirty = true;
    return (layer_state_t)compute_combined_layers();
}

void oneshot_mods_changed_user(uint8_t mods) {
    (void)mods;
    sync_dirty = true;
}

static void format_keycode_label(uint16_t kc, uint8_t top, uint8_t row, uint8_t col, char *out, size_t len) {
    if (kc == KC_TRNS) kc = dynamic_keymap_get_keycode(BASE, row, col);
    if (kc >= KC_A && kc <= KC_Z) { snprintf(out, len, "%c   ", 'A' + (kc - KC_A)); return; }
    if (kc >= KC_1 && kc <= KC_9) { snprintf(out, len, "%c   ", '1' + (kc - KC_1)); return; }
    if (kc == KC_0) { snprintf(out, len, "0   "); return; }
    if (kc >= KC_F1 && kc <= KC_F12) { snprintf(out, len, "F%-3u", (unsigned)(kc - KC_F1 + 1)); return; }
    if (kc == SYM_THUMB) { snprintf(out, len, "SYM "); return; }
    if (IS_QK_LAYER_TAP(kc)) { snprintf(out, len, "L%-3u", (unsigned)(QK_LAYER_TAP_GET_LAYER(kc) & 0x0F)); return; }
    if (IS_QK_MOD_TAP(kc)) { snprintf(out, len, "MT  "); return; }
    if (IS_QK_MOMENTARY(kc)) { snprintf(out, len, "M%-3u", (unsigned)(QK_MOMENTARY_GET_LAYER(kc) & 0x1F)); return; }
    switch (kc) {
        case KC_TAB:  snprintf(out, len, "TAB "); return;
        case KC_ENT:  snprintf(out, len, "ENT "); return;
        case KC_ESC:  snprintf(out, len, "ESC "); return;
        case KC_SPC:  snprintf(out, len, "SPC "); return;
        case KC_BSPC: snprintf(out, len, "BSP "); return;
        case KC_LCTL: snprintf(out, len, "CTL "); return;
        case KC_LSFT: snprintf(out, len, "SFT "); return;
        case KC_LALT: snprintf(out, len, "ALT "); return;
        case KC_LGUI: snprintf(out, len, "WIN "); return;
        case QK_MOUSE_BUTTON_1:  snprintf(out, len, "MB1 "); return;
        case QK_MOUSE_BUTTON_2:  snprintf(out, len, "MB2 "); return;
        case QK_MOUSE_BUTTON_3:  snprintf(out, len, "MB3 "); return;
        case QK_MOUSE_WHEEL_UP:   snprintf(out, len, "WUP "); return;
        case QK_MOUSE_WHEEL_DOWN: snprintf(out, len, "WDN "); return;
        case QK_MOUSE_WHEEL_LEFT: snprintf(out, len, "WLF "); return;
        case QK_MOUSE_WHEEL_RIGHT:snprintf(out, len, "WRT "); return;
        case KC_CAPS: snprintf(out, len, "CAP "); return;
        case KC_HOME: snprintf(out, len, "HOM "); return;
        case KC_END:  snprintf(out, len, "END "); return;
        case KC_PGUP: snprintf(out, len, "PGU "); return;
        case KC_PGDN: snprintf(out, len, "PGD "); return;
        case KC_MPLY: snprintf(out, len, "PLY "); return;
        case KC_MNXT: snprintf(out, len, "NXT "); return;
        case KC_MPRV: snprintf(out, len, "PRV "); return;
        case QK_BOOT: snprintf(out, len, "RST "); return;
        default:      snprintf(out, len, "%-4s", key_labels[top][row][col]); return;
    }
}

static void record_key_feedback(uint8_t row, uint8_t col) {
    if (row < 4 && col < 6) {
        uint8_t top = get_highest_layer(layer_state);
        if (top > FN) top = BASE;
        uint16_t kc = dynamic_keymap_get_keycode(top, row, col);
        format_keycode_label(kc, top, row, col, last_key_label, sizeof(last_key_label));
        last_key_at = timer_read32();
        last_key_seq++;
    }
}

bool process_record_user(uint16_t keycode, keyrecord_t *record) {
    uint8_t row = record->event.key.row;
    uint8_t col = record->event.key.col;
    uint32_t bit = 1UL << (row * 6 + col);
    bool pressed = record->event.pressed;

    if (pressed) {
        record_key_feedback(row, col);
    }

    if (keycode == SYM_THUMB) {
        if (pressed) {
            thumb_down = true;
            thumb_interrupted = false;
            thumb_started = timer_read32();
            if (music_mode) {
                music_mode = false;
                queue_mode = false;
                queue_command('B');
                exit_thumb = true;
                stop_music_volume_hold();
                local_layers &= ~(1U << SYMBOLS);
                layer_off(SYMBOLS);
            } else {
                local_layers |= (1U << SYMBOLS);
                layer_on(SYMBOLS);
            }
        } else {
            if (exit_thumb) {
                exit_thumb = false;
            } else {
                local_layers &= ~(1U << SYMBOLS);
                layer_off(SYMBOLS);
                if (!thumb_interrupted && timer_elapsed32(thumb_started) < get_tapping_term(keycode, record)) {
                    tap_code(KC_TAB);
                }
            }
            thumb_down = false;
            sequence = 0;
        }
        return false;
    }

    if (IS_QK_MOMENTARY(keycode)) {
        uint8_t l = QK_MOMENTARY_GET_LAYER(keycode);
        if (l < 4) {
            if (pressed) local_layers |= (1U << l);
            else local_layers &= ~(1U << l);
        }
    } else if (IS_QK_LAYER_TAP(keycode) && record->tap.count == 0) {
        uint8_t l = QK_LAYER_TAP_GET_LAYER(keycode);
        if (l < 4) {
            if (pressed) local_layers |= (1U << l);
            else local_layers &= ~(1U << l);
        }
    } else if (IS_QK_TOGGLE_LAYER(keycode) && pressed) {
        uint8_t l = QK_TOGGLE_LAYER_GET_LAYER(keycode);
        if (l < 4) local_layers ^= (1U << l);
    }

    if (!pressed) {
        if (row == 1 && col == 4 && vol_up) {
            vol_up = false;
            host_consumer_send(0);
        }
        if (row == 2 && col == 4 && vol_down) {
            vol_down = false;
            host_consumer_send(0);
        }
    }

    if (!pressed && (suppressed & bit)) {
        suppressed &= ~bit;
        return false;
    }

    if (pressed && thumb_down) thumb_interrupted = true;

    if (!music_mode && thumb_down && pressed) {
        if (row == 0 && col == 5) {
            sequence = 1;
            sequence_time = timer_read32();
            suppressed |= bit;
            return false;
        }
        if (sequence && timer_elapsed32(sequence_time) < 5000 && row == 1 && col == 5) {
            sequence_time = timer_read32();
            suppressed |= bit;
            if (sequence == 2) {
                sequence = 0;
                music_mode = true;
            } else {
                sequence = 2;
            }
            return false;
        }
        sequence = 0;
    }

    if (music_mode && pressed) {
        if (row == 1 && col == 0) {
            queue_command(queue_mode ? 'P' : 'O');
            if (queue_mode) queue_mode = false;
            else { queue_mode = true; queue_status = 0; }
            snprintf(music_action_label, sizeof(music_action_label), "%s", queue_mode ? "QUEUE" : "PLAYR");
            music_action_at = timer_read32();
            suppressed |= bit;
            return false;
        }
        if (queue_mode && row == 0 && col == 5) {
            queue_mode = false;
            queue_command('B');
            snprintf(music_action_label, sizeof(music_action_label), "BACK ");
            music_action_at = timer_read32();
            suppressed |= bit;
            return false;
        }
        if (queue_mode && row == 0 && col == 0) {
            queue_command('U');
            snprintf(music_action_label, sizeof(music_action_label), "UP   ");
            music_action_at = timer_read32();
            suppressed |= bit;
            return false;
        }
        if (queue_mode && row == 2 && col == 0) {
            queue_command('D');
            snprintf(music_action_label, sizeof(music_action_label), "DOWN ");
            music_action_at = timer_read32();
            suppressed |= bit;
            return false;
        }
        uint16_t action = KC_NO;
        const char *label = "";
        if (row == 2 && col == 2) { action = KC_MPLY; label = "PLAY "; }
        if (row == 2 && col == 1) { action = KC_MNXT; label = "NEXT "; }
        if (row == 2 && col == 3) { action = KC_MPRV; label = "PREV "; }
        if (row == 0 && col == 4) { action = KC_MUTE; label = "MUTE "; }
        if (row == 1 && col == 4) {
            action = KC_VOLU;
            label = "VOL+ ";
            vol_down = false;
            vol_up = true;
            vol_up_started = vol_up_last = timer_read32();
        }
        if (row == 2 && col == 4) {
            action = KC_VOLD;
            label = "VOL- ";
            vol_up = false;
            vol_down = true;
            vol_down_started = vol_down_last = timer_read32();
        }
        if (action != KC_NO) {
            suppressed |= bit;
            snprintf(music_action_label, sizeof(music_action_label), "%s", label);
            music_action_at = timer_read32();
            tap_code16(action);
            return false;
        }
    }
    if (pressed && remote_oneshot && !IS_QK_MOMENTARY(keycode) && !IS_QK_LAYER_TAP(keycode)) {
        key_consumed_dirty = true;
    }

    return true;
}

void matrix_scan_user(void) {
    if (!music_mode) {
        stop_music_volume_hold();
        return;
    }
    if (vol_up && !matrix_is_on(1, 4)) {
        vol_up = false;
        host_consumer_send(0);
    }
    if (vol_down && !matrix_is_on(2, 4)) {
        vol_down = false;
        host_consumer_send(0);
    }
    if (vol_up && timer_elapsed32(vol_up_started) > 400 &&
        timer_elapsed32(vol_up_last) > (timer_elapsed32(vol_up_started) > 1500 ? 75 : 220)) {
        tap_code16(KC_VOLU);
        vol_up_last = timer_read32();
    }
    if (vol_down && timer_elapsed32(vol_down_started) > 400 &&
        timer_elapsed32(vol_down_last) > (timer_elapsed32(vol_down_started) > 1500 ? 75 : 220)) {
        tap_code16(KC_VOLD);
        vol_down_last = timer_read32();
    }
}

static char track[16] = "Waiting for PC ";
static char artist[16] = "               ";
static uint32_t last_update, position_s, duration_s;
static bool has_media, playing;

static void handle_studio_packet(const uint8_t *data) {
    uint8_t cmd = data[1];
    uint8_t seq = data[2];
    uint8_t rsp[32] = {0};
    rsp[0] = STUDIO_RSP_MAGIC;
    rsp[1] = cmd;
    rsp[2] = seq;

    switch (cmd) {
        case CMD_GET_INFO:
            rsp[3] = 0; // 0 = left half
            rsp[4] = MATRIX_ROWS;
            rsp[5] = MATRIX_COLS;
            rsp[6] = DYNAMIC_KEYMAP_LAYER_COUNT;
            rsp[7] = 3; // Studio protocol v3
            rsp[8] = (uint8_t)layer_state & 0x0F;
            rsp[9] = 0x04; // bit 2 = OLED
            break;
        case CMD_GET_LAYER: {
            uint8_t layer = data[3];
            uint8_t chunk = data[4];
            uint8_t start = (chunk == 0) ? 0 : 12;
            uint8_t total = MATRIX_ROWS * MATRIX_COLS;
            uint8_t count = 0;
            rsp[3] = layer;
            rsp[4] = chunk;
            if (layer < DYNAMIC_KEYMAP_LAYER_COUNT && start < total) {
                for (uint8_t i = 0; i < 12 && (start + i) < total; i++) {
                    uint8_t  pos = start + i;
                    uint16_t kc  = dynamic_keymap_get_keycode(layer, pos / MATRIX_COLS, pos % MATRIX_COLS);
                    rsp[6 + i * 2]     = (uint8_t)(kc & 0xFF);
                    rsp[6 + i * 2 + 1] = (uint8_t)(kc >> 8);
                    count++;
                }
            }
            rsp[5] = count;
            break;
        }
        case CMD_SET_KEY: {
            uint8_t  layer = data[3];
            uint8_t  row   = data[4];
            uint8_t  col   = data[5];
            uint16_t kc    = (uint16_t)data[6] | ((uint16_t)data[7] << 8);
            if (layer < DYNAMIC_KEYMAP_LAYER_COUNT && row < MATRIX_ROWS && col < MATRIX_COLS) {
                dynamic_keymap_set_keycode(layer, row, col, kc);
                rsp[3] = 1;
            }
            rsp[4] = layer;
            rsp[5] = row;
            rsp[6] = col;
            rsp[7] = (uint8_t)(kc & 0xFF);
            rsp[8] = (uint8_t)(kc >> 8);
            break;
        }
        case CMD_GET_CFG:
            rsp[3] = sizeof(studio_cfg_t);
            memcpy(&rsp[4], &studio_cfg, sizeof(studio_cfg_t));
            break;
        case CMD_SET_CFG:
            if (data[3] == sizeof(studio_cfg_t)) {
                memcpy(&studio_cfg, &data[4], sizeof(studio_cfg_t));
                sanitize_studio_cfg(&studio_cfg);
                eeconfig_update_user_datablock(&studio_cfg, 0, sizeof(studio_cfg));
                last_sent_sync = 0xFF;
                sync_dirty     = true;
                layer_state_set((layer_state_t)compute_combined_layers());
                rsp[3] = 1;
            }
            break;
        case CMD_RESET_DEFAULTS:
            fill_default_studio_cfg(&studio_cfg);
            eeconfig_update_user_datablock(&studio_cfg, 0, sizeof(studio_cfg));
            dynamic_keymap_reset();
            local_layers   = 0;
            last_sent_sync = 0xFF;
            sync_dirty     = true;
            layer_state_set((layer_state_t)compute_combined_layers());
            rsp[3] = 1;
            break;
        default:
            rsp[3] = 0;
            break;
    }
    queue_studio_reply(rsp);
}

void raw_hid_receive(uint8_t *data, uint8_t length) {
    if (length != 32) return;
    if (data[0] == STUDIO_REQ_MAGIC) {
        handle_studio_packet(data);
        return;
    }
    if (data[0] == 'S') {
        for (uint8_t i = 0; i < 15; i++) {
            track[i] = data[1 + i] >= 32 && data[1 + i] <= 126 ? data[1 + i] : ' ';
            artist[i] = data[16 + i] >= 32 && data[16 + i] <= 126 ? data[16 + i] : ' ';
        }
        track[15] = artist[15] = '\0';
        last_update = timer_read32();
        has_media = true;
        if (pending_command) {
            uint8_t report[32] = {0};
            report[0] = 'C';
            report[1] = pending_seq;
            report[2] = pending_command;
            raw_hid_send(report, 32);
        }
    } else if (data[0] == 'A') {
        if (command_count && data[1] == pending_seq) {
            command_head = (command_head + 1) % 16;
            command_count--;
            if (command_count) {
                pending_command = command_buf[command_head];
                pending_seq = command_ids[command_head];
            } else {
                pending_command = 0;
            }
        }
    } else if (data[0] == 'Q') {
        queue_status = data[1];
        queue_index = data[2];
        queue_count = data[3];
        for (uint8_t r = 0; r < 3; r++) {
            for (uint8_t c = 0; c < 9; c++) {
                uint8_t v = data[4 + r * 9 + c];
                queue_lines[r][c] = (v >= 32 && v <= 126) ? v : ' ';
            }
            queue_lines[r][9] = 0;
        }
    } else if (data[0] == 'P') {
        position_s = (uint32_t)data[1] | ((uint32_t)data[2] << 8) | ((uint32_t)data[3] << 16) | ((uint32_t)data[4] << 24);
        duration_s = (uint32_t)data[5] | ((uint32_t)data[6] << 8) | ((uint32_t)data[7] << 16) | ((uint32_t)data[8] << 24);
        playing = data[9] != 0;
    } else if (data[0] == 'L') {
        remote_layers = data[1] & 0x0F;
        remote_oneshot = (data[1] & 0x80) != 0;
        layer_state_set((layer_state_t)compute_combined_layers());
    } else if (data[0] == 'K') {
        if (get_oneshot_mods()) {
            clear_oneshot_mods();
            sync_dirty = true;
        }
    } else if (data[0] == 'R') {
        last_sent_sync = 0xFF;
        sync_dirty = true;
    }
}

void housekeeping_task_user(void) {
    if (!usb_ready) return;

    while (studio_tx_count > 0) {
        raw_hid_send(studio_tx_ring[studio_tx_head], 32);
        studio_tx_head = (studio_tx_head + 1) % STUDIO_TX_SLOTS;
        studio_tx_count--;
    }

    if (sync_dirty && (studio_cfg.flags & STUDIO_FLAG_SYNC_EN)) {
        sync_dirty = false;
        uint8_t payload = get_sync_payload();
        if (payload != last_sent_sync) {
            last_sent_sync = payload;
            uint8_t report[32] = {0};
            report[0] = 'L';
            report[1] = payload;
            raw_hid_send(report, 32);
        }
    }
    if (key_consumed_dirty && (studio_cfg.flags & STUDIO_FLAG_SYNC_EN)) {
        key_consumed_dirty = false;
        uint8_t report[32] = {0};
        report[0] = 'K';
        raw_hid_send(report, 32);
    }
}

static uint32_t last_keys_at, last_keys;

static void write_mod_badges(uint8_t mods) {
    oled_write_char('C', (mods & MOD_MASK_CTRL) != 0);
    oled_write_char('S', (mods & MOD_MASK_SHIFT) != 0);
    oled_write_char('A', (mods & MOD_MASK_ALT) != 0);
    oled_write_char('G', (mods & MOD_MASK_GUI) != 0);
}

static void draw_keyboard_hud(bool symbols, uint8_t mods, bool caps, uint8_t wpm, bool key_recent) {
    char line[12];
    oled_set_cursor(0, 6);
    oled_write_P(caps ? PSTR("CAPS ") : (symbols ? PSTR("SYMB ") : PSTR("BASE ")), caps);
    write_mod_badges(mods);
    if (has_media) {
        oled_write_char('\x0E', key_recent);
    } else {
        oled_write_char(key_recent ? '\x07' : ' ', false);
    }

    oled_set_cursor(0, 7);
    snprintf(line, sizeof(line), ">%-4s W%3u", key_recent ? last_key_label : "IDLE", wpm);
    oled_write(line, false);

    uint8_t fill = (uint8_t)((wpm > 100 ? 100 : wpm) * 58 / 100);
    for (uint8_t x = 0; x < 60; x++) {
        oled_write_pixel(x, 63, x < fill);
    }
}

static void draw_keyboard(const char *image, uint32_t keys) {
    oled_set_cursor(0, 0);
    oled_write_raw_P(image, 1024);
    for (uint8_t row = 0; row < 4; row++) {
        for (uint8_t col = 0; col < 6; col++) {
            if (!(keys & (1UL << (row * 6 + col))) || (row == 3 && col < 3)) continue;
            uint8_t x = row == 3 ? 63 + (5 - col) * 21 : 3 + (5 - col) * 21;
            uint8_t y = row == 3 ? 48 : 1 + row * 15;
            for (uint8_t dy = 1; dy < 13; dy++) {
                for (uint8_t dx = 1; dx < 19; dx++) {
                    uint8_t px = x + dx, py = y + dy;
                    uint16_t index = px + (py / 8) * 128;
                    oled_write_pixel(px, py, !(pgm_read_byte(image + index) & (1U << (py % 8))));
                }
            }
        }
    }
}

static void format_grid_cell(uint16_t kc, char out[3]) {
    if (kc == KC_NO || kc == KC_TRNS) { out[0] = '-'; out[1] = '-'; out[2] = '\0'; return; }
    if (kc >= KC_A && kc <= KC_Z) { out[0] = (char)('A' + (kc - KC_A)); out[1] = ' '; out[2] = '\0'; return; }
    if (kc >= KC_1 && kc <= KC_9) { out[0] = (char)('1' + (kc - KC_1)); out[1] = ' '; out[2] = '\0'; return; }
    if (kc == KC_0) { out[0] = '0'; out[1] = ' '; out[2] = '\0'; return; }
    if (kc >= KC_F1 && kc <= KC_F9) { out[0] = 'F'; out[1] = (char)('1' + (kc - KC_F1)); out[2] = '\0'; return; }
    if (kc >= KC_F10 && kc <= KC_F12) { out[0] = '1'; out[1] = (char)('0' + (kc - KC_F10)); out[2] = '\0'; return; }
    if (kc == SYM_THUMB) { out[0] = 'S'; out[1] = 'Y'; out[2] = '\0'; return; }
    if (kc == LCTL_T(KC_ESC) || kc == KC_ESC) { out[0] = 'E'; out[1] = 'S'; out[2] = '\0'; return; }
    if (kc == LGUI_T(KC_ENT) || kc == KC_ENT) { out[0] = 'E'; out[1] = 'N'; out[2] = '\0'; return; }
    if (kc == LCTL(LGUI(KC_RGHT))) { out[0] = 'D'; out[1] = '>'; out[2] = '\0'; return; }
    if (kc == LCTL(LGUI(KC_LEFT))) { out[0] = 'D'; out[1] = '<'; out[2] = '\0'; return; }
    if (IS_QK_LAYER_TAP(kc)) { out[0] = 'L'; out[1] = (char)('0' + ((QK_LAYER_TAP_GET_LAYER(kc) & 0x0F) % 10)); out[2] = '\0'; return; }
    if (IS_QK_MOMENTARY(kc)) {
        uint8_t l = QK_MOMENTARY_GET_LAYER(kc) & 0x1F;
        if (l == FN) { out[0] = 'F'; out[1] = 'N'; }
        else { out[0] = 'M'; out[1] = (char)('0' + (l % 10)); }
        out[2] = '\0';
        return;
    }
    if (IS_QK_TOGGLE_LAYER(kc)) { out[0] = 'T'; out[1] = (char)('0' + ((QK_TOGGLE_LAYER_GET_LAYER(kc) & 0x1F) % 10)); out[2] = '\0'; return; }
    if (IS_QK_MOD_TAP(kc)) { out[0] = 'M'; out[1] = 'T'; out[2] = '\0'; return; }
    const char *s = "--";
    switch (kc) {
        case KC_TAB:  s = "TB"; break;
        case KC_SPC:  s = "SP"; break;
        case KC_BSPC: s = "BS"; break;
        case KC_DEL:  s = "DL"; break;
        case KC_CAPS: s = "CP"; break;
        case KC_HOME: s = "HM"; break;
        case KC_END:  s = "EN"; break;
        case KC_PGUP: s = "PU"; break;
        case KC_PGDN: s = "PD"; break;
        case KC_MPLY: s = "PL"; break;
        case KC_MNXT: s = "NX"; break;
        case KC_MPRV: s = "PV"; break;
        case KC_MUTE: s = "MT"; break;
        case KC_VOLU: s = "V+"; break;
        case KC_VOLD: s = "V-"; break;
        case KC_LCTL: s = "CT"; break;
        case KC_LSFT: s = "SF"; break;
        case KC_LALT: s = "AL"; break;
        case KC_LGUI: s = "WN"; break;
        case QK_MOUSE_BUTTON_1:   s = "B1"; break;
        case QK_MOUSE_BUTTON_2:   s = "B2"; break;
        case QK_MOUSE_BUTTON_3:   s = "B3"; break;
        case QK_MOUSE_WHEEL_UP:   s = "WU"; break;
        case QK_MOUSE_WHEEL_DOWN: s = "WD"; break;
        case QK_MOUSE_WHEEL_LEFT: s = "WL"; break;
        case QK_MOUSE_WHEEL_RIGHT:s = "WR"; break;
        case QK_BOOT: s = "RS"; break;
        default:      s = "KY"; break;
    }
    out[0] = s[0];
    out[1] = s[1];
    out[2] = '\0';
}

static void draw_layer_grid(uint8_t layer_idx, uint32_t keys, uint8_t mods, bool caps, uint8_t wpm, bool key_recent) {
    char buf[22];
    char cell[3];
    oled_set_cursor(0, 0);
    oled_write_P(layer_idx == NAV ? PSTR("NAV  ") : PSTR("FN   "), false);
    write_mod_badges(mods);
    oled_write_P(PSTR(" "), false);
    oled_write_P(caps ? PSTR("CAPS ") : PSTR("     "), caps);
    snprintf(buf, sizeof(buf), "W%3u", wpm);
    oled_write(buf, false);

    oled_set_cursor(0, 1);
    oled_write_P(PSTR("--------------------"), false);

    for (uint8_t r = 0; r < 3; r++) {
        oled_set_cursor(0, 2 + r);
        oled_write_char(' ', false);
        for (int8_t col = 5; col >= 0; col--) {
            bool on = (keys & (1UL << (r * 6 + col))) != 0;
            uint16_t kc = dynamic_keymap_get_keycode(layer_idx, r, (uint8_t)col);
            format_grid_cell(kc, cell);
            oled_write(cell, on);
            if (col > 0) oled_write_char(' ', false);
        }
        oled_write_P(PSTR("  "), false);
    }

    oled_set_cursor(0, 5);
    oled_write_P(PSTR("--------------------"), false);

    oled_set_cursor(0, 6);
    oled_write_P(PSTR(" THUMB: "), false);
    for (int8_t col = 5; col >= 3; col--) {
        uint16_t kc = dynamic_keymap_get_keycode(layer_idx, 3, (uint8_t)col);
        if (kc == KC_TRNS) kc = dynamic_keymap_get_keycode(BASE, 3, (uint8_t)col);
        format_grid_cell(kc, cell);
        oled_write(cell, (keys & (1UL << (3 * 6 + col))) != 0);
        if (col > 3) oled_write_char(' ', false);
    }
    oled_write_P(PSTR("     "), false);

    oled_set_cursor(0, 7);
    snprintf(buf, sizeof(buf), " KEY:%-4s   WPM:%3u", key_recent ? last_key_label : "IDLE", wpm);
    oled_write(buf, false);
}

static void write_time(uint32_t seconds) {
    char time_text[8];
    if (seconds > 5999) seconds = 5999;
    snprintf(time_text, sizeof(time_text), "%lu:%02lu", (unsigned long)(seconds / 60), (unsigned long)(seconds % 60));
    oled_write(time_text, false);
}

static void draw_player(void) {
    oled_set_cursor(0, 0);
    oled_write_P(PSTR(" SPOTIFY "), false);
    if (music_action_label[0] && timer_elapsed32(music_action_at) < 1200) {
        oled_write(music_action_label, true);
    } else {
        oled_write_P(PSTR("     "), false);
    }
    oled_write_ln_P(PSTR(""), false);
    oled_write_ln_P(PSTR(""), false);
    oled_write_P(PSTR("  "), false);
    oled_write_ln(has_media ? track : "Waiting for PC ", false);
    oled_write_P(PSTR("  "), false);
    oled_write_ln(has_media ? artist : "               ", false);
    oled_write_ln_P(PSTR(""), false);
    oled_write_ln_P(PSTR(""), false);
    oled_write_P(PSTR(" "), false);
    if (has_media && duration_s) {
        write_time(position_s);
        oled_write_P(PSTR(" / "), false);
        write_time(duration_s);
        oled_write_ln_P(PSTR("      "), false);
    } else {
        oled_write_ln_P(PSTR("--:-- / --:--      "), false);
    }
    oled_write_ln_P(playing && has_media ? PSTR(" PLAY  C:PAUSE") : PSTR(" PAUSE C:PLAY"), false);
    uint8_t frame = (timer_read32() / 500) % 4;
    if (!playing) frame = 0;
    for (uint8_t page = 0; page < 2; page++) {
        oled_set_cursor(18, page);
        oled_write_raw_P((const char *)&spotify_frames[frame][page * 16], 16);
    }
    uint8_t fill = duration_s ? (uint8_t)(((uint64_t)(position_s > duration_s ? duration_s : position_s) * 118) / duration_s) : 0;
    for (uint8_t x = 4; x < 124; x++) {
        for (uint8_t y = 42; y < 46; y++) {
            bool edge = x == 4 || x == 123 || y == 42 || y == 45;
            oled_write_pixel(x, y, edge || (x > 4 && x <= 4 + fill));
        }
    }
}

bool oled_task_user(void) {
    static bool prev_oled_en = true;
    bool oled_en = (studio_cfg.flags & STUDIO_FLAG_OLED_EN) != 0;
    if (oled_en != prev_oled_en) {
        prev_oled_en = oled_en;
        if (!oled_en) {
            oled_clear();
            oled_off();
            return false;
        }
        oled_on();
    }
    if (!oled_en) return false;
    if (has_media && timer_elapsed32(last_update) > 10000) has_media = false;
    uint32_t keys = 0;
    for (uint8_t row = 0; row < 4; row++) {
        for (uint8_t col = 0; col < 6; col++) {
            if (matrix_is_on(row, col)) keys |= 1UL << (row * 6 + col);
        }
    }
    if (keys) {
        last_keys = keys;
        last_keys_at = timer_read32();
    }

    uint8_t top = get_highest_layer(layer_state);
    uint32_t displayed_keys = keys ? keys : ((last_keys && timer_elapsed32(last_keys_at) < 550) ? last_keys : 0);
    bool key_recent = last_key_seq != 0 && timer_elapsed32(last_key_at) < 2500;
    uint8_t mods = get_mods() | get_oneshot_mods();
    bool caps = host_keyboard_led_state().caps_lock;
    uint8_t wpm = get_current_wpm();

    static int8_t previous_view = -1;
    static uint32_t previous_keys;
    static uint32_t previous_hud_sig;
    static uint32_t last_player_draw;

    int8_t view = music_mode ? (queue_mode ? 5 : 4)
                : (top == FN ? 3 : (top == NAV ? 2 : (top == SYMBOLS ? 1 : 0)));
    bool view_changed = view != previous_view;
    if (view_changed) {
        oled_clear();
        previous_view = view;
        previous_keys = UINT32_MAX;
        previous_hud_sig = UINT32_MAX;
    }

    if (music_mode) {
        // Let the OLED driver flush all dirty blocks before drawing again.
        if (view_changed || timer_elapsed32(last_player_draw) >= 300) {
            if (queue_mode) {
                oled_set_cursor(0, 0);
                oled_write_P(PSTR("QUEUE  T UP / B DOWN "), false);
                oled_set_cursor(0, 2);
                if (queue_status == 0) {
                    oled_write_P(PSTR("Waiting for phone    "), false);
                } else if (queue_status == 1) {
                    oled_write_P(PSTR("Queue not available  "), false);
                } else {
                    char line[22];
                    for (uint8_t i = 0; i < 3; i++) {
                        oled_set_cursor(0, 2 + i);
                        snprintf(line, sizeof(line), "%c %-9s          ", i == 1 ? '>' : ' ', queue_lines[i]);
                        oled_write(line, false);
                    }
                }
                oled_set_cursor(0, 6);
                oled_write_P(PSTR("G PLAY  TAB BACK     "), false);
            } else {
                draw_player();
            }
            last_player_draw = timer_read32();
        }
    } else {
        uint32_t hud_sig = (uint32_t)wpm
                         | ((uint32_t)mods << 8)
                         | ((uint32_t)caps << 16)
                         | ((uint32_t)key_recent << 17)
                         | ((uint32_t)has_media << 18)
                         | ((uint32_t)last_key_seq << 19);
        if (view == 2 || view == 3) {
            if (view_changed || keys != previous_keys || hud_sig != previous_hud_sig) {
                draw_layer_grid(view == 2 ? NAV : FN, keys, mods, caps, wpm, key_recent);
                previous_keys = keys;
                previous_hud_sig = hud_sig;
            }
        } else {
            if (view_changed || displayed_keys != previous_keys) {
                draw_keyboard(view == 1 ? symbols_image : base_image, displayed_keys);
                draw_keyboard_hud(view == 1, mods, caps, wpm, key_recent);
                previous_keys = displayed_keys;
                previous_hud_sig = hud_sig;
            } else if (hud_sig != previous_hud_sig) {
                draw_keyboard_hud(view == 1, mods, caps, wpm, key_recent);
                previous_hud_sig = hud_sig;
            }
        }
    }
    return false;
}
