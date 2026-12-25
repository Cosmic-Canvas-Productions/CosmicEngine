# Run against the same exported C# projects that the Studio agent just played.
[CmdletBinding()]
param(
    [Parameter(Mandatory)] [string] $Runtime,
    [Parameter(Mandatory)] [string] $OutputDirectory,
    [switch] $InvalidOnly
)
Set-StrictMode -Version Latest
$ErrorActionPreference='Stop'
$root=(Get-Item -LiteralPath $OutputDirectory).FullName
$out=(New-Item -ItemType Directory -Path "$root/Film").FullName
$program=(Get-Item -LiteralPath "$Runtime/bin/Cosmic.Player/release/Cosmic.Player.exe").FullName
$cache=Join-Path $out 'PipelineCache'
$bad=Join-Path $out 'Unpublished Ω'
$example=@('--film',$bad,'--frames','4')
function Assert-FilmRefusal([string]$Tag,[string[]]$Options,[string]$Reason,[string]$Exe=$program) {
    $log=Join-Path $out "$Tag.log"
    # CLI-only distributions do not embed a sample game.
    $files=if ($Exe -eq $program -and $Options[0] -ne '--authored') {
        @('--scene',"$PSScriptRoot/../Templates/Empty.json",'--catalog',"$PSScriptRoot/../Templates/Gallery.json")
    } else { @() }
    & $Exe @Options @files *> $log
    $code=$LASTEXITCODE
    $result=Get-Content -LiteralPath $log -Raw
    if (!$code -or !$result.Contains($Reason) -or (Test-Path -LiteralPath $bad) -or
        @(Get-ChildItem -LiteralPath $out -Directory -Force -Filter '.cosmic-film-*').Count) {
        throw "$Tag did not reject the request cleanly. Inspect $log"
    }
}
Assert-FilmRefusal 'NoFolder' @('--film-workers','1','--frames','5') 'Use film options with'
Assert-FilmRefusal 'NoDuration' @('--film',$bad) 'Use --film with'
Assert-FilmRefusal 'Rate' ($example+@('--film-fps','25')) 'Film rates are'
Assert-FilmRefusal 'Zero' ($example+@('--film-images-mib','0')) 'Expected an integer'
Assert-FilmRefusal 'TooMany' ($example+@('--film-workers','5')) 'Expected an integer'
Assert-FilmRefusal 'Twice' ($example+@('--film',$bad)) 'Unknown argument'
Assert-FilmRefusal 'Clock' @('--film',$bad,'--film-fps','24','--frames','2073601') '24 hours of simulation'
Assert-FilmRefusal 'StandardClock' @('--frames','2592001') '24 hours of simulation'
Assert-FilmRefusal 'CacheCollision' ($example+@('--pipeline-cache',"$bad/Cache")) 'outside the film folder'
Assert-FilmRefusal 'WorkerMemory' ($example+@('--size','1024x768','--film-pixels-mib','1')) '--film-pixels-mib'
Assert-FilmRefusal 'NoParent' @('--frames','5','--film',"$bad/Child") 'under an existing folder'
Assert-FilmRefusal 'Destination' @('--frames','1','--film',$out) 'new film directory'
Assert-FilmRefusal 'Image' ($example+@('--capture',"$out/Still.png")) 'Use --film with'
Assert-FilmRefusal 'Wave' ($example+@('--audio-out',"$out/Track.wav")) 'Use --film with'
Assert-FilmRefusal 'Tape' ($example+@('--record',"$out/Trace.creplay")) 'Use --film with'
Assert-FilmRefusal 'Timings' ($example+@('--benchmark-csv',"$out/Cost.csv")) 'Use --film with'
Assert-FilmRefusal 'Window' ($example+@('--window-check')) 'Use --film with'
Assert-FilmRefusal 'Live' @('--film',$bad,'--replay-live',"$out/Trace.creplay") 'Use --film with'
Assert-FilmRefusal 'Checkpoint' ($example+@('--use-save-profile','--checkpoint-directory',$out)) 'read-only --resume-checkpoint'
Assert-FilmRefusal 'WrongOrder' @('--authored','--film',$bad) 'Unsupported authored capture option'
Assert-FilmRefusal 'MissingTape' ($example+@('--input',"$out/Empty.json")) 'Empty.json'
if (@(Get-ChildItem -LiteralPath $out -File -Force|Where-Object {$_.Extension -ne '.log'}).Count) {
    throw 'A rejected film left output behind'
}
Write-Host 'Film rejected 21 invalid requests without publishing output'
if ($InvalidOnly) { $global:LASTEXITCODE=0; return }

function Find-FilmPlayer([string]$Project) {
    $files=@(Get-ChildItem -LiteralPath "$root/$Project/Builds" -Filter 'Play.exe' -File -Recurse)
    if ($files.Count -ne 1) { throw "Expected one exported $Project" }
    return $files[0].FullName
}
function Get-FilmHash([string] $File) {
    return (Get-FileHash -LiteralPath $File -Algorithm SHA256).Hash.ToLowerInvariant()
}
function Invoke-FilmTest([string]$Tag,[string]$Game,[string[]]$Options,[int]$Rate,[int]$Ticks,
                         [string]$Size,[string]$Controls,[string]$Expected,[string]$Reference='') {
    $folder=Join-Path $out $Tag
    $log="$folder.log"
    & $Game --film $folder @Options --raster --diagnostics --validation --pipeline-cache $cache --size $Size --no-checkpoints *> $log
    $code=$LASTEXITCODE
    $report=Get-Content -LiteralPath $log -Raw
    # Reject diagnostics and nonzero totals, while allowing only the exact
    # successful summary. PowerShell's default regex is case insensitive.
    if ($code -or $report -match '(?m)VUID-|Validation Error(?!s: 0\r?$)' -or
        $report -cnotmatch '(?m)^Validation errors: 0\r?$' -or
        !$report.Contains('Managed fixed callback bytes=0') -or
        !$report.Contains("Headless replay matched all 94 world matrices at tick $Ticks")) {
        throw "Film test failed in $log"
    }
    $manifest=Get-Content -LiteralPath "$folder/Film.json" -Raw|ConvertFrom-Json
    $stride=[int](120/$Rate)
    $count=[int][Math]::Ceiling($Ticks/$stride)
    $lastInterval=$Ticks-($count-1)*$stride
    if (!$report.Contains("finalIntervalTicks=$lastInterval")) {throw "Exposure duration differs from the final frame in $Tag"}
    if ($manifest.cosmicFilm -ne 1 -or $manifest.fps -ne $Rate -or $manifest.ticks -ne $Ticks -or
        $manifest.hertz -ne 120 -or $manifest.frameCount -ne $count -or $manifest.frames.Count -ne $count -or
        $manifest.world -cne $Expected -or "$($manifest.width)x$($manifest.height)" -cne $Size -or
        $manifest.controls -cne 'Controls.creplay' -or $manifest.controlsSha256 -cne (Get-FilmHash $Controls) -or
        (Get-FilmHash "$folder/Controls.creplay") -cne $manifest.controlsSha256) {
        throw "Frame counts, input or world differ in $Tag"
    }
    [long]$bytes=0
    [int]$previous=0
    foreach ($n in 1..$count) {
        $item=$manifest.frames[$n-1]
        $path='Frames/Frame-{0:000000}.png' -f $n
        $file=Get-Item -LiteralPath "$folder/$path"
        if ($item.file -cne $path -or $item.tick -ne [Math]::Min($Ticks,$n*$stride) -or
            $item.durationTicks -ne ($item.tick-$previous) -or $item.bytes -ne $file.Length -or
            $item.sha256 -cne (Get-FilmHash $file.FullName)) { throw "Image $n failed in $Tag" }
        $bytes+=$file.Length
        $previous=$item.tick
    }
    if ($manifest.imageBytes -ne $bytes -or !$report.Contains("pngBytes=$bytes") -or $previous -ne $Ticks) {
        throw "Incorrect image totals in $Tag"
    }
    if ($Reference -and (Get-FilmHash $Reference) -cne $manifest.frames[-1].sha256) {
        throw "The last image in $Tag differs from the original player capture"
    }
    $wave="$folder/Mix.wav"
    if ($Ticks -eq 160) {
        if ($manifest.audio.rate -ne 48000 -or $manifest.audio.frames -ne 64000 -or $manifest.audio.channels -ne 2 -or
            $manifest.audio.hash -cne 'df6236cabcb6e63b' -or $manifest.audio.sha256 -cne (Get-FilmHash $wave) -or
            (Get-FilmHash $wave) -cne (Get-FilmHash "$root/AudioAgent/Player.wav")) { throw "Unsynchronized sound in $Tag" }
    } elseif ($Ticks -eq 5) {
        if ($manifest.audio.frames -ne 2000 -or (Get-Item -LiteralPath $wave).Length -ne (58+2000*8) -or
            $manifest.audio.sha256 -cne (Get-FilmHash $wave)) {throw "Short clip sound duration differs in $Tag"}
    } elseif ($manifest.ui -cne 'b5f760674e883746' -or (Test-Path -LiteralPath $wave)) {
        throw "Unexpected audio or game UI in $Tag"
    }
    Write-Host "Film $Tag passed $count images and $Ticks ticks at $Rate fps"
}
$audio=Find-FilmPlayer 'Music desk'
$ui=Find-FilmPlayer 'Deck controls'
$music="$root/AudioAgent/Music.creplay"
$tape="$root/UiAgent/Controls.creplay"
$body='e96bac2b9bfb7e52'
$panel='cf25392a5860e6af'
Invoke-FilmTest 'Music' $audio @('--frames','40','--film-fps','30','--film-workers','1') 30 160 '480x270' $music $body "$root/AudioAgent/Player.png"
Invoke-FilmTest 'Music replay Ω' $audio @('--replay',$music,'--film-fps','30','--film-workers','4') 30 160 '480x270' $music $body "$root/AudioAgent/Replay.png"
if ((Get-FilmHash "$out/Music/Film.json") -cne (Get-FilmHash "$out/Music replay Ω/Film.json")) { throw 'Worker count changed the film' }
Invoke-FilmTest 'Panel' $ui @('--replay',$tape,'--film-fps','30') 30 25 '640x360' $tape $panel "$root/UiAgent/Replay.png"
Invoke-FilmTest 'Panel60' $ui @('--replay',$tape) 60 25 '640x360' $tape $panel
Invoke-FilmTest 'Fast' $ui @('--replay',$tape,'--film-fps','120') 120 25 '320x180' $tape $panel
Invoke-FilmTest 'Cinema' $audio @('--replay',$music,'--film-fps','24') 24 160 '320x180' $music $body
Invoke-FilmTest 'Panel40' $ui @('--replay',$tape,'--film-fps','40') 40 25 '320x180' $tape $panel
# Record exactly five simulation ticks and play them at a different image rate.
$short=Join-Path $out 'Five'
& $audio --film $short --film-fps 120 --frames 5 --raster --diagnostics --validation --pipeline-cache $cache --size 320x180 --no-checkpoints *> "$short.log"
if ($LASTEXITCODE) {throw "Cannot record five simulation ticks. Inspect $short.log"}
$shortManifest=Get-Content -LiteralPath "$short/Film.json" -Raw|ConvertFrom-Json
Invoke-FilmTest 'Five60' $audio @('--replay',"$short/Controls.creplay",'--film-fps','60') 60 5 '320x180' "$short/Controls.creplay" $shortManifest.world
$changed=Get-Content -LiteralPath "$out/Five60/Film.json" -Raw|ConvertFrom-Json
if (($changed.frames.durationTicks -join ',') -cne '2,2,1' -or
    $changed.audio.sha256 -cne $shortManifest.audio.sha256) {throw 'Changing the film rate changed the last tick or audio'}
Assert-FilmRefusal 'Quota' ($example+@('--film-images-mib','1','--size','1280x720','--raster','--pipeline-cache',$cache)) 'PNG byte limit exceeded' $ui
if ($LASTEXITCODE -eq 0) { throw 'Expected a failed PNG reservation' }
$global:LASTEXITCODE=0
Write-Host 'Film matched both exported games, all five frame rates, audio, last frames, UI and partial final frames'
