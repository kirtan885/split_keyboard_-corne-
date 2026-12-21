@echo off
setlocal
cd /d "%~dp0"
echo Kirtan Split Layer Sync Bridge Setup
echo Syncs Layer 1 (Symbols), Layer 2 (Nav), FN, and One-Shot state over USB Raw HID.

set "PYTHONW=D:\Keyboard {handwires}\Kirtan-Music-Mode\Kirtan-Music-Mode\.venv\Scripts\pythonw.exe"
if not exist "%PYTHONW%" (
    if not exist ".venv\Scripts\pythonw.exe" (
        py -3 -m venv .venv
        if errorlevel 1 goto :error
        ".venv\Scripts\python.exe" -m pip install hidapi
        if errorlevel 1 goto :error
    )
    set "PYTHONW=%CD%\.venv\Scripts\pythonw.exe"
)

set "BRIDGE_DIR=%CD%"
powershell -NoProfile -Command "$s=New-Object -ComObject WScript.Shell; $p=Join-Path ([Environment]::GetFolderPath('Startup')) 'Kirtan Split Sync Bridge.lnk'; $l=$s.CreateShortcut($p); $l.TargetPath=$env:PYTHONW; $l.Arguments=[string][char]34 + (Join-Path $env:BRIDGE_DIR 'split_sync_bridge.py') + [string][char]34; $l.WorkingDirectory=$env:BRIDGE_DIR; $l.Save()"
if errorlevel 1 goto :error

start "" "%PYTHONW%" "%CD%\split_sync_bridge.py"
echo Done! Split sync & Keyboard Studio API are running at http://127.0.0.1:8765/
echo Open Keyboard-Studio.html or http://127.0.0.1:8765/ to edit keys, cursor speed, and RGB live.
pause
exit /b 0

:error
echo Setup failed. Make sure Python 3 and hidapi are available.
pause
exit /b 1
