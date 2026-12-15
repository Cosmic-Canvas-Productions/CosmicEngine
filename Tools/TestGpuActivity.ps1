# Join MeasureGpuActivity readings to CompareCore process windows.
# Keep the raw counters even if a run proves unusable for timing.
[CmdletBinding()]
param(
    [Parameter(Mandatory)] [string] $ActivityDirectory,
    [Parameter(Mandatory)] [string] $ComparisonDirectory
)
Set-StrictMode -Version Latest
$ErrorActionPreference = 'Stop'
$root = (Get-Item -LiteralPath $ActivityDirectory).FullName
$output = Join-Path $root 'Coverage.csv'
$clock = [DateTimeOffset]
$records = @(Import-Csv -LiteralPath "$root\Activity.csv")
$windows = @(Import-Csv -LiteralPath "$ComparisonDirectory\runs.csv")
if (!$records.Count -or !$windows.Count) { throw 'Empty GPU activity or comparison run list.' }
$previous = [DateTimeOffset]::MinValue
foreach ($sample in $records) {
    $time = $clock::Parse($sample.Utc, [cultureinfo]::InvariantCulture)
    if ($time -le $previous) { throw 'GPU clock did not advance.' }
    $previous = $time
    $sample.Utc = $time
}
$position = 0
$last = [DateTimeOffset]::MinValue
$results = foreach ($run in $windows) {
    $start = $clock::Parse($run.StartUtc, [cultureinfo]::InvariantCulture)
    $end = $clock::Parse($run.EndUtc, [cultureinfo]::InvariantCulture)
    if ($end -le $start -or $start -lt $last) { throw 'Invalid or overlapping run windows.' }
    $last = $end
    $gap = 0.0
    $previous = $start
    $count = $measured = $active = $overlap = $rejected = 0
    $peak = $other = 0.0
    while ($position -lt $records.Count -and $records[$position].Utc -le $end) {
        $row = $records[$position++]
        if ($row.Utc -lt $start) { continue }
        ++$count
        if ([int]$row.Instances -gt 1) { ++$overlap }
        # Older logs contain sums without per-instance validation. Keep
        # process overlap evidence, but exclude corrupt readings from
        # activity counts, maxima and the position of the last good sample.
        $cosmic = [double]$row.Cosmic3D
        $outside = [double]$row.Other3D
        $modern = $null -ne $row.PSObject.Properties['InvalidCosmic']
        # A sum can include multiple engines. Accept up to 1,000 fully
        # occupied engines, safely below a wrapped 64-bit delta here.
        if ([double]::IsNaN($cosmic) -or [double]::IsNaN($outside) -or $cosmic -lt 0 -or $outside -lt 0 -or
            $cosmic -gt 100000 -or $outside -gt 100000 -or [int]$row.Rendering -gt [int]$row.Measured -or
            [int]$row.Rendering -gt $cosmic -or ($modern -and [int]$row.InvalidCosmic -gt 0) -or
            (!$modern -and [int]$row.Invalid -gt 0)) {
            ++$rejected
            continue
        }
        $gap = [math]::Max($gap, ($row.Utc-$previous).TotalMilliseconds)
        $previous = $row.Utc
        if ([int]$row.Measured -gt 0) { ++$measured }
        if ([int]$row.Rendering -gt 0) { ++$active }
        $peak = [math]::Max($peak, [double]$row.Cosmic3D)
        $other = [math]::Max($other, [double]$row.Other3D)
    }
    $gap = [math]::Max($gap, ($end-$previous).TotalMilliseconds)
    [pscustomobject]@{
        Sample = $run.Sample
        Build = $run.Build
        Run = $run.Run
        Frames = $run.Frames
        Samples = $count
        Measured = $measured
        Rendering = $active
        MultipleGames = $overlap
        Rejected = $rejected
        MaxCosmic3D = $peak
        MaxOther3D = $other
        MaxGapMs = [math]::Round($gap,2)
    }
}
$results | Export-Csv -LiteralPath $output -NoTypeInformation
$results | Format-Table
if ($results | Where-Object { !$_.Rendering -or $_.MultipleGames }) {
    throw 'At least one comparison lacked Cosmic GPU readings or had concurrent players. Check Coverage.csv.'
}
