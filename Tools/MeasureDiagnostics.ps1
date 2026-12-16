# Run after BuildManaged.ps1. Each process uses the same scene and varies
# the number of writing components. Alternate test order across processes.
[CmdletBinding()]
param(
    [string] $Checks = (& "$PSScriptRoot\Build\Path.ps1" Managed 'bin\Cosmic.Checks\release\Cosmic.Checks.dll'),
    [string] $OutputDirectory = (& "$PSScriptRoot\Build\Path.ps1" Tests ("diagnostics-" + (Get-Date -Format 'yyyyMMdd-HHmmss'))),
    [ValidateRange(1,20)] [int] $Repeat = 4,
    [ValidateRange(1,100000)] [int] $Ticks = 1200
)
Set-StrictMode -Version Latest
$ErrorActionPreference = 'Stop'
$app = Get-Item -LiteralPath $Checks
$bin = $app.DirectoryName
$files = $app.FullName,"$bin\Cosmic.dll","$bin\CosmicNative.dll"
$root = (New-Item -ItemType Directory -Path $OutputDirectory).FullName
$inputs = Get-FileHash -LiteralPath $files -Algorithm SHA256
$inputs | Select-Object Path,Hash | Export-Csv -NoTypeInformation -LiteralPath "$root\inputs.csv"

function Get-LogMedian([double[]] $Sorted) {
    $middle = $Sorted.Length -shr 1
    if ($Sorted.Length % 2) { return $Sorted[$middle] }
    return ($Sorted[$middle-1]+$Sorted[$middle])/2
}
function Get-LogP99([double[]] $Sorted) {
    return $Sorted[[int][Math]::Ceiling($Sorted.Length * 0.99)-1]
}

$runs = foreach ($run in 1..$Repeat) {
    Write-Host "Running diagnostics pass $run of $Repeat"
    $mode = if ($run % 2) { '--log-scale' } else { '--log-scale-reverse' }
    $trace = "$root\run-$run.json"
    dotnet $app.FullName $mode $trace $Ticks *> "$root\run-$run.log"
    if ($LASTEXITCODE) { throw "Read/write trial failed. Inspect $root\run-$run.log" }
    $data = Get-Content -LiteralPath $trace -Raw | ConvertFrom-Json
    if ($data.Scripts -ne 8192 -or $data.Transforms -ne 65536 -or
        ($data.Writes.PerTick | Sort-Object) -join ',' -ne '0,1,64,8192') {
        throw 'Missing logging workload.'
    }
    foreach ($case in $data.Writes) {
        if ($case.CallbackBytes -or $case.ThreadBytes -or $case.TickMs.Count -ne $Ticks -or
            $case.Records -ne ($Ticks+$data.Warmup)*$case.PerTick) { throw 'Incorrect log total or allocations.' }
    }
    $pairs = foreach ($case in $data.Reads) {
        if ($case.ThreadBytes -or $case.CallUs.Count -ne 128 -or $case.CallsPerSample -ne 512) {
            throw 'Invalid read workload.'
        }
        "$($case.Limit)/$($case.Count)"
    }
    if ($pairs -join ',' -ne '0/0,32/0,1/1,32/1,16/16,32/32') { throw 'Incorrect page coverage.' }
    $data
}
$writes = foreach ($bucket in $runs.Writes | Group-Object PerTick) {
    $cases = $bucket.Group
    $times = [double[]]$cases.TickMs
    if ($times.Length -ne $Repeat*$Ticks) { throw 'Incorrect timing sample count.' }
    [array]::Sort($times)
    [pscustomobject]@{
        PerTick = $cases[0].PerTick
        Ticks = $times.Length
        Records = $times.Length * [long]$cases[0].PerTick
        MedianMs = Get-LogMedian $times
        P99Ms = Get-LogP99 $times
        MaxMs = $times[-1]
        OverBudget = @($times.Where({ $_ -gt 1000.0/120 })).Count
        Collections = ($cases.Collections | Measure-Object -Sum).Sum
        ThreadBytes = ($cases.ThreadBytes | Measure-Object -Sum).Sum
    }
}
$reads = foreach ($bucket in $runs.Reads | Group-Object Limit,Count) {
    $cases = $bucket.Group
    $times = [double[]]$cases.CallUs
    if ($times.Length -ne $Repeat*128) { throw 'Incorrect page timing sample count.' }
    [array]::Sort($times)
    [pscustomobject]@{
        Limit = $cases[0].Limit
        Copied = $cases[0].Count
        Calls = $cases[0].CallsPerSample*$times.Length
        MedianUs = Get-LogMedian $times
        P99Us = Get-LogP99 $times
        MaxUs = $times[-1]
        ThreadBytes = ($cases.ThreadBytes | Measure-Object -Sum).Sum
    }
}
foreach ($item in $inputs) {
    if ((Get-FileHash -LiteralPath $item.Path).Hash -ne $item.Hash) { throw 'A measured binary changed.' }
}
$writes | Export-Csv -NoTypeInformation -LiteralPath "$root\writes.csv"
$reads | Export-Csv -NoTypeInformation -LiteralPath "$root\reads.csv"
$writes | Format-Table PerTick,Ticks,Records,MedianMs,P99Ms,MaxMs,OverBudget,ThreadBytes
$reads | Format-Table Limit,Copied,Calls,MedianUs,P99Us,MaxUs,ThreadBytes
