@echo off
setlocal
set "game=%~dp0out\Build\win-x64\Desktop\Lightwell-Windows-x64\CosmicLightwell.exe"
if not exist "%game%" set "game=%~dp0out\Build\win-x64\Desktop\GalleryDemo\Release\CosmicLightwell.exe"
if not exist "%game%" (
    echo Build the Release Lightwell sample first. See README.md.
    pause
    exit /b 1
)
if /I "%~x1"==".level" (
    "%game%" --edit --inset --size 1600x900 --level "%~f1"
) else (
    "%game%" --edit --inset --size 1600x900 %*
)
if errorlevel 1 (
    pause
    exit /b 1
)
