@echo off
setlocal
cd /d "%~dp0"
powershell -NoProfile -ExecutionPolicy Bypass -File "%~dp0CaretakerVR.ps1" -Action install %*
echo.
pause
