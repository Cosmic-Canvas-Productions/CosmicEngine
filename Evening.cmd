@echo off
setlocal
set "sample=%~dp0out\Build\win-x64\Desktop\Release\CosmicSandbox.exe"
if not exist "%sample%" (
    echo Build the Release Sponza sample first. See README.md.
    pause
    exit /b 1
)
rem Six column lights, three accent lights and two overhead beams.
"%sample%" --size 1600x900 --quality high --cut-sampling adaptive --lighting blue --lamp-scale .68 ^
    --wet .75 --puddles .87 --white-balance 4880 --ev100 5.21 --fog .0073 --bloom .073 --local-exposure .52 ^
    --garden both --fabric both --breeze 3.8 2.3 --eye 7.13 1.32 -.32 --target -.32 2.5 .02 --fov 56 ^
    --spot 504 -3.9 0.135 2.35 -3.9 2.96 3.13 4 15 2590 ^
    --spot 504 -3.9 0.135 -2.35 -3.9 2.96 -3.13 4 15 2590 ^
    --spot 504 0.14 0.135 2.35 0.14 2.96 3.13 4 15 2590 ^
    --spot 504 0.14 0.135 -2.35 0.14 2.96 -3.13 4 15 2590 ^
    --spot 504 4.21 0.135 2.35 4.21 2.96 3.13 4 15 2590 ^
    --spot 504 4.21 0.135 -2.35 4.21 2.96 -3.13 4 15 2590 ^
    --spot 1820 -12.7 3.92 1.28 -14.97 2.43 0 10 23 2880 ^
    --spot 1240 5.1 3.7 2.47 4.88 1.27 1.97 3 28 4100 ^
    --spot 1520 6.29 3.81 -2.52 5.8 1.3 -2 6 31 4050 ^
    --spot 13200 .1 9.84 -2.7 -.9 .28 .29 4 14 11200 ^
    --spot 17400 4.62 10.1 2.36 1.1 .2 .34 5.5 12.8 4250 %*
exit /b %errorlevel%
