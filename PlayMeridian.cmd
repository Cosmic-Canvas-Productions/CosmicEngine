@echo off
setlocal DisableDelayedExpansion
set "bin=%~dp0out\Managed\bin"
set "game=%bin%\Cosmic.Player\release\Cosmic.Player.exe"
set "scripts=%bin%\Meridian\release\Meridian.dll"
set "project=%~dp0Samples\Games\Meridian"
set "cache=%~dp0out\Managed\MeridianCache"
if not exist "%game%" goto missing
if not exist "%scripts%" goto missing
if /I "%~1"=="--check" (
    "%game%" --scene "%project%\Assets\Game.scene.json" --library "%project%\Assets\Game.library.json" --scripts "%scripts%" --pipeline-cache "%cache%" --frames 100 --input "%project%\Unlock.input.json" --size 960x540 --verify --diagnostics
    if errorlevel 1 exit /b 1
    exit /b 0
)
if "%~1"=="" echo Align the sun with A/D and the moon with W/S under the ruby at the top. Release both to unlock. R resets the puzzle.
"%game%" --scene "%project%\Assets\Game.scene.json" --library "%project%\Assets\Game.library.json" --scripts "%scripts%" --pipeline-cache "%cache%" %*
if errorlevel 1 (
    if "%~1"=="" pause
    exit /b 1
)
exit /b 0
:missing
echo Run Tools\BuildManaged.ps1 -Player first. See Documentation\Managed.md.
if "%~1"=="" pause
exit /b 1
