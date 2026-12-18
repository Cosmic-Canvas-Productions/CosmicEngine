# Record through the standalone player. No editor, overlays, interpolation or post-processing.
# FFmpeg creates independent, viewable copies of the original engine sequences.
[CmdletBinding()]
param(
    [Parameter(Mandatory)][ValidateSet("Bellwater","Starline")][string]$Game,
    [ValidatePattern('^[0-9a-zA-Z_-]+$')][string]$Name="Phase3-Review",
    [ValidatePattern('^[0-9a-zA-Z_-]+$')][string]$Source="StarlineFinal",
    [ValidatePattern('^[0-9a-zA-Z_-]+$')][string]$StarlineFrames
)
Set-StrictMode -Version Latest
$ErrorActionPreference="Stop"
$root=[IO.Path]::GetFullPath("$PSScriptRoot/../../..")
$dot="$root/out"
$movie="$dot/Staging/$Name-$Game.mp4"
$d="$dot/Phase3/$Source"
$check="$root/Samples/Starline/Checks/Movie.py"
$env:PYTHONDONTWRITEBYTECODE='1'
if([IO.Path]::Exists($movie)){throw 'Choose a new movie name.'}
Get-Command python,ffmpeg,ffprobe | Out-Null
if($Game -eq "Bellwater"){
    if ($StarlineFrames) {throw 'Bellwater always uses its own standalone capture'}
    $review="$dot/Phase3/$Name"
    $receipt=Get-Content -LiteralPath "$review/Review.json" -Raw | ConvertFrom-Json
    $single="$dot/Staging/$Name-Bellwater.zip"
    $controls="$review/Studio & game Ω/Replays/Crossing.creplay"
    if((Get-FileHash -LiteralPath $single).Hash -cne $receipt.standalone -or $receipt.objects -ne 349) {
        throw 'Use the tested standalone Bellwater export'
    }
    $d="$review-Film"
    $check="$PSScriptRoot/Bellwater.py"
    if([IO.Path]::Exists($d)){throw 'Choose a new results directory'}
    $null=New-Item -ItemType Directory -Path "$d/Candidate"
    [IO.Compression.ZipFile]::ExtractToDirectory($single,"$d/Standalone")
    $receipt|Add-Member -NotePropertyName controls -NotePropertyValue (Get-FileHash -LiteralPath $controls).Hash
    $receipt |ConvertTo-Json|Set-Content -LiteralPath "$d/Verified.json" -Encoding utf8
    Push-Location -LiteralPath $d
    try {
        & "$d/Standalone/Play.exe" --replay $controls --film "$d/Film" --film-fps 60 --size 1280x720 --film-images-mib 1536 --raster --validation --diagnostics --no-checkpoints --pipeline-cache "$d/Cache" *> "$d/Player.log"
        if ($LASTEXITCODE) {throw "Bellwater recording failed. See $d/Player.log"}
    }
    finally {Pop-Location}
}
$frames="$d/Film/Frames"
if ($StarlineFrames) {
    # A verification copy can share the full sequence with a completed run.
    # The independent checker always reads its reference PNGs in the copy.
    $prior="$dot/Phase3/$StarlineFrames/Film"
    if ((Get-FileHash -LiteralPath "$prior/Film.json").Hash -cne (Get-FileHash -LiteralPath "$d/Film/Film.json").Hash) {
        throw 'Verification and full recording manifests differ'
    }
    $frames="$prior/Frames"
}
foreach ($p in 'MovieEncode.log','MovieCheck.log','Candidate/Probe.json','Candidate/Movie.json') {
    if ([IO.Path]::Exists("$d/$p")) {throw 'Use a fresh verification directory'}
}
$verified=Get-Content -LiteralPath "$d/Film/Film.json" -Raw| ConvertFrom-Json
if ($verified.game -ne $Game -or $verified.fps -ne 60 -or $verified.hertz -ne 120) {throw 'Expected a direct 60 Hz recording'}
Push-Location -LiteralPath $d
try {
    $encode=@('-nostdin','-v','error','-xerror','-n','-threads','4','-framerate','60','-start_number','1',
        '-i',"$frames/Frame-%06d.png",'-i','Film/Mix.wav','-map','0:v:0','-map','1:a:0','-map_metadata','-1',
        '-vf','scale=in_range=full:out_range=tv:out_color_matrix=bt709:flags=accurate_rnd+full_chroma_int,format=yuv420p',
        '-colorspace','bt709','-color_trc','bt709','-color_primaries','bt709','-color_range','tv',
        '-c:v','libx264','-preset','fast','-threads','8','-crf','15','-c:a','aac','-b:a','320k',
        '-bsf:v','h264_metadata=colour_primaries=1:transfer_characteristics=1:matrix_coefficients=1:video_full_range_flag=0',
        '-movflags','+faststart',$movie)
    & ffmpeg @encode *> "$d/MovieEncode.log"
    if ($LASTEXITCODE) {throw "Encoding failed. See $d/MovieEncode.log"}
    & python -B $check $d $movie *> "$d/MovieCheck.log"
    if ($LASTEXITCODE) {Get-Content -LiteralPath "$d/MovieCheck.log" -Tail 6;throw 'Check the decoded capture.'}
    Get-Content -LiteralPath "$d/MovieCheck.log" -Tail 6
}
finally {Pop-Location}
