# Evaluate saved Release measurements. No application is launched. The default
# policy reports misses. Explicit policies fail after emitting all results.
[CmdletBinding()]
param(
    [Parameter(Mandatory)] [string] $Native,
    [Parameter(Mandatory)] [string] $Orbit,
    [Parameter(Mandatory)] [string] $Layouts,
    [Parameter(Mandatory)] [string] $Topology,
    [ValidateRange(1,1000)] [int] $FrameHz = 60,
    [ValidateRange(1,1000)] [int] $TickHz = 120,
    [ValidateSet(1,4)] [int] $Workers = 4,
    [ValidateSet('Report','P99','Steady','All')] [string] $Policy = 'Report'
)
Set-StrictMode -Version Latest
$ErrorActionPreference = 'Stop'
$frameLimit = 1000.0/$FrameHz
$tickLimit = 1000.0/$TickHz

function Get-CosmicTime([string] $Text) {
    $value = [double]::Parse($Text,[Globalization.NumberStyles]::Float,[cultureinfo]::InvariantCulture)
    if ($value -lt 0 -or [double]::IsInfinity($value) -or [double]::IsNaN($value)) { throw "Invalid timing $Text" }
    $value
}

function New-CosmicResult($Workload,$Metric,$Phase,$Budget,$Measurements) {
    # Never average percentiles. Use the slowest run at each percentile.
    $n = 0
    $misses = 0
    $late = 0
    $countKnown = $true
    $peak = $p99 = $p95 = 0.0
    foreach ($m in $Measurements) {
        if ($m.P95 -gt $m.P99 -or $m.P99 -gt $m.Max) { throw "Inconsistent percentiles for $Workload" }
        $n += $m.Count
        if ($null -ne $m.Late) { $late += $m.Late }
        elseif ($m.Max -gt $Budget) { $countKnown = $false }
        $p95 = [math]::Max($p95,$m.P95)
        $p99 = [math]::Max($p99,$m.P99)
        $peak = [math]::Max($peak,$m.Max)
        if ($m.Max -gt $Budget) { ++$misses }
    }
    if ($Measurements.Count -lt 3 -or !$n) { throw "Need at least three runs of $Workload" }
    [pscustomobject]@{
        Workload=$Workload; Metric=$Metric; Phase=$Phase; Runs=$Measurements.Count; Samples=$n
        CutSampling=if ($Workload -eq 'Sponza') { $sponzaMode }
        LimitMs=[math]::Round($Budget,6); RunP95Ms=$p95; RunP99Ms=$p99; PeakMs=$peak
        # Older trials have no per-tick recording. Never infer the count
        # of individual misses from their percentiles.
        SamplesOver=if ($countKnown) { $late }
        RunsOver=$misses; WithinP99=($p99 -le $Budget); WithinPeak=($misses -eq 0)
    }
}

# Check the issued driver, viewport and presentation mode as well as the
# frame sequence. Missing intervals are allowed only at the first frame.
$settings = Get-Content -LiteralPath (Join-Path $Orbit 'settings.json') -Raw | ConvertFrom-Json
if ($settings.Size -ne '1920x1080' -or $settings.Raster -or $settings.Validation -or
    $settings.Frames -lt 30 -or $settings.Ticks -ne 4*$settings.Frames -or
    $settings.Driver -notmatch '^Benchmark driver: .+') { throw 'Expected an unvalidated 1080p Orbit timing run' }

function Get-CosmicFrames([string] $Name, [string] $Folder, [string] $Pattern, [int] $Runs,
                          [int] $Frames, [int] $CutInterval) {
    $inputs = @(Get-ChildItem -LiteralPath $Folder -File -Filter $Pattern)
    if ($inputs.Count -ne $Runs) { throw "Unexpected number of $Name timelines" }
    $groups = [ordered]@{ 'Frame/steady'=@(); 'Interval/steady'=@(); 'Frame/startup'=@(); 'Interval/startup'=@() }
    if ($CutInterval) {
        $groups['Frame/cut'] = @()
        $groups['Interval/cut'] = @()
    }
    foreach ($file in $inputs) {
        $log = Get-Content -LiteralPath ([IO.Path]::ChangeExtension($file.FullName,'.log'))
        if ($settings.Driver -notin $log -or 'Viewport: 1920 x 1080' -notin $log -or
            ($CutInterval -and !($log -match '^Presentation: immediate\b'))) {
            throw "Mismatched device or output in $file"
        }
        if ($Name -eq 'Sponza' -and "Indirect sampling: adaptive, cuts $sponzaMode" -notin $log) {
            throw "Mismatched Sponza sampling mode in $file"
        }
        $series = @{}
        foreach ($group in $groups.Keys) { $series[$group] = [Collections.Generic.List[double]]::new() }
        $i = 0
        Import-Csv -LiteralPath $file.FullName | ForEach-Object {
            ++$i
            $expected = if ($i -eq 1) { 'first' } elseif ($i -le 8) { 'warmup' }
                        elseif ($CutInterval -and !(($i-1)%$CutInterval)) { 'cut' } else { 'steady' }
            if ($_.Frame -ne [string]$i -or $_.Phase -ne $expected) { throw "Unexpected frame $i in $file" }
            $phase = if ($i -le 8) { 'startup' } else { $expected }
            $series["Frame/$phase"].Add((Get-CosmicTime $_.FrameMs))
            if ($i -gt 1) { $series["Interval/$phase"].Add((Get-CosmicTime $_.IntervalMs)) }
        }
        if ($i -ne $Frames) { throw "Incomplete timeline $file" }
        foreach ($phase in $series.Keys) {
            $values = $series[$phase]
            $values.Sort()
            $n = $values.Count
            if (!$n) { throw "Missing $phase data in $file" }
            $late = 0
            for ($j = $n-1; $j -ge 0 -and $values[$j] -gt $frameLimit; --$j) { ++$late }
            $groups[$phase] += [pscustomobject]@{
                Count=$n; Late=$late; P95=$values[[int][math]::Ceiling(.95*$n)-1]
                P99=$values[[int][math]::Ceiling(.99*$n)-1]; Max=$values[$n-1]
            }
        }
    }
    foreach ($phase in $groups.Keys) {
        $metric,$label = $phase -split '/'
        New-CosmicResult $Name $metric $label $frameLimit $groups[$phase]
    }
}

# The two script reports and player must describe the same engine bridge
# and game assemblies. MeasureScripts writes the current build last.
$assemblies = 'Cosmic.dll','CosmicNative.dll','Orbit.dll'
$player = @(Import-Csv -LiteralPath (Join-Path $Orbit 'binaries.csv'))
function Get-CosmicTicks($Study,$Folder,$Cases) {
    $binaries = @(Import-Csv -LiteralPath (Join-Path $Folder 'binaries.csv'))
    foreach ($assembly in $assemblies) {
        $rendered = @($player | Where-Object { (Split-Path -Leaf $_.Path) -eq $assembly })
        $measured = @($binaries | Where-Object { (Split-Path -Leaf $_.Path) -eq $assembly })
        if ($rendered.Count -ne 1 -or $measured.Count -notin 1,2 -or $rendered[0].Hash -notmatch '^[0-9A-F]{64}$' -or
            $rendered[0].Hash -ne $measured[-1].Hash) { throw "Different $assembly in $Orbit and $Folder" }
    }
    $trials = @(Import-Csv -LiteralPath (Join-Path $Folder 'trials.csv') | Where-Object {
        $_.Build -eq 'after' -and $_.Workers -eq [string]$Workers
    })
    $runs = @($trials.Run | Sort-Object -Unique).Count
    if ($trials.Count -ne $runs*$Cases.Count) { throw "Incomplete script measurements in $Folder" }
    $counts = @{}
    if ($trials[0].PSObject.Properties['TraceHash'] -or (Test-Path -LiteralPath (Join-Path $Folder 'ticks-1.json'))) {
        $records = & (Join-Path $PSScriptRoot 'ReadScriptTicks.ps1') -Directory $Folder -TickHz $TickHz
        foreach ($record in $records) {
            if ($record.Workers -eq $Workers) {
                $counts["$($record.Layout)/$($record.Scripts)/$($record.Run)"] = $record.SamplesOver
            }
        }
    }
    foreach ($case in $Cases) {
        $matchesForCase = @($trials | Where-Object { "$($_.Layout)/$($_.Scripts)" -eq $case } | Sort-Object { [int]$_.Run })
        if ($matchesForCase.Count -ne $runs) { throw "Missing or duplicate script case $case" }
        $i = 0
        $samples = @(foreach ($trial in $matchesForCase) {
            ++$i
            if ($trial.Run -ne [string]$i -or $trial.Transforms -ne '65537' -or $trial.Ticks -ne '240') {
                throw "Unexpected script trial in $Folder"
            }
            [pscustomobject]@{
                Count=240; Late=$counts["$case/$i"]
                P95=Get-CosmicTime $trial.P95; P99=Get-CosmicTime $trial.P99; Max=Get-CosmicTime $trial.Worst
            }
        })
        New-CosmicResult "$Study $case" 'Tick' 'steady' $tickLimit $samples
    }
}

$games = @(Import-Csv -LiteralPath (Join-Path $Native 'summary.csv') | Where-Object Build -eq 'after')
$lightwell = @($games | Where-Object Sample -eq 'Lightwell')
$sponza = @($games | Where-Object Sample -eq 'Sandbox')
if ($lightwell.Count -ne 1 -or $sponza.Count -ne 1 -or $lightwell[0].Runs -ne $sponza[0].Runs) {
    throw 'Expected paired native game measurements'
}
# Legacy comparison reports always used 365 frames. A new report must
# agree on the requested count for both games and every actual timeline.
$nativeFrames = 365
if ($null -ne $lightwell[0].PSObject.Properties['Frames']) {
    $declared = $lightwell[0].Frames
    if ($declared -notmatch '^[1-9][0-9]{2,4}$' -or $declared -ne $sponza[0].Frames -or
        [int]$declared -lt 365 -or [int]$declared -gt 16384) { throw 'Inconsistent native frame counts' }
    $nativeFrames = [int]$declared
}
$sponzaMode = 'uniform'
if ($null -ne $sponza[0].PSObject.Properties['CutSampling']) {
    $sponzaMode = $sponza[0].CutSampling
    if ($sponzaMode -notin 'uniform','adaptive') { throw 'Unknown Sponza sampling mode' }
}
$results = @(
    Get-CosmicFrames Lightwell $Native 'Lightwell-after-*.csv' $lightwell[0].Runs $nativeFrames 120
    Get-CosmicFrames Sponza $Native 'Sandbox-after-*.csv' $sponza[0].Runs $nativeFrames 180
    Get-CosmicFrames Orbit $Orbit 'Orbit-*.csv' $settings.Runs $settings.Frames 0
    Get-CosmicTicks Layout $Layouts @('Grouped/8192','OneLateParent/8192','Layers/8192','Reversed/8192','Shuffled/8192','Grouped/4096','Grouped/4095')
    Get-CosmicTicks Tree $Topology @('Grouped/8192','Shared/8192','SharedLate/8192','SinglePivot/1','Shuffled/8192')
)
$results
$failed = @($results | Where-Object {
    if ($Policy -eq 'All') { !$_.WithinPeak }
    elseif ($_.Phase -eq 'steady') {
        if ($Policy -eq 'P99') { !$_.WithinP99 }
        elseif ($Policy -eq 'Steady') { !$_.WithinPeak }
    }
})
if ($failed.Count) {
    $names = ($failed | ForEach-Object { "$($_.Workload) $($_.Metric) $($_.Phase)" }) -join ', '
    throw "Budget exceeded ($Policy) by $names"
}
