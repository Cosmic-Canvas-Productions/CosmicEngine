# Re-run both Bellwater creation exercises on a trusted local Studio archive.
# Requires a matching Release OrbitChecks build, .NET 10 SDK and Windows GPU.
[CmdletBinding()]
param(
    [Parameter(Mandatory)][string]$Archive,
    [Parameter(Mandatory)][string]$Destination,
    [string]$UpgradeSource,
    [switch]$InteractiveDesktop
)
Set-StrictMode -Version Latest
$ErrorActionPreference='Stop'
$root=[IO.Path]::GetFullPath("$PSScriptRoot/../..")
$dest=[IO.Path]::GetFullPath($Destination)
$file=(Get-Item -LiteralPath $Archive).FullName
if ([IO.Path]::Exists($dest) -or !$dest.StartsWith("$root\out\",[StringComparison]::OrdinalIgnoreCase)) {
    throw 'Select an unused test folder under out.'
}
$art="$root/out/Phase3/External/Lantern/Lantern.glb"
if ((Get-FileHash -LiteralPath $art).Hash -ne 'A79458C4B02D695187A952F23A63B8BF278E7BC3D316A3C2A314F2D6974181F1') {
    throw 'Expected the reviewed Khronos Lantern.glb fixture. See Templates/Bellwater/README.md.'
}
if ($UpgradeSource) {$UpgradeSource=(Get-Item -LiteralPath $UpgradeSource).FullName}
$env:DOTNET_CLI_HOME="$root/out/Cache/Home"
$env:NUGET_PACKAGES="$root/out/Cache/Packages"
$env:DOTNET_CLI_TELEMETRY_OPTOUT='1'
$env:DOTNET_NOLOGO='1'
$null=[IO.Directory]::CreateDirectory($dest)
$kit="$dest/Installed"
$matched=& "$PSScriptRoot/PrepareChecks.ps1" -Archive $file -Destination $kit
$driver=$matched.checks
$timer=[Diagnostics.Stopwatch]::StartNew()
$events=[Collections.Generic.List[object]]::new()
function Invoke-CreatorStage([string]$Stage,[string]$Program,[string[]]$Arguments,[string]$Log) {
    $clock=[Diagnostics.Stopwatch]::StartNew()
    Write-Host "Verifying $Stage"
    $previous=$env:COSMIC_CHECK_DESKTOP
    try {
        $env:COSMIC_CHECK_DESKTOP=if ($InteractiveDesktop) {'interactive'} else {'separate'}
        & $Program @Arguments *> $Log
        $code=$LASTEXITCODE
    }
    finally {$env:COSMIC_CHECK_DESKTOP=$previous}
    $events.Add([pscustomobject]@{stage=$Stage;exitCode=$code;seconds=$clock.Elapsed.TotalSeconds;log=$Log})
    $events.ToArray() | ConvertTo-Json -AsArray | Set-Content -LiteralPath "$dest/Stages.json" -Encoding utf8
    if ($code -ne 0) {
        Get-Content -LiteralPath $Log -Tail 18 | Write-Host
        throw "$Stage exited with $code. Evidence retained in $dest"
    }
}
if ($UpgradeSource) {
    Invoke-CreatorStage 'Older pinned game' 'dotnet' @($driver,'--upgrade-test',$UpgradeSource,"$dest/Upgrade") "$dest/Upgrade.log"
}
foreach ($workflow in 'human','agent') {
    $folder="$dest/$workflow"
    foreach ($phase in 'create','reopen') {
        Invoke-CreatorStage "$workflow $phase" 'dotnet' @($driver,"--creator-$workflow",$root,$folder,$phase) "$dest/$workflow-$phase.log"
    }
    Invoke-CreatorStage "$workflow kit build" 'pwsh' @('-NoProfile','-File',"$kit/Project.ps1",
        '-GameDirectory',"$folder/Bellwater",'-BuildOnly') "$dest/$workflow-kit.log"
    $assembly="$folder/Bellwater/bin/Release/net10.0"
    if (!(Test-Path -LiteralPath "$assembly/Game.dll" -PathType Leaf) -or
        (Get-FileHash -LiteralPath "$assembly/Cosmic.UI.dll").Hash -ne (Get-FileHash -LiteralPath "$folder/Bellwater/API/Cosmic.UI.dll").Hash) {
        throw 'The kit launcher did not build the game with the published UI dependency.'
    }
    $export=Get-Content -LiteralPath "$folder/Reopen/Export.json" -Raw | ConvertFrom-Json
    $player=[IO.Path]::GetFullPath($export.player)
    if (!$player.StartsWith([IO.Path]::GetFullPath("$folder/Bellwater/Builds/"),[StringComparison]::OrdinalIgnoreCase) -or
        [IO.Path]::GetFileName($player) -ne 'Play.exe') {throw 'Expected an independent game export.'}
    $run=[IO.Path]::GetFullPath("$folder/Reopen/Player")
    $null=[IO.Directory]::CreateDirectory($run)
    $arguments=@('--replay',"$folder/Reopen/Crossing.creplay",'--verify','--validation','--diagnostics','--raster',
        '--size','1280x720','--no-checkpoints','--capture',"$run/Win.png",'--pipeline-cache',"$run/Cache",
        '--audio-out',"$run/Crossing.wav",'--profile','scripts','--profile-csv',"$run/Ticks.csv",'--benchmark-csv',"$run/Frames.csv")
    Push-Location -LiteralPath $run
    try {Invoke-CreatorStage "$workflow standalone" $player $arguments "$run/Player.log"}
    finally {Pop-Location}
    if ($workflow -eq 'human') {
        $keyboard=Get-Content -LiteralPath "$folder/Reopen/Keyboard.json" -Raw | ConvertFrom-Json
        $controls=@('--replay',"$folder/Reopen/Keyboard.creplay",'--verify','--validation','--diagnostics',
            '--raster','--size','1280x720','--no-checkpoints','--capture',"$run/Keyboard.png",'--pipeline-cache',"$run/Cache")
        Push-Location -LiteralPath $run
        try {Invoke-CreatorStage 'human keyboard recording' $player $controls "$run/Keyboard.log"}
        finally {Pop-Location}
        $log=Get-Content -LiteralPath "$run/Keyboard.log" -Raw
        foreach ($term in "world=$($keyboard.world)","Game UI tick=$($keyboard.ticks) hash=$($keyboard.hud)",
            "Headless audio matched through tick $($keyboard.ticks) hash=$($keyboard.mix)",
            "Headless replay matched all 349 world matrices at tick $($keyboard.ticks)",'Validation errors: 0','droppedTicks=0') {
            if (!$log.Contains($term) -or $log.Contains('VUID-')) {throw "Keyboard player verification failed at $term"}
        }
    }
}
Invoke-CreatorStage 'Comparison' 'dotnet' @($driver,'--compare-creators',"$dest/human","$dest/agent","$dest/Match.json") "$dest/Compare.log"
$verified=dotnet "$kit/bin/Cosmic.Tools/release/Cosmic.Tools.dll" --engine-info
if ($LASTEXITCODE -ne 0 -or ($verified | ConvertFrom-Json).installation.contentId -ne $matched.kit) {throw 'Installation changed.'}
[pscustomobject]@{status='Passed';kit=$matched.kit;seconds=$timer.Elapsed.TotalSeconds;stages=$events.Count;report="$dest/Match.json"}
