@echo off
setlocal DisableDelayedExpansion
set "bin=%~dp0bin"
set "player=%bin%\Cosmic.Player\release\Cosmic.Player.exe"
set "scene=%~dp0Relay\Assets\Game.scene.json"
set "catalog=%~dp0Game\Orbit.assets.json"
set "scripts=%~dp0Relay\Compiled\Relay.dll"
set "trace=%~dp0Relay\Compiled\Lap.creplay"
set "cache=%~dp0Cache"
if not exist "%player%" goto missing
if not exist "%scripts%" goto missing
if not exist "%bin%\Cosmic.Player\release\CosmicPhysics.dll" goto missing
if /I "%~1"=="--check" (
    "%player%" --scene "%scene%" --catalog "%catalog%" --scripts "%scripts%" --pipeline-cache "%cache%" --replay "%trace%" --size 960x540 --verify --diagnostics
    if errorlevel 1 exit /b 1
    exit /b 0
)
if "%~1"=="" echo Roll with WASD. Follow the moving light to six pads. Space brakes, R clears the lap.
"%player%" --scene "%scene%" --catalog "%catalog%" --scripts "%scripts%" --pipeline-cache "%cache%" %*
if errorlevel 1 (
    if "%~1"=="" pause
    exit /b 1
)
exit /b 0
:missing
echo Extract the complete starter including the optional physics module.
if "%~1"=="" pause
exit /b 1
