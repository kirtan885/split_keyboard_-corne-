# Kirtan Split Handwired Corne Keyboard (Dual Standalone USB)

QMK firmware and Windows layer-sync bridge for Kirtan's 42-key handwired split Corne-style keyboard. Both halves run independent RP2040 boards plugged directly into separate USB ports on Windows 11 with **no TRRS or serial wire** between halves.

## Three Separate Firmware Editions

Each edition is kept in its own independent top-level folder so nothing is mixed:

- **[Without-Joystick/](Without-Joystick)** *(frozen `v1.0-both-keyboards-complete`)*
  - `Without-Joystick/Left-Keyboard/` — `kirtan/leftqueue` (`0xFEED:0x4B36`), `left-queue-test.uf2`
  - `Without-Joystick/Right-Keyboard/` — `kirtan/rightcorne` (`0xFEED:0x4B38`), `kirtan_rightcorne_default.uf2` (pure keyboard only, no ADC/mouse driver) and `kirtan_rightcorne_test.uf2`
  - `Without-Joystick/Layer-Sync-Bridge/` — `split_sync_bridge.py` + `START-SPLIT-SYNC.bat`
- **[With-Joystick/](With-Joystick)** *(static `v2.0-both-keyboards-joystick`, no Studio EEPROM changes)*
  - `With-Joystick/Left-Keyboard/` — `kirtan/leftqueue` (`0xFEED:0x4B36`), `left-queue-test.uf2`
  - `With-Joystick/Right-Keyboard/` — `kirtan/rightcorne` (`0xFEED:0x4B38`), `kirtan_rightcorne_default.uf2` (keyboard + analog thumbstick **mouse cursor & left click**) and `kirtan_rightcorne_test.uf2`
  - `With-Joystick/Layer-Sync-Bridge/` — `split_sync_bridge.py` + `START-SPLIT-SYNC.bat`
- **[Changeable-Layout-Studio/](Changeable-Layout-Studio)** *(zero-reflash Studio edition)*
  - `Changeable-Layout-Studio/Keyboard-Studio.html` — self-contained browser configurator preloaded with Kirtan's 4-layer Corne layout; remap all 4 layers on both halves, tune joystick cursor speed/curve/deadzone/calibration, toggle RGB/OLED/combo/tapping term, and run REST API calls without reflashing firmware
  - `Changeable-Layout-Studio/Left-Keyboard/` — `kirtan/leftqueue` (`0xFEED:0x4B36`), `left-queue-test.uf2` (dynamic 4-layer EEPROM keymaps + Studio RPC)
  - `Changeable-Layout-Studio/Right-Keyboard/` — `kirtan/rightcorne` (`0xFEED:0x4B38`), `kirtan_rightcorne_default.uf2` (analog thumbstick mouse + dynamic 4-layer EEPROM keymaps + Studio RPC) and `kirtan_rightcorne_test.uf2`
  - `Changeable-Layout-Studio/Layer-Sync-Bridge/` — `split_sync_bridge.py` (USB Raw HID layer sync + `http://127.0.0.1:8765` REST API) + `START-SPLIT-SYNC.bat`

## Hardware Pinout (`COL2ROW`, `RP2040_FLASH_GENERIC_03H`)

- **Left (`leftqueue`):**
  - Rows: `GP6`, `GP7`, `GP8`, `GP9`
  - Cols: `GP10`, `GP11`, `GP12`, `GP13`, `GP14`, `GP15`
  - OLED: `GP4` (SDA), `GP5` (SCL), `I2CD0`
- **Right (`rightcorne`):**
  - Rows: `GP6`, `GP7`, `GP8`, `GP9`
  - Cols (left-to-right physical order): `GP10`, `GP11`, `GP12`, `GP15`, `GP14`, `GP13`
  - RGB LED: `GP23` (1 WS2812 LED, `vendor` PIO driver)
  - Analog Thumbstick Mouse (`With-Joystick/` only — `VCC` -> `3V3` pin 36, Probots YD-RP2040 `VREF` linked to `3V3`):
    - `VRX` -> `GP26` (`ADC0`, pin 31, calibrated `1018` / `512` / `5`, inverted so right = `+X`)
    - `VRY` -> `GP27` (`ADC1`, pin 32, calibrated `5` / `502` / `1018`)
    - `SW` -> `GP28` (pin 34, internal pull-up, 20 ms debounce -> Mouse Left Click)

## Keymap Overview (`BASE=0`, `SYMBOLS=1`, `NAV=2`, `FN=3`)

- **Left half:**
  - Top-left outer key: `LT(NAV, KC_TAB)` (tap `Tab`, hold > 200 ms for **Layer 2 `NAV`**)
  - Thumbs (inner to outer): `SYM_THUMB` (tap `Tab`, hold for **Layer 1 `SYMBOLS`**; also Spotify/Queue mode trigger), `LGUI_T(KC_ENT)` (tap `Enter`, hold > 200 ms for **Windows key `LGUI`**), `KC_LCTL` (becomes `MO(FN)` while `SYMBOLS` is held)
- **Right half:**
  - Thumbs (inner to outer): `KC_SPC` (Space), `KC_BSPC` (Backspace), `KC_RSFT` (Right Shift)
  - Outer pinky bottom (`fn`): `MO(FN)` (hold for **Layer 3 `FN`**)
  - Combo: `J + K = Esc` (`COMBO_TERM 40`)
- **Cross-half Raw HID Sync (`0xFF60:0x61`):**
  - `split_sync_bridge.py` relays `L` (layer bitmask), `K` (one-shot consume), and `R` (resync) packets between `0x4B36` and `0x4B38` while coexisting with `spotify_bridge.py`.

## Build Instructions (QMK MSYS)

1. Copy `keyboards/kirtan/leftqueue` and/or `keyboards/kirtan/rightcorne` from either `Without-Joystick/` or `With-Joystick/` into `qmk_firmware/keyboards/kirtan/`.
2. Compile in QMK MSYS:
   ```bash
   qmk compile -kb kirtan/leftqueue -km default -c -j 0
   qmk compile -kb kirtan/rightcorne -km default -c -j 0
   qmk compile -kb kirtan/rightcorne -km test -c -j 0
   ```
3. Hold `BOOTSEL` on only one RP2040 at a time and copy the `.uf2` file to `RPI-RP2`.
