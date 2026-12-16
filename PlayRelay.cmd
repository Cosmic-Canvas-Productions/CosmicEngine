@echo off
setlocal DisableDelayedExpansion
set "bin=%~dp0out\Managed\bin"
set "player=%bin%\Cosmic.Player\release\Cosmic.Player.exe"
set "scene=%~dp0Samples\Games\Relay\Assets\Game.scene.json"
set "catalog=%~dp0Samples\Games\Orbit\Orbit.assets.json"
set "scripts=%bin%\Relay\release\Relay.dll"
set "trace=%bin%\Relay\release\Lap.creplay"
set "cache=%~dp0out\Managed\RelayCache"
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
echo Run Tools\BuildPhysics.ps1 then Tools\BuildManaged.ps1 -Player -Physics. See Documentation\Physics.md.
if "%~1"=="" pause
exit /b 1
