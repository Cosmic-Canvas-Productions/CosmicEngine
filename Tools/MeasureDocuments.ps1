# Windows x64, .NET 10. Run after BuildManaged.ps1, with other workloads stopped.
[CmdletBinding()]
param(
    [string] $Checks = (& "$PSScriptRoot\Build\Path.ps1" Managed 'bin\Cosmic.Checks\release\Cosmic.Checks.dll'),
    [string] $ReferenceChecks,
    [switch] $RequireIdenticalOutput,
    [string] $OutputDirectory = (& "$PSScriptRoot\Build\Path.ps1" Tests ("scene-files-" + (Get-Date -Format 'yyyyMMdd-HHmmss'))),
    [ValidateRange(1,20)] [int] $Repeat = 3
)
$ErrorActionPreference = 'Stop'
Set-StrictMode -Version Latest
if ($RequireIdenticalOutput -and !$ReferenceChecks) { throw 'Supply a reference to check identical output.' }
$root = (New-Item -ItemType Directory -Path $OutputDirectory).FullName
$programs = [ordered]@{}
if ($ReferenceChecks) { $programs['before'] = (Get-Item -LiteralPath $ReferenceChecks).FullName }
$programs['after'] = (Get-Item -LiteralPath $Checks).FullName
$files = foreach ($program in $programs.Values) {
    $directory = Split-Path -Parent $program
    foreach ($path in $program,(Join-Path $directory 'Cosmic.dll'),(Join-Path $directory 'CosmicNative.dll')) {
        Get-FileHash -LiteralPath $path -Algorithm SHA256
    }
}
$files | Select-Object Path,Hash | Export-Csv -NoTypeInformation -LiteralPath "$root\binaries.csv"
if ($ReferenceChecks) {
    if ($files[0].Hash -ne $files[3].Hash -or $files[1].Hash -ne $files[4].Hash) {
        throw 'Use the same check and managed engine assemblies for the two native builds.'
    }
    if ($files[2].Hash -eq $files[5].Hash) { throw 'Both native scene binaries are identical.' }
}

$sourceHash = $null
$hashes = @{}
$metrics = 'LoadMs','EditMs','SaveMs','ReopenMs','LoadPeakBytes','SavePeakBytes','BothPeakBytes'
$trials = foreach ($run in 1..$Repeat) {
    $order = @($programs.Keys)
    if (!($run % 2)) { [array]::Reverse($order) }
    foreach ($phase in $order) {
        $log = "$root\$phase-$run.json"
        Write-Host "Checking $phase, run $run of $Repeat"
        dotnet $programs[$phase] --document-scale $root 2>&1 | Out-File -LiteralPath $log -Encoding utf8
        if ($LASTEXITCODE) { throw "Scene file checks failed. See $log" }
        $result = Get-Content -LiteralPath $log -Raw | ConvertFrom-Json
        if ($result.Objects -ne 262144 -or $result.Changes -ne 1024 -or
            $result.InputHash -notmatch '^[0-9A-F]{64}$' -or $result.OutputHash -notmatch '^[0-9A-F]{64}$' -or
            $result.InputBytes -le 0 -or $result.OutputBytes -le 0 -or
            $result.InputBytes -gt 64MB -or $result.OutputBytes -gt 64MB -or
            $result.SavePeakBytes -lt $result.LoadPeakBytes -or $result.BothPeakBytes -lt $result.SavePeakBytes) {
            throw "Unexpected scene or process counters. See $log"
        }
        foreach ($metric in $metrics) {
            $value = [double]$result.$metric
            if ($value -le 0 -or [double]::IsInfinity($value) -or [double]::IsNaN($value)) {
                throw "Invalid $metric in $log"
            }
        }
        if ($sourceHash -and $sourceHash -ne $result.InputHash) { throw "Input scene changed in $log" }
        if ($hashes.ContainsKey($phase) -and $hashes[$phase] -ne $result.OutputHash) { throw "Output scene changed in $log" }
        $sourceHash = $result.InputHash
        $hashes[$phase] = $result.OutputHash
        $result | Select-Object @{n='Build';e={$phase}},@{n='Run';e={$run}},*
    }
}
foreach ($file in $files) {
    if ((Get-FileHash -LiteralPath $file.Path -Algorithm SHA256).Hash -ne $file.Hash) {
        throw "Binary changed during measurement $($file.Path)"
    }
}
$trials | Export-Csv -NoTypeInformation -LiteralPath "$root\trials.csv"
if ($RequireIdenticalOutput -and $hashes['before'] -cne $hashes['after']) {
    throw "Authored scene bytes changed between builds. See $root\trials.csv"
}
$summary = foreach ($phase in $programs.Keys) {
    $rows = @($trials | Where-Object Build -eq $phase)
    if ($rows.Count -ne $Repeat) { throw "Incomplete measurement for $phase" }
    $values = [ordered]@{ Build=$phase; Runs=$Repeat; OutputBytes=$rows[0].OutputBytes }
    foreach ($metric in $metrics) {
        $ordered = @($rows | ForEach-Object { [double]$_.$metric } | Sort-Object)
        $middle = [int][Math]::Floor($Repeat/2)
        $values[$metric] = if ($Repeat % 2) { $ordered[$middle] } else { ($ordered[$middle-1]+$ordered[$middle])/2 }
    }
    [pscustomobject]$values
}
$summary | Export-Csv -NoTypeInformation -LiteralPath "$root\summary.csv"
$summary | Format-Table -AutoSize
Write-Host "Median elapsed times and cumulative process peaks. Results in $root"
