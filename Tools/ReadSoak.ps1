# Read one flushed soak run. Commands can also inspect a run in progress
# without -ExpectedFrames. Give a frame count when verifying a finished job.
[CmdletBinding()]
param(
    [Parameter(Mandatory, Position=0)] [string] $Path,
    [ValidateRange(1, 10000000)] [int] $ExpectedFrames,
    [ValidateRange(1, 64)] [int] $Cameras,
    [ValidateRange(0, 10000000)] [int] $SkipIntervals = 0
)
Set-StrictMode -Version Latest
$ErrorActionPreference = 'Stop'
$previous = @{}
$frame = 0
$submissions = 0
$elapsed = 0.0
$interval = 0
$cuts = 0
$totalGpu = 0.0
$gpuFrames = 0
$timingPeak = 0.0
$worstP95 = 0.0
$maxDrain = 0.0
$previousPartial = $false
$counters = 'BytesUploaded','Promotions','Evictions','Cancelled','SurfaceRevision','TargetRevision'
$states = 'ActiveBytes','ReservedBytes','Allocations','Blocks','LocalUsage','ProcessPrivate','WorkingSet','ResidentPairs'
$memory = [ordered]@{}
foreach ($name in $states) {
    $memory[$name] = @{ Low=[long]::MaxValue; High=0L; First=0L; Last=0L }
}

Import-Csv -LiteralPath $Path | ForEach-Object {
    ++$interval
    $row = $_
    # Use invariant casts even when the OS expects a comma decimal separator.
    $count = [int]$row.WindowFrames
    $now = [double]$row.Seconds
    if ($interval -eq 1) { $width = $count }
    if ($count -le 0 -or $count -gt $width -or $previousPartial -or $row.Frame -ne [string]($frame + $count) -or
        $now -le $elapsed -or [long]$row.Submissions -lt ($submissions + $count) -or [int]$row.Cuts -gt $count -or
        [int]$row.Cuts -lt 0 -or [int]$row.ValidationErrors -ne 0 -or [int]$row.Failed -ne 0 -or
        [long]$row.ActiveBytes -le 0 -or [long]$row.ActiveBytes -gt [long]$row.ReservedBytes -or
        [long]$row.Allocations -le 0 -or [long]$row.Blocks -le 0) {
        throw "Invalid frame, error or memory count at interval $interval"
    }
    if ($Cameras -and ([long]$row.Submissions -ne [long]$row.Frame * $Cameras -or [int]$row.ActiveViewports + 1 -ne $Cameras)) {
        throw "Camera count changed at interval $interval"
    }
    foreach ($name in 'FrameP50','FrameP95','FrameMax','DrainMs','Seconds','GpuMsPerFrame') {
        $value = [double]$row.$name
        if (($name -ne 'GpuMsPerFrame' -and -not $row.$name) -or $value -lt 0 -or
            [double]::IsInfinity($value) -or [double]::IsNaN($value)) {
            throw "Invalid $name at interval $interval"
        }
    }
    if ([double]$row.FrameP50 -gt [double]$row.FrameP95 -or [double]$row.FrameP95 -gt [double]$row.FrameMax) {
        throw "Invalid percentiles at interval $interval"
    }
    foreach ($name in $counters) {
        if (-not $row.$name -or [long]$row.$name -lt [long]$previous[$name]) {
            throw "Missing or decreasing $name at interval $interval"
        }
        $previous[$name] = [long]$row.$name
    }
    $previousPartial = $count -lt $width
    $cuts += [int]$row.Cuts
    $frame += $count
    $submissions = [long]$row.Submissions
    $elapsed = $now
    $timingPeak = [Math]::Max($timingPeak, [double]$row.FrameMax)
    $worstP95 = [Math]::Max($worstP95, [double]$row.FrameP95)
    $maxDrain = [Math]::Max($maxDrain, [double]$row.DrainMs)
    if ($row.GpuMsPerFrame) {
        $totalGpu += [double]$row.GpuMsPerFrame * $count
        $gpuFrames += $count
    }
    if ($interval -gt $SkipIntervals) {
        foreach ($name in $states) {
            $quantity = [long]$row.$name
            if (-not $row.$name -or $quantity -lt 0) { throw "Invalid $name at interval $interval" }
            $stats = $memory[$name]
            if ($interval -eq $SkipIntervals + 1) { $stats.First = $quantity }
            $stats.Last = $quantity
            $stats.Low = [Math]::Min([long]$stats.Low, $quantity)
            $stats.High = [Math]::Max([long]$stats.High, $quantity)
        }
    }
}
if ($ExpectedFrames -and $frame -ne $ExpectedFrames) { throw "Found $frame frames, expected $ExpectedFrames" }
if ($interval -le $SkipIntervals) { throw 'No complete rows after the requested warm-up.' }

[pscustomobject]@{
    Frames = $frame; Intervals = $interval; Cuts = $cuts; Submissions = $submissions
    Seconds = [Math]::Round($elapsed, 3)
    MeanGpuMs = if ($gpuFrames -eq $frame) { [Math]::Round($totalGpu / $gpuFrames, 3) }
    WorstIntervalP95Ms = $worstP95; MaxFrameMs = $timingPeak; MaxDrainMs = $maxDrain
    UploadedMiB = [Math]::Round($previous.BytesUploaded / 1MB, 2)
    Promotions = $previous.Promotions; Evictions = $previous.Evictions; Cancelled = $previous.Cancelled
    MemoryFromInterval = $SkipIntervals + 1
} | Format-List
$table = foreach ($name in $states) {
    $stats = $memory[$name]
    $unit = if ($name -in 'Allocations','Blocks','ResidentPairs') { 1 } else { 1MB }
    $label = if ($unit -eq 1) { $name } else { "$name (MiB)" }
    [pscustomobject]@{
        Metric = $label
        First = [Math]::Round($stats.First / $unit, 3)
        Low = [Math]::Round($stats.Low / $unit, 3)
        High = [Math]::Round($stats.High / $unit, 3)
        Last = [Math]::Round($stats.Last / $unit, 3)
        Change = [Math]::Round(($stats.Last - $stats.First) / $unit, 3)
    }
}
$table | Format-Table -AutoSize
