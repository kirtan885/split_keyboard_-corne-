// Copyright 2026 Kirtan
// SPDX-License-Identifier: GPL-2.0-or-later

#include QMK_KEYBOARD_H
#include "raw_hid.h"
#include "symbols_image.h"
#include "spotify_frames.h"
#include <stdio.h>
#include <string.h>

enum layers { BASE, SYMBOLS, NAV, FN };
enum custom_keycodes { SYM_THUMB = SAFE_RANGE };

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

static const char *const grid_labels[2][3][6] = {
    [0] = { // NAV (cols 0..5)
        {"PU", "--", "--", "--", "--", "--"},
        {"PD", "D>", "D<", "EN", "HM", "--"},
        {"--", "--", "--", "--", "--", "--"}
    },
    [1] = { // FN (cols 0..5)
        {"F5",  "F4", "F3", "F2", "F1", "--"},
        {"F11", "NX", "PV", "PL", "--", "--"},
        {"CP",  "--", "--", "--", "--", "RS"}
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

static bool local_sym;
static bool local_nav;
static bool local_fn;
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

static uint8_t get_local_layer_mask(void) {
    uint8_t mask = 0;
    if (local_sym) mask |= (1U << SYMBOLS);
    if (local_nav) mask |= (1U << NAV);
    if (local_fn) mask |= (1U << FN);
    return mask;
}

static uint8_t get_sync_payload(void) {
    return get_local_layer_mask() | (get_oneshot_mods() ? 0x80 : 0);
}

static uint8_t compute_combined_layers(void) {
    uint8_t combined = get_local_layer_mask() | (remote_layers & 0x0F);
    if ((combined & (1U << SYMBOLS)) && (combined & (1U << NAV))) {
        combined |= (1U << FN);
    }
    return combined;
}

void keyboard_post_init_user(void) {
    usb_ready = true;
    rgblight_disable_noeeprom();
}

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

static void record_key_feedback(uint8_t row, uint8_t col) {
    if (row < 4 && col < 6) {
        uint8_t top = get_highest_layer(layer_state);
        if (top > FN) top = BASE;
        snprintf(last_key_label, sizeof(last_key_label), "%-4s", key_labels[top][row][col]);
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
                local_sym = false;
                layer_off(SYMBOLS);
            } else {
                local_sym = true;
                layer_on(SYMBOLS);
            }
        } else {
            if (exit_thumb) {
                exit_thumb = false;
            } else {
                local_sym = false;
                layer_off(SYMBOLS);
                if (!thumb_interrupted && timer_elapsed32(thumb_started) < TAPPING_TERM) {
                    tap_code(KC_TAB);
                }
            }
            thumb_down = false;
            sequence = 0;
        }
        return false;
    }

    if (keycode == LT(NAV, KC_TAB) && record->tap.count == 0) {
        local_nav = pressed;
    } else if (keycode == MO(FN)) {
        local_fn = pressed;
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
    if (pressed && remote_oneshot && keycode != LT(NAV, KC_TAB) && keycode != MO(FN)) {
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

void raw_hid_receive(uint8_t *data, uint8_t length) {
    if (length != 32) return;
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

static void draw_layer_grid(uint8_t layer_idx, uint32_t keys, uint8_t mods, bool caps, uint8_t wpm, bool key_recent) {
    char buf[22];
    oled_set_cursor(0, 0);
    oled_write_P(layer_idx == NAV ? PSTR("NAV  ") : PSTR("FN   "), false);
    write_mod_badges(mods);
    oled_write_P(PSTR(" "), false);
    oled_write_P(caps ? PSTR("CAPS ") : PSTR("     "), caps);
    snprintf(buf, sizeof(buf), "W%3u", wpm);
    oled_write(buf, false);

    oled_set_cursor(0, 1);
    oled_write_P(PSTR("--------------------"), false);

    uint8_t tbl = layer_idx == NAV ? 0 : 1;
    for (uint8_t r = 0; r < 3; r++) {
        oled_set_cursor(0, 2 + r);
        oled_write_char(' ', false);
        for (int8_t col = 5; col >= 0; col--) {
            bool on = (keys & (1UL << (r * 6 + col))) != 0;
            oled_write(grid_labels[tbl][r][col], on);
            if (col > 0) oled_write_char(' ', false);
        }
    }

    oled_set_cursor(0, 5);
    oled_write_P(PSTR("--------------------"), false);

    oled_set_cursor(0, 6);
    oled_write_P(PSTR(" THUMB: "), false);
    if (layer_idx == NAV) {
        oled_write_P(PSTR("--"), (keys & (1UL << (3 * 6 + 5))) != 0);
        oled_write_char(' ', false);
        oled_write_P(PSTR("ES"), (keys & (1UL << (3 * 6 + 4))) != 0);
        oled_write_char(' ', false);
        oled_write_P(PSTR("EN"), (keys & (1UL << (3 * 6 + 3))) != 0);
    } else {
        oled_write_P(PSTR("FN"), (keys & (1UL << (3 * 6 + 5))) != 0);
        oled_write_char(' ', false);
        oled_write_P(PSTR("--"), (keys & (1UL << (3 * 6 + 4))) != 0);
        oled_write_char(' ', false);
        oled_write_P(PSTR("SY"), (keys & (1UL << (3 * 6 + 3))) != 0);
    }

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
