# Pool individual measurements, never percentiles. Use the actual presentation
# mode and the intervals joined by the renderer before any rows are filtered.
# Example: ./Tools/SummarizeRenderer.ps1 build/Immediate,build/Fifo -Profile Play,Detail |
#     Format-Table Profile,Presentation,Steady,FrameP95Ms,GpuP95Ms,CutPeakMaxMs,FirstPixelOutCount,FirstPixelOutP95Ms
[CmdletBinding()]
param(
    [Parameter(Mandatory, Position=0)] [string[]] $Directory,
    [string[]] $Profile = @(),
    [string[]] $Pass = @()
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

$identity = 'Arguments','Device','Driver','Presentation','Raster','Resolution','RendererSHA256','Visibility','Indirect'
foreach ($folder in $Directory) {
    $manifest = Import-Csv -LiteralPath (Join-Path $folder 'Results.csv')
    if (!$manifest) { throw "No recorded measurements in $folder" }
    foreach ($group in ($manifest | Group-Object -Property Profile)) {
        if ($Profile.Count -and $group.Name -notin $Profile) { continue }
        $first = $group.Group[0]
        $out = [ordered]@{ Directory = $folder; Profile = $first.Profile; Runs = $group.Count }
        foreach ($key in $identity) {
            if ($first.PSObject.Properties[$key]) { $out[$key] = $first.$key }
        }
        $out.AllocatedMiB = 0.0
        $columns = [ordered]@{ Frame = 'FrameMs'; Gpu = 'GpuMs'; Interval = 'IntervalMs' }
        $feedback = $null -ne $first.PSObject.Properties['Feedback']
        if ($feedback) {
            foreach ($stage in 'QueueEnd','Dequeued','FirstPixelOut','FirstPixelVisible') {
                $columns[$stage] = $stage + 'Ms'
                $out[$stage + 'Samples'] = 0
            }
        }
        foreach ($field in $Pass) { $columns.Add($field,$field) }
        $samples = @{}
        foreach ($key in $columns.Keys) { $samples[$key] = [System.Collections.Generic.List[double]]::new() }
        $peaks = [System.Collections.Generic.List[double]]::new()
        $cutGpu = [System.Collections.Generic.List[double]]::new()
        $out.GpuOver60Hz = $out.GpuOver30Hz = 0
        $seen = @{}
        $out.Frames = $out.Steady = $out.Over60Hz = $out.Over30Hz = 0
        if ($feedback) { $out.Requests = $out.Reports = 0 }

        foreach ($run in $group.Group) {
            foreach ($key in $identity) {
                if ($out.Contains($key) -and $run.$key -cne $first.$key) { throw "Different $key in $($run.Timeline)" }
            }
            if ($seen.ContainsKey($run.Round) -or $seen.ContainsKey($run.Timeline)) { throw "Duplicate run in $folder" }
            $seen[$run.Round] = $seen[$run.Timeline] = $true
            if ($run.Timeline -notmatch '^[A-Za-z0-9_-]+\.csv$') { throw 'Expected a benchmark file name' }
            $file = (Get-Item -LiteralPath (Join-Path $folder $run.Timeline)).FullName
            $out.AllocatedMiB = [math]::Max($out.AllocatedMiB,[double]$run.AllocatedMiB)
            $steady = $cuts = $index = $tail = 0
            # Stream numeric timelines. The writer emits unquoted field names
            # and scalar values. No row or pending camera cut crosses a file.
            $fields = @{}
            foreach ($line in [System.IO.File]::ReadLines($file)) {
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
                $time = $cells[$fields.FrameMs]
                if (!$time -or !([double]$time -ge 0 -and [double]$time -le [double]::MaxValue)) { throw "Invalid frame time in $file" }
                $ms = [double]$time
                if ($phase -eq 'cut') {
                    ++$cuts
                    $peaks.Add($ms)
                    $value = $cells[$fields.GpuMs]
                    if ($value) {
                        $number = [double]$value
                        if (!($number -ge 0 -and $number -le [double]::MaxValue)) { throw "Invalid cut GPU time in $file" }
                        $cutGpu.Add($number)
                    }
                    $tail = 2
                } elseif ($tail) {
                    $peaks[$peaks.Count-1] = [math]::Max($peaks[$peaks.Count-1],$ms)
                    --$tail
                }
                if ($phase -ne 'steady') { continue }
                ++$steady
                if ($ms -gt 1000/60) { ++$out.Over60Hz }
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
                        if ($number -gt 1000/60) { ++$out.GpuOver60Hz }
                        if ($number -gt 1000/30) { ++$out.GpuOver30Hz }
                    }
                }
            }
            if ($steady -ne [int]$run.SteadyFrames -or $cuts -ne [int]$run.CameraCuts -or
                ($run.Arguments -match '--frames (\d+)' -and $index -ne [int]$Matches[1])) { throw "Incomplete timeline $file" }
            $out.Steady += $steady
            $out.Frames += $index
        }
        foreach ($key in $columns.Keys) { Add-Distribution $out $key $samples[$key] }
        if (!$samples.Gpu.Count) { $out.GpuOver60Hz = $out.GpuOver30Hz = $null }
        Add-Distribution $out 'CutGpu' $cutGpu
        Add-Distribution $out 'CutPeak' $peaks
        [pscustomobject]$out
    }
}
