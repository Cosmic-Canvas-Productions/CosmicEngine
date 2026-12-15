@echo off
setlocal DisableDelayedExpansion
set "player=%~dp0bin\Cosmic.Player\release\Cosmic.Player.exe"
set "cache=%~dp0Cache"
set "game=%~dp0Meridian"
set "scene=%game%\Assets\Game.scene.json"
set "library=%game%\Assets\Game.library.json"
set "scripts=%game%\Compiled\Meridian.dll"
if /I "%~1"=="--check" (
    "%player%" --scene "%scene%" --library "%library%" --scripts "%scripts%" --pipeline-cache "%cache%" --frames 100 --input "%game%\Unlock.input.json" --size 960x540 --verify --diagnostics
    if errorlevel 1 exit /b 1
    exit /b 0
)
if not "%~1"=="" set "scene=%~f1"
echo Align the sun with A/D and the moon with W/S under the ruby at the top. Release both to unlock. R resets the puzzle.
"%player%" --scene "%scene%" --library "%library%" --scripts "%scripts%" --pipeline-cache "%cache%"
if errorlevel 1 (
    pause
    exit /b 1
)
