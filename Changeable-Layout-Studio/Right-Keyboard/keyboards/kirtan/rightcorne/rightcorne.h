// Copyright 2026 Kirtan
// SPDX-License-Identifier: GPL-2.0-or-later

#pragma once

#include "quantum.h"

#define STUDIO_FLAG_SYNC_EN   (1U << 0)
#define STUDIO_FLAG_COMBO_EN  (1U << 1)
#define STUDIO_FLAG_INV_X     (1U << 2)
#define STUDIO_FLAG_INV_Y     (1U << 3)
#define STUDIO_FLAG_RGB_EN    (1U << 4)
#define STUDIO_FLAG_OLED_EN   (1U << 5)
#define STUDIO_CURVE_SHIFT    6

enum joy_layer_mode {
    JOY_MODE_MOUSE    = 0,
    JOY_MODE_ARROWS   = 1,
    JOY_MODE_SCROLL   = 2,
    JOY_MODE_DISABLED = 3,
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
    uint8_t  rgb_colors[5][3]; // [0]=BASE, [1]=SYMBOLS, [2]=NAV, [3]=FN, [4]=ACTIVE
} studio_cfg_t;

typedef struct __attribute__((packed)) {
    uint8_t joy_layer_modes[4]; // Per-layer stick behavior (BASE, SYMBOLS, NAV, FN)
    uint8_t scroll_speed_pct;   // 20..250%
    uint8_t arrow_deadzone;     // 50..350 ADC counts deflection threshold
    uint8_t arrow_click_mode;   // 0=Mouse Click, 1=Enter (KC_ENT), 2=Space (KC_SPC)
    uint8_t reserved;
} studio_ext_cfg_t;

_Static_assert(sizeof(studio_cfg_t) == 28, "studio_cfg_t must be 28 bytes");
_Static_assert(sizeof(studio_ext_cfg_t) == 8, "studio_ext_cfg_t must be 8 bytes");

bool                    rightcorne_joystick_button_down(void);
uint8_t                 rightcorne_get_active_joy_mode(void);
const studio_cfg_t     *rightcorne_get_cfg(void);
void                    rightcorne_set_cfg(const studio_cfg_t *cfg);
const studio_ext_cfg_t *rightcorne_get_ext_cfg(void);
void                    rightcorne_set_ext_cfg(const studio_ext_cfg_t *ext);
void                    rightcorne_calibrate_joystick(uint16_t *out_x, uint16_t *out_y);
void                    rightcorne_get_joystick_live(uint16_t *out_x, uint16_t *out_y, bool *out_sw);
void                    rightcorne_reset_studio_defaults(void);
