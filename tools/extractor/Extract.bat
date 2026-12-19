@echo off
setlocal
rem Deep Space Waifu Vita - extractor for Windows.
rem Double-click to search Steam automatically, or drag the game folder onto this file.
cd /d "%~dp0"

where py >nul 2>nul
if %errorlevel%==0 (set PY=py -3) else (set PY=python)
%PY% --version >nul 2>nul
if errorlevel 1 (
  echo Python 3.10 or newer is required: https://www.python.org/downloads/
  echo Tick "Add python.exe to PATH" during setup.
  pause
  exit /b 1
)

if not exist .venv (
  echo Creating Python environment ...
  %PY% -m venv .venv || goto :fail
)
call .venv\Scripts\activate.bat
python -m pip install --disable-pip-version-check --no-cache-dir -q -r requirements.txt || goto :fail

if "%~1"=="" (
  python dsw_extract.py --out out
) else (
  python dsw_extract.py --game "%~1" --out out
)
if errorlevel 1 goto :fail
echo.
echo Finished. Copy the "ux0" folder inside "%~dp0out" to your Vita's ux0:
pause
exit /b 0

:fail
echo.
echo Something went wrong, see the messages above.
pause
exit /b 1
