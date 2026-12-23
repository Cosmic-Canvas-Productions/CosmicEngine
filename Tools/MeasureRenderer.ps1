# Serial, capture-free runs of the Sponza tour. The simulation rate is
# independent of wall time. Keep raw counters alongside the compact table.
[CmdletBinding()]
param(
    [string] $Renderer = (& "$PSScriptRoot\Build\Path.ps1" Desktop 'Release\CosmicSandbox.exe'),
    [string] $OutputDirectory = (& "$PSScriptRoot\Build\Path.ps1" Tests ("Measurements-" + (Get-Date -Format 'yyyyMMdd-HHmmss'))),
    [ValidateRange(32, 65536)] [int] $Frames = 300,
    [ValidateRange(1, 50)] [int] $Repeat = 1,
    [ValidateSet('immediate', 'fifo', 'mailbox', 'offscreen')] [string] $Presentation = 'immediate',
    [switch] $PresentTiming,
    [switch] $AdaptiveCuts,
    [switch] $FullBounces,
    [switch] $Inset,
    [ValidateSet('Palace', 'Garden', 'Scaled', 'Play', 'Detail', 'Balanced', 'Raster',
                 'BalancedNative', 'Performance', 'Volume', 'RasterGarden')]
    [string[]] $Profile = @(),
    [ValidateRange(1, 1000)] [int] $SimulationFps = 30
)
Set-StrictMode -Version Latest
$ErrorActionPreference = 'Stop'
if ($PresentTiming -and $Presentation -eq 'offscreen') { throw 'Presentation feedback needs a window.' }
$executable = (Get-Item -LiteralPath $Renderer -ErrorAction Stop).FullName
if (Test-Path -LiteralPath $OutputDirectory) { throw 'Choose a new folder for the timing logs.' }
$destination = (New-Item -ItemType Directory -Path $OutputDirectory).FullName
$identity = Get-FileHash -LiteralPath $executable -Algorithm SHA256
$started = [DateTime]::UtcNow
$animated = '--garden both --fabric both --breeze 3.8 2.3 --sky atmosphere'
$cases = [ordered]@{
    Palace   = '--size 2560x1440 --quality high'
    Garden   = "--size 2560x1440 --quality high $animated"
    Scaled   = "--size 2560x1440 --quality high $animated --render-scale .6666667"
    Play     = '--size 1920x1080 --quality high'
    Detail   = "--size 1920x1080 --quality high $animated"
    Balanced = "--size 1920x1080 --quality balanced $animated --render-scale .75"
    Raster   = '--size 1920x1080 --quality high --rays off'
}
# Keep the customary tour length and profile order for callers without
# -Profile. These extra runs compare Studio paths on the same animation.
if ($Profile.Count) {
    $cases['BalancedNative'] = "--size 2560x1440 --quality balanced $animated"
    $cases['Performance'] = "--size 2560x1440 --quality balanced $animated --render-scale .6666667"
    $cases['Volume'] = "--size 2560x1440 --quality high $animated --gi volume"
    $cases['RasterGarden'] = "--size 2560x1440 --quality high $animated --rays off"
}
$headless = $Presentation -eq 'offscreen'
$mode = if ($headless) { '--offscreen' } else { "--present $($Presentation.ToLowerInvariant())" }
$action = if ($headless) { 'submission' } else { 'present' }
$completion = if ($headless) { 'Rendered offscreen' } else { 'Presented' }
$base = "--benchmark $mode --tour --fps $SimulationFps --meter auto --fog .003 --frames $Frames"
if ($PresentTiming) { $base += ' --present-timing' }
if ($AdaptiveCuts) { $base += ' --cut-sampling adaptive' }
if ($FullBounces) { $base += ' --bounce-sampling full' }
if ($Inset) { $base += ' --inset' }
$rows = @()
for ($round = 1; $round -le $Repeat; ++$round) {
    foreach ($item in $cases.GetEnumerator()) {
        $name = $item.Key
        if ($Profile.Count -and $name -notin $Profile) { continue }
        $stem = if ($round -eq 1) { $name } else { "$name-$round" }
        Write-Host "Running $name for $Frames frames, round $round of $Repeat"
        $arguments = ($base + ' ' + $item.Value) -split ' '
        $file = Join-Path $destination "$stem.log"
        $timeline = Join-Path $destination "$stem.csv"
        & $executable @arguments --benchmark-csv $timeline | Out-File -LiteralPath $file -Encoding utf8
        if ($LASTEXITCODE) { throw "$name failed with exit code $LASTEXITCODE" }
        $log = Get-Content -LiteralPath $file -Raw
        $row = [ordered]@{ Profile = $name; Round = $round; Timeline = "$stem.csv"; Arguments = ($arguments -join ' ') }
        $row['RendererSHA256'] = $identity.Hash
        $row['Visibility'] = if ($log -match 'Tracing: Vulkan ray queries') { 'hardware' }
            elseif ($log -match 'Tracing: software BVH') { 'software' } else { 'raster' }
        $row['Indirect'] = if ($log -match 'Surface cache:') { 'surface' }
            elseif ($log -match 'Indirect: voxel') { 'volume' } else { 'environment' }
        $row['Driver'] = if ($log -match 'Benchmark driver: ([^\r\n]+)') { $Matches[1] } else { '' }
        foreach ($pattern in @(
            @('Device', 'Vulkan: ([^\r\n]+)'),
            @('Resolution', 'display ([0-9]+x[0-9]+)'),
            @('Raster', 'raster ([0-9]+x[0-9]+)'),
            @('AllocatedMiB', 'Renderer allocated=([\d.]+)'),
            @('FirstFrameMs', "First frame prepare through $action=([\d.]+)"),
            @('RunMeanMs', 'Complete run through GPU drain [\d.]+ ms, mean ([\d.]+) ms/frame'),
            @('Over60Hz', 'Steady overruns 60Hz=(\d+)'),
            @('Over30Hz', 'Steady overruns 60Hz=\d+ 30Hz=(\d+)'),
            @('SteadyFrames', "Prepare through $action n=(\d+)")
        )) {
            if ($log -notmatch $pattern[1]) { throw "Missing $($pattern[0]) in $file" }
            $row[$pattern[0]] = $Matches[1]
        }
        if ($headless) {
            if ($log -match 'Presentation:' -or $log -notmatch 'Offscreen target') { throw "Expected an offscreen run in $file" }
            $row['Presentation'] = 'offscreen'
        } else {
            if ($log -notmatch 'Presentation: ([^| \r\n]+)') { throw "Missing presentation mode in $file" }
            $row['Presentation'] = $Matches[1]
        }
        if ($log -notmatch "Startup first $action [^\r\n]+ cumulative ([\d.]+) ms") { throw "Missing startup time in $file" }
        $row['FirstPresentMs'] = if ($headless) { '' } else { $Matches[1] }
        $row['FirstSubmissionMs'] = if ($headless) { $Matches[1] } else { '' }
        if ($log -notmatch "$completion $Frames frames" -or $log -notmatch 'Sponza:') {
            throw "$name did not complete the Sponza tour"
        }
        $row['FirstGpuMs'] = if ($log -match "First frame prepare through $action=[\d.]+ gpu=([\d.]+)") { $Matches[1] } else { '' }
        $row['CameraCuts'] = if ($log -match 'Camera cuts frame n=(\d+)') { $Matches[1] } else { 0 }
        if (([System.Linq.Enumerable]::Count([System.IO.File]::ReadLines($timeline))) -ne $Frames + 1) {
            throw "$name wrote an incomplete frame timeline"
        }
        $interval = if ($headless) { 'Submission interval' } else { 'Present call interval' }
        $stages = [ordered]@{
            Frame = "Prepare through $action"
            GPU = 'Steady GPU'
            Cut = 'Camera cuts GPU'
            CutFrame = 'Camera cuts frame'
            CutPeak = 'Camera cuts three-frame peak'
            Interval = $interval
        }
        if ($PresentTiming) {
            if ($log -notmatch 'Presentation feedback (active|unavailable) requested=(\d+) reports=(\d+) pending=(\d+) refreshDurationNs=(\d+) refreshIntervalNs=(\d+)') {
                throw "Missing presentation feedback in $file"
            }
            $row['Feedback'] = $Matches[1]
            $row['Requests'] = $Matches[2]
            $row['Reports'] = $Matches[3]
            $row['Pending'] = $Matches[4]
            $row['RefreshDurationNs'] = $Matches[5]
            $row['RefreshIntervalNs'] = $Matches[6]
            $clocks = [ordered]@{
                QueueEnd = 'Queue end'
                Dequeued = 'Request dequeued'
                FirstPixelOut = 'First pixel out'
                FirstPixelVisible = 'First pixel visible'
            }
            foreach ($key in $clocks.Keys) {
                $label = $clocks[$key]
                $row[$key + 'Samples'] = if ($log -match "$label timestamps=(\d+) of ") { $Matches[1] } else { '' }
                foreach ($phase in @('interval','cuts')) {
                    $prefix = if ($phase -eq 'interval') { $key } else { $key + 'Cut' }
                    $stages[$prefix] = "$label $phase"
                    $row[$prefix + 'Count'] = if ($log -match "$label $phase n=(\d+) ") { $Matches[1] } else { 0 }
                }
            }
        }
        foreach ($prefix in $stages.Keys) {
            $stage = $stages[$prefix]
            foreach ($metric in @('median','p95','p99','max')) {
                $value = ''
                if ($log -match "$stage [^\r\n]* $metric=([\d.]+)") { $value = $Matches[1] }
                elseif ($prefix -eq 'Frame') { throw "Missing $stage $metric in $file" }
                $suffix = $metric.Substring(0,1).ToUpperInvariant() + $metric.Substring(1)
                $row[$prefix + $suffix + 'Ms'] = $value
            }
        }
        $rows += [pscustomobject]$row
        $rows | Export-Csv -LiteralPath (Join-Path $destination 'Results.csv') -NoTypeInformation -Encoding utf8
    }
}
# Read the cooked content only after the timed runs to avoid warming
# the filesystem cache before the first scene load. Store base names only.
if ((Get-FileHash -LiteralPath $executable -Algorithm SHA256).Hash -ne $identity.Hash) {
    throw 'The renderer was replaced during the timings. Repeat with a stable executable.'
}
$bin = Split-Path -Parent $executable
$content = foreach ($name in 'Sponza.cscene','Sponza.ccards','Sponza.cbvh','Kloppenheim.cibl','Display.clut') {
    foreach ($directory in $bin,(Split-Path -Parent $bin)) {
        $path = Join-Path $directory "Assets/$name"
        if (!(Test-Path -LiteralPath $path -PathType Leaf)) { continue }
        $file = Get-Item -LiteralPath $path
        if ($file.LastWriteTimeUtc -gt $started) { throw "$name changed during the timings" }
        $hash = (Get-FileHash -LiteralPath $file.FullName -Algorithm SHA256).Hash
        [pscustomobject]@{ File = $name; Bytes = $file.Length; SHA256 = $hash }
        break
    }
}
$content | Export-Csv -LiteralPath (Join-Path $destination 'Assets.csv') -NoTypeInformation -Encoding utf8
$rows | Format-Table Profile, Round, Presentation, Raster, Resolution, FrameMedianMs, FrameP95Ms, GPUMedianMs, CutMaxMs, RunMeanMs, Over30Hz, AllocatedMiB
if ($PresentTiming) {
    $rows | Format-Table Profile, Round, Feedback, Requests, Reports, FirstPixelOutSamples, FirstPixelOutCount, FirstPixelOutMedianMs, FirstPixelOutP95Ms
}
# Summarize after collection so reading a large timeline never warms
# the filesystem cache between timed runs. Pool frames across repeats.
& "$PSScriptRoot/SummarizeRenderer.ps1" -Directory $destination |
    Export-Csv -LiteralPath (Join-Path $destination 'Pooled.csv') -NoTypeInformation -Encoding utf8
Write-Host "Results in $destination"
