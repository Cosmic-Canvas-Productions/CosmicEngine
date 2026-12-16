@echo off
setlocal
set "sample=%~dp0out\Build\win-x64\Desktop\Release\CosmicSandbox.exe"
if not exist "%sample%" (
    echo Build the Release Sponza sample first. See README.md.
    pause
    exit /b 1
)
"%sample%" --tour --size 1600x900 --quality high --sky atmosphere --garden both --fabric banners --breeze 3.8 2.3 --meter auto --local-exposure .9 --fog .0025 --exposure -.18 --shutter-angle 105 %*
if errorlevel 1 (
    pause
    exit /b 1
)
