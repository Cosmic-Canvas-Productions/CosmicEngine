@echo off
setlocal DisableDelayedExpansion
set "home=%~dp0"
set "program=%home%build\managed\bin\Cosmic.Studio\release\Cosmic.Studio.exe"
if not exist "%program%" (
    echo Build the Windows editor with Tools\BuildStudio.ps1 first.
    exit /b 1
)
if not exist "%home%build\StudioScenes\" mkdir "%home%build\StudioScenes"
if not exist "%home%build\StudioScenes\" exit /b 1
start "" "%program%" --scene "%home%Managed\Relay\Assets\Game.scene.json" --catalog "%home%Managed\Orbit\Orbit.assets.json" --scripts "%home%build\managed\bin\Relay\release\Relay.dll" --reload-scripts --save-directory "%home%build\StudioScenes" --cache "%home%build\StudioCache"
