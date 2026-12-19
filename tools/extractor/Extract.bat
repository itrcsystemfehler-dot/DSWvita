@echo off
setlocal enabledelayedexpansion
rem Deep Space Waifu Vita - extractor for Windows.
rem Double-click to search Steam automatically, or drag the game folder onto this file.
cd /d "%~dp0"

rem Prefer a well-tested Python (3.13 .. 3.10); very new versions may lack
rem prebuilt packages for the texture/audio decoders.
set PY=
for %%V in (3.13 3.12 3.11 3.10) do (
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
  echo Python 3.10 - 3.13 is required: https://www.python.org/downloads/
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
call .venv\Scripts\activate.bat
echo Installing/updating required packages ...
python -m pip install --disable-pip-version-check --no-cache-dir -q -r requirements.txt || goto :fail
rem Optional: reads the game's script data into out\meta. Not needed to play.
python -m pip install --disable-pip-version-check --no-cache-dir -q TypeTreeGeneratorAPI >nul 2>nul

rem If Python gets killed by a crash inside a decoder, the extractor skips the
rem object that caused it on the next run, so simply start it again.
set TRIES=0
:run
set /a TRIES+=1
if "%~1"=="" (
  python dsw_extract.py --out out
) else (
  python dsw_extract.py --game "%~1" --out out
)
set RC=%errorlevel%
if "%RC%"=="0" goto :ok
if "%RC%"=="1" goto :fail
if "%RC%"=="2" goto :fail
if %TRIES% GEQ 10 goto :fail
echo.
echo The extractor stopped unexpectedly (code %RC%). Restarting, the object that caused it is skipped ...
echo.
goto :run

:ok
echo.
echo Finished. Copy the "ux0" folder inside "%~dp0out" to your Vita's ux0:
echo so that ux0:data\DeepSpaceWaifu\manifest.json exists.
pause
exit /b 0

:fail
echo.
echo Something went wrong, see the messages above and "%~dp0out\extract-log.txt".
pause
exit /b 1
