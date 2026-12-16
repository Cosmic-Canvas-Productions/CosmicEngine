@echo off
setlocal DisableDelayedExpansion
set "studio=%~dp0Studio\bin\Cosmic.Studio\release\Cosmic.Studio.exe"
set "project=%~dp0Projects\Starline\Game.cosmicproject"
if not exist "%studio%" exit /b 1
if not exist "%project%" exit /b 1
if not exist "%~dp0UserData\" mkdir "%~dp0UserData"
if not exist "%~dp0UserData\" exit /b 1
if "%~1"=="--check" goto check
start "" "%studio%" --project "%project%" --trust-project --cache "%~dp0UserData\StudioCache"
exit /b %errorlevel%
:check
"%studio%" --project "%project%" --trust-project --cache "%~dp0UserData\StudioCache" --validation --check "%~dp0UserData\Review"
exit /b %errorlevel%
