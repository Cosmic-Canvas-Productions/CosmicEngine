# Compare scheduled C# components against a separately linked native driver.
# Check every step, including startup, before publishing a result table.
[CmdletBinding()]
param(
    [string] $PhysicsBin = (& "$PSScriptRoot\Build\Path.ps1" Physics 'Release'),
    [string] $ChecksBin = (& "$PSScriptRoot\Build\Path.ps1" Managed 'bin\Cosmic.Checks\release'),
    [string] $OutputDirectory = (& "$PSScriptRoot\Build\Path.ps1" Tests ("PhysicsRows-" + (Get-Date -Format 'yyyyMMdd-HHmmss')))
)
Set-StrictMode -Version Latest
$ErrorActionPreference = 'Stop'
if (Test-Path -LiteralPath $OutputDirectory) { throw 'Choose a new physics comparison directory.' }
$probe = (Get-Item -LiteralPath "$PhysicsBin\CosmicPhysicsProbe.exe").FullName
$checks = (Get-Item -LiteralPath "$ChecksBin\Cosmic.Checks.dll").FullName
$source = (Get-FileHash -LiteralPath "$PhysicsBin\CosmicPhysics.dll").Hash
if ((Get-FileHash -LiteralPath "$ChecksBin\CosmicPhysics.dll").Hash -ne $source) {
    throw 'The C# test and probe builds use different physics modules.'
}
$files = $probe,$checks,"$PhysicsBin\CosmicPhysics.dll","$ChecksBin\CosmicPhysics.dll",
         "$ChecksBin\CosmicNative.dll","$ChecksBin\Cosmic.dll"
$before = Get-FileHash -LiteralPath $files
$out = (New-Item -ItemType Directory -Path $OutputDirectory).FullName
$results = [System.Collections.Generic.List[object]]::new()
function Compare-CosmicPhysicsTicks([string]$Mode,[int]$Bodies,[int]$Workers,[int]$Children,[int]$Ticks) {
    $id = "$Mode-$Workers"
    $folder = (New-Item -ItemType Directory -Path "$out\$id").FullName
    & $probe $Bodies $Workers $Mode $Ticks "$folder\Native.csv" --delta
    if ($LASTEXITCODE) { throw "Native probe failed in $id" }
    dotnet $checks --physics-scale $Mode $Bodies $Workers $Ticks $Children "$folder\Scene.json"
    if ($LASTEXITCODE) { throw "Managed simulation failed in $id" }
    $native = @(Import-Csv -LiteralPath "$folder\Native.csv")
    $scene = Get-Content -LiteralPath "$folder\Scene.json" -Raw -Encoding utf8 | ConvertFrom-Json
    $steps = $Ticks+180
    if ($scene.mode -cne $Mode -or $scene.count -ne $Bodies -or $scene.workers -ne $Workers -or
        $scene.children -ne $Children -or $scene.ticks -ne $Ticks -or $scene.warm -ne 180 -or
        $native.Count -ne $steps -or $scene.digests.Count -ne $steps -or $scene.active.Count -ne $steps -or
        $scene.events.Count -ne $steps -or $scene.times.Count -ne $Ticks) {
        throw "Incomplete or wrong workload in $id"
    }
    if ($scene.cold -or $scene.callbacks -or $scene.allocated) { throw "Managed hot allocation in $id" }
    for ($i=0; $i -lt $steps; ++$i) {
        $row = $native[$i]
        if ([int]$row.Tick -ne $i+1 -or [int]$row.Measured -ne [int]($i -ge 180) -or
            $row.Digest -cne $scene.digests[$i] -or [int]$row.Active -ne $scene.active[$i] -or
            [int]$row.Contacts -ne $scene.events[$i]) {
            throw "Divergence in $id at tick $($i+1)"
        }
        foreach ($field in 'NewCalls','NewBytes','JoltCalls','JoltBytes') {
            if ($row.$field -cne '0') { throw "$field in $id at tick $($i+1)" }
        }
    }
    foreach ($prior in $results) {
        if ($prior.Mode -eq $Mode -and ($prior.World -cne $scene.world -or $prior.Digest -cne $scene.digests[-1])) {
            throw "Worker count changed the simulation in $id"
        }
    }
    $results.Add([pscustomobject]@{
        Mode=$Mode; Workers=$Workers; Bodies=$Bodies; Children=$Children; Steps=$steps
        World=$scene.world; Digest=$scene.digests[-1]; Late=$scene.late
    })
}
# Include a non-power-of-two wrap, sleeping bodies, dense script owners,
# an all-body burst and several generations with no moving bodies.
foreach ($workers in 1,4) {
    Compare-CosmicPhysicsTicks rotate 1033 $workers 3 141
    Compare-CosmicPhysicsTicks rolling 512 $workers 1 101
}
Compare-CosmicPhysicsTicks rest 512 1 0 101
Compare-CosmicPhysicsTicks burst 4096 1 1 41
Compare-CosmicPhysicsTicks tiles 512 2 1 41
Compare-CosmicPhysicsTicks dormant 16384 1 0 41
# All three modes must return identical closest-hit bytes at every
# step, including the first 24 rounds before timing. Each driver also
# verifies the count and nearest three for every truncated query.
$reference = $null
$queries = foreach ($mode in 'batch','single','prefix') {
    $sub = (New-Item -ItemType Directory -Path "$out/Shapes-$mode").FullName
    & $probe --query-scale 257 12 $mode "$sub/Native.csv" | Write-Host
    if ($LASTEXITCODE) { throw "Native shape queries failed for $mode" }
    dotnet $checks --query-scale 257 12 $mode "$sub/Managed.csv" | Write-Host
    if ($LASTEXITCODE) { throw "Managed shape queries failed for $mode" }
    foreach ($driver in 'Native','Managed') {
        $table = @(Import-Csv -LiteralPath "$sub/$driver.csv")
        if ($table.Count -ne 36) { throw "Incomplete shape query trace for $driver" }
        if ($null -eq $reference) { $reference = $table }
        for ($i=0; $i -lt $table.Count; ++$i) {
            $row = $table[$i]
            if ([int]$row.Tick -ne $i+1 -or [int]$row.Measured -ne [int]($i -ge 24) -or
                $row.Digest -cnotmatch '^[0-9a-f]{1,16}$' -or $row.Digest -cne $reference[$i].Digest) {
                throw "Shape query mismatch for $mode $driver at step $($i+1)"
            }
        }
        [pscustomobject]@{ Driver=$driver; Mode=$mode; Queries=257*$table.Count; Digest=$table[-1].Digest }
    }
}
if ($queries.Count -ne 6) { throw "Incomplete shape query comparison" }
$queries | Export-Csv -NoTypeInformation -LiteralPath "$out/ShapeQueries.csv"
Write-Host "Matched $($queries.Count) shape query traces."
if (Compare-Object $before (Get-FileHash -LiteralPath $files) -Property Path,Hash) {
    throw 'The physics comparison binaries changed during verification.'
}
$before | Select-Object Path,Hash | Export-Csv -NoTypeInformation -LiteralPath "$out\Binaries.csv"
$results | Export-Csv -NoTypeInformation -LiteralPath "$out\Results.csv"
Write-Host "Matched $($results.Count) physics workloads in $out"
