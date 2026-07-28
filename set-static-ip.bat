@echo off
net session >nul 2>&1
if errorlevel 1 (
    echo [FAIL] Please run as Administrator ^(right-click - Run as administrator^)
    pause
    exit /b 1
)

powershell -NoProfile -ExecutionPolicy Bypass -File "%~dp0set-static-ip.ps1"
set ERR=%ERRORLEVEL%
echo.
pause
exit /b %ERR%
