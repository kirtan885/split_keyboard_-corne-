// Copyright 2026 Kirtan
// SPDX-License-Identifier: GPL-2.0-or-later

#include QMK_KEYBOARD_H
#include "raw_hid.h"
#include "dynamic_keymap.h"
#include "rightcorne.h"
#include <string.h>

enum layers {
    BASE,
    SYMBOLS,
    NAV,
    FN,
};

#define STUDIO_REQ_MAGIC 0xAA
#define STUDIO_RSP_MAGIC 0xAB
#define STUDIO_TX_SLOTS  4

enum studio_cmds {
    CMD_GET_INFO       = 0x01,
    CMD_GET_LAYER      = 0x02,
    CMD_SET_KEY        = 0x03,
    CMD_GET_CFG        = 0x04,
    CMD_SET_CFG        = 0x05,
    CMD_CAL_JOYSTICK   = 0x06,
    CMD_RESET_DEFAULTS = 0x07,
    CMD_GET_EXT        = 0x08,
    CMD_SET_EXT        = 0x09,
};

static uint8_t  local_layers;
static uint8_t  remote_layers;
static bool     remote_oneshot;
static uint8_t  last_sent_sync = 0xFF;
static bool     sync_dirty;
static bool     key_consumed_dirty;
static bool     usb_ready;
static bool     rgb_key_down;
static uint8_t  rgb_cfg_gen;
static uint32_t last_rgb_sig = UINT32_MAX;

static uint8_t studio_tx_ring[STUDIO_TX_SLOTS][32];
static uint8_t studio_tx_head;
static uint8_t studio_tx_count;

// Columns 0..5 map inner-to-outer (left-to-right on the right half):
//   GP10=col0 (Y/H/N), GP11=col1 (U/J/M), GP12=col2 (I/K/,),
//   GP15=col3 (O/L/.), GP14=col4 (P/;/: /), GP13=col5 (BSPC/'/FN)
// Thumbs on GP9 cols 3..5:
//   col3(GP15) = Space, col4(GP14) = Backspace, col5(GP13) = Right Shift
const uint16_t PROGMEM keymaps[][MATRIX_ROWS][MATRIX_COLS] = {
    [BASE] = LAYOUT_ortho_4x6(
        KC_Y,    KC_U,    KC_I,    KC_O,    KC_P,    KC_BSPC,
        KC_H,    KC_J,    KC_K,    KC_L,    KC_SCLN, KC_QUOT,
        KC_N,    KC_M,    KC_COMM, KC_DOT,  KC_SLSH, MO(FN),
        KC_NO,   KC_NO,   KC_NO,   KC_SPC,  KC_BSPC, KC_RSFT
    ),
    [SYMBOLS] = LAYOUT_ortho_4x6(
        KC_CIRC, KC_AMPR, KC_ASTR, KC_LPRN, KC_RPRN, KC_TRNS,
        KC_6,    KC_7,    KC_8,    KC_9,    KC_0,    KC_TRNS,
        KC_RCBR, KC_RBRC, KC_RABK, KC_PLUS, KC_MINS, KC_GRV,
        KC_NO,   KC_NO,   KC_NO,   KC_UNDS, KC_TRNS, KC_COLN
    ),
    [NAV] = LAYOUT_ortho_4x6(
        KC_TRNS, KC_TRNS, KC_TRNS, KC_TRNS, KC_TRNS, KC_DEL,
        KC_LEFT, KC_DOWN, KC_UP,   KC_RGHT, KC_APP,  KC_TRNS,
        KC_TRNS, KC_TRNS, KC_TRNS, KC_TRNS, KC_TRNS, KC_TRNS,
        KC_NO,   KC_NO,   KC_NO,   KC_TRNS, KC_TRNS, KC_TRNS
    ),
    [FN] = LAYOUT_ortho_4x6(
        KC_F6,         KC_F7,           KC_F8,   KC_F9,   KC_F10,  KC_TRNS,
        KC_F12,        KC_VOLD,         KC_MUTE, KC_VOLU, KC_TRNS, KC_TRNS,
        LGUI(KC_PSCR), LGUI(LSFT(KC_S)), KC_PSCR, KC_TRNS, KC_TRNS, KC_TRNS,
        KC_NO,         KC_NO,           KC_NO,   KC_TRNS, KC_TRNS, KC_TRNS
    ),
};

// Legend: j + k = esc
const uint16_t PROGMEM jk_esc_combo[] = {KC_J, KC_K, COMBO_END};
combo_t key_combos[] = {
    COMBO(jk_esc_combo, KC_ESC),
};

static uint8_t get_sync_payload(void) {
    bool osm_armed = (get_oneshot_mods() != 0) || is_oneshot_layer_active();
    return (local_layers & 0x0F) | (osm_armed ? 0x80 : 0);
}

static uint8_t compute_combined_layers(void) {
    const studio_cfg_t *cfg      = rightcorne_get_cfg();
    uint8_t             combined = local_layers & 0x0F;
    if (cfg->flags & STUDIO_FLAG_SYNC_EN) {
        combined |= (remote_layers & 0x0F);
    }
    if ((combined & (1U << SYMBOLS)) && (combined & (1U << NAV))) {
        combined |= (1U << FN);
    }
    return combined;
}

static void queue_studio_reply(const uint8_t *pkt) {
    if (studio_tx_count >= STUDIO_TX_SLOTS) {
        return;
    }
    uint8_t tail = (studio_tx_head + studio_tx_count) % STUDIO_TX_SLOTS;
    memcpy(studio_tx_ring[tail], pkt, 32);
    studio_tx_count++;
}

static void update_rgb_if_needed(void) {
    const studio_cfg_t *cfg    = rightcorne_get_cfg();
    uint8_t             top    = get_highest_layer(layer_state);
    bool                active = rgb_key_down || rightcorne_joystick_button_down();
    uint32_t            sig    = ((uint32_t)rgb_cfg_gen << 16) | ((uint32_t)active << 8) | top;
    if (sig == last_rgb_sig) {
        return;
    }
    last_rgb_sig = sig;

    if (!(cfg->flags & STUDIO_FLAG_RGB_EN) || cfg->rgb_brightness == 0) {
        rgblight_setrgb(0, 0, 0);
        return;
    }

    uint8_t idx = active ? 4 : (top <= FN ? top : 0);
    uint8_t r   = (uint8_t)(((uint16_t)cfg->rgb_colors[idx][0] * cfg->rgb_brightness) / 100);
    uint8_t g   = (uint8_t)(((uint16_t)cfg->rgb_colors[idx][1] * cfg->rgb_brightness) / 100);
    uint8_t b   = (uint8_t)(((uint16_t)cfg->rgb_colors[idx][2] * cfg->rgb_brightness) / 100);
    rgblight_setrgb(r, g, b);
}

static void track_local_layer_key(uint16_t keycode, keyrecord_t *record) {
    bool pressed = record->event.pressed;
    if (IS_QK_MOMENTARY(keycode)) {
        uint8_t layer = QK_MOMENTARY_GET_LAYER(keycode);
        if (layer < 4) {
            if (pressed) local_layers |= (1U << layer);
            else local_layers &= ~(1U << layer);
        }
    } else if (IS_QK_LAYER_TAP(keycode) && record->tap.count == 0) {
        uint8_t layer = QK_LAYER_TAP_GET_LAYER(keycode);
        if (layer < 4) {
            if (pressed) local_layers |= (1U << layer);
            else local_layers &= ~(1U << layer);
        }
    } else if (IS_QK_TOGGLE_LAYER(keycode) && pressed) {
        uint8_t layer = QK_TOGGLE_LAYER_GET_LAYER(keycode);
        if (layer < 4) {
            local_layers ^= (1U << layer);
        }
    } else if (IS_QK_ONE_SHOT_LAYER(keycode)) {
        uint8_t layer = QK_ONE_SHOT_LAYER_GET_LAYER(keycode);
        if (layer < 4 && pressed) {
            local_layers |= (1U << layer);
        }
    }
}

static void handle_studio_packet(const uint8_t *data) {
    uint8_t cmd = data[1];
    uint8_t seq = data[2];
    uint8_t rsp[32] = {0};
    rsp[0] = STUDIO_RSP_MAGIC;
    rsp[1] = cmd;
    rsp[2] = seq;

    switch (cmd) {
        case CMD_GET_INFO: {
            uint16_t jx = 0, jy = 0;
            bool     jsw = false;
            rightcorne_get_joystick_live(&jx, &jy, &jsw);
            rsp[3]  = 1; // 1 = right half
            rsp[4]  = MATRIX_ROWS;
            rsp[5]  = MATRIX_COLS;
            rsp[6]  = DYNAMIC_KEYMAP_LAYER_COUNT;
            rsp[7]  = 3; // Studio protocol v3
            rsp[8]  = (uint8_t)layer_state & 0x0F;
            rsp[9]  = 0x0B; // bits: 0=mouse, 1=rgb, 3=combo, (dyn implied)
            rsp[10] = (uint8_t)(jx & 0xFF);
            rsp[11] = (uint8_t)(jx >> 8);
            rsp[12] = (uint8_t)(jy & 0xFF);
            rsp[13] = (uint8_t)(jy >> 8);
            rsp[14] = jsw ? 1 : 0;
            rsp[15] = rightcorne_get_active_joy_mode();
            break;
        }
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
        case CMD_GET_CFG: {
            const studio_cfg_t *cfg = rightcorne_get_cfg();
            rsp[3] = sizeof(studio_cfg_t);
            memcpy(&rsp[4], cfg, sizeof(studio_cfg_t));
            break;
        }
        case CMD_SET_CFG: {
            if (data[3] == sizeof(studio_cfg_t)) {
                studio_cfg_t next;
                memcpy(&next, &data[4], sizeof(studio_cfg_t));
                rightcorne_set_cfg(&next);
                rgb_cfg_gen++;
                last_sent_sync = 0xFF;
                sync_dirty     = true;
                layer_state_set((layer_state_t)compute_combined_layers());
                rsp[3] = 1;
            }
            break;
        }
        case CMD_CAL_JOYSTICK: {
            uint16_t cx = 0, cy = 0;
            rightcorne_calibrate_joystick(&cx, &cy);
            rsp[3] = 1;
            rsp[4] = (uint8_t)(cx & 0xFF);
            rsp[5] = (uint8_t)(cx >> 8);
            rsp[6] = (uint8_t)(cy & 0xFF);
            rsp[7] = (uint8_t)(cy >> 8);
            break;
        }
        case CMD_RESET_DEFAULTS: {
            rightcorne_reset_studio_defaults();
            rgb_cfg_gen++;
            local_layers   = 0;
            last_sent_sync = 0xFF;
            sync_dirty     = true;
            layer_state_set((layer_state_t)compute_combined_layers());
            rsp[3] = 1;
            break;
        }
        case CMD_GET_EXT: {
            const studio_ext_cfg_t *ext = rightcorne_get_ext_cfg();
            rsp[3] = sizeof(studio_ext_cfg_t);
            memcpy(&rsp[4], ext, sizeof(studio_ext_cfg_t));
            break;
        }
        case CMD_SET_EXT: {
            if (data[3] == sizeof(studio_ext_cfg_t)) {
                studio_ext_cfg_t next;
                memcpy(&next, &data[4], sizeof(studio_ext_cfg_t));
                rightcorne_set_ext_cfg(&next);
                rsp[3] = 1;
            }
            break;
        }
        default:
            rsp[3] = 0;
            break;
    }
    queue_studio_reply(rsp);
}

void keyboard_post_init_user(void) {
    usb_ready = true;
    rgblight_enable_noeeprom();
    rgblight_mode_noeeprom(RGBLIGHT_MODE_STATIC_LIGHT);
    update_rgb_if_needed();
}

layer_state_t layer_state_set_user(layer_state_t state) {
    (void)state;
    sync_dirty = true;
    return (layer_state_t)compute_combined_layers();
}

void oneshot_layer_changed_user(uint8_t layer) {
    if (layer == 0) {
        local_layers &= ~((1U << SYMBOLS) | (1U << NAV) | (1U << FN));
    }
    sync_dirty = true;
}

void oneshot_mods_changed_user(uint8_t mods) {
    (void)mods;
    sync_dirty = true;
}

void raw_hid_receive(uint8_t *data, uint8_t length) {
    if (length != 32) return;
    if (data[0] == STUDIO_REQ_MAGIC) {
        handle_studio_packet(data);
        return;
    }
    if (data[0] == 'L') {
        remote_layers  = data[1] & 0x0F;
        remote_oneshot = (data[1] & 0x80) != 0;
        layer_state_set((layer_state_t)compute_combined_layers());
    } else if (data[0] == 'K') {
        if (is_oneshot_layer_active()) {
            clear_oneshot_layer_state(ONESHOT_OTHER_KEY_PRESSED);
        }
        if (get_oneshot_mods()) {
            clear_oneshot_mods();
        }
        layer_state_set((layer_state_t)compute_combined_layers());
    } else if (data[0] == 'R') {
        last_sent_sync = 0xFF;
        sync_dirty     = true;
    }
}

bool process_record_user(uint16_t keycode, keyrecord_t *record) {
    bool pressed = record->event.pressed;
    rgb_key_down = pressed;

    track_local_layer_key(keycode, record);

    if (pressed && remote_oneshot && !IS_QK_MOMENTARY(keycode) && !IS_QK_ONE_SHOT_LAYER(keycode) && !IS_QK_ONE_SHOT_MOD(keycode)) {
        key_consumed_dirty = true;
    }
    return true;
}

void housekeeping_task_user(void) {
    update_rgb_if_needed();
    if (!usb_ready) return;

    const studio_cfg_t *cfg = rightcorne_get_cfg();

    while (studio_tx_count > 0) {
        raw_hid_send(studio_tx_ring[studio_tx_head], 32);
        studio_tx_head = (studio_tx_head + 1) % STUDIO_TX_SLOTS;
        studio_tx_count--;
    }

    if (sync_dirty && (cfg->flags & STUDIO_FLAG_SYNC_EN)) {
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
    if (key_consumed_dirty && (cfg->flags & STUDIO_FLAG_SYNC_EN)) {
        key_consumed_dirty = false;
        uint8_t report[32] = {0};
        report[0] = 'K';
        raw_hid_send(report, 32);
    }
}
