@echo off
setlocal
rem Deep Space Waifu Vita - converts the stage data of an AssetRipper export.
rem Drag the "ExportedProject" folder of your AssetRipper export onto this file.
rem The result (images, sounds and stage data) goes to out\ux0\data\DeepSpaceWaifu next to this file.
cd /d "%~dp0"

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
  echo Python 3.10 or newer is required: https://www.python.org/downloads/
  pause
  exit /b 1
)

set EXPORT=%~1
if "%EXPORT%"=="" (
  echo Drag the "ExportedProject" folder of your AssetRipper export onto Stages.bat.
  pause
  exit /b 1
)

if not exist .venv-stages\Scripts\python.exe (
  echo Creating Python environment ...
  %PY% -m venv .venv-stages || goto :fail
)
set VPY=.venv-stages\Scripts\python.exe
%VPY% -m pip install --disable-pip-version-check --quiet pillow numpy soundfile || goto :fail

echo Converting stage data ...
%VPY% dsw_stages.py --export "%EXPORT%" --out "out\ux0\data\DeepSpaceWaifu\stages" || goto :fail
echo Converting the menu layout and fonts ...
%VPY% dsw_menu.py --export "%EXPORT%" --out "out\ux0\data\DeepSpaceWaifu\stages" || goto :fail
echo Converting images and sounds ...
%VPY% dsw_ripper_assets.py --export "%EXPORT%" --out "out\ux0\data\DeepSpaceWaifu" --sprites "out\ux0\data\DeepSpaceWaifu\stages\sprites.json" || goto :fail
echo.
echo Done. Copy out\ux0 to ux0: on your Vita (it replaces the data of the old extractor).
pause
exit /b 0

:fail
echo Conversion failed, see the messages above.
pause
exit /b 1
