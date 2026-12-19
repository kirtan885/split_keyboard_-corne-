@echo off
setlocal
cd /d "%~dp0"
echo Kirtan Spotify bridge setup
echo This installs packages in this folder and starts the bridge at Windows sign-in.
set "PYTHON_EXE=%USERPROFILE%\AppData\Roaming\uv\python\cpython-3.14.4-windows-x86_64-none\python.exe"
if not exist "%PYTHON_EXE%" (
    echo The expected Windows Python 3.14 was not found. Send this message for help.
    pause
    exit /b 1
)
if not exist ".venv\Scripts\python.exe" "%PYTHON_EXE%" -m venv .venv
if errorlevel 1 goto :error
".venv\Scripts\python.exe" -m pip install hidapi winrt-Windows.Media.Control
if errorlevel 1 goto :error
set "KIRTAN_BRIDGE_DIR=%CD%"
powershell -NoProfile -Command "$s=New-Object -ComObject WScript.Shell; $p=Join-Path ([Environment]::GetFolderPath('Startup')) 'Kirtan Spotify Bridge.lnk'; $l=$s.CreateShortcut($p); $l.TargetPath=Join-Path $env:KIRTAN_BRIDGE_DIR '.venv\Scripts\pythonw.exe'; $l.Arguments=[string][char]34 + (Join-Path $env:KIRTAN_BRIDGE_DIR 'spotify_bridge.py') + [char]34; $l.WorkingDirectory=$env:KIRTAN_BRIDGE_DIR; $l.Save()"
if errorlevel 1 goto :error
start "" ".venv\Scripts\pythonw.exe" "%CD%\spotify_bridge.py"
echo Done. The bridge now runs in the background and at Windows sign-in.
echo Open Spotify Desktop and connect the keyboard.
pause
exit /b 0
:error
echo Setup did not finish. Please send a screenshot of this window.
pause
exit /b 1
