#!/usr/bin/env bash
set -euo pipefail

BRIDGE_DIR="$(cd "$(dirname "$0")" && pwd)"
cd "$BRIDGE_DIR"

echo "=== Kirtan Split Corne Studio & Layer Sync Setup (Linux) ==="

UDEV_RULE="/etc/udev/rules.d/99-kirtan-corne.rules"
if [ ! -f "$UDEV_RULE" ]; then
    echo "Installing udev permissions for Left (0xFEED:0x4B36) and Right (0xFEED:0x4B38)..."
    RULE_TEXT='KERNEL=="hidraw*", ATTRS{idVendor}=="feed", ATTRS{idProduct}=="4b36", MODE="0666", TAG+="uaccess"
KERNEL=="hidraw*", ATTRS{idVendor}=="feed", ATTRS{idProduct}=="4b38", MODE="0666", TAG+="uaccess"'
    if command -v sudo >/dev/null 2>&1; then
        printf '%s\n' "$RULE_TEXT" | sudo tee "$UDEV_RULE" >/dev/null
        sudo udevadm control --reload-rules && sudo udevadm trigger || true
    elif [ "$(id -u)" -eq 0 ]; then
        printf '%s\n' "$RULE_TEXT" > "$UDEV_RULE"
        udevadm control --reload-rules && udevadm trigger || true
    else
        echo "Note: add $UDEV_RULE manually if /dev/hidraw permissions are denied."
    fi
fi

PY="$(command -v python3 || true)"
if [ -z "$PY" ]; then
    echo "Python 3 not found. Install python3 first (e.g. sudo apt install python3)."
    exit 1
fi

RUN_PY="$PY"
VENV_DIR="$BRIDGE_DIR/.venv-linux"
if [ ! -x "$VENV_DIR/bin/python" ]; then
    if "$PY" -m venv "$VENV_DIR" >/dev/null 2>&1; then
        if "$VENV_DIR/bin/pip" install --quiet hidapi >/dev/null 2>&1; then
            RUN_PY="$VENV_DIR/bin/python"
        fi
    fi
else
    if "$VENV_DIR/bin/python" -c "import hid" >/dev/null 2>&1; then
        RUN_PY="$VENV_DIR/bin/python"
    fi
fi

SYSTEMD_DIR="$HOME/.config/systemd/user"
if command -v systemctl >/dev/null 2>&1 && systemctl --user status >/dev/null 2>&1; then
    mkdir -p "$SYSTEMD_DIR"
    cat > "$SYSTEMD_DIR/kirtan-split-sync.service" <<EOF
[Unit]
Description=Kirtan Split Corne Layer Sync & Keyboard Studio Bridge
After=default.target

[Service]
Type=simple
WorkingDirectory=$BRIDGE_DIR
ExecStart=$RUN_PY $BRIDGE_DIR/split_sync_bridge.py
Restart=always
RestartSec=2

[Install]
WantedBy=default.target
EOF
    systemctl --user daemon-reload
    systemctl --user enable kirtan-split-sync.service
    systemctl --user restart kirtan-split-sync.service
    echo "Installed and started systemd user service: kirtan-split-sync.service"
else
    AUTOSTART_DIR="$HOME/.config/autostart"
    mkdir -p "$AUTOSTART_DIR"
    cat > "$AUTOSTART_DIR/kirtan-split-sync.desktop" <<EOF
[Desktop Entry]
Type=Application
Name=Kirtan Split Corne Sync Bridge
Exec=$RUN_PY $BRIDGE_DIR/split_sync_bridge.py
Path=$BRIDGE_DIR
Terminal=false
X-GNOME-Autostart-enabled=true
EOF
    nohup "$RUN_PY" "$BRIDGE_DIR/split_sync_bridge.py" >/tmp/kirtan-split-sync.log 2>&1 &
    echo "Installed XDG autostart entry and started background bridge."
fi

echo "Done! Split Sync + Keyboard Studio running at http://127.0.0.1:8765/"
command -v xdg-open >/dev/null 2>&1 && (xdg-open "http://127.0.0.1:8765/" >/dev/null 2>&1 || true)
