// Copyright 2026 Kirtan
// SPDX-License-Identifier: GPL-2.0-or-later

#include "rightcorne.h"

#ifdef POINTING_DEVICE_ENABLE
#    include "analog.h"
#    include "gpio.h"
#    include "pointing_device.h"
#    include "timer.h"

#    define JOYSTICK_AXIS_TRAVEL 490
#    define JOYSTICK_SW_DEBOUNCE_MS 20

static int32_t  mouse_acc_x = 0;
static int32_t  mouse_acc_y = 0;
static bool     switch_raw_previous = false;
static bool     switch_stable       = false;
static uint16_t switch_changed_at   = 0;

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
    if (abs_delta <= JOYSTICK_DEADZONE) {
        // Drop residual sub-pixel fraction inside deadzone to stop cursor creep.
        *accum = 0;
        return 0;
    }

    int32_t mag = abs_delta - JOYSTICK_DEADZONE;
    if (mag > JOYSTICK_AXIS_TRAVEL) {
        mag = JOYSTICK_AXIS_TRAVEL;
    }

    // Q8 fixed-point speed (1/256 px per 8 ms): fine 1px control near center + fast full-tilt sweep.
    int32_t speed_q8 = 24 + (mag * 96) / JOYSTICK_AXIS_TRAVEL + (mag * mag) / 100;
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

bool pointing_device_driver_init(void) {
    gpio_set_pin_input_high(JOYSTICK_SW_PIN);
    mouse_acc_x         = 0;
    mouse_acc_y         = 0;
    switch_raw_previous = false;
    switch_stable       = false;
    switch_changed_at   = timer_read();
    return true;
}

report_mouse_t pointing_device_driver_get_report(report_mouse_t mouse_report) {
    uint16_t raw_x = read_adc_settled(JOYSTICK_VRX_PIN);
    uint16_t raw_y = read_adc_settled(JOYSTICK_VRY_PIN);

    // VRX sweeps 1018 (left) -> 512 (rest) -> 5 (right), so +X is (center - raw).
    int32_t raw_dx = (int32_t)JOYSTICK_X_CENTER - (int32_t)raw_x;
    // VRY sweeps 5 (up) -> 502 (rest) -> 1018 (down), matching HID mouse Y (-Y = up).
    int32_t raw_dy = (int32_t)raw_y - (int32_t)JOYSTICK_Y_CENTER;

    mouse_report.x = axis_to_mouse_delta(raw_dx, &mouse_acc_x);
    mouse_report.y = axis_to_mouse_delta(raw_dy, &mouse_acc_y);

    bool pressed = !gpio_read_pin(JOYSTICK_SW_PIN);
    if (pressed != switch_raw_previous) {
        switch_raw_previous = pressed;
        switch_changed_at   = timer_read();
    }
    if (pressed != switch_stable && timer_elapsed(switch_changed_at) >= JOYSTICK_SW_DEBOUNCE_MS) {
        switch_stable = pressed;
    }

    mouse_report.buttons = pointing_device_handle_buttons(mouse_report.buttons, switch_stable, POINTING_DEVICE_BUTTON1);
    return mouse_report;
}

uint16_t pointing_device_driver_get_cpi(void) {
    return 0;
}

void pointing_device_driver_set_cpi(uint16_t cpi) {
    (void)cpi;
}
#else
bool rightcorne_joystick_button_down(void) {
    return false;
}
#endif
