#include QMK_KEYBOARD_H

const uint16_t PROGMEM keymaps[][MATRIX_ROWS][MATRIX_COLS] = {
    [0] = LAYOUT_ortho_4x4(
        KC_1, KC_2, KC_3, KC_4,
        KC_5, KC_6, KC_7, KC_8,
        KC_9, KC_0, KC_A, KC_B,
        KC_C, KC_D, KC_E, KC_F
    )
};

void keyboard_post_init_user(void) {
    rgblight_enable_noeeprom();
    rgblight_mode_noeeprom(RGBLIGHT_MODE_STATIC_LIGHT);
    rgblight_setrgb(0, 0, 24);
}

bool process_record_user(uint16_t keycode, keyrecord_t *record) {
    (void)keycode;
    if (record->event.pressed) {
        rgblight_setrgb(0, 24, 0);
    } else {
        rgblight_setrgb(0, 0, 24);
    }
    return true;
}

bool oled_task_user(void) {
    oled_set_cursor(0, 0);
    oled_write_ln_P(PSTR("KIRTAN KEYPAD"), false);
    oled_write_ln_P(PSTR("OLED READY"), false);
    oled_write_ln_P(PSTR("1234"), false);
    oled_write_ln_P(PSTR("5678"), false);
    oled_write_ln_P(PSTR("90AB"), false);
    oled_write_ln_P(PSTR("CDEF"), false);
    return false;
}
