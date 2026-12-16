@echo off
setlocal DisableDelayedExpansion
set "game=%~dp0Games\Starline\Play.exe"
set "profile=%~dp0UserData\Saves"
if "%~1"=="--check" goto check
if not exist "%profile%\" mkdir "%profile%"
if not exist "%profile%\" exit /b 1
"%game%" --use-save-profile --checkpoint-directory "%profile%" --pipeline-cache "%~dp0UserData\PlayCache"
exit /b %errorlevel%
:check
"%game%" --verify-build
exit /b %errorlevel%
