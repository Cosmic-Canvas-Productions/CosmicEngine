# Pool individual measurements, never percentiles. Use the actual presentation
# mode and the intervals joined by the renderer before any rows are filtered.
# Example: ./Tools/SummarizeRenderer.ps1 build/Immediate,build/Fifo -Profile Play,Detail |
#     Format-Table Profile,Presentation,Steady,FrameP95Ms,GpuP95Ms,CutPeakMaxMs,FirstPixelOutCount,FirstPixelOutP95Ms
[CmdletBinding()]
param(
    [Parameter(Mandatory, Position=0)] [string[]] $Directory,
    [string[]] $Profile = @(),
    [string[]] $Pass = @(),
    [switch] $ByShot
)
Set-StrictMode -Version Latest
$ErrorActionPreference = 'Stop'

function Add-Distribution($OutputRow, [string] $Label, [System.Collections.Generic.List[double]] $Times) {
    $Times.Sort()
    $OutputRow[$Label + 'Count'] = $Times.Count
    $OutputRow[$Label + 'MeanMs'] = if ($Times.Count) { [System.Linq.Enumerable]::Average($Times) }
    foreach ($percent in 50,95,99,100) {
        $name = switch ($percent) { 50 { 'Median' } 100 { 'Max' } default { "P$percent" } }
        $value = if ($Times.Count) { $Times[[int][math]::Ceiling($Times.Count*$percent/100.0)-1] }
        $OutputRow[$Label + $name + 'Ms'] = $value
    }
}

# One bucket pools either a whole profile or one visit between camera cuts.
# Keep the distributions separate so a long slow shot cannot be hidden
# by the quicker parts of a tour.
function New-FrameBucket($Header, $Columns, $Start, $Number) {
    $row = [ordered]@{}
    foreach ($key in $Header.Keys) { $row[$key] = $Header[$key] }
    if ($Number) {
        $row.Shot = $Number
        $row.FirstFrame = $Start
    }
    $row.Frames = $row.Steady = $row.Over60Hz = $row.Over30Hz = 0
    $row.GpuOver60Hz = $row.GpuOver30Hz = 0
    $row.LongestOver60Hz = $row.GpuLongestOver60Hz = 0
    $samples = @{}
    foreach ($key in $Columns.Keys) { $samples[$key] = [System.Collections.Generic.List[double]]::new() }
    @{
        Row = $row
        Samples = $samples
        Peaks = [System.Collections.Generic.List[double]]::new()
        CutGpu = [System.Collections.Generic.List[double]]::new()
    }
}

# The recorder stores durations as unsigned nanoseconds. Reject corrupt
# totals in older captures, including wraps on overlapping GPU intervals.
$maxMilliseconds = [double][uint64]::MaxValue / 1e6
$identity = 'Arguments','Device','Driver','Presentation','Raster','Resolution','RendererSHA256','Visibility','Indirect'
foreach ($folder in $Directory) {
    $manifest = Import-Csv -LiteralPath (Join-Path $folder 'Results.csv')
    if (!$manifest) { throw "No recorded measurements in $folder" }
    foreach ($group in ($manifest | Group-Object -Property Profile)) {
        if ($Profile.Count -and $group.Name -notin $Profile) { continue }
        $first = $group.Group[0]
        $header = [ordered]@{ Directory = $folder; Profile = $first.Profile; Runs = $group.Count }
        foreach ($key in $identity) {
            if ($first.PSObject.Properties[$key]) { $header[$key] = $first.$key }
        }
        $header.AllocatedMiB = 0.0
        foreach ($run in $group.Group) {
            $header.AllocatedMiB = [math]::Max($header.AllocatedMiB,[double]$run.AllocatedMiB)
        }
        $columns = [ordered]@{ Frame = 'FrameMs'; Gpu = 'GpuMs'; Interval = 'IntervalMs' }
        $feedback = $null -ne $first.PSObject.Properties['Feedback']
        if ($feedback) {
            foreach ($stage in 'QueueEnd','Dequeued','FirstPixelOut','FirstPixelVisible') {
                $columns[$stage] = $stage + 'Ms'
                $header[$stage + 'Samples'] = 0
            }
        }
        foreach ($field in $Pass) { $columns.Add($field,$field) }
        if ($feedback) { $header.Requests = $header.Reports = 0 }
        $buckets = [System.Collections.Generic.List[object]]::new()
        $seen = @{}
        $runIndex = 0
        foreach ($run in $group.Group) {
            foreach ($key in $identity) {
                if ($header.Contains($key) -and $run.$key -cne $first.$key) { throw "Different $key in $($run.Timeline)" }
            }
            if ($seen.ContainsKey($run.Round) -or $seen.ContainsKey($run.Timeline)) { throw "Duplicate run in $folder" }
            $seen[$run.Round] = $seen[$run.Timeline] = $true
            if ($run.Timeline -notmatch '^[A-Za-z0-9_-]+\.csv$') { throw 'Expected a benchmark file name' }
            $file = (Get-Item -LiteralPath (Join-Path $folder $run.Timeline)).FullName
            $steady = $cuts = $index = $tail = $frameRun = $gpuRun = 0
            # Stream numeric timelines. The writer emits unquoted field names
            # and scalar values. No row or pending camera cut crosses a file.
            $fields = @{}
            $reader = [System.IO.File]::OpenText($file)
            try {
                while ($null -ne ($line = $reader.ReadLine())) {
                    $cells = $line.Split(',')
                    if (!$fields.Count) {
                        for ($i=0; $i -lt $cells.Length; ++$i) { $fields.Add($cells[$i],$i) }
                        $required = @('Frame','Phase') + @($columns.Values)
                        if ($feedback) { $required += 'TimingRequested','TimingReported','QueueEndNs','DequeuedNs','FirstPixelOutNs','FirstPixelVisibleNs' }
                        foreach ($key in $required) {
                            if (!$fields.ContainsKey($key)) { throw "Missing $key in $file" }
                        }
                        continue
                    }
                    ++$index
                    if ($cells.Length -ne $fields.Count -or [int]$cells[$fields.Frame] -ne $index) { throw "Invalid row $index in $file" }
                    $phase = $cells[$fields.Phase]
                    if ($phase -notin 'first','warmup','cut','steady') { throw "Unexpected phase $phase in $file" }
                    if ($phase -eq 'cut') {
                        if ($index -eq 1) { throw "Unexpected cut on the first frame in $file" }
                        ++$cuts
                    }
                    if ($index -eq 1 -or ($ByShot -and $phase -eq 'cut')) {
                        $slot = if ($ByShot) { $cuts } else { 0 }
                        if ($slot -eq $buckets.Count) {
                            if ($runIndex) { throw "Different camera cuts in $file" }
                            $number = if ($ByShot) { $slot+1 } else { 0 }
                            $buckets.Add((New-FrameBucket $header $columns $index $number))
                        }
                        $bucket = $buckets[$slot]
                        $out = $bucket.Row
                        if ($ByShot -and $out.FirstFrame -ne $index) { throw "Different camera cuts in $file" }
                        $samples = $bucket.Samples
                        $peaks = $bucket.Peaks
                        $cutGpu = $bucket.CutGpu
                    }
                    ++$out.Frames
                    $clock = $cells[$fields.GpuMs]
                    if ($clock -and !([double]$clock -ge 0 -and [double]$clock -le $maxMilliseconds)) {
                        throw "Invalid GPU time on row $index in $file"
                    }
                    $time = $cells[$fields.FrameMs]
                    if (!$time -or !([double]$time -ge 0 -and [double]$time -le [double]::MaxValue)) { throw "Invalid frame time in $file" }
                    $ms = [double]$time
                    if ($phase -eq 'cut') {
                        $peaks.Add($ms)
                        if ($clock) { $cutGpu.Add([double]$clock) }
                        $tail = 2
                    } elseif ($tail) {
                        $peaks[$peaks.Count-1] = [math]::Max($peaks[$peaks.Count-1],$ms)
                        --$tail
                    }
                    if ($phase -ne 'steady') {
                        $frameRun = $gpuRun = 0
                        continue
                    }
                    ++$steady
                    ++$out.Steady
                    if ($ms -gt 1000/60) {
                        ++$out.Over60Hz
                        $out.LongestOver60Hz = [math]::Max($out.LongestOver60Hz,++$frameRun)
                    } else { $frameRun = 0 }
                    if (!$clock) { $gpuRun = 0 }
                    if ($ms -gt 1000/30) { ++$out.Over30Hz }
                    if ($feedback) {
                        $out.Requests += [int]$cells[$fields.TimingRequested]
                        $out.Reports += [int]$cells[$fields.TimingReported]
                        foreach ($stage in 'QueueEnd','Dequeued','FirstPixelOut','FirstPixelVisible') {
                            if ($cells[$fields[$stage+'Ns']] -as [uint64]) { ++$out[$stage+'Samples'] }
                        }
                    }
                    foreach ($key in $columns.Keys) {
                        $value = $cells[$fields[$columns[$key]]]
                        if (!$value) { continue }
                        $number = [double]$value
                        if (!($number -ge 0 -and $number -le [double]::MaxValue)) { throw "Invalid $key in $file" }
                        $samples[$key].Add($number)
                        if ($key -eq 'Gpu') {
                            if ($number -gt 1000/60) {
                                ++$out.GpuOver60Hz
                                $out.GpuLongestOver60Hz = [math]::Max($out.GpuLongestOver60Hz,++$gpuRun)
                            } else { $gpuRun = 0 }
                            if ($number -gt 1000/30) { ++$out.GpuOver30Hz }
                        }
                    }
                }
            } finally { $reader.Dispose() }
            if ($steady -ne [int]$run.SteadyFrames -or $cuts -ne [int]$run.CameraCuts -or
                ($run.Arguments -match '--frames (\d+)' -and $index -ne [int]$Matches[1])) { throw "Incomplete timeline $file" }
            if (!$index) { throw "Empty timeline $file" }
            if ($ByShot -and ($cuts+1) -ne $buckets.Count) { throw "Different camera cuts in $file" }
            ++$runIndex
        }
        foreach ($bucket in $buckets) {
            $out = $bucket.Row
            foreach ($key in $columns.Keys) { Add-Distribution $out $key $bucket.Samples[$key] }
            if (!$bucket.Samples.Gpu.Count) { $out.GpuOver60Hz = $out.GpuOver30Hz = $out.GpuLongestOver60Hz = $null }
            Add-Distribution $out 'CutGpu' $bucket.CutGpu
            Add-Distribution $out 'CutPeak' $bucket.Peaks
            [pscustomobject]$out
        }
    }
}
