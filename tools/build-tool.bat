@echo off
rem 重新打包 LPK2Pet.exe（需要 Python 3.10+ 与 pyinstaller）
setlocal
cd /d "%~dp0"

where python >nul 2>nul
if errorlevel 1 (
  echo 未找到 python，请先安装 Python 3.10+ 并加入 PATH
  pause
  exit /b 1
)

python -c "import PyInstaller" >nul 2>nul
if errorlevel 1 (
  echo 正在安装 pyinstaller...
  python -m pip install pyinstaller
)

python -m PyInstaller --noconfirm --onefile --noconsole --name LPK2Pet ^
  --distpath "%~dp0dist" --workpath "%TEMP%\pyi-work" --specpath "%TEMP%\pyi-spec" ^
  "%~dp0lpk2pet.py"

if errorlevel 1 (
  echo 打包失败
  pause
  exit /b 1
)

echo.
echo 完成：%~dp0dist\LPK2Pet.exe
pause
