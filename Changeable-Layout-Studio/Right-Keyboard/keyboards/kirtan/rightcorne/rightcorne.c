// Copyright 2026 Kirtan
// SPDX-License-Identifier: GPL-2.0-or-later

#include "rightcorne.h"
#include "eeconfig.h"
#include <string.h>

#ifdef DYNAMIC_KEYMAP_ENABLE
#    include "dynamic_keymap.h"
#endif

#ifdef POINTING_DEVICE_ENABLE
#    include "analog.h"
#    include "gpio.h"
#    include "pointing_device.h"
#    include "timer.h"

#    define JOYSTICK_AXIS_TRAVEL 490
#    define JOYSTICK_SW_DEBOUNCE_MS 20

static int32_t  mouse_acc_x         = 0;
static int32_t  mouse_acc_y         = 0;
static bool     switch_raw_previous = false;
static bool     switch_stable       = false;
static uint16_t switch_changed_at   = 0;
static uint32_t last_adc_sample_ms  = 0;
static uint16_t live_raw_x          = JOYSTICK_X_CENTER;
static uint16_t live_raw_y          = JOYSTICK_Y_CENTER;
#endif

static studio_cfg_t studio_cfg;

static void fill_default_cfg(studio_cfg_t *cfg) {
    cfg->tapping_term    = TAPPING_TERM;
    cfg->mouse_speed_pct = 100;
    cfg->joy_x_center    = JOYSTICK_X_CENTER;
    cfg->joy_y_center    = JOYSTICK_Y_CENTER;
    cfg->flags           = STUDIO_FLAG_SYNC_EN | STUDIO_FLAG_COMBO_EN | STUDIO_FLAG_INV_X | STUDIO_FLAG_RGB_EN;
    cfg->joy_deadzone    = JOYSTICK_DEADZONE;
    cfg->joy_throttle_ms = 8;
    cfg->joy_click_btn   = 0; // POINTING_DEVICE_BUTTON1 (left click)
    cfg->rgb_brightness  = 12;

    static const uint8_t default_palette[5][3] = {
        {0, 0, 200},   // BASE: blue
        {0, 200, 200}, // SYMBOLS: cyan
        {200, 140, 0}, // NAV: amber
        {200, 0, 200}, // FN: purple
        {0, 220, 0},   // ACTIVE: green
    };
    memcpy(cfg->rgb_colors, default_palette, sizeof(default_palette));
}

static bool sanitize_cfg(studio_cfg_t *cfg) {
    bool modified = false;
    if (cfg->tapping_term == 0 && cfg->mouse_speed_pct == 0 && cfg->joy_x_center == 0 && cfg->joy_y_center == 0) {
        fill_default_cfg(cfg);
        return true;
    }
    if (cfg->tapping_term < 50 || cfg->tapping_term > 600) { cfg->tapping_term = TAPPING_TERM; modified = true; }
    if (cfg->mouse_speed_pct < 10 || cfg->mouse_speed_pct > 400) { cfg->mouse_speed_pct = 100; modified = true; }
    if (cfg->joy_x_center < 50 || cfg->joy_x_center > 970) { cfg->joy_x_center = JOYSTICK_X_CENTER; modified = true; }
    if (cfg->joy_y_center < 50 || cfg->joy_y_center > 970) { cfg->joy_y_center = JOYSTICK_Y_CENTER; modified = true; }
    if (cfg->joy_deadzone < 2 || cfg->joy_deadzone > 80) { cfg->joy_deadzone = JOYSTICK_DEADZONE; modified = true; }
    if (cfg->joy_throttle_ms < 2 || cfg->joy_throttle_ms > 30) { cfg->joy_throttle_ms = 8; modified = true; }
    if (cfg->joy_click_btn > 3) { cfg->joy_click_btn = 0; modified = true; }
    if (cfg->rgb_brightness > 100) { cfg->rgb_brightness = 100; modified = true; }
    return modified;
}

static void apply_runtime_cfg(void) {
#ifdef COMBO_ENABLE
    if (studio_cfg.flags & STUDIO_FLAG_COMBO_EN) {
        combo_enable();
    } else {
        combo_disable();
    }
#endif
}

const studio_cfg_t *rightcorne_get_cfg(void) {
    return &studio_cfg;
}

void rightcorne_set_cfg(const studio_cfg_t *cfg) {
    studio_cfg = *cfg;
    sanitize_cfg(&studio_cfg);
    eeconfig_update_kb_datablock(&studio_cfg, 0, sizeof(studio_cfg));
    apply_runtime_cfg();
}

void rightcorne_reset_studio_defaults(void) {
    fill_default_cfg(&studio_cfg);
    eeconfig_update_kb_datablock(&studio_cfg, 0, sizeof(studio_cfg));
#ifdef DYNAMIC_KEYMAP_ENABLE
    dynamic_keymap_reset();
#endif
    apply_runtime_cfg();
}

void eeconfig_init_kb_datablock(void) {
    // Runs inside quantum_init()->eeconfig_prepare_datablocks() before keyboard_post_init_kb.
    fill_default_cfg(&studio_cfg);
    eeconfig_update_kb_datablock(&studio_cfg, 0, sizeof(studio_cfg));
#ifdef DYNAMIC_KEYMAP_ENABLE
    dynamic_keymap_reset();
#endif
}

void eeconfig_init_kb(void) {
    fill_default_cfg(&studio_cfg);
    eeconfig_update_kb_datablock(&studio_cfg, 0, sizeof(studio_cfg));
#ifdef DYNAMIC_KEYMAP_ENABLE
    dynamic_keymap_reset();
#endif
    eeconfig_init_user();
}

void keyboard_post_init_kb(void) {
    if (!eeconfig_is_kb_datablock_valid()) {
        eeconfig_init_kb_datablock();
    } else {
        eeconfig_read_kb_datablock(&studio_cfg, 0, sizeof(studio_cfg));
        if (sanitize_cfg(&studio_cfg)) {
            eeconfig_update_kb_datablock(&studio_cfg, 0, sizeof(studio_cfg));
        }
    }
    apply_runtime_cfg();
    keyboard_post_init_user();
}

#ifdef TAPPING_TERM_PER_KEY
uint16_t get_tapping_term(uint16_t keycode, keyrecord_t *record) {
    (void)keycode;
    (void)record;
    return studio_cfg.tapping_term ? studio_cfg.tapping_term : TAPPING_TERM;
}
#endif

#ifdef POINTING_DEVICE_ENABLE
/**
 * @brief Read a settled 10-bit ADC sample after discarding the post-mux sample.
 */
static uint16_t read_adc_settled(pin_t pin) {
    // Discard first conversion after switching ADC mux so RP2040 S&H settles.
    (void)analogReadPin(pin);
    uint32_t sum = 0;
    for (uint8_t i = 0; i < 4; i++) {
        sum += (uint16_t)analogReadPin(pin);
    }
    return (uint16_t)(sum >> 2);
}

/**
 * @brief Convert raw calibrated deflection into sub-pixel smooth mouse delta.
 */
static int8_t axis_to_mouse_delta(int32_t raw_delta, int32_t *accum) {
    int32_t abs_delta = raw_delta < 0 ? -raw_delta : raw_delta;
    if (abs_delta <= (int32_t)studio_cfg.joy_deadzone) {
        // Drop residual sub-pixel fraction inside deadzone to stop cursor creep.
        *accum = 0;
        return 0;
    }

    int32_t mag = abs_delta - (int32_t)studio_cfg.joy_deadzone;
    if (mag > JOYSTICK_AXIS_TRAVEL) {
        mag = JOYSTICK_AXIS_TRAVEL;
    }

    uint8_t curve    = (studio_cfg.flags >> STUDIO_CURVE_SHIFT) & 0x03;
    int32_t base_q8  = 24;
    int32_t quad_div = 100;
    if (curve == 1) {
        // Precision curve: gentler low and mid-tilt motion.
        base_q8  = 16;
        quad_div = 160;
    } else if (curve == 2) {
        // Fast curve: higher responsiveness for quick sweeps.
        base_q8  = 34;
        quad_div = 65;
    }

    int32_t speed_q8 = base_q8 + (mag * 96) / JOYSTICK_AXIS_TRAVEL + (mag * mag) / quad_div;
    speed_q8         = (speed_q8 * (int32_t)studio_cfg.mouse_speed_pct) / 100;
    if (speed_q8 < 8) {
        speed_q8 = 8;
    }
    if (raw_delta < 0) {
        speed_q8 = -speed_q8;
    }

    *accum += speed_q8;
    int32_t step = *accum / 256;
    *accum %= 256;

    if (step > 127) {
        return 127;
    }
    if (step < -127) {
        return -127;
    }
    return (int8_t)step;
}

bool rightcorne_joystick_button_down(void) {
    return switch_stable;
}

void rightcorne_calibrate_joystick(uint16_t *out_x, uint16_t *out_y) {
    uint16_t cx = read_adc_settled(JOYSTICK_VRX_PIN);
    uint16_t cy = read_adc_settled(JOYSTICK_VRY_PIN);
    live_raw_x  = cx;
    live_raw_y  = cy;
    mouse_acc_x = 0;
    mouse_acc_y = 0;
    studio_cfg.joy_x_center = cx;
    studio_cfg.joy_y_center = cy;
    eeconfig_update_kb_datablock(&studio_cfg, 0, sizeof(studio_cfg));
    *out_x = cx;
    *out_y = cy;
}

void rightcorne_get_joystick_live(uint16_t *out_x, uint16_t *out_y, bool *out_sw) {
    *out_x  = live_raw_x;
    *out_y  = live_raw_y;
    *out_sw = switch_stable;
}

bool pointing_device_driver_init(void) {
    gpio_set_pin_input_high(JOYSTICK_SW_PIN);
    mouse_acc_x         = 0;
    mouse_acc_y         = 0;
    switch_raw_previous = false;
    switch_stable       = false;
    switch_changed_at   = timer_read();
    last_adc_sample_ms  = timer_read32();
    return true;
}

report_mouse_t pointing_device_driver_get_report(report_mouse_t mouse_report) {
    bool pressed = !gpio_read_pin(JOYSTICK_SW_PIN);
    if (pressed != switch_raw_previous) {
        switch_raw_previous = pressed;
        switch_changed_at   = timer_read();
    }
    if (pressed != switch_stable && timer_elapsed(switch_changed_at) >= JOYSTICK_SW_DEBOUNCE_MS) {
        switch_stable = pressed;
    }

    // Clear all mapped stick click bits before setting the active button index.
    mouse_report.buttons &= ~((1U << POINTING_DEVICE_BUTTON1) | (1U << POINTING_DEVICE_BUTTON2) | (1U << POINTING_DEVICE_BUTTON3));
    if (studio_cfg.joy_click_btn == 0) {
        mouse_report.buttons = pointing_device_handle_buttons(mouse_report.buttons, switch_stable, POINTING_DEVICE_BUTTON1);
    } else if (studio_cfg.joy_click_btn == 1) {
        mouse_report.buttons = pointing_device_handle_buttons(mouse_report.buttons, switch_stable, POINTING_DEVICE_BUTTON2);
    } else if (studio_cfg.joy_click_btn == 2) {
        mouse_report.buttons = pointing_device_handle_buttons(mouse_report.buttons, switch_stable, POINTING_DEVICE_BUTTON3);
    }

    if (timer_elapsed32(last_adc_sample_ms) < studio_cfg.joy_throttle_ms) {
        mouse_report.x = 0;
        mouse_report.y = 0;
        return mouse_report;
    }
    last_adc_sample_ms = timer_read32();

    uint16_t raw_x = read_adc_settled(JOYSTICK_VRX_PIN);
    uint16_t raw_y = read_adc_settled(JOYSTICK_VRY_PIN);
    live_raw_x     = raw_x;
    live_raw_y     = raw_y;

    int32_t raw_dx = (studio_cfg.flags & STUDIO_FLAG_INV_X)
                       ? ((int32_t)studio_cfg.joy_x_center - (int32_t)raw_x)
                       : ((int32_t)raw_x - (int32_t)studio_cfg.joy_x_center);
    int32_t raw_dy = (studio_cfg.flags & STUDIO_FLAG_INV_Y)
                       ? ((int32_t)studio_cfg.joy_y_center - (int32_t)raw_y)
                       : ((int32_t)raw_y - (int32_t)studio_cfg.joy_y_center);

    mouse_report.x = axis_to_mouse_delta(raw_dx, &mouse_acc_x);
    mouse_report.y = axis_to_mouse_delta(raw_dy, &mouse_acc_y);
    return mouse_report;
}

uint16_t pointing_device_driver_get_cpi(void) {
    return studio_cfg.mouse_speed_pct;
}

void pointing_device_driver_set_cpi(uint16_t cpi) {
    studio_cfg.mouse_speed_pct = cpi;
    sanitize_cfg(&studio_cfg);
    eeconfig_update_kb_datablock(&studio_cfg, 0, sizeof(studio_cfg));
}
#else
bool rightcorne_joystick_button_down(void) {
    return false;
}

void rightcorne_calibrate_joystick(uint16_t *out_x, uint16_t *out_y) {
    *out_x = JOYSTICK_X_CENTER;
    *out_y = JOYSTICK_Y_CENTER;
}

void rightcorne_get_joystick_live(uint16_t *out_x, uint16_t *out_y, bool *out_sw) {
    *out_x  = JOYSTICK_X_CENTER;
    *out_y  = JOYSTICK_Y_CENTER;
    *out_sw = false;
}
#endif
