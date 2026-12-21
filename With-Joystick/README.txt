COMPLETE BOTH KEYBOARDS - WITH RIGHT ANALOG JOYSTICK MOUSE
===========================================================

This folder contains the complete standalone-USB firmware for BOTH halves
with the Probots YD-RP2040 analog thumbstick integrated as a mouse + left
click on the right half.

1. Left-Keyboard/ (0xFEED:0x4B36, keyboard: kirtan/leftqueue)
   - Flash: Left-Keyboard\left-queue-test.uf2
   - Features: Reddit Corne left layout, LT(NAV, KC_TAB) hold for Layer 2,
     SYM_THUMB for Layer 1, LGUI_T(KC_ENT) for Enter / hold Windows key,
     interactive 128x64 OLED (HUD + NAV/FN grids + Spotify/Queue mode),
     DEBOUNCE 15, TAP_CODE_DELAY 15, matrix_is_on() Spotify volume fix,
     deferred Raw HID sync.

2. Right-Keyboard/ (0xFEED:0x4B38, keyboard: kirtan/rightcorne)
   - Flash: Right-Keyboard\kirtan_rightcorne_default.uf2
   - Matrix wiring check binary: Right-Keyboard\kirtan_rightcorne_test.uf2
   - Keyboard: instant KC_SPC / KC_BSPC / KC_RSFT thumbs, hold MO(FN) pinky,
     J+K=Esc combo, GP23 RGB status LED, DEBOUNCE 15, QUICK_TAP_TERM 0,
     deferred Raw HID sync.
   - Analog Thumbstick Mouse (3.3 V only, VREF linked to 3V3):
     - VRX -> GP26 (ADC0, calibrated 1018/512/5, inverted so right = +X)
     - VRY -> GP27 (ADC1, calibrated 5/502/1018, up = -Y)
     - SW  -> GP28 (INPUT_PULLUP, 20 ms debounce -> Mouse Left Click)
     - Deadzone: +/-14 counts, post-mux ADC settle + 4x average, 8 ms polling.

3. Layer-Sync-Bridge/
   - Run START-SPLIT-SYNC.bat on Windows so Layer 1, Layer 2, and FN sync
     live between 0x4B36 and 0x4B38 over USB Raw HID (0xFF60:0x61) with no
     wire between halves.
