@echo off
setlocal DisableDelayedExpansion
set "program=%~dp0Cosmic.Orbit\release\Cosmic.Studio.exe"
if "%~1"=="--check" goto check
if not "%~1"=="" exit /b 2
start "" "%program%"
exit /b %errorlevel%
:check
if "%~2"=="" exit /b 2
set "sample=%~dp0.."
"%program%" --scene "%sample%\Relay\Assets\Game.scene.json" --catalog "%sample%\Game\Orbit.assets.json" --scripts "%sample%\Relay\Compiled\Relay.dll" --validation --raster --check "%~2" --cache "%~2\Viewport"
exit /b %errorlevel%
