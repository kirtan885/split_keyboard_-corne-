# Kirtan Split Handwired Corne Keyboard (Dual Standalone USB)

QMK firmware and Windows layer-sync bridge for Kirtan's 42-key handwired split Corne-style keyboard. Both halves run independent RP2040 boards plugged directly into separate USB ports on Windows 11 with **no TRRS or serial wire** between halves.

## Repository Layout

- `Kirtan-Queue-Test/` — **Left half** (`kirtan/leftqueue`, USB `0xFEED:0x4B36`)
  - 128×64 SSD1306 I2C OLED (`GP4` SDA, `GP5` SCL, `I2CD0`) with interactive layer/WPM HUD, `NAV`/`FN` key grids, and Spotify/Android Queue mode
  - Ready-to-flash binary: `Kirtan-Queue-Test/left-queue-test.uf2`
- `Kirtan-Right-Corne/` — **Right half** (`kirtan/rightcorne`, USB `0xFEED:0x4B38`)
  - `GP23` WS2812 status LED (Green while key pressed; Blue `BASE`, Cyan `SYMBOLS`, Amber `NAV`, Purple `FN`)
  - Windows Raw HID sync bridge: `Kirtan-Right-Corne/split_sync_bridge.py` + `Kirtan-Right-Corne/START-SPLIT-SYNC.bat`
  - Ready-to-flash binaries: `Kirtan-Right-Corne/kirtan_rightcorne_default.uf2` and `Kirtan-Right-Corne/kirtan_rightcorne_test.uf2` (`A`–`X` matrix wiring check)

## Hardware Pinout (`COL2ROW`, `RP2040_FLASH_GENERIC_03H`)

- **Left (`leftqueue`):**
  - Rows: `GP6`, `GP7`, `GP8`, `GP9`
  - Cols: `GP10`, `GP11`, `GP12`, `GP13`, `GP14`, `GP15`
  - OLED: `GP4` (SDA), `GP5` (SCL)
- **Right (`rightcorne`):**
  - Rows: `GP6`, `GP7`, `GP8`, `GP9`
  - Cols (left-to-right physical order): `GP10`, `GP11`, `GP12`, `GP15`, `GP14`, `GP13`
  - RGB LED: `GP23` (1 WS2812 LED, `vendor` PIO driver)

## Keymap Overview (`BASE=0`, `SYMBOLS=1`, `NAV=2`, `FN=3`)

- **Left half:**
  - Top-left outer key: `LT(NAV, KC_TAB)` (tap `Tab`, hold > 200 ms for **Layer 2 `NAV`**)
  - Thumbs (inner to outer):
    - `SYM_THUMB` (tap `Tab`, hold for **Layer 1 `SYMBOLS`**; also Spotify/Queue mode trigger)
    - `LGUI_T(KC_ENT)` (tap `Enter`, hold > 200 ms for **Windows key `LGUI`**)
    - `KC_LCTL` (becomes `MO(FN)` while `SYMBOLS` is held)
- **Right half:**
  - Thumbs (inner to outer): `KC_SPC` (Space), `KC_BSPC` (Backspace), `KC_RSFT` (Right Shift)
  - Outer pinky bottom (`fn`): `MO(FN)` (hold for **Layer 3 `FN`**)
  - Combo: `J + K = Esc` (`COMBO_TERM 40`)
- **Cross-half Raw HID Sync (`0xFF60:0x61`):**
  - `split_sync_bridge.py` relays `L` (layer bitmask), `K` (one-shot consume), and `R` (resync) packets between `0x4B36` and `0x4B38` while coexisting with `spotify_bridge.py`.

## Build Instructions (QMK MSYS)

1. Copy `keyboards/kirtan/leftqueue` and/or `keyboards/kirtan/rightcorne` into `qmk_firmware/keyboards/kirtan/`.
2. Compile in QMK MSYS:
   ```bash
   qmk compile -kb kirtan/leftqueue -km default -c -j 0
   qmk compile -kb kirtan/rightcorne -km default -c -j 0
   qmk compile -kb kirtan/rightcorne -km test -c -j 0
   ```
3. Hold `BOOTSEL` on only one RP2040 at a time and copy the `.uf2` file to `RPI-RP2`.
