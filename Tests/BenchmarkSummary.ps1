# CPU fixture for the camera tour report. Run from CTest's writable build directory.
Set-StrictMode -Version Latest
$ErrorActionPreference = 'Stop'
$tool = Join-Path $PSScriptRoot '../Tools/SummarizeRenderer.ps1'
$folder = (New-Item -ItemType Directory -Force -Path 'BenchmarkSummaryFixture').FullName
$manifest = Join-Path $folder 'Results.csv'
$files = @()
foreach ($round in 1,2) {
    $timeline = "Play-$round.csv"
    # Two distinct runs with a missing interval, one legit zero-length interval,
    # one submission with no timing report and a wait two calls after the cut.
    $last = if ($round -eq 1) { 47 } else { 6 }
    $lastGpu = if ($round -eq 1) { 38 } else { 14 }
    $lines = @(
        'Frame,Phase,FrameMs,GpuMs,IntervalMs,TimingRequested,TimingReported,QueueEndNs,DequeuedNs,FirstPixelOutNs,FirstPixelVisibleNs,QueueEndMs,DequeuedMs,FirstPixelOutMs,FirstPixelVisibleMs,cosmic.gather',
        '1,first,401,398,,1,1,1,,1,,,,,,12',
        '2,warmup,125,120,125,1,1,5,,2,,4,,1,,4',
        '3,steady,10,9,10,1,1,10,,2,,5,,0,,3',
        '4,cut,15,12,16,1,1,20,,10,,10,,8,,4',
        '5,steady,14,12,15,1,0,,,,,,,,,2',
        "6,steady,$last,$lastGpu,17,1,1,40,,18,,,,,,1"
    )
    Set-Content -LiteralPath (Join-Path $folder $timeline) -Value $lines -Encoding utf8
    $files += [pscustomobject]@{
        Profile='Play'; Visibility='hardware'; Indirect='surface'; Timeline=$timeline; Round=$round; Arguments='--frames 6'; Feedback='active';
        AllocatedMiB=300+$round; SteadyFrames=3; CameraCuts=1; RendererSHA256='abc'; Driver='v1'
    }
}
$files | Export-Csv -LiteralPath $manifest -NoTypeInformation -Encoding utf8
$result = & $tool $folder -Pass cosmic.gather
if ($result.LongestOver60Hz -ne 1 -or $result.GpuLongestOver60Hz -ne 1 -or
    $result.Runs -ne 2 -or $result.Frames -ne 12 -or $result.Steady -ne 6 -or $result.AllocatedMiB -ne 302 -or
    $result.FrameMedianMs -ne 10 -or $result.FrameP95Ms -ne 47 -or $result.GpuMedianMs -ne 12 -or
    $result.Visibility -ne 'hardware' -or $result.Indirect -ne 'surface' -or
    $result.GpuOver60Hz -ne 1 -or $result.GpuOver30Hz -ne 1 -or
    $result.GpuMeanMs -ne (94/6) -or $result.FrameMeanMs -ne (101/6) -or
    $result.CutGpuCount -ne 2 -or $result.CutGpuMaxMs -ne 12 -or $result.CutGpuMeanMs -ne 12 -or
    $null -ne $result.FirstPixelVisibleMeanMs -or
    $result.CutPeakCount -ne 2 -or $result.CutPeakMedianMs -ne 15 -or $result.CutPeakMaxMs -ne 47 -or
    $result.Over30Hz -ne 1 -or $result.Over60Hz -ne 1 -or $result.'cosmic.gatherMedianMs' -ne 2 -or
    $result.Requests -ne 6 -or $result.Reports -ne 4 -or $result.FirstPixelOutSamples -ne 4 -or
    $result.FirstPixelOutCount -ne 2 -or $result.FirstPixelOutP95Ms -ne 0 -or
    $result.FirstPixelVisibleCount -ne 0 -or $null -ne $result.FirstPixelVisibleP95Ms) {
    throw 'Incorrect pooled renderer statistics'
}

$shots = @(& $tool $folder -ByShot -Pass cosmic.gather)
if ($shots.Count -ne 2 -or $shots[0].Shot -ne 1 -or $shots[0].FirstFrame -ne 1 -or
    $shots[0].Frames -ne 6 -or $shots[0].Steady -ne 2 -or $shots[0].CutPeakCount -ne 0 -or
    $shots[1].Shot -ne 2 -or $shots[1].FirstFrame -ne 4 -or $shots[1].Steady -ne 4 -or
    $shots[1].GpuMeanMs -ne 19 -or $shots[1].CutPeakMaxMs -ne 47 -or
    $shots[1].Reports -ne 2 -or $shots[1].'cosmic.gatherMeanMs' -ne 1.5) {
    throw 'Camera visits did not pool the same shots across both runs'
}

# A streak ends at a camera cut, missing GPU reading, or the end of a run.
$backups = @{}
foreach ($file in $files) {
    $path = Join-Path $folder $file.Timeline
    $original = [System.IO.File]::ReadAllLines($path)
    $backups[$path] = $original.Clone()
    foreach ($i in 3,5,6) {
        $parts = $original[$i].Split(',')
        $parts[2] = '24'
        $parts[3] = if ($i -eq 5) { '' } else { '19' }
        $original[$i] = $parts -join ','
    }
    Set-Content -LiteralPath $path -Value $original -Encoding utf8
}
$consecutive = & $tool $folder
if ($consecutive.LongestOver60Hz -ne 2 -or $consecutive.GpuLongestOver60Hz -ne 1) {
    throw 'Missed-frame streak crossed a cut, missing reading or run'
}
function Test-TimelineRejection([string[]] $Changed, [string] $Message) {
    Set-Content -LiteralPath $path -Value $Changed -Encoding utf8
    try { & $tool $folder -ByShot | Out-Null }
    catch {
        if ($_.Exception.Message -like "$Message*") { return }
        throw
    }
    finally { Set-Content -LiteralPath $path -Value $original -Encoding utf8 }
    throw "Accepted an invalid timeline, expected $Message"
}
$changed = $original.Clone()
$changed[3] = $original[3].Replace(',steady,',',cut,')
$changed[4] = $original[4].Replace(',cut,',',steady,')
Test-TimelineRejection $changed 'Different camera cuts'
$changed = $original.Clone()
$changed[2] = $original[2].Replace(',120,',',18446744074523.773438,')
Test-TimelineRejection $changed 'Invalid GPU time'
foreach ($saved in $backups.GetEnumerator()) {
    Set-Content -LiteralPath $saved.Key -Value $saved.Value -Encoding utf8
}


function Test-ManifestRejection([string] $field, $value, [string] $message) {
    $original = $files[1].$field
    $files[1].$field = $value
    $files | Export-Csv -LiteralPath $manifest -NoTypeInformation -Encoding utf8
    $files[1].$field = $original
    try { & $tool $folder | Out-Null }
    catch {
        if ($_.Exception.Message -like "$message*") { return }
        throw
    }
    throw "Accepted an invalid $field"
}
Test-ManifestRejection Round 1 'Duplicate run'
Test-ManifestRejection RendererSHA256 'other' 'Different RendererSHA256'
Test-ManifestRejection Driver 'v2' 'Different Driver'
Test-ManifestRejection Visibility 'raster' 'Different Visibility'
Test-ManifestRejection Indirect 'volume' 'Different Indirect'
Test-ManifestRejection Arguments '--frames 15' 'Different Arguments'
Test-ManifestRejection SteadyFrames 8 'Incomplete timeline'
$files | Export-Csv -LiteralPath $manifest -NoTypeInformation -Encoding utf8
# A device without timestamps cannot report zero GPU cost or zero misses.
foreach ($file in $files) {
    $path = Join-Path $folder $file.Timeline
    $fixture = [System.IO.File]::ReadAllLines($path)
    for ($i=1; $i -lt $fixture.Count; ++$i) {
        $parts = $fixture[$i].Split(',')
        $parts[3] = ''
        $fixture[$i] = $parts -join ','
    }
    Set-Content -LiteralPath $path -Value $fixture -Encoding utf8
}
$missing = & $tool $folder
if ($null -ne $missing.GpuLongestOver60Hz -or $missing.GpuCount -ne 0 -or $missing.CutGpuCount -ne 0 -or $null -ne $missing.CutGpuMeanMs -or
    $null -ne $missing.GpuOver60Hz -or $null -ne $missing.GpuOver30Hz -or $null -ne $missing.GpuMeanMs -or
    $missing.FrameMeanMs -ne $result.FrameMeanMs) { throw 'Incorrect handling of missing GPU clocks' }
Write-Host 'Pooled frame intervals, cut windows, driver coverage and incompatible runs passed'
