# Work from the locally built and trusted ZIP and a completed VerifyCreators run.
# Keep the inputs and prior attempts. Leave both deliveries clean for first launch.
[CmdletBinding()]
param(
    [Parameter(Mandatory)][string]$Creators,
    [Parameter(Mandatory)][ValidatePattern('^[a-zA-Z0-9][a-zA-Z0-9_-]{0,60}$')][string]$Name
)
Set-StrictMode -Version Latest
$ErrorActionPreference='Stop'
$root=[IO.Path]::GetFullPath("$PSScriptRoot/../..")
$source=(Get-Item -LiteralPath $Creators).FullName
$stage="$root/out/Staging/$Name"
$check="$root/out/Phase3/$Name"
$bundle="$stage.zip"
$single="$stage-Bellwater.zip"
foreach ($path in $stage,$check,$bundle,$single) {
    if ([IO.Path]::Exists($path)) {throw "Use another name. $path exists."}
}
$env:DOTNET_CLI_HOME="$root/out/Cache/Home"
$env:NUGET_PACKAGES="$root/out/Cache/Packages"
$env:DOTNET_CLI_TELEMETRY_OPTOUT='1'
$env:DOTNET_NOLOGO='1'
function Read-ReviewJson([string]$Path) {
    return Get-Content -LiteralPath $Path -Raw | ConvertFrom-Json
}
function Get-ReviewHash([string]$Path) {
    return (Get-FileHash -LiteralPath $Path -Algorithm SHA256).Hash
}
function Assert-ReviewKit([string]$Cli) {
    $metadata=dotnet $Cli --engine-info
    if ($LASTEXITCODE) {throw "Kit validation failed. $metadata"}
    $report=$metadata | ConvertFrom-Json
    if ($report.status -ne 'verified' -or $report.installation.contentId -cne $matched.after) {
        throw 'Installation does not match the creator exercise.'
    }
}
function Read-ReviewHealth([string]$Cli,[string]$Folder) {
    $data=dotnet $Cli --project-health $Folder
    if ($LASTEXITCODE) {throw "Project health failed. $data"}
    $health=$data | ConvertFrom-Json
    if (!$health.ready -or $health.truncated -or $health.objects.Count -ne 349) {
        throw 'Expected a complete and ready Bellwater project.'
    }
    return $health
}
function Copy-ReviewItem([string]$From,[string]$To,[string]$Relative,[string]$Hash) {
    if ([IO.Path]::IsPathRooted($Relative) -or $Relative -match '(^|[\\/])\.\.?([\\/]|$)|:') {
        throw "Invalid manifest path $Relative"
    }
    $target=[IO.Path]::Combine($To,$Relative)
    $null=[IO.Directory]::CreateDirectory([IO.Path]::GetDirectoryName($target))
    [IO.File]::Copy([IO.Path]::Combine($From,$Relative),$target)
    if ((Get-ReviewHash $target) -ne $Hash) {throw "Changed file $Relative"}
}
$matched=Read-ReviewJson "$source/Installed/Verification/Matched.json"
$results=Read-ReviewJson "$source/Match.json"
$local=$results.studio
$game="$source/human/Bellwater"
$run="$source/human/Reopen"
$export=Read-ReviewJson "$run/Export.json"
$manifest=Read-ReviewJson "$game/Game.cosmicversion"
if ((Get-ReviewHash $matched.archive) -ne $matched.sha256 -or $matched.before -cne $matched.after -or
    $matched.after -cne $manifest.preferredEngine.contentId -or !$results.sameAuthoredData -or
    $local.world -cne $results.agent.world -or $local.player -cne $export.player -or
    !$local.player.StartsWith([IO.Path]::GetFullPath("$game/Builds/"),[StringComparison]::OrdinalIgnoreCase)) {
    throw 'Creator evidence does not match.'
}
$player=[IO.Path]::GetDirectoryName($local.player)
$build=Read-ReviewJson "$player/Game.cosmicbuild"
if ($build.id -ne $manifest.projectId -or $build.sources -ne $export.sources -or
    $build.files.Count+1 -ne $local.files) {throw 'Export metadata changed.'}
$timer=[Diagnostics.Stopwatch]::StartNew()
$null=[IO.Directory]::CreateDirectory($check)
[IO.Compression.ZipFile]::ExtractToDirectory($matched.archive,"$stage/Studio")
$tools='Studio/bin/Cosmic.Tools/release/Cosmic.Tools.dll'
Assert-ReviewKit "$stage/$tools"
$health=Read-ReviewHealth "$stage/$tools" $game
$shared=@($health.files | Where-Object role -eq 'Shared')
foreach ($entry in $shared) {
    if ($entry.directory) {throw 'Expected individual shared files.'}
    Copy-ReviewItem $game "$stage/Bellwater" $entry.path (Get-ReviewHash "$game/$($entry.path)")
}
foreach ($entry in $build.files) {
    Copy-ReviewItem $player "$stage/Player" $entry.path $entry.sha256
}
Copy-ReviewItem $player "$stage/Player" 'Game.cosmicbuild' (Get-ReviewHash "$player/Game.cosmicbuild")
foreach ($replay in 'Crossing.creplay','Keyboard.creplay') {
    Copy-ReviewItem $run "$stage/Replays" $replay (Get-ReviewHash "$run/$replay")
}
$launch=@{
    'Open Studio'='"%~dp0Studio\bin\Cosmic.Studio\release\Cosmic.Studio.exe" --start'
    'Inspect Bellwater'='"%~dp0Studio\bin\Cosmic.Studio\release\Cosmic.Studio.exe" --inspect "%~dp0Bellwater" --raster'
    'Play Bellwater'='"%~dp0Player\Play.exe" --raster'
    'Watch crossing'='"%~dp0Player\Play.exe" --raster --replay-live "%~dp0Replays\Crossing.creplay" --no-checkpoints'
}
foreach ($key in $launch.Keys) {
    [IO.File]::WriteAllLines("$stage/$key.cmd",@('@echo off','setlocal DisableDelayedExpansion',('start "" '+$launch[$key])),[Text.Encoding]::ASCII)
}
[IO.File]::Copy("$PSScriptRoot/Review.md","$stage/README.md")
$compression=[IO.Compression.CompressionLevel]::Fastest
[IO.Compression.ZipFile]::CreateFromDirectory("$stage/Player",$single,$compression,$false)
[IO.Compression.ZipFile]::CreateFromDirectory($stage,$bundle,$compression,$false)

# Test the two independent extractions, including paths with whitespace and Unicode.
$review="$check/Studio & game Ω"
$bare="$check/Standalone Ω"
[IO.Compression.ZipFile]::ExtractToDirectory($single,$bare)
[IO.Compression.ZipFile]::ExtractToDirectory($bundle,$review)
Assert-ReviewKit "$review/$tools"
$before=Read-ReviewHealth "$review/$tools" "$review/Bellwater"
if ($before.files.Count -ne $shared.Count) {throw 'Expected shared sources only.'}
function Confirm-ReviewSources {
    foreach ($entry in $shared) {
        if ((Get-ReviewHash "$review/Bellwater/$($entry.path)") -ne (Get-ReviewHash "$game/$($entry.path)")) {
            throw "Source changed at $($entry.path)"
        }
    }
}
Confirm-ReviewSources
foreach ($entry in $build.files) {
    if ((Get-ReviewHash "$bare/$($entry.path)") -ne $entry.sha256 -or
        (Get-ReviewHash "$review/Player/$($entry.path)") -ne $entry.sha256) {throw "Player change at $($entry.path)"}
}
$files=@(Get-ChildItem -LiteralPath $bare -File -Recurse -Force)
if ($files.Count -ne $local.files -or ($files | Measure-Object -Property Length -Sum).Sum -ne $local.bytes -or
    ($files.Name -match 'Avalonia|Cosmic\.Studio|Cosmic\.Tools|Cosmic\.Orbit')) {throw 'Unexpected standalone contents.'}

Push-Location -LiteralPath $check
try {
    & "$bare/Play.exe" --replay "$review/Replays/Crossing.creplay" --verify --validation --diagnostics --raster --size 1280x720 `
        --no-checkpoints --capture "$check/Win.png" --pipeline-cache "$check/Cache" --audio-out "$check/Crossing.wav" *> "$check/Player.log"
    if ($LASTEXITCODE) {throw 'Standalone replay failed. See Player.log.'}
    $log=Get-Content -LiteralPath "$check/Player.log" -Raw
    foreach ($phrase in "world=$($local.world)","Game UI tick=1200 hash=$($local.ui)",
        "Headless audio matched through tick 1200 hash=$($local.mix.hash)",
        'Headless replay matched all 349 world matrices at tick 1200','Validation errors: 0','droppedTicks=0') {
        if (!$log.Contains($phrase)) {throw "Missing $phrase"}
    }
    foreach ($asset in 'Win.png','Crossing.wav') {
        if ((Get-ReviewHash "$check/$asset") -ne (Get-ReviewHash "$run/Player/$asset")) {throw "Replay mismatch in $asset"}
    }
    # Also run the real window and elapsed-time input path. Keep the desktop
    # quiet during verification. The preceding run checks the full stereo mix.
    & "$bare/Play.exe" --replay-live "$review/Replays/Crossing.creplay" --verify --validation --diagnostics --raster `
        --size 1280x720 --no-checkpoints --mute --pipeline-cache "$check/Cache" *> "$check/Live.log"
    if ($LASTEXITCODE) {throw 'Windowed replay failed. See Live.log.'}
    $live=Get-Content -LiteralPath "$check/Live.log" -Raw
    if ($live -notmatch '(?m)^Live replay presented window size=[1-9][0-9]*x[1-9][0-9]* tick=0\r?$') {
        throw 'Live replay did not present a visible frame at tick zero. See Live.log.'
    }
    $liveWindow=$Matches[0].TrimEnd()
    foreach ($phrase in "world=$($local.world)","Game UI tick=1200 hash=$($local.ui)",
        'Headless replay matched all 349 world matrices at tick 1200','Validation errors: 0','droppedTicks=0') {
        if (!$live.Contains($phrase)) {throw "Missing $phrase in Live.log"}
    }
    # PowerShell returns immediately from an unpiped WinExe. Wait for the
    # actual GUI process, including renderer shutdown and validation.
    $start=[Diagnostics.ProcessStartInfo]::new("$review/Studio/bin/Cosmic.Studio/release/Cosmic.Studio.exe")
    $start.WorkingDirectory=$check
    $start.UseShellExecute=$false
    $start.CreateNoWindow=$true
    $start.RedirectStandardError=$true
    foreach ($arg in '--project',"$review/Bellwater",'--trust-project','--profile',"$check/Profile",'--cache',
        "$check/StudioCache",'--no-user-packages','--validation','--raster','--check',"$check/Window") {
        $start.ArgumentList.Add($arg)
    }
    $studio=[Diagnostics.Process]::Start($start)
    try {
        $output=$studio.StandardError.ReadToEndAsync()
        $studio.WaitForExit()
        $output.Result | Set-Content -LiteralPath "$check/Studio.log" -Encoding utf8
        if ($studio.ExitCode -or ![IO.File]::Exists("$check/Window/Studio.png") -or
            !$output.Result.Contains('349 objects')) {throw 'See Studio.log.'}
    }
    finally {$studio.Dispose()}
}
finally {Pop-Location}
Confirm-ReviewSources
Assert-ReviewKit "$review/$tools"
$null=Read-ReviewHealth "$review/$tools" "$review/Bellwater"
$summary=[ordered]@{
    installation=$matched.after; archive=$matched.sha256; sources=$shared.Count; objects=$health.objects.Count
    bundle=(Get-ReviewHash $bundle); bundleBytes=(Get-Item -LiteralPath $bundle).Length
    standalone=(Get-ReviewHash $single); standaloneBytes=(Get-Item -LiteralPath $single).Length
    playerFiles=$files.Count; playerBytes=$local.bytes; world=$local.world; hud=$local.ui; mix=$local.mix.hash
    liveWindow=$liveWindow
    png=(Get-ReviewHash "$check/Win.png"); wav=(Get-ReviewHash "$check/Crossing.wav"); seconds=$timer.Elapsed.TotalSeconds
}
$summary | ConvertTo-Json | Set-Content -LiteralPath "$check/Review.json" -Encoding utf8
[pscustomobject]$summary
