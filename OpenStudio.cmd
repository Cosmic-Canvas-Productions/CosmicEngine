@echo off
setlocal DisableDelayedExpansion
set "home=%~dp0"
set "program=%home%out\Managed\bin\Cosmic.Studio\release\Cosmic.Studio.exe"
if not exist "%program%" (
    echo Build the Windows editor with Tools\BuildStudio.ps1 first.
    exit /b 1
)
if not exist "%home%out\StudioScenes\" mkdir "%home%out\StudioScenes"
if not exist "%home%out\StudioScenes\" exit /b 1
start "" "%program%" --scene "%home%Samples\Games\Relay\Assets\Game.scene.json" --catalog "%home%Samples\Games\Orbit\Orbit.assets.json" --scripts "%home%out\Managed\bin\Relay\release\Relay.dll" --reload-scripts --save-directory "%home%out\StudioScenes" --cache "%home%out\StudioCache"
