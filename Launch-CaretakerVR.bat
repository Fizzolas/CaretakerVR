@echo off
cd /d "%~dp0"
python "tools\CaretakerVR-Manager.py"
if errorlevel 1 pause
