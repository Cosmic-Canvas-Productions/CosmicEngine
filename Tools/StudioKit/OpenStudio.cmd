@echo off
setlocal DisableDelayedExpansion
set "home=%~dp0"
set "program=%home%bin\Cosmic.Studio\release\Cosmic.Studio.exe"
if not exist "%program%" exit /b 1
if "%~1"=="--check" goto check
if not "%~1"=="" exit /b 2
start "" "%program%"
exit /b %errorlevel%
:check
set "output=%~2"
if not defined output set "output=%home%Launch"
if not exist "%home%Relay\Compiled\Relay.dll" goto corecheck
"%program%" --scene "%home%Relay\Assets\Game.scene.json" --catalog "%home%Game\Orbit.assets.json" --scripts "%home%Relay\Compiled\Relay.dll" --no-user-packages --profile "%output%\Profile" --validation --raster --check "%output%" --cache "%output%\Viewport"
exit /b %errorlevel%
:corecheck
set "checkproject=%output%\Starter-%RANDOM%-%RANDOM%"
if not exist "%output%\" mkdir "%output%"
if errorlevel 1 exit /b 1
"%home%bin\Cosmic.Tools\release\Cosmic.Tools.exe" --create-project "%checkproject%" --name "Starter" --template empty
if errorlevel 1 exit /b 1
"%program%" --project "%checkproject%" --trust-project --no-user-packages --profile "%output%\Profile" --validation --raster --check "%output%" --cache "%output%\Viewport"
exit /b %errorlevel%
