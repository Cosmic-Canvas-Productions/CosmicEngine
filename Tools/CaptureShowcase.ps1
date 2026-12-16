# Render a fixed-rate edit through the normal Vulkan path. Run from PowerShell.
# A new destination preserves every source PNG as well as the finished clips.
[CmdletBinding()]
param(
    [string] $Renderer = (& "$PSScriptRoot\Build\Path.ps1" Desktop 'Release\CosmicSandbox.exe'),
    [string] $OutputDirectory = (& "$PSScriptRoot\Build\Path.ps1" Benchmarks 'Showcase'),
    [ValidateSet('balanced', 'high', 'ultra')] [string] $Quality = 'ultra',
    [ValidatePattern('^[0-9]+x[0-9]+$')] [string] $Size = '1920x1080',
    [string[]] $Take = @()
)
Set-StrictMode -Version Latest
$ErrorActionPreference = 'Stop'
$executable = (Get-Item -LiteralPath $Renderer -ErrorAction Stop).FullName
$encoder = (Get-Command ffmpeg -CommandType Application -ErrorAction Stop | Select-Object -First 1).Source
$probe = (Get-Command ffprobe -CommandType Application -ErrorAction Stop | Select-Object -First 1).Source
$width, $height = $Size -split 'x'
if (([int]$width % 2) -or ([int]$height % 2) -or [int]$width -lt 2 -or [int]$height -lt 2) {
    throw 'Choose positive, even dimensions for H.264 playback.'
}
$fps = 30
$preroll = 12
$common = "--fps $fps --quality $Quality --size $Size --sky atmosphere --fog .0025 --garden both --fabric banners --breeze 3.8 2.3 --meter auto --local-exposure .9" -split ' '
# --at is absolute simulation time. The solar clock includes this offset.
# Keep the entire preroll and shot between consecutive cuts of the tour.
$shots = @(
    @{ Name = 'Sunrise'; Frames = 135; Options = '--tour --at .05 --sun-angle 161 51 --sun-kelvin 4250 --sky-kelvin 8500 --wet .22 --puddles .58 --shutter-angle 96 --fog .006' }
    @{ Name = 'Silk'; Frames = 84; Options = '--eye 5.2 4.12 -.53 --target 3.92 4.49 -2.37 --fov 46 --sun-angle 141 63 --focus 4.7 --rack-focus 1.65 2.55 --aperture-mm 10 --blades 8 --exposure -.32 --shutter-angle 128' }
    @{ Name = 'Courtyard'; Frames = 150; Options = '--tour --at 24.05 --sun-time 2026-06-21T10:22:00Z --shutter-angle 105 --clouds .50 --wind 3.8 2.3 --exposure -.22' }
    @{ Name = 'Citrus'; Frames = 81; Options = '--eye 2.71 1.74 .62 --target 4.22 1.76 1.81 --fov 41 --sun-angle 149 64 --focus 1.36 --aperture-mm 9 --blades 9 --fog .003 --shutter-angle 110' }
    @{ Name = 'HighSun'; Frames = 141; Options = '--at 24.7 --sun-time 2026-06-21T02:17:00Z --day-rate 1160 --clouds .53 --wind 3.8 2.3 --exposure -.22' }
    @{ Name = 'Gallery'; Frames = 132; Options = '--tour --at 18.2 --sun-angle -168 47 --sky-kelvin 7900 --sun-kelvin 4400 --fog .004 --shutter-angle 108 --exposure -.35' }
    @{ Name = 'Twilight'; Frames = 135; Options = '--tour --at 6.13 --lighting blue --lamp-scale .45 --sky-lux 540 --sky-kelvin 12800 --white-balance 4350 --exposure -.35 --wet .55 --puddles .9 --shutter-angle 96' }
    @{ Name = 'Lantern'; Frames = 84; Options = '--tour --at 13.72 --lighting blue --lamp-scale .55 --sky-lux 550 --sky-kelvin 14000 --white-balance 4800 --exposure -.95 --shutter-angle 96 --focus 1.22 --aperture-mm 6 --blades 8' }
    @{ Name = 'Night'; Frames = 108; Options = '--view 3 --lighting night --wet .65 --puddles .91 --exposure -.42 --white-balance 3940 --shutter-angle 112' }
)
foreach ($name in $Take) {
    if ($name -notin $shots.Name) { throw "Unknown shot $name. Choose from $($shots.Name -join ', ')." }
}
if ($Take.Count) { $shots = @($shots | Where-Object { $_.Name -in $Take }) }
if (Test-Path -LiteralPath $OutputDirectory) {
    throw "Choose a new folder to preserve previous captures. $OutputDirectory already exists."
}
$folder = (New-Item -ItemType Directory -Path $OutputDirectory).FullName
$edit = Join-Path $folder 'Edit.txt'
function Confirm-FrameCount([string] $Video, [int] $Expected) {
    $count = & $probe -v error -select_streams v:0 -count_frames -show_entries stream=nb_read_frames -of csv=p=0 $Video
    if ($LASTEXITCODE -or [int]$count -ne $Expected) { throw "Expected $Expected frames in $Video. Found $count." }
}

$total = 0
foreach ($shot in $shots) {
    $name = $shot.Name
    $dest = Join-Path $folder $name
    $options = $shot.Options -split ' '
    $count = $preroll + $shot.Frames
    Write-Host "Rendering $name ($($shot.Frames) frames at $Size, $Quality)"
    & $executable @common @options --frames $count --sequence $dest | Out-File -Encoding utf8 -FilePath "$dest.log"
    if ($LASTEXITCODE) { throw "Capture failed for $name. Check $dest.log." }

    $pattern = Join-Path $dest 'frame-%06d.png'
    $clip = "$dest.mp4"
    $encode = @(
        '-framerate', $fps, '-start_number', $preroll, '-start_number_range', 1, '-i', $pattern,
        '-frames:v', $shot.Frames, '-an', '-c:v', 'libx264', '-preset', 'medium', '-crf', 15,
        '-vf', 'scale=out_color_matrix=bt709:out_range=tv', '-pix_fmt', 'yuv420p',
        '-colorspace', 'bt709', '-color_trc', 'iec61966-2-1', '-color_primaries', 'bt709', $clip
    )
    & $encoder -nostdin -v warning -xerror -n @encode
    if ($LASTEXITCODE) { throw "Encoding failed for $name." }
    Confirm-FrameCount $clip $shot.Frames
    Add-Content -LiteralPath $edit -Value "file '$name.mp4'" -Encoding ascii
    $total += $shot.Frames
}

$movie = Join-Path $folder 'Cosmic-Sponza.mp4'
# Keep the sRGB transfer curve from the displayed PNGs. Some encoders
# propagate only the matrix tag. Carry all three tags in the H.264 stream.
$color = 'h264_metadata=colour_primaries=1:transfer_characteristics=13:matrix_coefficients=1'
& $encoder -nostdin -v warning -xerror -n -f concat -i $edit -c copy -bsf:v $color -color_primaries bt709 -color_trc iec61966-2-1 -colorspace bt709 -movflags +faststart $movie
if ($LASTEXITCODE) { throw 'Could not join the takes.' }
Confirm-FrameCount $movie $total
Write-Host "Verified $movie ($total frames, $($total / $fps) seconds)"
