#include QMK_KEYBOARD_H

const uint16_t PROGMEM keymaps[][MATRIX_ROWS][MATRIX_COLS] = {
    [0] = LAYOUT_ortho_4x6(
        KC_A, KC_B, KC_C, KC_D, KC_E, KC_F,
        KC_G, KC_H, KC_I, KC_J, KC_K, KC_L,
        KC_M, KC_N, KC_O, KC_P, KC_Q, KC_R,
        KC_S, KC_T, KC_U, KC_V, KC_W, KC_X
    )
};

static uint8_t last_row;
static uint8_t last_col;
static bool key_seen;

void keyboard_post_init_user(void) {
    rgblight_disable_noeeprom();
}

bool process_record_user(uint16_t keycode, keyrecord_t *record) {
    (void)keycode;
    if (record->event.pressed) {
        last_row = record->event.key.row;
        last_col = record->event.key.col;
        key_seen = true;
    }
    return true;
}

oled_rotation_t oled_init_user(oled_rotation_t rotation) {
    (void)rotation;
    return OLED_ROTATION_180;
}

bool oled_task_user(void) {
    oled_set_cursor(0, 0);
    oled_write_ln_P(PSTR("   KIRTAN KEYBOARD"), false);
    oled_write_ln_P(PSTR("--------------------"), false);
    oled_write_ln_P(PSTR("  LEFT MATRIX TEST"), false);
    oled_write_ln_P(PSTR(""), false);
    oled_write_P(PSTR(" LAST KEY : "), false);
    if (key_seen && last_row < 4 && last_col < 6) {
        oled_write_char('A' + last_row * 6 + last_col, false);
    } else {
        oled_write_char('-', false);
    }
    oled_write_ln_P(PSTR("       "), false);
    oled_write_P(PSTR(" POSITION : "), false);
    if (key_seen && last_row < 4 && last_col < 6) {
        oled_write_char('R', false);
        oled_write_char('1' + last_row, false);
        oled_write_char(' ', false);
        oled_write_char('C', false);
        oled_write_char('1' + last_col, false);
    } else {
        oled_write_P(PSTR("-- --"), false);
    }
    oled_write_ln_P(PSTR("   "), false);
    oled_write_ln_P(PSTR("--------------------"), false);
    oled_write_ln_P(PSTR("   PRESS EACH KEY"), false);
    return false;
}
