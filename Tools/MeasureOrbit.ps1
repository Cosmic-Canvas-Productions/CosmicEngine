# Repeated offscreen timings for Orbit, Meridian, Switchyard or Relay. Use -Validation
# for a separate reliability run. Compare timings only with identical settings.
[CmdletBinding()]
param(
    [string] $Executable = (& "$PSScriptRoot\Build\Path.ps1" Managed 'bin\Cosmic.Player\release\Cosmic.Player.exe'),
    [string] $OutputDirectory = (& "$PSScriptRoot\Build\Path.ps1" Tests ("orbit-" + (Get-Date -Format 'yyyyMMdd-HHmmss'))),
    [ValidateRange(1,20)] [int] $Repeat = 3,
    [ValidateRange(30,16384)] [int] $Frames = 365,
    [ValidateSet('1920x1080','1280x720','640x360')] [string] $Size = '1920x1080',
    [switch] $Validation,
    [switch] $Raster,
    [switch] $Meridian,
    [string] $Pack,
    [switch] $Switchyard,
    [switch] $Relay
)
Set-StrictMode -Version Latest
$ErrorActionPreference = 'Stop'
$app = (Get-Item -LiteralPath $Executable).FullName
$dir = Split-Path -Parent $app
if (([int]$Switchyard.IsPresent + [int]$Meridian.IsPresent + [int]$Relay.IsPresent) -gt 1) {
    throw 'Choose one game at a time.'
}
if ($Pack -and !$Meridian -and !$Switchyard) { throw 'Use -Pack with -Meridian or -Switchyard.' }
if ($Meridian -and $Frames -lt 100) { throw 'Give Meridian at least 100 frames to finish the unlock sequence.' }
if ($Switchyard) {
    if (!$PSBoundParameters.ContainsKey('Frames')) { $Frames = 1080 }
    if ($Frames % 540) { throw 'Use a multiple of 540 frames for complete dispatch rounds.' }
}
if ($Relay) {
    if ($PSBoundParameters.ContainsKey('Frames')) { throw 'Relay uses exactly one recorded lap per run. Set -Repeat instead.' }
    $Frames = 207
}
$game = if ($Meridian) { 'Meridian' } elseif ($Switchyard) { 'Switchyard' } elseif ($Relay) { 'Relay' } else { 'Orbit' }
$objects = if ($Meridian) { 22 } elseif ($Switchyard) { 129 } elseif ($Relay) { 126 } else { 138 }
$prefix = if ($Meridian -or $Switchyard) { 'Cosmic' } else { 'Orbit' }
$out = (New-Item -ItemType Directory -Path $OutputDirectory).FullName
$files = @(foreach ($file in 'Cosmic.Player.exe','Cosmic.Player.dll','Cosmic.dll','CosmicNative.dll',
                            'Assets\Display.clut') {
    Get-FileHash -LiteralPath (Join-Path $dir $file)
})
$project = @()
if ($Meridian -or $Switchyard) {
    $base = (Get-Item -LiteralPath "$PSScriptRoot\..\Samples\Games\$game").FullName
    $assembly = if ($Switchyard) { 'Switchyard.Game' } else { 'Meridian' }
    $scripts = (Get-Item -LiteralPath "$dir\..\..\$assembly\release\$assembly.dll").FullName
    $scene = "$base\Assets\Game.scene.json"
    $unlock = "$base\Unlock.input.json"
    if ($Switchyard) {
        $files += Get-FileHash -LiteralPath "$dir\..\..\$assembly\release\Switchyard.dll","$base\Express.input.json"
        # A dispatch press on the first tick of the next round starts
        # another delivery. Avoid filling a long measurement with idle ticks.
        $round = @(Get-Content -LiteralPath "$base\Express.input.json" -Raw | ConvertFrom-Json)
        if (($round | Measure-Object -Property ticks -Sum).Sum -ne 2160) { throw 'Incomplete input fixture.' }
        $series = $round * [int]($Frames/540)
        $unlock = "$out\Rounds.input.json"
        ConvertTo-Json -InputObject $series -Depth 4 | Set-Content -LiteralPath $unlock -Encoding utf8NoBOM
    }
    $library = if ($Pack) { (Get-Item -LiteralPath $Pack).FullName } else { "$base\Assets\Game.library.json" }
    $files += Get-FileHash -LiteralPath $scene,$scripts,$unlock,$library
    if (!$Pack) { $files += Get-ChildItem -LiteralPath "$base\Assets\Source" -File -Recurse | Get-FileHash }
    $project = @('--scene',$scene,'--library',$library,'--scripts',$scripts,'--input',$unlock)
} elseif ($Relay) {
    $root = (Get-Item -LiteralPath "$PSScriptRoot\..\Managed").FullName
    $scene = "$root\Relay\Assets\Game.scene.json"
    $catalog = "$root\Orbit\Orbit.assets.json"
    $relayDir = (Get-Item -LiteralPath "$dir\..\..\Relay\release").FullName
    $scripts = "$relayDir\Relay.dll"
    $replay = "$relayDir\Lap.creplay"
    $files += Get-FileHash -LiteralPath $scene,$catalog,$scripts,$replay,"$dir\CosmicPhysics.dll"
    $project = @('--scene',$scene,'--catalog',$catalog,'--scripts',$scripts,'--replay',$replay)
} else {
    $files += Get-FileHash -LiteralPath "$dir\Orbit.dll","$dir\Assets\Orbit.assets.json","$dir\Assets\Observatory.scene.json"
}
$files | Select-Object Path,Hash | Export-Csv -NoTypeInformation -LiteralPath "$out\binaries.csv"

function Get-OrbitPercentile($Values, [double] $Quantile) {
    $sorted = @($Values | ForEach-Object { [double]::Parse($_,[cultureinfo]::InvariantCulture) } | Sort-Object)
    [Math]::Round($sorted[[math]::Ceiling($Quantile*$sorted.Count)-1],4)
}

$ticks = 4*$Frames
$digest = $null
$driver = $null
$options = $project + @('--size',$Size,'--verify','--diagnostics','--pipeline-cache',"$out\Cache")
if (!$Relay) { $options += @('--frames',$Frames) }
if ($Validation) { $options += '--validation' }
if ($Raster) { $options += '--raster' }
$metrics = 'FrameMs','SceneMs','IntervalMs','GpuMs'
$startup = [System.Collections.Generic.List[object]]::new()
$all = @(foreach ($run in 1..$Repeat) {
    Write-Host "Measuring $game at $Size for $Frames frames, run $run of $Repeat"
    $log = "$out\$game-$run.log"
    $csv = "$out\$game-$run.csv"
    & $app @options --benchmark-csv $csv 2>&1 | Out-File -LiteralPath $log -Encoding utf8
    $code = $LASTEXITCODE
    $text = Get-Content -LiteralPath $log -Raw
    if ($code -or $text -match 'VUID-' -or ($Validation -and $text -notmatch 'Validation errors: 0\b') -or
        $text -notmatch "Headless replay matched all $objects world matrices at tick $ticks\b" -or
        $text -notmatch 'Managed fixed callback bytes=0\b' -or
        $text -notmatch "$prefix frames=$Frames ticks=$ticks retries=0 droppedTicks=0 world=([0-9a-f]{16})") {
        throw "Incomplete replay. Inspect $log"
    }
    if ($digest -and $Matches[1] -ne $digest) { throw "World digest differs. Inspect $log" }
    $digest = $Matches[1]
    # The released star keeps rotating. Only tick 400 matches the MCP
    # checkpoint. The independent replay above checks any final tick.
    if ($Meridian -and $ticks -eq 400 -and $digest -ne '3270c5628df2935d') {
        throw "Meridian did not reach the expected tick 400 pose. See $log"
    }
    if ($Switchyard -and $digest -ne '94125ecafc8b73e9') {
        throw "Switchyard did not reach the expected 12/12 pose. See $log"
    }
    if ($Relay -and $digest -ne 'e1c28f9184922bb9') {
        throw "Relay did not reach the recorded six-pad finish. See $log"
    }
    $record = [ordered]@{ Run = $run }
    foreach ($phase in 'prepareMs','initializationMs','elapsedMs') {
        if ($phase -eq 'prepareMs' -and !$Meridian -and !$Switchyard) { continue }
        if ($text -notmatch "\b$phase=([0-9.eE+-]+)") { throw "Missing $phase in $log" }
        $record[$phase] = [double]::Parse($Matches[1],[cultureinfo]::InvariantCulture)
    }
    $startup.Add([pscustomobject]$record)
    $current = @(Get-Content -LiteralPath $log | Where-Object { $_ -match '^Benchmark driver:' }) -join '|'
    if (!$current -or ($driver -and $driver -ne $current)) { throw "Unexpected driver. Inspect $log" }
    $driver = $current
    $rows = @(Import-Csv -LiteralPath $csv | Select-Object Frame,Phase,SceneMs,FrameMs,IntervalMs,GpuMs)
    if ($rows.Count -ne $Frames -or @($rows | Where-Object Phase -eq 'steady').Count -ne $Frames-8) {
        throw "Unexpected frame sequence. Inspect $csv"
    }
    for ($i = 0; $i -lt $Frames; ++$i) {
        if ([int]$rows[$i].Frame -ne $i+1 -or !$rows[$i].GpuMs -or ($i -and !$rows[$i].IntervalMs)) {
            throw "Missing frame or timing data. Inspect $csv"
        }
    }
    $rows
})
$steady = @($all | Where-Object Phase -eq 'steady')
$summary = foreach ($metric in $metrics) {
    $samples = @($all.$metric | Where-Object { $_ -ne '' })
    [pscustomobject]@{
        Metric = $metric; Steady = $steady.Count
        Median = Get-OrbitPercentile $steady.$metric .5
        P95 = Get-OrbitPercentile $steady.$metric .95
        P99 = Get-OrbitPercentile $steady.$metric .99
        Worst = Get-OrbitPercentile $steady.$metric 1
        Over60Hz = @($steady.$metric | Where-Object { [double]::Parse($_,[cultureinfo]::InvariantCulture) -gt (1000/60) }).Count
        TotalOver60Hz = @($samples | Where-Object { [double]::Parse($_,[cultureinfo]::InvariantCulture) -gt (1000/60) }).Count
        MaxWithStartup = Get-OrbitPercentile $samples 1
    }
}
foreach ($file in $files) {
    if ((Get-FileHash -LiteralPath $file.Path).Hash -ne $file.Hash) {
        throw "Player file changed during measurement $($file.Path)"
    }
}
$summary | Export-Csv -NoTypeInformation -LiteralPath "$out\summary.csv"
$startup | Export-Csv -NoTypeInformation -LiteralPath "$out\startup.csv"
[pscustomobject]@{
    Game=$game; Packed=[bool]$Pack
    Size=$Size; Runs=$Repeat; Frames=$Frames; Ticks=$ticks; Digest=$digest; Driver=$driver
    Validation=[bool]$Validation; Raster=[bool]$Raster
} | ConvertTo-Json | Set-Content -LiteralPath "$out\settings.json" -Encoding utf8
$summary | Format-Table -AutoSize
Write-Host "Verified $ticks ticks per run. Timings in milliseconds in $out"
