// Copyright 2026 Kirtan
// SPDX-License-Identifier: GPL-2.0-or-later

#include QMK_KEYBOARD_H
#include "raw_hid.h"
#include "rightcorne.h"

enum layers {
    BASE,
    SYMBOLS,
    NAV,
    FN,
};

static bool local_fn;
static uint8_t remote_layers;
static bool remote_oneshot;
static uint8_t last_sent_sync = 0xFF;
static bool sync_dirty;
static bool key_consumed_dirty;
static bool usb_ready;
static bool rgb_key_down;
static uint16_t last_rgb_state = 0xFFFF;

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

static uint8_t get_local_layer_mask(void) {
    return local_fn ? (1U << FN) : 0;
}

static uint8_t get_sync_payload(void) {
    return get_local_layer_mask();
}

static uint8_t compute_combined_layers(void) {
    uint8_t combined = get_local_layer_mask() | (remote_layers & 0x0F);
    if ((combined & (1U << SYMBOLS)) && (combined & (1U << NAV))) {
        combined |= (1U << FN);
    }
    return combined;
}

static void update_rgb_if_needed(void) {
    uint8_t top = get_highest_layer(layer_state);
    bool active = rgb_key_down || rightcorne_joystick_button_down();
    uint16_t desired = ((uint16_t)active << 8) | top;
    if (desired == last_rgb_state) return;
    last_rgb_state = desired;
    if (active) {
        rgblight_setrgb(0, 24, 0);
        return;
    }
    switch (top) {
        case SYMBOLS:
            rgblight_setrgb(0, 20, 20);
            break;
        case NAV:
            rgblight_setrgb(20, 14, 0);
            break;
        case FN:
            rgblight_setrgb(20, 0, 20);
            break;
        default:
            rgblight_setrgb(0, 0, 20);
            break;
    }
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

void raw_hid_receive(uint8_t *data, uint8_t length) {
    if (length != 32) return;
    if (data[0] == 'L') {
        remote_layers = data[1] & 0x0F;
        remote_oneshot = (data[1] & 0x80) != 0;
        layer_state_set((layer_state_t)compute_combined_layers());
    } else if (data[0] == 'K') {
        if (get_oneshot_mods()) {
            clear_oneshot_mods();
        }
        layer_state_set((layer_state_t)compute_combined_layers());
    } else if (data[0] == 'R') {
        last_sent_sync = 0xFF;
        sync_dirty = true;
    }
}

bool process_record_user(uint16_t keycode, keyrecord_t *record) {
    bool pressed = record->event.pressed;
    rgb_key_down = pressed;

    if (keycode == MO(FN)) {
        local_fn = pressed;
    } else if (pressed && remote_oneshot) {
        key_consumed_dirty = true;
    }

    return true;
}

void housekeeping_task_user(void) {
    update_rgb_if_needed();
    if (!usb_ready) return;

    if (sync_dirty) {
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
    if (key_consumed_dirty) {
        key_consumed_dirty = false;
        uint8_t report[32] = {0};
        report[0] = 'K';
        raw_hid_send(report, 32);
    }
}
