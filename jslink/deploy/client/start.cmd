@echo off
setlocal
cd /d "%~dp0"

if not exist "%~dp0jsl.exe" (
    echo [x] jsl.exe missing
    pause
    exit /b 1
)

echo starting tunnel client ...
start "jsl-client" /min "%~dp0jsl.exe" client --config "%~dp0jsl-client.conf"

echo starting xray client ...
start "xray-client" /min "%~dp0xray\xray.exe" run -c "%~dp0xray-client.json"

ping -n 4 127.0.0.1 >nul 2>&1

echo.
echo   SOCKS5 proxy : 127.0.0.1:10888
echo   tunnel local : 127.0.0.1:15616 (tcp) / 15617 (udp)
echo   stop with    : stop.cmd
echo.
netstat -ano | findstr ":10888"
echo.
pause
endlocal
