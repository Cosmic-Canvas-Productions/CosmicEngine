#Requires -Version 7.0
[CmdletBinding()]
param(
    [Parameter(Mandatory)] [string] $Reference,
    [Parameter(Mandatory)] [string] $Candidate,
    [Parameter(Mandatory)] [string] $OutputDirectory,
    [ValidateRange(1,16)] [int] $Repeat = 4,
    [ValidateRange(1,4096)] [int] $Warmup = 48,
    [ValidateRange(1,20000)] [int] $Ticks = 360
)
Set-StrictMode -Version Latest
$ErrorActionPreference = 'Stop'
if (Test-Path -LiteralPath $OutputDirectory) { throw 'Choose a new result directory.' }
$root = (New-Item -ItemType Directory -Path $OutputDirectory).FullName
$programs = [ordered]@{
    Before = (Get-Item -LiteralPath $Reference).FullName
    After = (Get-Item -LiteralPath $Candidate).FullName
}
$hashes = @(Get-FileHash -LiteralPath @($programs.Values))
$hashes | Select-Object Path,Hash | Export-Csv "$root/Binaries.csv" -NoTypeInformation
$scenes = 'roots','pairs','partial','sparse','chains','shuffled','isolated'
$keys = @{}
function Get-TransformMedian([double[]] $Data) {
    [Array]::Sort($Data)
    return ($Data[($Data.Count-1) -shr 1]+$Data[$Data.Count -shr 1])/2
}
function Invoke-TransformTrial($Side, $Scene, $Workers, $Round, $First) {
    $directory = "$Scene-$Workers-$Side-$Round"
    $folder = (New-Item -ItemType Directory -Path "$root/$directory").FullName
    $info = [Diagnostics.ProcessStartInfo]::new($programs[$Side])
    $info.WorkingDirectory = $folder
    $info.UseShellExecute = $false
    $info.CreateNoWindow = $true
    $info.RedirectStandardOutput = $info.RedirectStandardError = $true
    foreach ($arg in $Scene,$Workers,$Warmup,$Ticks) { $info.ArgumentList.Add([string]$arg) }
    $process = [Diagnostics.Process]::Start($info)
    try {
        $stdout = $process.StandardOutput.ReadToEndAsync()
        $stderr = $process.StandardError.ReadToEndAsync()
        if (!$process.WaitForExit(600000)) {
            $process.Kill()
            $process.WaitForExit()
            throw "Timed out in $directory"
        }
        $log = $stdout.GetAwaiter().GetResult() + $stderr.GetAwaiter().GetResult()
        [IO.File]::WriteAllText("$folder/Trial.log",$log)
        if ($process.ExitCode -or $log -notmatch "^$Scene workers=$Workers ticks=$Ticks world=([a-f0-9]+) allocations=0\s*$") {
            throw "Unexpected result in $directory"
        }
        $digest = $Matches[1]
    }
    finally { $process.Dispose() }
    $rows = @(Import-Csv -LiteralPath "$folder/Ticks.csv")
    if ($rows.Count -ne $Ticks) { throw "Missing samples in $directory" }
    $key = "$digest/$($rows.Changes -join ',')/$($rows.Affected -join ',')"
    if (!$keys.ContainsKey($Scene)) { $keys[$Scene] = $key }
    if ($keys[$Scene] -cne $key) { throw "Different final poses or change counts for $directory" }
    $tick = $Warmup
    foreach ($row in $rows) {
        ++$tick
        $total = [double]$row.TotalMs
        $parts = [double]$row.PrepareMs + [double]$row.ApplyMs
        if ([int]$row.Tick -ne $tick -or [int]$row.Allocations -ne 0 -or
            ![double]::IsFinite($total) -or ![double]::IsFinite($parts) -or
            $total -lt 0 -or [Math]::Abs($total-$parts) -gt .000002) {
            throw "Invalid sample in $directory at tick $tick"
        }
    }
    [pscustomobject]@{
        Scene = $Scene
        Workers = $Workers
        Round = $Round
        Binary = $Side
        First = $First
        Warmup = $Warmup
        Ticks = $Ticks
        PrepareMs = Get-TransformMedian $rows.PrepareMs
        ApplyMs = Get-TransformMedian $rows.ApplyMs
        MedianMs = Get-TransformMedian $rows.TotalMs
        Digest = $digest
        Directory = $directory
    } | Export-Csv "$root/Runs.csv" -NoTypeInformation -Append
    return $rows
}

$result = foreach ($scene in $scenes) {
    foreach ($workers in 1,4) {
        Write-Host "Checking $scene with $workers workers"
        $samples = @{ Before = [Collections.Generic.List[object]]::new()
                      After  = [Collections.Generic.List[object]]::new() }
        for ($round = 1; $round -le $Repeat; ++$round) {
            $order = if ($round % 2) { 'Before','After' } else { 'After','Before' }
            foreach ($side in $order) {
                $rows = @(Invoke-TransformTrial $side $scene $workers $round ($order[0] -eq $side))
                $samples[$side].AddRange($rows)
            }
        }
        foreach ($side in 'Before','After') {
            $rows = $samples[$side]
            $times = [double[]]$rows.TotalMs
            if ($times.Count -ne $Repeat*$Ticks) { throw "Incomplete series for $scene" }
            [Array]::Sort($times)
            [pscustomobject]@{
                Scene = $scene
                Workers = $workers
                Binary = $side
                Ticks = $times.Count
                Changes = Get-TransformMedian $rows.Changes
                Affected = Get-TransformMedian $rows.Affected
                PrepareMs = Get-TransformMedian $rows.PrepareMs
                ApplyMs = Get-TransformMedian $rows.ApplyMs
                MedianMs = Get-TransformMedian $times
                P95Ms = $times[[Math]::Ceiling($times.Count*.95)-1]
                P99Ms = $times[[Math]::Ceiling($times.Count*.99)-1]
                MaxMs = $times[-1]
                OverBudget = @($times.Where({ $_ -gt 1000/120 })).Count
                Allocations = ($rows.Allocations | Measure-Object -Sum).Sum
            }
        }
    }
}
if (Compare-Object $hashes (Get-FileHash -LiteralPath @($programs.Values)) -Property Path,Hash) {
    throw 'A benchmark executable changed during the comparison.'
}
$result | Export-Csv -LiteralPath "$root/Summary.csv" -NoTypeInformation
$result | Format-Table Scene,Workers,Binary,PrepareMs,ApplyMs,MedianMs,P99Ms,MaxMs,OverBudget
Write-Host "Verified poses and update counts in $root"
