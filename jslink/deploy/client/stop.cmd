@echo off
taskkill /f /im jsl.exe 2>nul
taskkill /f /im xray.exe 2>nul
echo stopped.
timeout /t 2 >nul
