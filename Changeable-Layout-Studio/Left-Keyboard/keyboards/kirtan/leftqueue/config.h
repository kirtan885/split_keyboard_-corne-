// Copyright 2026 Kirtan
// SPDX-License-Identifier: GPL-2.0-or-later

#pragma once

// Standard SPI read boot stage for the YD board's external flash.
#define RP2040_FLASH_GENERIC_03H

#define I2C1_SDA_PIN GP4
#define I2C1_SCL_PIN GP5
#define OLED_DISPLAY_128X64
#define I2C_DRIVER I2CD0

#define OLED_UPDATE_PROCESS_LIMIT 4
#define TAPPING_TERM 200
#define TAPPING_TERM_PER_KEY
#define DEBOUNCE 15
#define TAP_CODE_DELAY 15

// Dynamic keymaps (default 4 layers) + 28-byte persistent Studio settings block in EEPROM.
#define EECONFIG_USER_DATA_SIZE 28
#define EECONFIG_USER_DATA_VERSION 0x4B4C0003UL
