# Run after BuildManaged.ps1. Each sample order runs in a new process.
[CmdletBinding()]
param(
    [string] $Checks = (& "$PSScriptRoot\Build\Path.ps1" Managed 'bin\Cosmic.Checks\release\Cosmic.Checks.dll'),
    [string] $OutputDirectory = (& "$PSScriptRoot\Build\Path.ps1" Tests ("fields-" + (Get-Date -Format 'yyyyMMdd-HHmmss'))),
    [ValidateRange(1,20)] [int] $Repeat = 4,
    [ValidateRange(1,100000)] [int] $Ticks = 1200,
    [ValidateRange(128,100000)] [int] $Batches = 8192
)
$ErrorActionPreference = 'Stop'
Set-StrictMode -Version Latest
$app = Get-Item -LiteralPath $Checks
$bin = $app.DirectoryName
$files = $app.FullName,"$bin\Cosmic.dll","$bin\CosmicNative.dll"
$root = (New-Item -ItemType Directory -Path $OutputDirectory).FullName
$inputs = Get-FileHash -LiteralPath $files -Algorithm SHA256
$inputs | Select-Object Path,Hash | Export-Csv -NoTypeInformation -LiteralPath "$root\inputs.csv"
function Get-FieldPercentile([double[]] $Sorted, [int] $Rank) {
    $index = [int][Math]::Ceiling($Sorted.Length * $Rank / 100.0)
    return $Sorted[$index-1]
}
function Get-FieldMedian([double[]] $Values) {
    [array]::Sort($Values)
    $middle = $Values.Length -shr 1
    if ($Values.Length % 2) { return $Values[$middle] }
    return ($Values[$middle-1] + $Values[$middle]) / 2
}

$rows = foreach ($run in 1..$Repeat) {
    $mode = if ($run % 2) { '--field-scale' } else { '--field-scale-reverse' }
    $trace = "$root\ticks-$run.json"
    Write-Host "Testing 8192 behaviours and 65536 transforms, run $run of $Repeat"
    dotnet $app.FullName $mode $trace $Ticks *> "$root\ticks-$run.log"
    if ($LASTEXITCODE) { throw "Tick measurement failed. Inspect $root\ticks-$run.log" }
    $samples = @(Get-Content -LiteralPath $trace -Raw | ConvertFrom-Json)
    if ($samples.Count -ne 10) { throw 'Expected five layouts with two worker limits.' }
    foreach ($entry in $samples) {
        if ($entry.TickMs.Count -ne $Ticks -or $entry.CallbackBytes -or $entry.ThreadBytes) {
            throw 'Missing ticks or unexpected managed allocations.'
        }
        $entry
    }
}
$metrics = foreach ($group in $rows | Group-Object Layout,Workers) {
    if ($group.Count -ne $Repeat) { throw 'Missing layout or worker setting.' }
    $data = $group.Group
    $times = [double[]]$data.TickMs
    [array]::Sort($times)
    if ($times.Length -ne $Ticks*$Repeat) { throw 'Wrong sample count.' }
    [pscustomobject]@{
        Layout = $data[0].Layout
        Workers = $data[0].Workers
        Ticks = $times.Length
        OpenMedianMs = Get-FieldMedian $data.OpenMs
        PlayMedianMs = Get-FieldMedian $data.StartMs
        PlayMedianBytes = Get-FieldMedian $data.StartBytes
        MedianMs = Get-FieldMedian $times
        P95Ms = Get-FieldPercentile $times 95
        P99Ms = Get-FieldPercentile $times 99
        MaxMs = $times[-1]
        OverBudget = @($times.Where({ $_ -gt 1000.0/120 })).Count
        CallbackBytes = ($data.CallbackBytes | Measure-Object -Sum).Sum
        ThreadBytes = ($data.ThreadBytes | Measure-Object -Sum).Sum
        Collections = ($data.Collections | Measure-Object -Sum).Sum
    }
}
$metrics | Export-Csv -LiteralPath "$root\simulation.csv" -NoTypeInformation
$metrics | Format-Table Layout,Workers,Ticks,MedianMs,P99Ms,MaxMs,OverBudget,ThreadBytes

Write-Host "Testing $Batches bulk edits of 1024 components each"
dotnet $app.FullName --field-edits "$root\edits.json" $Batches *> "$root\edits.log"
if ($LASTEXITCODE) { throw "Edit measurement failed. Inspect $root\edits.log" }
$edit = Get-Content -LiteralPath "$root\edits.json" -Raw | ConvertFrom-Json
if ($edit.Trace.Count -ne $Batches -or $edit.Owners -ne 1024 -or $edit.Singles.Count -ne 64) {
    throw 'Incomplete edit records.'
}
$edit.Usage | Export-Csv -LiteralPath "$root\memory.csv" -NoTypeInformation
$times = [double[]]$edit.Trace.SubmitMs
[array]::Sort($times)
[pscustomobject]@{
    Batches = $Batches
    Components = $edit.Owners
    Rejected = $edit.Failures
    IndividualMedianMs = Get-FieldMedian $edit.Singles
    BatchMedianMs = Get-FieldMedian $times
    BatchP99Ms = Get-FieldPercentile $times 99
    BatchMaxMs = $times[-1]
    UndoMedianMs = Get-FieldMedian $edit.Trace.UndoMs
    RedoMedianMs = Get-FieldMedian $edit.Trace.RedoMs
    SubmitBytes = ($edit.Trace.SubmitBytes | Measure-Object -Sum).Sum
    HistoryBytes = ($edit.Trace.HistoryBytes | Measure-Object -Sum).Sum
    PeakSampledPrivateBytes = ($edit.Usage.PrivateBytes | Measure-Object -Maximum).Maximum
} | Export-Csv -LiteralPath "$root\authoring.csv" -NoTypeInformation
Get-Content -LiteralPath "$root\edits.log"
if (Compare-Object $inputs (Get-FileHash -LiteralPath $files -Algorithm SHA256) -Property Path,Hash) {
    throw 'Input binaries changed during the tests.'
}
Write-Host "Verified measurements in $root"

