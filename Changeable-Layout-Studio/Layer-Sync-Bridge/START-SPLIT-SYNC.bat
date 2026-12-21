@echo off
setlocal
cd /d "%~dp0"
echo Kirtan Split Layer Sync Bridge Setup
echo Syncs Layer 1 (Symbols), Layer 2 (Nav), FN, and One-Shot state over USB Raw HID.

set "BRIDGE_DIR=%CD%"
set "PYTHONW="
if exist "%BRIDGE_DIR%\.venv\Scripts\pythonw.exe" set "PYTHONW=%BRIDGE_DIR%\.venv\Scripts\pythonw.exe"
if "%PYTHONW%"=="" if exist "D:\Keyboard {handwires}\Kirtan-Music-Mode\Kirtan-Music-Mode\.venv\Scripts\pythonw.exe" set "PYTHONW=D:\Keyboard {handwires}\Kirtan-Music-Mode\Kirtan-Music-Mode\.venv\Scripts\pythonw.exe"

if "%PYTHONW%"=="" (
    py -3 -m venv "%BRIDGE_DIR%\.venv" >nul 2>&1
    if not errorlevel 1 (
        "%BRIDGE_DIR%\.venv\Scripts\python.exe" -m pip install -q hidapi >nul 2>&1
        if not errorlevel 1 set "PYTHONW=%BRIDGE_DIR%\.venv\Scripts\pythonw.exe"
    )
)

if not "%PYTHONW%"=="" if exist "%PYTHONW%" (
    powershell -NoProfile -Command "$s=New-Object -ComObject WScript.Shell; $p=Join-Path ([Environment]::GetFolderPath('Startup')) 'Kirtan Split Sync Bridge.lnk'; $l=$s.CreateShortcut($p); $l.TargetPath=$env:PYTHONW; $l.Arguments=[string][char]34 + (Join-Path $env:BRIDGE_DIR 'split_sync_bridge.py') + [string][char]34; $l.WorkingDirectory=$env:BRIDGE_DIR; $l.Save()"
    if errorlevel 1 goto :error
    start "" "%PYTHONW%" "%BRIDGE_DIR%\split_sync_bridge.py"
    echo Done! Full Split Sync + Keyboard Studio API are running at http://127.0.0.1:8765/
    echo Auto-start at Windows login is enabled cleanly in Startup.
    pause
    exit /b 0
)

if exist "%BRIDGE_DIR%\Kirtan-Split-Sync.exe" (
    echo Python not found on this PC - using standalone Kirtan-Split-Sync.exe!
    powershell -NoProfile -Command "$s=New-Object -ComObject WScript.Shell; $p=Join-Path ([Environment]::GetFolderPath('Startup')) 'Kirtan Split Sync Bridge.lnk'; $l=$s.CreateShortcut($p); $l.TargetPath=(Join-Path $env:BRIDGE_DIR 'Kirtan-Split-Sync.exe'); $l.Arguments='--silent'; $l.WorkingDirectory=$env:BRIDGE_DIR; $l.Save()"
    start "" "%BRIDGE_DIR%\Kirtan-Split-Sync.exe"
    echo Done! Standalone Split Sync tray app started and added to Windows Startup.
    pause
    exit /b 0
)

:error
echo Setup failed. Run Kirtan-Split-Sync.exe directly or install Python 3 + hidapi.
pause
exit /b 1
