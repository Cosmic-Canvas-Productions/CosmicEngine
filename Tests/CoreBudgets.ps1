# Synthetic input for the budget reader. No GPU, managed runtime or wall clock required.
Set-StrictMode -Version Latest
$ErrorActionPreference = 'Stop'
$tool = Join-Path $PSScriptRoot '../Tools/CheckCoreBudgets.ps1'
$root = (New-Item -ItemType Directory -Force -Path 'CoreBudgetFixture').FullName
$folders = @{}
foreach ($name in 'Native','Orbit','Layouts','Topology') {
    $folders[$name] = (New-Item -ItemType Directory -Force -Path (Join-Path $root $name)).FullName
}
$driver = 'Benchmark driver: sample'
@{Size='1920x1080';Frames=30;Runs=3;Ticks=120;Driver=$driver;Raster=$false;Validation=$false} |
    ConvertTo-Json | Set-Content -LiteralPath "$root/Orbit/settings.json" -Encoding utf8
'Sample,Build,Runs','Lightwell,after,3','Sandbox,after,3' |
    Set-Content -LiteralPath "$root/Native/summary.csv" -Encoding utf8
foreach ($run in 1..3) {
    foreach ($game in 'Lightwell','Sandbox','Orbit') {
        $base = "$root/Native/$game-after-$run"
        $cut = if ($game -eq 'Lightwell') {120} else {180}
        $count = 365
        $log = @($driver,'Viewport: 1920 x 1080','Presentation: immediate')
        if ($game -eq 'Sandbox') { $log += 'Indirect sampling: adaptive, cuts uniform' }
        if ($game -eq 'Orbit') {
            $count = 30
            $base = "$root/Orbit/Orbit-$run"
            $log = $log[0..1]
        }
        $log | Set-Content -LiteralPath "$base.log" -Encoding utf8
        $rows = @('Frame,Phase,FrameMs,IntervalMs')
        $rows += foreach ($i in 1..$count) {
            if ($i -eq 1) { '1,first,75,' }
            elseif ($i -le 8) { "$i,warmup,10,10" }
            elseif (!(($i-1)%$cut)) { "$i,cut,25,24" }
            elseif ($run -eq 2 -and $i -eq 80) { "$i,steady,10,22" }
            else { "$i,steady,10,10" }
        }
        $rows | Set-Content -LiteralPath "$base.csv" -Encoding utf8
    }
}
$hash = 'A'*64
$files = 'Path,Hash',"Cosmic.dll,$hash","CosmicNative.dll,$hash","Orbit.dll,$hash"
$files | Set-Content -LiteralPath "$root/Orbit/binaries.csv" -Encoding utf8
foreach ($source in 'Layouts','Topology') {
    $files | Set-Content -LiteralPath "$root/$source/binaries.csv" -Encoding utf8
    $cases = @('Grouped,8192','Shuffled,8192')
    if ($source -eq 'Layouts') {
        $cases += 'OneLateParent,8192','Layers,8192','Reversed,8192','Grouped,4095','Grouped,4096'
    } else { $cases += 'Shared,8192','SharedLate,8192','SinglePivot,1' }
    $trials = @('Run,Build,Layout,Scripts,Transforms,Workers,Ticks,P95,P99,Worst')
    $trials += foreach ($run in 1..3) {
        foreach ($case in $cases) {
            "$run,before,$case,65537,4,240,40,50,60"
            "$run,after,$case,65537,1,240,8,9,10"
            "$run,after,$case,65537,4,240,4,5,6"
        }
    }
    $trials | Set-Content -LiteralPath "$root/$source/trials.csv" -Encoding utf8
}
function Test-BudgetRejection([scriptblock] $Run,[string] $Reason) {
    try { & $Run | Out-Null }
    catch {
        if ($_.Exception.Message -notlike "*$Reason*") { throw }
        return
    }
    throw "Budget check should have rejected $Reason"
}

$results = @(& $tool @folders -Policy P99)
$gap = @($results | Where-Object { $_.Workload -eq 'Lightwell' -and $_.Metric -eq 'Interval' -and $_.Phase -eq 'steady' })
if ($results.Count -ne 28 -or $gap.Count -ne 1 -or $gap[0].Samples -ne 1062 -or $gap[0].RunP99Ms -ne 10 -or
    $gap[0].PeakMs -ne 22 -or $gap[0].RunsOver -ne 1 -or $gap[0].SamplesOver -ne 1 -or $gap[0].WithinPeak -or
    @($results | Where-Object { $_.Metric -eq 'Tick' -and $_.PeakMs -eq 6 }).Count -ne 12) {
    throw 'Wrong frame phases, tail, workload or worker selection'
}
Test-BudgetRejection { & $tool @folders -Policy Steady } 'Lightwell Interval steady'
Test-BudgetRejection { & $tool @folders -Policy All } 'Sponza Frame cut'
Test-BudgetRejection { & $tool @folders -Policy P99 -Workers 1 } 'Tree Shared/8192 Tick'
Test-BudgetRejection { & $tool @folders -Policy P99 -FrameHz 120 } 'Orbit Frame steady'

$counts = 'Sample,Build,Runs,Frames,CutSampling','Lightwell,after,3,366,','Sandbox,after,3,365,uniform'
$counts | Set-Content -LiteralPath "$root/Native/summary.csv" -Encoding utf8
Test-BudgetRejection { & $tool @folders } 'Inconsistent native frame counts'
$counts[2] = 'Sandbox,after,3,366,uniform'
$counts | Set-Content -LiteralPath "$root/Native/summary.csv" -Encoding utf8
Test-BudgetRejection { & $tool @folders } 'Incomplete timeline'
foreach ($file in Get-ChildItem -LiteralPath "$root/Native" -File -Filter '*-after-*.csv') {
    $interval = if ($file.Name -eq 'Lightwell-after-2.csv') { 22 } else { 10 }
    "366,steady,10,$interval" | Add-Content -LiteralPath $file.FullName -Encoding utf8
}
$counts[2] = 'Sandbox,after,3,366,adaptive'
$counts | Set-Content -LiteralPath "$root/Native/summary.csv" -Encoding utf8
Test-BudgetRejection { & $tool @folders } 'Mismatched Sponza sampling mode'
foreach ($run in 1..3) {
    $path = "$root/Native/Sandbox-after-$run.log"
    (Get-Content -LiteralPath $path).Replace('cuts uniform','cuts adaptive') | Set-Content -LiteralPath $path -Encoding utf8
}
$extended = @(& $tool @folders -Policy P99)
if (@($extended | Where-Object CutSampling -eq 'adaptive').Count -ne 6) {
    throw 'Expected six Sponza rows with the measured cut setting'
}
$gap = $extended | Where-Object { $_.Workload -eq 'Lightwell' -and $_.Metric -eq 'Interval' -and $_.Phase -eq 'steady' }
if ($gap.Samples -ne 1065 -or $gap.SamplesOver -ne 2 -or $gap.RunsOver -ne 1) {
    throw 'Lost an interval or counted a single run twice'
}
$single = @(& $tool @folders -Workers 1 | Where-Object Metric -eq 'Tick')
if ($single.Count -ne 12 -or @($single | Where-Object { $null -ne $_.SamplesOver }).Count) {
    throw 'A percentile cannot supply an individual tick miss count'
}

# Two late ticks in a single trial pass p99. Check their original order,
# the exact budget boundary, worker filtering and the fallback for old runs.
$recorded = (New-Item -ItemType Directory -Force -Path "$root/Recorded").FullName
$reader = Join-Path $PSScriptRoot '../Tools/ReadScriptTicks.ps1'
$files | Set-Content -LiteralPath "$recorded/binaries.csv" -Encoding utf8
$rows = foreach ($run in 1..3) {
    $recording = foreach ($layout in 'Grouped','Shuffled','Shared','SharedLate','SinglePivot') {
        foreach ($workers in 1,4) {
            $values = @(1.0)*240
            if ($layout -eq 'Shared' -and $run -eq 2 -and $workers -eq 4) {
                $values[5] = 12.5
                $values[82] = 10.0
            }
            [pscustomobject]@{
                Layout=$layout; Workers=$workers; FirstTick=25; Milliseconds=$values
                Scripts=if ($layout -eq 'SinglePivot') { 1 } else { 8192 }
                Gen0=0; Gen1=0; Gen2=0
            }
        }
    }
    $file = "$recorded/ticks-$run.json"
    $recording | ConvertTo-Json -Depth 4 -Compress | Set-Content -LiteralPath $file -Encoding utf8
    $digest = (Get-FileHash -LiteralPath $file -Algorithm SHA256).Hash
    foreach ($case in $recording) {
        [pscustomobject]@{
            Run=$run; Build='after'; Layout=$case.Layout; Scripts=$case.Scripts; Transforms=65537
            Workers=$case.Workers; Ticks=240; Median=1; P95=1; P99=1; TraceHash=$digest
            Worst=($case.Milliseconds | Measure-Object -Maximum).Maximum
        }
    }
}
$rows | Export-Csv -NoTypeInformation -LiteralPath "$recorded/trials.csv"
$withTraces = $folders.Clone()
$withTraces.Topology = $recorded
$timings = @(& $tool @withTraces -Policy P99 | Where-Object Workload -eq 'Tree Shared/8192')
$late = @(& $reader $recorded -OnlyLate)
$boundary = @(& $reader $recorded -TickHz 100 -OnlyLate)
if ($timings.Count -ne 1 -or $timings[0].SamplesOver -ne 2 -or $timings[0].RunsOver -ne 1 -or
    $late.Count -ne 2 -or $late[0].Tick -ne 30 -or $late[1].Tick -ne 107 -or $late[0].Run -ne 2 -or
    $boundary.Count -ne 1 -or $boundary[0].Milliseconds -ne 12.5) { throw 'Incorrect late tick evidence' }
Test-BudgetRejection { & $tool @withTraces -Policy Steady } 'Tree Shared/8192 Tick'
$rows[0].Worst = 9
$rows | Export-Csv -NoTypeInformation -LiteralPath "$recorded/trials.csv"
Test-BudgetRejection { & $reader $recorded } 'Tick statistics disagree'
'[]' | Set-Content -LiteralPath "$recorded/ticks-1.json" -Encoding utf8
Test-BudgetRejection { & $reader $recorded } 'recording hash'

# Each mutation should be rejected even by the reporting policy.
$files.Replace($hash,('B'*64)) | Set-Content -LiteralPath "$root/Layouts/binaries.csv" -Encoding utf8
Test-BudgetRejection { & $tool @folders } 'Different Cosmic.dll'
$files | Set-Content -LiteralPath "$root/Layouts/binaries.csv" -Encoding utf8
$trials[1..3] | Add-Content -LiteralPath "$root/Topology/trials.csv" -Encoding utf8
Test-BudgetRejection { & $tool @folders } 'Incomplete script measurements'
$trials | Set-Content -LiteralPath "$root/Topology/trials.csv" -Encoding utf8
$timeline = "$root/Orbit/Orbit-3.csv"
$sourceRows = Get-Content -LiteralPath $timeline
$sourceRows.Replace('10,10','NaN,10') | Set-Content -LiteralPath $timeline -Encoding utf8
Test-BudgetRejection { & $tool @folders } 'Invalid timing'
$sourceRows[0..29] | Set-Content -LiteralPath $timeline -Encoding utf8
Test-BudgetRejection { & $tool @folders } 'Incomplete timeline'
Write-Host 'Frame phases, raw ticks, worker selection, policies, artifact hashes and malformed measurements passed'

& (Join-Path $PSScriptRoot 'GpuActivity.ps1')
