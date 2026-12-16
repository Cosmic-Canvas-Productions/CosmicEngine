# Windows Release, .NET 10. Run on an otherwise idle machine. A reference
# build must include its own matching managed assemblies and native bridge.
[CmdletBinding()]
param(
    [string] $Checks = (& "$PSScriptRoot\Build\Path.ps1" Managed 'bin\Cosmic.Checks\release\Cosmic.Checks.dll'),
    [string] $ReferenceChecks,
    [switch] $Topology,
    # Only the current build receives the optional trace path. Older
    # reference programs still get the original two arguments.
    [switch] $RecordTicks,
    [string] $OutputDirectory = (& "$PSScriptRoot\Build\Path.ps1" Tests ("script-measure-" + (Get-Date -Format 'yyyyMMdd-HHmmss'))),
    [ValidateRange(1,20)] [int] $Repeat = 3
)
$ErrorActionPreference = 'Stop'
Set-StrictMode -Version Latest
$root = (New-Item -ItemType Directory -Path $OutputDirectory).FullName
$programs = [ordered]@{}
if ($ReferenceChecks) { $programs['before'] = (Get-Item -LiteralPath $ReferenceChecks).FullName }
$programs['after'] = (Get-Item -LiteralPath $Checks).FullName
$option = if ($Topology) { '--topology' } else { '--layouts' }
$cases = if ($Topology) { 10 } else { 14 }
$assemblies = 'Cosmic.Checks.dll','Cosmic.dll','CosmicNative.dll','Orbit.dll'
$files = foreach ($program in $programs.Values) {
    $directory = Split-Path -Parent $program
    foreach ($file in $assemblies) {
        Get-FileHash -LiteralPath (Join-Path $directory $file) -Algorithm SHA256
    }
}
$files | Select-Object Path,Hash | Export-Csv -NoTypeInformation -LiteralPath "$root\binaries.csv"
if ($ReferenceChecks) {
    $different = $false
    for ($i = 0; $i -lt $assemblies.Count; ++$i) {
        if ($files[$i].Hash -ne $files[$i+$assemblies.Count].Hash) { $different = $true }
    }
    if (!$different) { throw "The two builds are byte-identical. Check the build paths and $root\binaries.csv" }
}

function Convert-ScriptTiming([string] $Number) {
    [double]::Parse($Number.Replace(',','.'), [cultureinfo]::InvariantCulture)
}
function Get-ScriptMedian($Samples) {
    $values = @($Samples | Sort-Object)
    $middle = [int][Math]::Floor($values.Count/2)
    if ($values.Count%2) { return $values[$middle] }
    ($values[$middle-1]+$values[$middle])/2
}
$pattern = '^Scale: (\d+) scripts, (\d+) transforms, up to (\d+) workers, (\d+) ticks, load ([\d.,]+) ms, ' +
           'median ([\d.,]+) ms, p95 ([\d.,]+) ms, p99 ([\d.,]+) ms, max ([\d.,]+) ms, ' +
           '0 managed callback bytes, 0 total thread bytes$'
$rows = foreach ($round in 1..$Repeat) {
    $order = @($programs.Keys)
    if (!($round%2)) { [array]::Reverse($order) }
    foreach ($phase in $order) {
        Write-Host "Measuring $phase, run $round of $Repeat"
        $log = "$root\$phase-$round.log"
        $arguments = @($option,$root)
        $record = $RecordTicks -and $phase -eq 'after'
        $trace = "$root\ticks-$round.json"
        if ($record) { $arguments += $trace }
        dotnet $programs[$phase] @arguments 2>&1 | Out-File -LiteralPath $log -Encoding utf8
        if ($LASTEXITCODE) { throw "Script benchmark failed. Inspect $log" }
        $digest = if ($record) { (Get-FileHash -LiteralPath $trace -Algorithm SHA256).Hash }
        $layout = $null
        $seen = @{}
        foreach ($line in Get-Content -LiteralPath $log) {
            if ($line -match '^Layout (\w+), (\d+) moving groups, camera True$') {
                $layout = $Matches[1]
                $expected = [int]$Matches[2]
            } elseif ($line -match $pattern) {
                if (!$layout -or [int]$Matches[1] -ne $expected -or [int]$Matches[2] -ne 65537 -or
                    [int]$Matches[3] -notin 1,4 -or [int]$Matches[4] -ne 240) { throw "Invalid benchmark case. Inspect $log" }
                $case = "$layout-$expected-$($Matches[3])"
                if ($seen.ContainsKey($case)) { throw "Duplicate benchmark result in $log" }
                $seen[$case] = $true
                $row = [ordered]@{
                    Run=$round; Build=$phase; Layout=$layout; Scripts=$expected; Transforms=[int]$Matches[2]
                    Workers=[int]$Matches[3]; Ticks=[int]$Matches[4]
                    Load=Convert-ScriptTiming $Matches[5]; Median=Convert-ScriptTiming $Matches[6]
                    P95=Convert-ScriptTiming $Matches[7]; P99=Convert-ScriptTiming $Matches[8]
                    Worst=Convert-ScriptTiming $Matches[9]
                }
                if ($RecordTicks) { $row.TraceHash = $digest }
                [pscustomobject]$row
            } elseif ($line.Trim()) { throw "Unexpected benchmark data in $log" }
        }
        if ($seen.Count -ne $cases) { throw "Incomplete benchmark data in $log" }
    }
}
foreach ($file in $files) {
    if ((Get-FileHash -LiteralPath $file.Path -Algorithm SHA256).Hash -ne $file.Hash) {
        throw "Benchmark binary changed during measurement: $($file.Path)"
    }
}
$rows | Export-Csv -NoTypeInformation -LiteralPath "$root\trials.csv"
if ($RecordTicks) {
    & (Join-Path $PSScriptRoot 'ReadScriptTicks.ps1') -Directory $root | Out-Null
}
$summary = $rows | Group-Object -Property Layout,Scripts,Workers,Build | ForEach-Object {
    if ($_.Count -ne $Repeat) { throw "Mismatched benchmark cases in $root" }
    $first = $_.Group[0]
    [pscustomobject]@{
        Layout=$first.Layout; Scripts=$first.Scripts; Workers=$first.Workers; Build=$first.Build; Runs=$_.Count
        Load=Get-ScriptMedian $_.Group.Load; Median=Get-ScriptMedian $_.Group.Median
        P95=Get-ScriptMedian $_.Group.P95; P99=Get-ScriptMedian $_.Group.P99
        Worst=($_.Group.Worst | Measure-Object -Maximum).Maximum
    }
}
$summary | Export-Csv -NoTypeInformation -LiteralPath "$root\summary.csv"
$summary | Sort-Object -Property Layout,Scripts,Workers,Build | Format-Table -AutoSize
Write-Host "Median of run statistics in milliseconds, with the largest single tick across all runs. Results in $root"
