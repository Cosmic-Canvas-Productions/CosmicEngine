# Run a separate 512-tick startup session, then one uninterrupted scripted
# world per worker setting. Both raw traces use Stopwatch units.
[CmdletBinding()]
param(
    [string] $Checks = (& "$PSScriptRoot\Build\Path.ps1" Managed 'bin\Cosmic.Checks\release\Cosmic.Checks.dll'),
    [string] $OutputDirectory = (& "$PSScriptRoot\Build\Path.ps1" Tests ("script-soak-" + (Get-Date -Format 'yyyyMMdd-HHmmss'))),
    [ValidateRange(240,432000)] [int] $Ticks = 14400,
    [switch] $FourFirst,
    [switch] $RequireEveryTick
)
Set-StrictMode -Version Latest
$ErrorActionPreference = 'Stop'
$program = (Get-Item -LiteralPath $Checks).FullName
$folder = Split-Path -Parent $program
$root = (New-Item -ItemType Directory -Path $OutputDirectory).FullName
$files = foreach ($name in 'Cosmic.Checks.dll','Cosmic.dll','CosmicNative.dll','Orbit.dll') {
    Get-FileHash -LiteralPath (Join-Path $folder $name) -Algorithm SHA256
}
$files | Select-Object Path,Hash | Export-Csv -NoTypeInformation -LiteralPath "$root\binaries.csv"
$order = if ($FourFirst) { 4,1 } else { 1,4 }
foreach ($workers in $order) {
    Write-Host "Measuring $Ticks ticks with up to $workers workers"
    dotnet $program --script-soak $root $workers $Ticks 2>&1 | Out-File -LiteralPath "$root\run-$workers.log" -Encoding utf8
    if ($LASTEXITCODE) { throw "Simulation failed. Inspect $root\run-$workers.log" }
    foreach ($file in $files) {
        if ((Get-FileHash -LiteralPath $file.Path).Hash -ne $file.Hash) {
            throw "Binary changed during measurement $($file.Path)"
        }
    }
}

$late = [Collections.Generic.List[object]]::new()
$rows = foreach ($workers in $order) {
    $file = "$root\ticks-$workers.json"
    $record = Get-Content -LiteralPath $file -Raw | ConvertFrom-Json
    if ($record.Workers -ne $workers -or $record.FirstTick -ne 25 -or $record.LastTick -ne $Ticks+24 -or
        $record.Scripts -ne 8192 -or $record.Transforms -ne 65537 -or $record.Layout -ne 'Shuffled' -or
        $record.Authored -notmatch '^[0-9A-F]{64}$' -or $record.Played -notmatch '^[0-9A-F]{64}$' -or
        $record.Elapsed.Count -ne $Ticks -or $record.ThreadBytes -or $record.CallbackBytes -or
        $record.Frequency -le 0 -or $record.Total -le 0 -or
        $record.Gen0 -lt 0 -or $record.Gen1 -lt 0 -or $record.Gen2 -lt 0) { throw "Invalid report $file" }
    $hz = [long]$record.Frequency
    $startup = $record.Startup
    if ($startup.Elapsed.Count -ne 512 -or $startup.ThreadBytes -lt 0 -or $startup.CallbackBytes -lt 0 -or
        $startup.Gen0 -lt 0 -or $startup.Gen1 -lt 0 -or $startup.Gen2 -lt 0) { throw "Invalid startup report $file" }
    $startupMax = $startupSum = 0L
    $startupLate = 0
    foreach ($duration in $startup.Elapsed) {
        if ($duration -le 0) { throw "Invalid startup duration in $file" }
        $startupSum += $duration
        if ($duration -gt $startupMax) { $startupMax = $duration }
        if ($duration*120 -gt $hz) { ++$startupLate }
    }
    if ($startupSum -gt $startup.Total) { throw "Startup duration mismatch in $file" }
    $times = [long[]]$record.Elapsed
    $start = $late.Count
    $sum = 0L
    $streak = $longest = 0
    for ($i=0; $i -lt $Ticks; ++$i) {
        $duration = $times[$i]
        if ($duration -le 0) { throw "Invalid duration in $file" }
        $sum += $duration
        if ($duration*120 -gt $hz) {
            ++$streak
            if ($streak -gt $longest) { $longest = $streak }
            $late.Add([pscustomobject]@{
                Workers=$workers; Tick=$record.FirstTick+$i; Milliseconds=1000.0*$duration/$hz
            })
        } else { $streak = 0 }
    }
    if ($sum -gt $record.Total) { throw "Total duration mismatch in $file" }
    [array]::Sort($times)
    [pscustomobject]@{
        Workers=$workers; Ticks=$Ticks; Seconds=$record.Total/$hz
        MedianMs=1000.0*$times[[int][math]::Ceiling($Ticks*0.50)-1]/$hz
        P95Ms=1000.0*$times[[int][math]::Ceiling($Ticks*0.95)-1]/$hz
        P99Ms=1000.0*$times[[int][math]::Ceiling($Ticks*0.99)-1]/$hz
        P999Ms=1000.0*$times[[int][math]::Ceiling($Ticks*0.999)-1]/$hz
        PeakMs=1000.0*$times[-1]/$hz
        Late=$late.Count-$start; LongestStreak=$longest
        ThreadBytes=$record.ThreadBytes; CallbackBytes=$record.CallbackBytes
        Gen0=$record.Gen0; Gen1=$record.Gen1; Gen2=$record.Gen2
        StartupThreadBytes=$startup.ThreadBytes; StartupCallbackBytes=$startup.CallbackBytes
        StartupPeakMs=1000.0*$startupMax/$hz; StartupLate=$startupLate
        Authored=$record.Authored; Played=$record.Played; TraceHash=(Get-FileHash -LiteralPath $file).Hash
    }
}
if ($rows[0].Played -ne $rows[1].Played -or $rows[0].Authored -ne $rows[1].Authored) {
    throw 'One and four workers produced different transforms'
}
$rows | Export-Csv -NoTypeInformation -LiteralPath "$root\summary.csv"
if ($late.Count) { $late | Export-Csv -NoTypeInformation -LiteralPath "$root\late.csv" }
$rows | Format-Table Workers,Ticks,MedianMs,P95Ms,P99Ms,P999Ms,PeakMs,Late,LongestStreak -AutoSize
$rows | Format-Table Workers,StartupThreadBytes,StartupCallbackBytes,StartupPeakMs,StartupLate -AutoSize
Write-Host "Both worlds matched before play, at the end of play and after stop. Results in $root"
$lateStartup = $rows[0].StartupLate + $rows[1].StartupLate
if ($RequireEveryTick -and ($late.Count -or $lateStartup)) {
    throw "$($late.Count) steady and $lateStartup startup ticks exceeded the 120 Hz budget"
}
