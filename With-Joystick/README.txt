COMPLETE BOTH KEYBOARDS - WITH JOYSTICK MOUSE + LIVE KEYBOARD STUDIO
======================================================================

Flash ONCE per Pico, then edit all 4 layers (BASE, SYMBOLS, NAV, FN),
joystick cursor speed, deadzone, calibration, tapping term, combos, OLED,
and RGB colors live in Keyboard-Studio.html (saved permanently in RP2040
EEPROM — no reflashing required).

1. Left-Keyboard/ (0xFEED:0x4B36, keyboard: kirtan/leftqueue)
   - Flash: Left-Keyboard\left-queue-test.uf2
   - Dynamic keymap (4 layers), live OLED + WPM + Spotify/Queue mode,
     DEBOUNCE 15, TAP_CODE_DELAY 15, deferred Raw HID sync, Studio RPC.

2. Right-Keyboard/ (0xFEED:0x4B38, keyboard: kirtan/rightcorne)
   - Flash: Right-Keyboard\kirtan_rightcorne_default.uf2
   - Dynamic keymap (4 layers), analog thumbstick mouse (GP26 VRX, GP27 VRY,
     GP28 SW left/right/middle click), GP23 RGB LED, J+K=Esc combo,
     Studio RPC + persistent EEPROM settings.

3. Keyboard Studio & REST API (Zero-Reflash Configurator):
   - Run Layer-Sync-Bridge\START-SPLIT-SYNC.bat (starts USB layer sync +
     local HTTP JSON REST API on http://127.0.0.1:8765).
   - Open With-Joystick\Keyboard-Studio.html or http://127.0.0.1:8765/
     in any browser (or use Direct WebHID in Chrome/Edge if bridge is off).
   - API endpoints:
     GET  /api/status
     GET  /api/config[/left|right]
     POST /api/config[/left|right]
     GET  /api/keymap/{left|right}/{layer}
     POST /api/keymap/{left|right}/{layer}/{row}/{col}
     POST /api/mouse/calibrate
     GET  /api/export
     POST /api/import
     POST /api/reset/{left|right|both}
