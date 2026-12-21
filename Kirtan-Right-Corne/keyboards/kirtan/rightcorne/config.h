// Copyright 2026 Kirtan
// SPDX-License-Identifier: GPL-2.0-or-later

#pragma once

// Standard SPI read boot stage for the YD-RP2040 board's external flash.
#define RP2040_FLASH_GENERIC_03H

#define TAPPING_TERM 200
#define QUICK_TAP_TERM 0
#define DEBOUNCE 15
#define COMBO_TERM 40
#define ONESHOT_TIMEOUT 3000

// Analog thumbstick mouse on GP26 (VRX), GP27 (VRY), GP28 (SW left click) at 3.3 V.
#define POINTING_DEVICE_TASK_THROTTLE_MS 8
#define JOYSTICK_VRX_PIN GP26
#define JOYSTICK_VRY_PIN GP27
#define JOYSTICK_SW_PIN GP28
#define JOYSTICK_X_CENTER 512
#define JOYSTICK_Y_CENTER 502
#define JOYSTICK_DEADZONE 14
