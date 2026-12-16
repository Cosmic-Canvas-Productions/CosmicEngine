# Windows Release, same machine and driver. Run when other GPU work is idle.
[CmdletBinding()]
param(
    [Parameter(Mandatory)] [string] $ReferenceDirectory,
    [string] $Build = (& "$PSScriptRoot\Build\Path.ps1" Desktop),
    [string] $OutputDirectory = (& "$PSScriptRoot\Build\Path.ps1" Tests ("core-compare-" + (Get-Date -Format 'yyyyMMdd-HHmmss'))),
    [ValidateRange(1,20)] [int] $Repeat = 3,
    [ValidateRange(365,16384)] [int] $Frames = 365,
    [ValidateSet('uniform','adaptive')] [string] $CutSampling = 'uniform'
)
$ErrorActionPreference = 'Stop'
Set-StrictMode -Version Latest
$CutSampling = $CutSampling.ToLowerInvariant()
$root = (New-Item -ItemType Directory -Path $OutputDirectory).FullName
$before = (Get-Item -LiteralPath $ReferenceDirectory).FullName
$after = (Get-Item -LiteralPath $Build).FullName
$games = [ordered]@{
    Lightwell = @("$before\CosmicLightwell.exe", "$after\GalleryDemo\Release\CosmicLightwell.exe")
    Sandbox = @("$before\CosmicSandbox.exe", "$after\Release\CosmicSandbox.exe")
}

function Get-CorePercentile($series, [double] $p) {
    $values = @($series | ForEach-Object {
        $number = [double]::Parse($_,[cultureinfo]::InvariantCulture)
        if ($number -lt 0 -or [double]::IsInfinity($number) -or [double]::IsNaN($number)) { throw 'Invalid timing.' }
        $number
    } | Sort-Object)
    if (!$values.Count) { throw 'Empty timing sample.' }
    [math]::Round($values[[math]::Ceiling($p*$values.Count)-1],4)
}

function Invoke-CoreGame([string] $Program, [string[]] $Options, [string] $Log, [string] $Sample) {
    if ($Sample -eq 'Sandbox') { $Options += @('--cut-sampling',$CutSampling) }
    & $Program @Options 2>&1 | Out-File -LiteralPath $Log -Encoding utf8
    if ($LASTEXITCODE -or (Select-String -LiteralPath $Log -Pattern 'VUID-|^Validation errors: [1-9]' -Quiet)) {
        throw "Game failed. Inspect $Log"
    }
    if ($Sample -eq 'Sandbox' -and !(Select-String -LiteralPath $Log -Pattern "^Indirect sampling: adaptive, cuts $CutSampling$" -Quiet)) {
        throw "Unexpected Sponza sampling mode in $Log"
    }
}

$executables = foreach ($game in $games.Values) { Get-FileHash -LiteralPath $game -Algorithm SHA256 }
$executables | Select-Object Path,Hash | Export-Csv -NoTypeInformation -LiteralPath "$root\executables.csv"

# Resolve data as the samples do. Reject an edited board or a stale cooked
# scene before attributing a timing change to the executable.
function Get-CoreAssets([string] $Sample, [string] $Program) {
    $folder = Split-Path -Parent $Program
    $display = "$folder\Assets\Display.clut"
    if (!(Test-Path -LiteralPath $display -PathType Leaf)) { $display = "$folder\..\Assets\Display.clut" }
    Get-FileHash -LiteralPath $display
    if ($Sample -eq 'Lightwell') {
        Get-FileHash -LiteralPath "$folder\Assets\Gallery.level"
    } else {
        $scene = "$folder\Assets"
        if (!(Test-Path -LiteralPath "$scene\Sponza.cscene" -PathType Leaf)) { $scene = "$folder\..\Assets" }
        foreach ($file in 'Sponza.cscene','Sponza.ctail','Sponza.ccards','Sponza.cbvh','Kloppenheim.cibl') {
            Get-FileHash -LiteralPath "$scene\$file"
        }
        if (Test-Path -LiteralPath "$scene\Sponza.cbc7" -PathType Leaf) { Get-FileHash -LiteralPath "$scene\Sponza.cbc7" }
    }
}
$assets = foreach ($name in $games.Keys) {
    $reference = @(Get-CoreAssets $name $games[$name][0])
    $current = @(Get-CoreAssets $name $games[$name][1])
    if ($reference.Count -ne $current.Count) { throw "Different asset sets for $name" }
    for ($i = 0; $i -lt $reference.Count; ++$i) {
        if ($reference[$i].Hash -ne $current[$i].Hash) { throw "Different asset content at $($current[$i].Path)" }
        [pscustomobject]@{ Sample=$name; Reference=$reference[$i].Path; Current=$current[$i].Path; SHA256=$current[$i].Hash }
    }
}
$assets | Export-Csv -NoTypeInformation -LiteralPath "$root\assets.csv"
$windows = [System.Collections.Generic.List[object]]::new()
$summary = foreach ($name in $games.Keys) {
    $paths = $games[$name]
    $options = @('--size','1920x1080','--present','immediate','--frames',"$Frames",'--pipeline-cache',"$root\$name-cache")
    if ($name -eq 'Sandbox') { $options += @('--tour','--fps','30','--quality','high','--meter','auto','--fog','.003') }
    $driver = $null
    $timeline = $null
    $i = 0
    for ($round = 0; $round -lt $Repeat; ++$round) {
        foreach ($index in @(($round % 2), (1-($round % 2)))) {
            $phase = @('before','after')[$index]
            ++$i
            $base = "$root\$name-$phase-$i"
            Write-Host "Measuring $name $phase, run $i"
            $started = [DateTimeOffset]::UtcNow
            Invoke-CoreGame $paths[$index] ($options + @('--benchmark-csv',"$base.csv")) "$base.log" $name
            $finished = [DateTimeOffset]::UtcNow
            $windows.Add([pscustomobject]@{
                Sample = $name; Build = $phase; Run = $i; Frames = $Frames
                File = "$name-$phase-$i.csv"
                StartUtc = $started.ToString('o'); EndUtc = $finished.ToString('o')
            })
            $current = @(Get-Content -LiteralPath "$base.log" | Where-Object { $_ -match '^Benchmark driver:|^Presentation:' }) -join '|'
            if ($current -notmatch 'Benchmark driver:' -or $current -notmatch 'Presentation: immediate' -or ($driver -and $current -ne $driver)) {
                throw "Unexpected driver or presentation mode in $base.log"
            }
            $driver = $current
            $phases = @(Import-Csv -LiteralPath "$base.csv" | ForEach-Object Phase)
            $sequence = $phases -join ','
            if ($phases.Count -ne $Frames -or ($timeline -and $sequence -ne $timeline)) { throw "Different frame sequence in $base.csv" }
            $timeline = $sequence
        }
    }

    foreach ($phase in 'before','after') {
        $runs = @(Get-ChildItem -LiteralPath $root -Filter "$name-$phase-*.csv")
        # Keep the full timings on disk. A sustained run can contain
        # hundreds of thousands of rows with many GPU pass columns.
        $data = @($runs | ForEach-Object {
            Import-Csv -LiteralPath $_.FullName | Select-Object Phase,FrameMs,SceneMs,IntervalMs,GpuMs
        })
        $steady = @($data | Where-Object Phase -eq 'steady')
        $cuts = @($data | Where-Object Phase -eq 'cut')
        $startup = @($data | Where-Object Phase -in 'first','warmup')
        if ($runs.Count -ne $Repeat -or ($steady.Count+$cuts.Count+$startup.Count) -ne $Frames*$Repeat) {
            throw "Incomplete frame classification for $name $phase"
        }
        [pscustomobject]@{
            Sample = $name; Build = $phase; Runs = $runs.Count; Frames = $Frames; Steady = $steady.Count
            CutSampling = if ($name -eq 'Sandbox') { $CutSampling }
            FrameMedian = Get-CorePercentile $steady.FrameMs .50
            Frame95 = Get-CorePercentile $steady.FrameMs .95
            Frame99 = Get-CorePercentile $steady.FrameMs .99
            FrameMax = Get-CorePercentile $steady.FrameMs 1
            MaxWithStartup = Get-CorePercentile $data.FrameMs 1
            SteadyOver60Hz = @($steady | Where-Object { [double]$_.FrameMs -gt 1000/60 }).Count
            Scene95 = Get-CorePercentile $steady.SceneMs .95
            Scene99 = Get-CorePercentile $steady.SceneMs .99
            Interval95 = Get-CorePercentile $steady.IntervalMs .95
            IntervalOver60Hz = @($steady | Where-Object { [double]$_.IntervalMs -gt 1000/60 }).Count
            GPU95 = Get-CorePercentile $steady.GpuMs .95
            GPUOver60Hz = @($steady | Where-Object { [double]$_.GpuMs -gt 1000/60 }).Count
            Startup = $startup.Count; StartupMax = Get-CorePercentile $startup.FrameMs 1
            StartupOver60Hz = @($startup | Where-Object { [double]$_.FrameMs -gt 1000/60 }).Count
            Cuts = $cuts.Count; CutMax = Get-CorePercentile $cuts.FrameMs 1
            CutsOver60Hz = @($cuts | Where-Object { [double]$_.FrameMs -gt 1000/60 }).Count
        }
    }
}
$windows | Export-Csv -NoTypeInformation -LiteralPath "$root\runs.csv"
$summary | Export-Csv -NoTypeInformation -LiteralPath "$root\summary.csv"
$summary | Format-Table

$captures = [ordered]@{
    board = @('Lightwell','--benchmark','--frames','126')
    tour = @('Sandbox','--offscreen','--tour','--fps','30','--first-frame','87','--frames','12')
    cut = @('Sandbox','--offscreen','--tour','--fps','30','--first-frame','174','--frames','13')
}
$hashes = foreach ($scene in $captures.Keys) {
    $arguments = $captures[$scene]
    $name = $arguments[0]
    $options = @('--size','480x270','--inset','--validation','--pipeline-cache',"$root\$name-cache") + $arguments[1..($arguments.Count-1)]
    foreach ($index in 0,1) {
        $phase = @('before','after')[$index]
        $base = "$root\$scene-$phase"
        Invoke-CoreGame $games[$name][$index] ($options + @('--capture',"$base.png")) "$base.log" $name
        if (!(Select-String -LiteralPath "$base.log" -Pattern '^Validation errors: 0$' -Quiet)) { throw "Missing validation result in $base.log" }
    }
    $hash = (Get-FileHash -LiteralPath "$root\$scene-before.png").Hash
    if ($hash -ne (Get-FileHash -LiteralPath "$root\$scene-after.png").Hash) { throw "Different $scene capture" }
    [pscustomobject]@{ Scene = $scene; SHA256 = $hash }
}
foreach ($file in $executables) {
    if ((Get-FileHash -LiteralPath $file.Path).Hash -ne $file.Hash) {
        throw "Executable changed during measurement $($file.Path)"
    }
}
foreach ($asset in $assets) {
    foreach ($path in $asset.Reference,$asset.Current) {
        if ((Get-FileHash -LiteralPath $path).Hash -ne $asset.SHA256) {
            throw "Asset changed during measurement $path"
        }
    }
}
$hashes | Export-Csv -NoTypeInformation -LiteralPath "$root\captures.csv"
$hashes | Format-Table
Write-Host "Comparison complete in $root"
