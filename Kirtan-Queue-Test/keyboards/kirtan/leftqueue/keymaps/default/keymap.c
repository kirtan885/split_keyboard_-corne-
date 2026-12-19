#include QMK_KEYBOARD_H
#include "raw_hid.h"
#include "symbols_image.h"
#include "spotify_frames.h"
#include <stdio.h>

enum layers { BASE, SYMBOLS };
enum custom_keycodes { SYM_THUMB = SAFE_RANGE };

const uint16_t PROGMEM keymaps[][MATRIX_ROWS][MATRIX_COLS] = {
    [BASE] = LAYOUT_ortho_4x6(
        KC_T,    KC_R,    KC_E,    KC_W,    KC_Q,    KC_TAB,
        KC_G,    KC_F,    KC_D,    KC_S,    KC_A,    KC_LALT,
        KC_B,    KC_V,    KC_C,    KC_X,    KC_Z,    KC_LSFT,
        KC_NO,   KC_NO,   KC_NO,   SYM_THUMB, LGUI_T(KC_ENT), KC_LCTL
    ),
    [SYMBOLS] = LAYOUT_ortho_4x6(
        KC_PERC, KC_DLR,  KC_HASH, KC_AT,   KC_EXLM, KC_TRNS,
        KC_5,    KC_4,    KC_3,    KC_2,    KC_1,    KC_TRNS,
        KC_LCBR, KC_LBRC, KC_LABK, KC_PIPE, KC_EQL,  KC_TILD,
        KC_NO,   KC_NO,   KC_NO,   KC_TRNS, KC_TRNS, KC_TRNS
    )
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
    command_buf[tail] = c; command_ids[tail] = ++command_seq; command_count++;
    pending_command = command_buf[command_head]; pending_seq = command_ids[command_head];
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

void keyboard_post_init_user(void) { rgblight_disable_noeeprom(); }

oled_rotation_t oled_init_user(oled_rotation_t rotation) {
    (void)rotation;
    return OLED_ROTATION_180;
}

bool process_record_user(uint16_t keycode, keyrecord_t *record) {
    uint8_t row = record->event.key.row;
    uint8_t col = record->event.key.col;
    uint32_t bit = 1UL << (row * 6 + col);
    bool pressed = record->event.pressed;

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
                vol_up = vol_down = false;
                layer_off(SYMBOLS);
            } else {
                layer_on(SYMBOLS);
            }
        } else {
            if (exit_thumb) {
                exit_thumb = false;
            } else {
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

    if (!pressed && (suppressed & bit)) {
        suppressed &= ~bit;
        if (row == 1 && col == 4) vol_up = false;
        if (row == 2 && col == 4) vol_down = false;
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
            suppressed |= bit; return false;
        }
        if (queue_mode && row == 0 && col == 5) {
            queue_mode = false; queue_command('B'); suppressed |= bit; return false;
        }
        if (queue_mode && row == 0 && col == 0) { queue_command('U'); suppressed |= bit; return false; }
        if (queue_mode && row == 2 && col == 0) { queue_command('D'); suppressed |= bit; return false; }
        uint16_t action = KC_NO;
        if (row == 2 && col == 2) action = KC_MPLY;
        if (row == 2 && col == 1) action = KC_MNXT;
        if (row == 2 && col == 3) action = KC_MPRV;
        if (row == 0 && col == 4) action = KC_MUTE;
        if (row == 1 && col == 4) {
            action = KC_VOLU;
            vol_up = true;
            vol_up_started = vol_up_last = timer_read32();
        }
        if (row == 2 && col == 4) {
            action = KC_VOLD;
            vol_down = true;
            vol_down_started = vol_down_last = timer_read32();
        }
        if (action != KC_NO) {
            suppressed |= bit;
            tap_code16(action);
            return false;
        }
    }
    return true;
}

void matrix_scan_user(void) {
    if (music_mode && vol_up && timer_elapsed32(vol_up_started) > 400 &&
        timer_elapsed32(vol_up_last) > (timer_elapsed32(vol_up_started) > 1500 ? 75 : 220)) {
        tap_code16(KC_VOLU);
        vol_up_last = timer_read32();
    }
    if (music_mode && vol_down && timer_elapsed32(vol_down_started) > 400 &&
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
        if (pending_command) { uint8_t report[32] = {0}; report[0]='C'; report[1]=pending_seq; report[2]=pending_command; raw_hid_send(report,32); }
    } else if (data[0] == 'A') {
        if (command_count && data[1] == pending_seq) {
            command_head = (command_head + 1) % 16; command_count--;
            if (command_count) { pending_command = command_buf[command_head]; pending_seq = command_ids[command_head]; }
            else pending_command = 0;
        }
    } else if (data[0] == 'Q') {
        queue_status=data[1]; queue_index=data[2]; queue_count=data[3];
        for (uint8_t r=0;r<3;r++) { for(uint8_t c=0;c<9;c++) { uint8_t v=data[4+r*9+c]; queue_lines[r][c]=(v>=32 && v<=126)?v:' '; } queue_lines[r][9]=0; }
    } else if (data[0] == 'P') {
        position_s = (uint32_t)data[1] | ((uint32_t)data[2] << 8) | ((uint32_t)data[3] << 16) | ((uint32_t)data[4] << 24);
        duration_s = (uint32_t)data[5] | ((uint32_t)data[6] << 8) | ((uint32_t)data[7] << 16) | ((uint32_t)data[8] << 24);
        playing = data[9] != 0;
    }
}

static uint32_t last_keys_at, last_keys;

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

static void write_time(uint32_t seconds) {
    char time_text[8];
    if (seconds > 5999) seconds = 5999;
    snprintf(time_text, sizeof(time_text), "%lu:%02lu", (unsigned long)(seconds / 60), (unsigned long)(seconds % 60));
    oled_write(time_text, false);
}

static void draw_player(void) {
    oled_set_cursor(0, 0);
    oled_write_ln_P(PSTR(" SPOTIFY"), false);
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
    if (keys) { last_keys = keys; last_keys_at = timer_read32(); }
    bool symbols = layer_state_is(SYMBOLS);
    uint32_t displayed_keys = keys ? keys : ((last_keys && timer_elapsed32(last_keys_at) < 700) ? last_keys : 0);
    static int8_t previous_view = -1;
    static uint32_t previous_keys;
    static uint32_t last_player_draw;
    int8_t view = music_mode ? (queue_mode ? 3 : 2) : (symbols ? 1 : 0);
    bool view_changed = view != previous_view;
    if (view_changed) {
        oled_clear();
        previous_view = view;
        previous_keys = UINT32_MAX;
    }
    if (music_mode) {
        // Let the OLED driver flush all dirty blocks before drawing again.
        if (view_changed || timer_elapsed32(last_player_draw) >= 300) {
            if (queue_mode) {
                oled_set_cursor(0,0); oled_write("QUEUE  T UP / B DOWN ", false);
                oled_set_cursor(0,2);
                if (queue_status == 0) { oled_write("Waiting for phone    ", false); }
                else if (queue_status == 1) { oled_write("Queue not available  ", false); }
                else {
                    char line[22];
                    for (uint8_t i=0;i<3;i++) { oled_set_cursor(0,2+i); snprintf(line,sizeof(line),"%c %-9s          ",i==1?'>':' ',queue_lines[i]); oled_write(line,false); }
                }
                oled_set_cursor(0,6); oled_write("G PLAY  TAB BACK     ",false);
            } else draw_player();
            last_player_draw = timer_read32();
        }
    } else if (displayed_keys != previous_keys) {
        draw_keyboard(symbols ? symbols_image : base_image, displayed_keys);
        previous_keys = displayed_keys;
    }
    return false;
}
