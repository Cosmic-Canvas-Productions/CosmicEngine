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
    $lines = @(
        'Frame,Phase,FrameMs,GpuMs,IntervalMs,TimingRequested,TimingReported,QueueEndNs,DequeuedNs,FirstPixelOutNs,FirstPixelVisibleNs,QueueEndMs,DequeuedMs,FirstPixelOutMs,FirstPixelVisibleMs,cosmic.gather',
        '1,first,401,398,,1,1,1,,1,,,,,,12',
        '2,warmup,125,120,125,1,1,5,,2,,4,,1,,4',
        '3,steady,10,9,10,1,1,10,,2,,5,,0,,3',
        '4,cut,15,12,16,1,1,20,,10,,10,,8,,4',
        '5,steady,14,12,15,1,0,,,,,,,,,2',
        "6,steady,$last,14,17,1,1,40,,18,,,,,,1"
    )
    Set-Content -LiteralPath (Join-Path $folder $timeline) -Value $lines -Encoding utf8
    $files += [pscustomobject]@{
        Profile='Play'; Timeline=$timeline; Round=$round; Arguments='--frames 6'; Feedback='active';
        AllocatedMiB=300+$round; SteadyFrames=3; CameraCuts=1; RendererSHA256='abc'; Driver='v1'
    }
}
$files | Export-Csv -LiteralPath $manifest -NoTypeInformation -Encoding utf8
$result = & $tool $folder -Pass cosmic.gather
if ($result.Runs -ne 2 -or $result.Frames -ne 12 -or $result.Steady -ne 6 -or $result.AllocatedMiB -ne 302 -or
    $result.FrameMedianMs -ne 10 -or $result.FrameP95Ms -ne 47 -or $result.GpuMedianMs -ne 12 -or
    $result.CutPeakCount -ne 2 -or $result.CutPeakMedianMs -ne 15 -or $result.CutPeakMaxMs -ne 47 -or
    $result.Over30Hz -ne 1 -or $result.Over60Hz -ne 1 -or $result.'cosmic.gatherMedianMs' -ne 2 -or
    $result.Requests -ne 6 -or $result.Reports -ne 4 -or $result.FirstPixelOutSamples -ne 4 -or
    $result.FirstPixelOutCount -ne 2 -or $result.FirstPixelOutP95Ms -ne 0 -or
    $result.FirstPixelVisibleCount -ne 0 -or $null -ne $result.FirstPixelVisibleP95Ms) {
    throw 'Incorrect pooled renderer statistics'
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
Test-ManifestRejection Arguments '--frames 15' 'Different Arguments'
Test-ManifestRejection SteadyFrames 8 'Incomplete timeline'
$files | Export-Csv -LiteralPath $manifest -NoTypeInformation -Encoding utf8
Write-Host 'Pooled frame intervals, cut windows, driver coverage and incompatible runs passed'
