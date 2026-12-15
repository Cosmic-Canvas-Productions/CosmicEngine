@echo off
setlocal DisableDelayedExpansion
set "game=%~dp0build\managed\bin\Cosmic.Player\release\Cosmic.Player.exe"
set "cache=%~dp0build\managed\OrbitCache"
if not exist "%game%" (
    echo Build the C# sample with Tools\BuildManaged.ps1 -Player first. See Documentation\Managed.md.
    pause
    exit /b 1
)
if /I "%~x1"==".json" (
    "%game%" --pipeline-cache "%cache%" --scene "%~f1"
) else (
    "%game%" --pipeline-cache "%cache%" %*
)
if errorlevel 1 (
    pause
    exit /b 1
)
