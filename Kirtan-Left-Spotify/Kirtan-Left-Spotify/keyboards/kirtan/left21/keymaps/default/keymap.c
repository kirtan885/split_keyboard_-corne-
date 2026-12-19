#include QMK_KEYBOARD_H

enum layers { BASE, SYMBOLS };

const uint16_t PROGMEM keymaps[][MATRIX_ROWS][MATRIX_COLS] = {
    [BASE] = LAYOUT_ortho_4x6(
        KC_T,    KC_R,    KC_E,    KC_W,    KC_Q,    KC_TAB,
        KC_G,    KC_F,    KC_D,    KC_S,    KC_A,    OSM(MOD_LALT),
        KC_B,    KC_V,    KC_C,    KC_X,    KC_Z,    OSM(MOD_LSFT),
        KC_NO,   KC_NO,   KC_NO,   LT(SYMBOLS, KC_TAB), LGUI_T(KC_ENT), KC_LCTL
    ),
    [SYMBOLS] = LAYOUT_ortho_4x6(
        KC_PERC, KC_DLR,  KC_HASH, KC_AT,   KC_EXLM, KC_TRNS,
        KC_5,    KC_4,    KC_3,    KC_2,    KC_1,    KC_TRNS,
        KC_LCBR, KC_LBRC, KC_LABK, KC_PIPE, KC_EQL,  KC_TILD,
        KC_NO,   KC_NO,   KC_NO,   KC_TRNS, KC_TRNS, KC_TRNS
    )
};

void keyboard_post_init_user(void) {
    rgblight_disable_noeeprom();
}

oled_rotation_t oled_init_user(oled_rotation_t rotation) {
    (void)rotation;
    return OLED_ROTATION_180;
}

bool oled_task_user(void) {
    oled_set_cursor(0, 0);
    oled_write_ln_P(PSTR("   KIRTAN KEYBOARD"), false);
    oled_write_ln_P(PSTR("--------------------"), false);
    oled_write_ln_P(PSTR("     LEFT HALF"), false);
    oled_write_ln_P(PSTR(""), false);
    if (layer_state_is(SYMBOLS)) {
        oled_write_ln_P(PSTR("  LAYER: SYMBOLS    "), false);
    } else {
        oled_write_ln_P(PSTR("  LAYER: BASE       "), false);
    }
    oled_write_ln_P(PSTR(""), false);
    oled_write_ln_P(PSTR("--------------------"), false);
    oled_write_ln_P(PSTR("    READY"), false);
    return false;
}
