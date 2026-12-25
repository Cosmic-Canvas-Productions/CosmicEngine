# Re-run the Inventory and both Bellwater creation exercises on a trusted Studio archive.
# Requires a matching Release OrbitChecks build, .NET 10 SDK and Windows GPU.
[CmdletBinding()]
param(
    [Parameter(Mandatory)][string]$Archive,
    [Parameter(Mandatory)][string]$Destination,
    [string]$UpgradeSource,
    [string]$ChecksDirectory,
    [string]$WaveDirectory,
    [switch]$InventoryOnly,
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
if ($InventoryOnly -and ($UpgradeSource -or $WaveDirectory)) {throw 'Use Bellwater inputs only for the full check.'}
if ($UpgradeSource) {$UpgradeSource=(Get-Item -LiteralPath $UpgradeSource).FullName}
if ($WaveDirectory) { $WaveDirectory=[IO.Path]::GetFullPath($WaveDirectory) }
if (!$env:DOTNET_CLI_HOME) { $env:DOTNET_CLI_HOME="$root/out/Cache/Home" }
if (!$env:NUGET_PACKAGES) { $env:NUGET_PACKAGES="$root/out/Cache/Packages" }
$env:DOTNET_CLI_TELEMETRY_OPTOUT='1'
$env:DOTNET_NOLOGO='1'
$null=[IO.Directory]::CreateDirectory($dest)
$kit="$dest/Installed"
$matched=& "$PSScriptRoot/PrepareChecks.ps1" -Archive $file -Destination $kit -ChecksDirectory $ChecksDirectory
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
# Exercise the exported SDL window and replay that fresh recording headlessly.
# The keyboard and touch events are synthetic. No real device is required.
function Invoke-WindowCase([string]$Label,[string]$Player,[string]$OutputPath,[object[]]$InputEvents,
        [int]$Frames,[string]$Hud,[string[]]$Expected,[int]$Matrices) {
    $null=[IO.Directory]::CreateDirectory($OutputPath)
    $prefix=Join-Path $OutputPath $Label
    $InputEvents | ConvertTo-Json -AsArray | Set-Content -LiteralPath "$prefix.json" -Encoding utf8
    $common=@('--diagnostics','--validation','--raster','--mute','--size','1280x720',
        '--no-checkpoints','--pipeline-cache',"$OutputPath/Cache")
    $ticks=4*$Frames
    $checks=@("Game UI tick=$ticks hash=$Hud",'droppedTicks=0','Validation errors: 0')+$Expected
    Push-Location -LiteralPath $OutputPath
    try {
        Invoke-CreatorStage "$Label events" $Player ($common+@('--window-events',"$prefix.json",
            '--frames',"$Frames",'--record',"$prefix.creplay")) "$prefix.log"
        Invoke-CreatorStage "$Label replay" $Player ($common+@('--verify','--replay',"$prefix.creplay")) "$prefix-replay.log"
    }
    finally { Pop-Location }
    foreach ($phase in "$prefix.log","$prefix-replay.log") {
        $content=Get-Content -LiteralPath $phase -Raw
        if ($phase -eq "$prefix-replay.log") { $checks+="Headless replay matched all $Matrices world matrices at tick $ticks" }
        foreach ($needle in $checks) {
            if (!$content.Contains($needle) -or $content.Contains('VUID-')) {throw "$phase failed at $needle"}
        }
    }
}

$museum="$dest/Inventory"
foreach ($pass in 'create','reopen') {
    Invoke-CreatorStage "Inventory $pass" 'dotnet' @($driver,'--creator-inventory',$museum,$pass) "$dest/Inventory-$pass.log"
}
$created=Get-Content -LiteralPath "$museum/Create/Passed.json" -Raw | ConvertFrom-Json
$reopened=Get-Content -LiteralPath "$museum/Reopen/Passed.json" -Raw | ConvertFrom-Json
if ($created.start -cne $reopened.start -or $created.kit -cne $matched.kit -or $reopened.kit -cne $matched.kit -or
    $reopened.purchases.Count -ne 2 -or @($reopened.purchases.hud | Select-Object -Unique).Count -ne 2) {
    throw 'Inventory lost saved content, changed kit or did not distinguish both items.'
}
foreach ($purchase in $reopened.purchases) {
    $press=@(
        @{frame=0;kind='touchDown';x=$purchase.x/1280;y=$purchase.y/720}
        @{frame=0;kind='touchUp';x=$purchase.x/1280;y=$purchase.y/720}
    )
    Invoke-WindowCase $purchase.key "$museum/Standalone/Play.exe" "$museum/Player" $press 1 $purchase.hud @() 3
}

# One tap starts the game. Direction changes occur on boundaries of the 4-tick frames.
$movement=@(
    @{ frame=40;kind='down';key='Key.A' }
    @{ frame=85;kind='up';key='Key.A' }
    @{ frame=85;kind='down';key='Key.D' }
    @{ frame=175;kind='up';key='Key.D' }
    @{ frame=175;kind='down';key='Key.Left' }
    @{ frame=220;kind='up';key='Key.Left' }
)

function Write-CreatorReport([string]$Status,[string]$Bellwater,[string]$Reason) {
    $verified=dotnet "$kit/bin/Cosmic.Tools/release/Cosmic.Tools.dll" --engine-info
    if ($LASTEXITCODE -ne 0 -or ($verified | ConvertFrom-Json).installation.contentId -cne $matched.kit) {throw 'Installation changed.'}
    $summary=[pscustomobject]@{
        status=$Status;kit=$matched.kit;archiveSha256=(Get-FileHash -LiteralPath $file).Hash
        seconds=$timer.Elapsed.TotalSeconds;stages=$events.Count
        inventory='Passed';bellwater=$Bellwater;reason=$Reason
        upgrade=if (!$UpgradeSource) {'Untested'} elseif ($Bellwater -eq 'Passed') {'Passed'} else {'Untested'}
        report=if ($Bellwater -eq 'Passed') {"$dest/Match.json"} else {$null}
    }
    $summary | ConvertTo-Json | Set-Content -LiteralPath "$dest/Summary.json" -Encoding utf8
    $summary
}
if ($InventoryOnly) {
    Write-CreatorReport 'Partial' 'Untested' 'Inventory only requested.'
    return
}
$required=@($art)
if ($WaveDirectory) {
    foreach ($clip in '01 Dawn','02 Rain','03 Tide','04 Bell','05 Gull','06 Spray','07 Rise','08 Slip','09 Harbour') {
        $required+=Join-Path $WaveDirectory "$clip.wav"
    }
}
$missing=@($required | Where-Object {!(Test-Path -LiteralPath $_ -PathType Leaf)})
if ($missing.Count) {
    Write-CreatorReport 'Partial' 'Untested' ("Missing input files. "+($missing -join ', '))
    throw "Bellwater untested. Restore the required fixtures listed in $dest/Summary.json"
}
if ((Get-FileHash -LiteralPath $art).Hash -cne 'A79458C4B02D695187A952F23A63B8BF278E7BC3D316A3C2A314F2D6974181F1') {
    Write-CreatorReport 'Failed' 'Untested' 'Lantern.glb hash mismatch.'
    throw 'Expected the reviewed Khronos Lantern.glb fixture. See Templates/Bellwater/README.md.'
}
if ($UpgradeSource) {
    Invoke-CreatorStage 'Older pinned game' 'dotnet' @($driver,'--upgrade-test',$UpgradeSource,"$dest/Upgrade") "$dest/Upgrade.log"
}
foreach ($workflow in 'human','agent') {
    $folder="$dest/$workflow"
    foreach ($phase in 'create','reopen') {
        $entry=@($driver,"--creator-$workflow",$root,$folder,$phase)
        if ($phase -eq 'create' -and $WaveDirectory) { $entry+=$WaveDirectory }
        Invoke-CreatorStage "$workflow $phase" 'dotnet' $entry "$dest/$workflow-$phase.log"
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
        '--mute','--audio-out',"$run/Crossing.wav",'--profile','scripts','--profile-csv',"$run/Ticks.csv",'--benchmark-csv',"$run/Frames.csv")
    Push-Location -LiteralPath $run
    try {Invoke-CreatorStage "$workflow standalone" $player $arguments "$run/Player.log"}
    finally {Pop-Location}
    if ($workflow -eq 'human') {
        $keyboard=Get-Content -LiteralPath "$folder/Reopen/Keyboard.json" -Raw | ConvertFrom-Json
        $controls=@('--replay',"$folder/Reopen/Keyboard.creplay",'--verify','--validation','--diagnostics',
            '--raster','--mute','--size','1280x720','--no-checkpoints','--capture',"$run/Keyboard.png",'--pipeline-cache',"$run/Cache")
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
    $expected=@("world=$($export.world)","Audio ticks=1200 hash=$($export.mix.hash)",
        'Crossing complete in','with 6 bells')
    foreach ($mode in 'Keyboard','Touch') {
        $launch=if ($mode -eq 'Touch') {
            @{ frame=0;kind='touchDown';x=961/1280;y=662/720 }
            @{ frame=0;kind='touchUp';x=961/1280;y=662/720 }
        } else {
            @{ frame=0;kind='down';key='Key.Space' }
            @{ frame=0;kind='up';key='Key.Space' }
        }
        Invoke-WindowCase "$workflow-$mode" $player $run ($launch+$movement) 300 $export.hud $expected 349
    }
}
Invoke-CreatorStage 'Comparison' 'dotnet' @($driver,'--compare-creators',"$dest/human","$dest/agent","$dest/Match.json") "$dest/Compare.log"
Write-CreatorReport 'Passed' 'Passed' ''
