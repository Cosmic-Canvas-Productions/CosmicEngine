@echo off
setlocal DisableDelayedExpansion
set "home=%~dp0"
set "program=%home%bin\Cosmic.Studio\release\Cosmic.Studio.exe"
set "scripts=%home%Relay\Compiled\Relay.dll"
if exist "%home%Relay\bin\Release\net10.0\Game.dll" set "scripts=%home%Relay\bin\Release\net10.0\Game.dll"
if not exist "%home%Scenes\" mkdir "%home%Scenes"
if not exist "%home%Scenes\" exit /b 1
if "%~1"=="--check" goto check
start "" "%program%" --scene "%home%Relay\Assets\Game.scene.json" --catalog "%home%Game\Orbit.assets.json" --scripts "%scripts%" --reload-scripts --save-directory "%home%Scenes" --cache "%home%StudioCache"
exit /b %errorlevel%
:check
"%program%" --scene "%home%Relay\Assets\Game.scene.json" --catalog "%home%Game\Orbit.assets.json" --scripts "%scripts%" --reload-scripts --save-directory "%home%Scenes" --cache "%home%StudioCache" --validation --check "%home%Launch"
exit /b %errorlevel%
