@echo off
setlocal
net session >nul 2>&1
if errorlevel 1 (
    echo Requesting administrator rights ...
    powershell -NoProfile -ExecutionPolicy Bypass -Command "Start-Process -FilePath '%~f0' -Verb RunAs"
    exit /b
)
powershell -NoProfile -ExecutionPolicy Bypass -File "%~dp0uninstall-service.ps1" %*
echo.
pause
endlocal
