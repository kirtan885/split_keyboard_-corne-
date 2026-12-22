#!/bin/bash
set -euo pipefail

BRIDGE_DIR="$(cd "$(dirname "$0")" && pwd)"
cd "$BRIDGE_DIR"

echo "=== Kirtan Split Corne Studio & Layer Sync Setup (macOS) ==="

PY=""
for cand in "$(command -v python3 || true)" "/opt/homebrew/bin/python3" "/usr/local/bin/python3" "/usr/bin/python3"; do
    if [ -n "$cand" ] && [ -x "$cand" ]; then
        PY="$cand"
        break
    fi
done

if [ -z "$PY" ]; then
    echo "Python 3 not found. Install via Homebrew (brew install python) or https://www.python.org/downloads/macos/"
    read -r -p "Press Enter to exit..."
    exit 1
fi

VENV_DIR="$BRIDGE_DIR/.venv-mac"
if [ ! -x "$VENV_DIR/bin/python" ]; then
    echo "Creating isolated Python environment (.venv-mac)..."
    "$PY" -m venv "$VENV_DIR"
fi

if ! "$VENV_DIR/bin/python" -c "import hid" >/dev/null 2>&1; then
    echo "Installing hidapi..."
    "$VENV_DIR/bin/pip" install --quiet hidapi
fi

AGENT_DIR="$HOME/Library/LaunchAgents"
PLIST="$AGENT_DIR/com.kirtan.splitsync.plist"
mkdir -p "$AGENT_DIR"

cat > "$PLIST" <<EOF
<?xml version="1.0" encoding="UTF-8"?>
<!DOCTYPE plist PUBLIC "-//Apple//DTD PLIST 1.0//EN" "http://www.apple.com/DTDs/PropertyList-1.0.dtd">
<plist version="1.0">
<dict>
    <key>Label</key>
    <string>com.kirtan.splitsync</string>
    <key>ProgramArguments</key>
    <array>
        <string>$VENV_DIR/bin/python</string>
        <string>$BRIDGE_DIR/split_sync_bridge.py</string>
    </array>
    <key>WorkingDirectory</key>
    <string>$BRIDGE_DIR</string>
    <key>RunAtLoad</key>
    <true/>
    <key>KeepAlive</key>
    <true/>
    <key>StandardOutPath</key>
    <string>/tmp/kirtan-split-sync.log</string>
    <key>StandardErrorPath</key>
    <string>/tmp/kirtan-split-sync.log</string>
</dict>
</plist>
EOF

UID_NUM="$(id -u)"
launchctl bootout "gui/$UID_NUM" "$PLIST" >/dev/null 2>&1 || launchctl unload -w "$PLIST" >/dev/null 2>&1 || true
launchctl bootstrap "gui/$UID_NUM" "$PLIST" >/dev/null 2>&1 || launchctl load -w "$PLIST"

echo "Done! Split Sync + Keyboard Studio installed as auto-start macOS LaunchAgent."
echo "Opening http://127.0.0.1:8765/ (keeps syncing automatically even when apps close or Mac restarts)."
sleep 1
open "http://127.0.0.1:8765/" || true
