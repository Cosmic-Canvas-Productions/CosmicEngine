@echo off
setlocal DisableDelayedExpansion
set "bin=%~dp0out\Managed\bin"
set "project=%~dp0Samples\Games\Switchyard"
set "cache=%~dp0out\Managed\SwitchyardCache"
if exist "%~dp0Switchyard\Compiled\Switchyard.Game.dll" (
    set "bin=%~dp0bin"
    set "project=%~dp0Switchyard"
    set "cache=%~dp0Cache"
)
set "game=%bin%\Cosmic.Player\release\Cosmic.Player.exe"
set "scripts=%bin%\Switchyard.Game\release\Switchyard.Game.dll"
if exist "%project%\Compiled\Switchyard.Game.dll" set "scripts=%project%\Compiled\Switchyard.Game.dll"
set "scene=%project%\Assets\Game.scene.json"
set "library=%project%\Assets\Game.library.json"
if not exist "%game%" goto missing
if not exist "%scripts%" goto missing
if /I "%~1"=="--check" (
    "%game%" --scene "%scene%" --library "%library%" --scripts "%scripts%" --pipeline-cache "%cache%" --frames 540 --input "%project%\Express.input.json" --size 960x540 --verify --diagnostics
    if errorlevel 1 exit /b 1
    exit /b 0
)
if "%~1"=="" echo Space starts. Hold W for triangle, release for diamond, hold S for circle. R resets. F7 pauses.
"%game%" --scene "%scene%" --library "%library%" --scripts "%scripts%" --pipeline-cache "%cache%" %*
if errorlevel 1 (
    if "%~1"=="" pause
    exit /b 1
)
exit /b 0
:missing
echo Run Tools\BuildManaged.ps1 -Player and then Tools\BuildSwitchyard.ps1. See Documentation\Switchyard.md.
if "%~1"=="" pause
exit /b 1
