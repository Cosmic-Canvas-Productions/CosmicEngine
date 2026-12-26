@echo off
setlocal DisableDelayedExpansion
set "studio=%~dp0out\Managed\bin\Cosmic.Studio\release"
if not exist "%studio%\Cosmic.Studio.exe" goto build
if not exist "%studio%\Avalonia.Win32.dll" goto build
"%SystemRoot%\System32\findstr.exe" /L /C:"Avalonia.Win32/" "%studio%\Cosmic.Studio.deps.json" >nul
if errorlevel 1 goto build
start "" "%studio%\Cosmic.Studio.exe" %*
exit /b %errorlevel%
:build
echo Run this from the repository root in PowerShell 7.4 or newer.
echo .\Cosmic.ps1 Build -Target StudioKit -Configuration Release
exit /b 1
