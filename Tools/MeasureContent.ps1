# Windows x64. Each cook and pack check starts a separate importer process.
# OS file caching remains enabled. Use a fresh output directory for each study.
[CmdletBinding()]
param(
    [string] $Importer = (& "$PSScriptRoot\Build\Path.ps1" Desktop 'Release\CosmicImport.exe'),
    [string] $Recipe = (Join-Path $PSScriptRoot '..\Samples\Games\Meridian\Assets\Game.library.json'),
    [string] $OutputDirectory = (& "$PSScriptRoot\Build\Path.ps1" Tests ("content-" + (Get-Date -Format 'yyyyMMdd-HHmmss'))),
    [ValidateRange(1,8)] [int[]] $Workers = @(1,4,8),
    [ValidateRange(1,20)] [int] $Repeat = 3,
    [ValidateRange(2,100)] [int] $Reads = 3
)
$ErrorActionPreference = 'Stop'
Set-StrictMode -Version Latest
$exe = (Get-Item -LiteralPath $Importer).FullName
$file = (Get-Item -LiteralPath $Recipe).FullName
if (!$Workers.Count -or @($Workers | Sort-Object -Unique).Count -ne $Workers.Count) {
    throw 'Supply one or more distinct worker counts.'
}
$root = (New-Item -ItemType Directory -Path $OutputDirectory).FullName
Get-FileHash -LiteralPath $exe,$file -Algorithm SHA256 |
    Select-Object Path,Hash | Export-Csv -NoTypeInformation -LiteralPath "$root\inputs.csv"

function Read-ContentMetrics([string] $Line) {
    $values = [ordered]@{}
    foreach ($pair in $Line.Split(' ')) {
        if ($pair -notmatch '^(\w+)=(.+)$') { continue }
        $key = $Matches[1]
        $value = $Matches[2]
        if ($key -eq 'blake3') { $values[$key] = $value }
        elseif ($key -eq 'ms') { $values[$key] = [double]::Parse($value,[cultureinfo]::InvariantCulture) }
        else { $values[$key] = [uint64]::Parse($value,[cultureinfo]::InvariantCulture) }
    }
    if ($values.blake3 -notmatch '^[0-9a-f]{64}$' -or $values.ms -le 0 -or
        $values.peakWorkingSet -le 0 -or $values.payloadBytes -le 0 -or
        $values.payloadBytes -gt $values.cookedBytes -or $values.geometryStreams -gt $values.meshes -or
        $values.pixelStreams -gt $values.materials) { throw "Invalid importer counters in $Line" }
    return $values
}

function Get-ContentMedian([double[]] $Values) {
    [array]::Sort($Values)
    $middle = $Values.Length -shr 1
    if ($Values.Length % 2) { return $Values[$middle] }
    return ($Values[$middle - 1] + $Values[$middle]) / 2
}

$packHash = $null
$digest = $null
$rows = foreach ($run in 1..$Repeat) {
    $order = $Workers.Clone()
    if (!($run % 2)) { [array]::Reverse($order) }
    foreach ($count in $order) {
        $base = "$root\run-$run-workers-$count"
        $pack = "$base.cpack"
        Write-Host "Measuring $count worker(s), run $run of $Repeat"
        & $exe cook $file $pack --workers $count --repeat $Reads 2>&1 | Out-File -LiteralPath "$base-cook.log" -Encoding utf8
        if ($LASTEXITCODE) { throw "Cook failed. See $base-cook.log" }
        $hash = (Get-FileHash -LiteralPath $pack -Algorithm SHA256).Hash
        if ($packHash -and $hash -ne $packHash) { throw "Non-identical packs. See $pack" }
        $packHash = $hash
        $packBytes = (Get-Item -LiteralPath $pack).Length
        & $exe check $pack --workers $count --repeat $Reads 2>&1 | Out-File -LiteralPath "$base-pack.log" -Encoding utf8
        if ($LASTEXITCODE) { throw "Pack check failed. See $base-pack.log" }
        foreach ($kind in 'Sources','Pack') {
            $log = if ($kind -eq 'Sources') { "$base-cook.log" } else { "$base-pack.log" }
            $lines = @(Get-Content -LiteralPath $log | Where-Object { $_.StartsWith("$kind ms=") })
            if ($lines.Count -ne $Reads) { throw "Unexpected number of readings in $log" }
            for ($i = 0; $i -lt $Reads; $i++) {
                $values = Read-ContentMetrics $lines[$i]
                if ($digest -and $values.blake3 -ne $digest) { throw "Source fingerprint changed in $log" }
                $digest = $values.blake3
                if ($kind -eq 'Pack') {
                    $probe = if ($i) { 32 } else { 0 }
                    if ($values.bytesRead -ne ($packBytes + $probe) -or $values.chartsBaked -or $values.imagesDecoded -or
                        ($i -and ($values.reusedMeshes -ne $values.meshes -or $values.reusedMaterials -ne $values.materials))) {
                        throw "Repeated import work or wrong length in $log"
                    }
                } elseif ($i -and ($values.reusedMeshes -ne $values.meshes -or
                         $values.reusedMaterials -ne $values.materials -or $values.chartsBaked -or $values.imagesDecoded)) {
                    throw "Unchanged source data was rebuilt in $log"
                }
                $values.Run = $run
                $values.Workers = $count
                $values.Stage = if (!$i) { "Open$kind" } else { "Reload$kind" }
                $values.Pass = $i + 1
                $values.PackBytes = $packBytes
                $values.PackSha256 = $hash
                [pscustomobject]$values
            }
        }
    }
}
$rows | Export-Csv -NoTypeInformation -LiteralPath "$root\readings.csv"
$summary = foreach ($count in $Workers) {
    foreach ($stage in 'OpenSources','ReloadSources','OpenPack','ReloadPack') {
        $series = @($rows | Where-Object { $_.Workers -eq $count -and $_.Stage -eq $stage })
        [pscustomobject]@{
            Workers = $count
            Stage = $stage
            Readings = $series.Count
            MedianMs = [math]::Round((Get-ContentMedian $series.ms),3)
            MaxMs = ($series.ms | Measure-Object -Maximum).Maximum
            ProcessPeakMiB = [math]::Round(($series.peakWorkingSet | Measure-Object -Maximum).Maximum / 1MB,2)
        }
    }
}
$summary | Export-Csv -NoTypeInformation -LiteralPath "$root\summary.csv"
Write-Host "All packs matched SHA-256 $packHash"
$summary | Format-Table -AutoSize
