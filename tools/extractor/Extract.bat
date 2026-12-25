@echo off
setlocal enabledelayedexpansion
rem Deep Space Waifu Vita - extractor for Windows.
rem Double-click to search Steam automatically, or drag the game folder (or the
rem "ExportedProject" folder of an AssetRipper export) onto this file.
cd /d "%~dp0"
set SCRIPT=dsw_build.py
if not exist %SCRIPT% set SCRIPT=..\stages\dsw_build.py

set PY=
for %%V in (3.13 3.12 3.11 3.14 3.10) do (
  if not defined PY (
    py -%%V --version >nul 2>nul && set PY=py -%%V
  )
)
if not defined PY (
  py -3 --version >nul 2>nul && set PY=py -3
)
if not defined PY (
  python --version >nul 2>nul && set PY=python
)
if not defined PY (
  echo Python 3.10 or newer is required: https://www.python.org/downloads/
  echo Tick "Add python.exe to PATH" during setup.
  pause
  exit /b 1
)
for /f "delims=" %%I in ('%PY% --version') do set PYVER=%%I
echo Using %PYVER%

rem Recreate the environment if it was made with another Python version.
set OLDVER=
if exist .venv\created-with.txt set /p OLDVER=<.venv\created-with.txt
if not "!OLDVER!"=="%PYVER%" (
  if exist .venv rmdir /s /q .venv
)
if not exist .venv\Scripts\python.exe (
  echo Creating Python environment ...
  %PY% -m venv .venv || goto :fail
  >.venv\created-with.txt echo %PYVER%
)
set VPY=.venv\Scripts\python.exe
echo Installing/updating required packages ...
%VPY% -m pip install --disable-pip-version-check --no-cache-dir -q -r requirements.txt || goto :fail

if "%~1"=="" (
  %VPY% %SCRIPT% --out out --work work
) else (
  %VPY% %SCRIPT% "%~1" --out out --work work
)
if errorlevel 1 goto :fail
echo.
echo Finished. Copy the "ux0" folder inside "%~dp0out" to your Vita's ux0:
echo so that ux0:data\DeepSpaceWaifu\manifest.json exists.
echo The "work" folder is only needed to run this again and may be deleted.
pause
exit /b 0

:fail
echo.
echo Something went wrong, see the messages above and "%~dp0out\extract-log.txt".
pause
exit /b 1
