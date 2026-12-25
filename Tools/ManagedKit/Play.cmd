@echo off
setlocal DisableDelayedExpansion
set "player=%~dp0bin\Cosmic.Player\release\Cosmic.Player.exe"
set "cache=%~dp0Cache"
set "scene=%~dp0Game\Observatory.scene.json"
if /I "%~1"=="--check" (
    "%player%" --sample Orbit --scene "%scene%" --catalog "%~dp0Game\Orbit.assets.json" --pipeline-cache "%cache%" --size 640x360 --frames 15 --verify --diagnostics
    if errorlevel 1 exit /b 1
    exit /b 0
)
if not "%~1"=="" set "scene=%~f1"
"%player%" --sample Orbit --scene "%scene%" --catalog "%~dp0Game\Orbit.assets.json" --pipeline-cache "%cache%"
if errorlevel 1 (
    pause
    exit /b 1
)
