# Run on an idle machine after BuildPhysics.ps1 -Configuration Release.
[CmdletBinding()]
param(
    [string] $Probe = (& "$PSScriptRoot\Build\Path.ps1" Physics 'Release\CosmicPhysicsProbe.exe'),
    [string] $OutputDirectory = (& "$PSScriptRoot\Build\Path.ps1" Tests ("PhysicsTiming-" + (Get-Date -Format 'yyyyMMdd-HHmmss'))),
    [ValidateRange(1,16384)] [int[]] $Bodies = @(256,1024),
    [ValidateRange(1,16)] [int[]] $Workers = @(1,2,4),
    [ValidateSet('rolling','stack','rest')] [string[]] $Workloads = @('rolling','stack','rest'),
    [ValidateRange(1,100000)] [int] $Ticks = 480,
    [ValidateRange(1,20)] [int] $Repeat = 3
)
$ErrorActionPreference = 'Stop'
Set-StrictMode -Version Latest
$app = (Get-Item -LiteralPath $Probe).FullName
if (!$Bodies.Count -or !$Workers.Count -or !$Workloads.Count) { throw 'Empty test matrix.' }
if (Test-Path -LiteralPath $OutputDirectory) { throw 'Choose a new timing output directory.' }
$out = (New-Item -ItemType Directory -Path $OutputDirectory).FullName
$binary = Get-FileHash -LiteralPath $app
$binary | Select-Object Path,Hash | Export-Csv -NoTypeInformation -LiteralPath "$out\Binary.csv"

# Keep each workload in a separate process, reverse the sweep on alternate
# passes and compare every tick to the first worker count that completed.
$plans = @(foreach ($mode in $Workloads) {
    foreach ($count in $Bodies) {
        foreach ($threads in $Workers) {
            [pscustomobject]@{Workload=$mode.ToLowerInvariant(); Bodies=$count; Workers=$threads}
        }
    }
})
$runs = @(foreach ($iteration in 1..$Repeat) {
    if ($iteration -gt 1) { [Array]::Reverse($plans) }
    foreach ($plan in $plans) {
        $mode = $plan.Workload
        $count = $plan.Bodies
        $threads = $plan.Workers
        $label = "$mode-$count-$threads-$iteration"
        Write-Host "Measuring $label"
        & $app $count $threads $mode $Ticks "$out\$label.csv" *> "$out\$label.log"
        if ($LASTEXITCODE) { throw "Failed physics trial. See $out\$label.log" }
        $summary = Select-String -LiteralPath "$out\$label.log" -Pattern '^Mode='
        $values = @{}
        foreach ($pair in $summary.Line.Split(' ')) {
            $name,$value = $pair.Split('=')
            $values[$name] = $value
        }
        if ($values.Mode -ne $mode -or [int]$values.Bodies -ne $count -or [int]$values.Workers -ne $threads -or
            [int]$values.Steps -ne 180+$Ticks -or [long]$values.Cpp -or [long]$values.Jolt -or
            [long]$values.Bytes -or [long]$values.Spills -or [long]$values.Upstream) {
            throw "Unexpected workload, allocation or spill in $label"
        }
        [pscustomobject]@{
            Trial=$label; Workload=$mode; Bodies=$count; Workers=$threads; Repeat=$iteration
            OpenMs=$values.OpenMs; Ticks=$Ticks; MedianNs=$values.MedianNs; P99Ns=$values.P99Ns; MaxNs=$values.MaxNs
            Late=$values.Late; Contacts=$values.Contacts; ScratchBytes=$values.Peak; World=$values.World
        }
    }
})
if ((Get-FileHash -LiteralPath $app).Hash -ne $binary.Hash) { throw 'Physics probe changed during measurement.' }
$runs | Export-Csv -LiteralPath "$out\Runs.csv" -NoTypeInformation

$results = @(foreach ($set in $runs | Group-Object Workload,Bodies) {
    $reference = $null
    foreach ($group in $set.Group | Group-Object Workers) {
        $samples = [Collections.Generic.List[long]]::new()
        $late = 0
        foreach ($row in $group.Group) {
            $trace = @(Import-Csv -LiteralPath "$out\$($row.Trial).csv")
            if ($trace.Count -ne 180+$Ticks -or $trace[-1].Digest -ne $row.World) { throw "Bad trial $($row.Trial)" }
            if (!$reference) { $reference = $trace }
            $times = [Collections.Generic.List[long]]::new()
            $over = 0
            $events = 0L
            for ($i=0; $i -lt $trace.Count; ++$i) {
                $sample = $trace[$i]
                $events += [long]$sample.Contacts
                if ([int]$sample.Tick -ne $i+1 -or [int]$sample.Measured -ne [int]($i -ge 180) -or
                    [long]$sample.Nanoseconds -lt 0 -or [long]$sample.NewCalls -or [long]$sample.NewBytes -or
                    [long]$sample.JoltCalls -or [long]$sample.JoltBytes -or $sample.Digest -ne $reference[$i].Digest -or
                    $sample.Active -ne $reference[$i].Active -or $sample.Contacts -ne $reference[$i].Contacts) {
                    throw "Mismatched physics result in $($row.Trial) at tick $($i+1)"
                }
                if ($i -lt 180) { continue }
                $times.Add([long]$sample.Nanoseconds)
                if ([long]$sample.Nanoseconds -gt 8333333) { ++$over }
            }
            $times.Sort()
            $p99 = [int][Math]::Ceiling($Ticks*0.99)-1
            if ($events -ne [long]$row.Contacts -or $over -ne [int]$row.Late -or
                $times[$Ticks -shr 1] -ne [long]$row.MedianNs -or $times[$p99] -ne [long]$row.P99Ns -or
                $times[$Ticks-1] -ne [long]$row.MaxNs) { throw "Incorrect summary $($row.Trial)" }
            $late += $over
            $samples.AddRange($times)
        }
        if ($samples.Count -ne $Ticks*$Repeat) { throw 'Incomplete worker sweep.' }
        $samples.Sort()
        $n = $samples.Count
        $mid = $n -shr 1
        $p99 = [int][Math]::Ceiling($n*0.99)-1
        $first = $group.Group[0]
        [pscustomobject]@{
            Workload=$first.Workload; Bodies=$first.Bodies; Workers=$first.Workers; Ticks=$n
            MedianMs=($samples[$mid]+$samples[($n-1) -shr 1])/2e6
            P99Ms=$samples[$p99]/1e6; MaxMs=$samples[$n-1]/1e6; Late=$late
            World=$first.World
        }
    }
})
$results | Export-Csv -LiteralPath "$out\Summary.csv" -NoTypeInformation
$results | Format-Table -AutoSize
Write-Host "Verified all $($runs.Count) runs, including the first 180 steps of each process. See $out"
