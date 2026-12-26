@echo off
setlocal
cd /d "%~dp0"

where python >nul 2>&1
if not errorlevel 1 (
    python -c "import tkinter" >nul 2>&1
    if not errorlevel 1 (
        python "tools\CaretakerVR-Manager.py" %*
        if errorlevel 1 pause
        exit /b %errorlevel%
    )
)

where py >nul 2>&1
if not errorlevel 1 (
    py -3 -c "import tkinter" >nul 2>&1
    if not errorlevel 1 (
        py -3 "tools\CaretakerVR-Manager.py" %*
        if errorlevel 1 pause
        exit /b %errorlevel%
    )
)

echo [CaretakerVR] Python 3 with tkinter was not found on PATH.
echo.
echo Option 1: Install Python 3 from https://www.python.org/downloads/ (check "Add python.exe to PATH")
echo           and re-run Launch-CaretakerVR.bat.
echo Option 2: Use the zero-Python CLI scripts instead:
echo             Install-CaretakerVR.bat
echo             powershell -NoProfile -ExecutionPolicy Bypass -File .\CaretakerVR.ps1 launch-vr
echo.
pause
exit /b 1
