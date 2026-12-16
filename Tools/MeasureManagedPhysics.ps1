# Re-run a completed MeasurePhysics matrix from a C# game. The timed
# pass excludes hashing. A second pass checks all bodies and transitions
# against every step in the native run, including warmup and sleep.
[CmdletBinding()]
param(
    [Parameter(Mandatory)] [string] $NativeDirectory,
    [string] $Checks = (& "$PSScriptRoot\Build\Path.ps1" Managed 'bin\Cosmic.Checks\release\Cosmic.Checks.dll'),
    [string] $OutputDirectory = (& "$PSScriptRoot\Build\Path.ps1" Tests ("ManagedPhysics-" + (Get-Date -Format 'yyyyMMdd-HHmmss'))),
    [ValidateRange(0,63)] [int] $Children = 15
)
$ErrorActionPreference = 'Stop'
Set-StrictMode -Version Latest
$native = (Get-Item -LiteralPath $NativeDirectory).FullName
$app = (Get-Item -LiteralPath $Checks).FullName
$bin = Split-Path -LiteralPath $app
$files = @(Get-FileHash -LiteralPath $app,"$bin\Cosmic.dll","$bin\CosmicNative.dll","$bin\CosmicPhysics.dll")
$runs = @(Import-Csv -LiteralPath "$native\Runs.csv")
if (!$runs.Count -or !(Test-Path -LiteralPath "$native\Summary.csv")) { throw 'Supply a complete native run.' }
if (Test-Path -LiteralPath $OutputDirectory) { throw 'Choose a new timing output directory.' }
$out = (New-Item -ItemType Directory -Path $OutputDirectory).FullName
$files | Select-Object Path,Hash | Export-Csv -LiteralPath "$out\Binaries.csv" -NoTypeInformation
$results = @(foreach ($r in $runs) {
    $label = $r.Trial
    if ($label -notmatch '^(rolling|stack|rest)-[1-9]\d*-[1-9]\d*-[1-9]\d*$' -or
        $label -ne "$($r.Workload)-$($r.Bodies)-$($r.Workers)-$($r.Repeat)") { throw 'Invalid trial label.' }
    $json = "$out\$label.json"
    Write-Host "Measuring managed $label"
    dotnet $app --physics-scale $r.Workload $r.Bodies $r.Workers $r.Ticks $Children $json *> "$out\$label.log"
    if ($LASTEXITCODE) { throw "Managed simulation failed. See $out\$label.log" }
    $d = Get-Content -LiteralPath $json -Raw | ConvertFrom-Json
    $trace = @(Import-Csv -LiteralPath "$native\$label.csv")
    if ($d.count -ne [int]$r.Bodies -or $d.workers -ne [int]$r.Workers -or $d.mode -ne $r.Workload -or
        $d.ticks -ne [int]$r.Ticks -or $d.children -ne $Children -or $d.warm -ne 180 -or
        $d.allocated -or $d.callbacks -or $d.cold -or $d.digests[-1] -ne $r.World -or
        $d.times.Count -ne $d.ticks -or $d.digests.Count -ne $trace.Count -or
        $trace.Count -ne $d.ticks+$d.warm -or $d.events.Count -ne $trace.Count -or
        $d.active.Count -ne $trace.Count) { throw "Incomplete managed run or allocation in $label" }
    for ($i=0; $i -lt $trace.Count; ++$i) {
        $row = $trace[$i]
        if ($d.digests[$i] -ne $row.Digest -or $d.events[$i] -ne [int]$row.Contacts -or
            $d.active[$i] -ne [int]$row.Active -or [int]$row.Tick -ne $i+1) {
            throw "Native and managed physics differ at tick $($i+1) of $label"
        }
    }
    $times = [double[]]$d.times
    [Array]::Sort($times)
    $n = $times.Length
    $late = @($times | Where-Object { $_ -gt (1000.0/120) }).Count
    if ($late -ne $d.late -or $times[0] -lt 0) { throw "Invalid timing data in $label" }
    [pscustomobject]@{
        Trial=$label; Workload=$d.mode; Bodies=$d.count; Workers=$d.workers; Repeat=[int]$r.Repeat
        Children=$Children; Transforms=2+$d.count*($Children+1); Ticks=$n; OpenMs=$d.openMs; PlayMs=$d.playMs
        MedianMs=($times[$n -shr 1]+$times[($n-1) -shr 1])/2
        P99Ms=$times[[int][Math]::Ceiling($n*0.99)-1]; MaxMs=$times[-1]; Late=$late
        ScratchBytes=$d.scratch; GC0=$d.gc[0]; GC1=$d.gc[1]; GC2=$d.gc[2]; Poses=$d.world; Physics=$d.digests[-1]
    }
})
foreach ($file in $files) {
    if ((Get-FileHash -LiteralPath $file.Path).Hash -ne $file.Hash) { throw "Binary changed during measurement. $($file.Path)" }
}
foreach ($set in $results | Group-Object Workload,Bodies) {
    if (@($set.Group | Group-Object Poses,Physics).Count -ne 1) { throw "Worker count changed the scene in $($set.Name)" }
}
$results | Export-Csv -LiteralPath "$out\Runs.csv" -NoTypeInformation
$results | Format-Table Workload,Bodies,Workers,Transforms,Ticks,MedianMs,P99Ms,MaxMs,Late -AutoSize
Write-Host "Verified $($results.Count) managed simulations against $native. See $out"
