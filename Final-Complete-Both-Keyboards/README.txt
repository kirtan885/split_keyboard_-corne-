FINAL COMPLETE BASELINE - BOTH KEYBOARDS (PRE-JOYSTICK)
========================================================

This folder freezes the complete working non-joystick firmware and sync bridge
for both standalone USB RP2040 halves (Git tag: v1.0-both-keyboards-complete).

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
   - Features: Reddit Corne right layout, instant KC_SPC / KC_BSPC / KC_RSFT
     thumbs, hold MO(FN) pinky, J+K=Esc combo, GP23 RGB layer/key LED,
     DEBOUNCE 15, QUICK_TAP_TERM 0, deferred Raw HID sync.

3. Layer-Sync-Bridge/
   - Run START-SPLIT-SYNC.bat on Windows so Layer 1, Layer 2, and FN sync
     live between 0x4B36 and 0x4B38 over USB Raw HID (0xFF60:0x61) with no
     wire between halves.
