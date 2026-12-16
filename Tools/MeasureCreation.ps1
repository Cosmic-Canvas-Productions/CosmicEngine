# Windows x64, .NET 10. Run after BuildManaged.ps1. Each pair saves the
# scene twice and requires identical content, including IDs above 2^53.
[CmdletBinding()]
param(
    [string] $Checks = (& "$PSScriptRoot\Build\Path.ps1" Managed 'bin\Cosmic.Checks\release\Cosmic.Checks.dll'),
    [string] $OutputDirectory = (& "$PSScriptRoot\Build\Path.ps1" Tests ("scene-create-" + (Get-Date -Format 'yyyyMMdd-HHmmss'))),
    [ValidateRange(1,20)] [int] $Repeat = 6
)
$ErrorActionPreference = 'Stop'
Set-StrictMode -Version Latest
$root = (New-Item -ItemType Directory -Path $OutputDirectory).FullName
$program = (Get-Item -LiteralPath $Checks).FullName
$directory = Split-Path -Parent $program
$files = foreach ($path in $program,(Join-Path $directory 'Cosmic.dll'),(Join-Path $directory 'CosmicNative.dll')) {
    Get-FileHash -LiteralPath $path -Algorithm SHA256
}
$files | Select-Object Path,Hash | Export-Csv -NoTypeInformation -LiteralPath "$root\binaries.csv"
$metrics = 'SingleMs','BatchMs','UndoMs','RedoMs','SingleBytes','BatchBytes'
$cases = '1024/32','8192/256','8192/1024','65536/1024'
$expected = @{}
$trials = foreach ($run in 1..$Repeat) {
    $log = "$root\run-$run.jsonl"
    Write-Host "Checking creation, round $run of $Repeat"
    dotnet $program --creation-scale $root $run 2>&1 | Out-File -LiteralPath $log -Encoding utf8
    if ($LASTEXITCODE) { throw "Creation checks failed. See $log" }
    $seen = @{}
    foreach ($line in Get-Content -LiteralPath $log) {
        $row = $line | ConvertFrom-Json
        $key = "$($row.Count)/$($row.Additions)"
        if ($key -notin $cases -or $seen.ContainsKey($key) -or $row.Run -ne $run -or
            $row.GroupFirst -ne ($run%2 -eq 0) -or $row.SHA256 -notmatch '^[0-9A-F]{64}$' -or
            ($expected.ContainsKey($key) -and $expected[$key] -ne $row.SHA256)) {
            throw "Unexpected creation case, order or saved content in $log"
        }
        foreach ($metric in $metrics) {
            $value = [double]$row.$metric
            if ($value -lt 0 -or ($metric.EndsWith('Ms') -and !$value) -or
                [double]::IsInfinity($value) -or [double]::IsNaN($value)) { throw "Invalid $metric in $log" }
        }
        $seen[$key] = $true
        $expected[$key] = $row.SHA256
        $row
    }
    if ($seen.Count -ne $cases.Count) { throw "Incomplete run in $log" }
}
foreach ($file in $files) {
    if ((Get-FileHash -LiteralPath $file.Path).Hash -ne $file.Hash) {
        throw "Binary changed during measurement $($file.Path)"
    }
}
$trials | Export-Csv -NoTypeInformation -LiteralPath "$root\trials.csv"
$summary = foreach ($case in $cases) {
    $rows = @($trials | Where-Object { "$($_.Count)/$($_.Additions)" -eq $case })
    $values = [ordered]@{ Objects=$rows[0].Count; Additions=$rows[0].Additions; Runs=$rows.Count }
    foreach ($metric in $metrics) {
        $ordered = @($rows | ForEach-Object { [double]$_.$metric } | Sort-Object)
        $middle = [int][Math]::Floor($Repeat/2)
        $values[$metric] = if ($Repeat%2) { $ordered[$middle] } else { ($ordered[$middle-1]+$ordered[$middle])/2 }
    }
    [pscustomobject]$values
}
$summary | Export-Csv -NoTypeInformation -LiteralPath "$root\summary.csv"
$summary | Format-Table -AutoSize
Write-Host "Median elapsed times and managed allocations on the calling thread. Results in $root"
