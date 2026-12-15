# Validate one recorded MeasureScripts directory. Return a row per trial,
# or each individual late tick in its original simulation order.
[CmdletBinding()]
param(
    [Parameter(Mandatory, Position=0)] [string] $Directory,
    [ValidateRange(1,1000)] [int] $TickHz = 120,
    [switch] $OnlyLate
)
Set-StrictMode -Version Latest
$ErrorActionPreference = 'Stop'
$limit = 1000.0/$TickHz
$trials = @(Import-Csv -LiteralPath (Join-Path $Directory 'trials.csv') | Where-Object Build -eq 'after')
if (!$trials.Count -or !$trials[0].PSObject.Properties['TraceHash']) {
    throw 'No tick traces. Run MeasureScripts.ps1 with -RecordTicks.'
}
$runs = @($trials | Group-Object Run | Sort-Object { [int]$_.Name })
if (@(Get-ChildItem -LiteralPath $Directory -File -Filter 'ticks-*.json').Count -ne $runs.Count) {
    throw "Wrong number of tick recordings in $Directory"
}
$round = 0
$results = foreach ($run in $runs) {
    ++$round
    $file = Join-Path $Directory "ticks-$round.json"
    $digest = (Get-FileHash -LiteralPath $file -Algorithm SHA256).Hash
    if ($run.Name -ne [string]$round -or ($run.Group | Where-Object TraceHash -ne $digest)) {
        throw "Tick recording hash or run number mismatch in $file"
    }
    $expected = @{}
    foreach ($row in $run.Group) {
        $key = "$($row.Layout)/$($row.Scripts)/$($row.Workers)"
        if ($expected.ContainsKey($key)) { throw "Duplicate tick trial $key" }
        $expected[$key] = $row
    }
    foreach ($trial in (Get-Content -LiteralPath $file -Raw | ConvertFrom-Json)) {
        $key = "$($trial.Layout)/$($trial.Scripts)/$($trial.Workers)"
        $row = $expected[$key]
        if (!$row -or $row.Ticks -ne '240' -or $trial.FirstTick -ne 25 -or
            $trial.Milliseconds.Count -ne 240 -or $trial.Workers -notin 1,4) {
            throw "Unexpected tick series $key in $file"
        }
        $expected.Remove($key)
        foreach ($count in $trial.Gen0,$trial.Gen1,$trial.Gen2) {
            if (($count -isnot [int] -and $count -isnot [long]) -or $count -lt 0) { throw "Invalid GC count in $file" }
        }
        $values = [double[]]::new(240)
        $late = 0
        for ($i = 0; $i -lt 240; ++$i) {
            $ms = $trial.Milliseconds[$i]
            if (($ms -isnot [double] -and $ms -isnot [long] -and $ms -isnot [int]) -or
                $ms -le 0 -or [double]::IsInfinity($ms) -or [double]::IsNaN($ms)) { throw "Invalid tick time in $file" }
            $values[$i] = $ms
            if ($ms -gt $limit) {
                ++$late
                if ($OnlyLate) {
                    [pscustomobject]@{
                        Run=$round; Layout=$trial.Layout; Scripts=$trial.Scripts; Workers=$trial.Workers
                        Tick=($trial.FirstTick+$i); Milliseconds=$ms
                        TrialGen0=$trial.Gen0; TrialGen1=$trial.Gen1; TrialGen2=$trial.Gen2
                    }
                }
            }
        }
        [array]::Sort($values)
        if ($values[119] -ne [double]$row.Median -or $values[227] -ne [double]$row.P95 -or
            $values[237] -ne [double]$row.P99 -or $values[239] -ne [double]$row.Worst) {
            throw "Tick statistics disagree for $key in $file"
        }
        if (!$OnlyLate) {
            [pscustomobject]@{
                Run=$round; Layout=$trial.Layout; Scripts=$trial.Scripts; Workers=$trial.Workers
                Samples=$values.Count; SamplesOver=$late; PeakMs=$values[239]
                Gen0=$trial.Gen0; Gen1=$trial.Gen1; Gen2=$trial.Gen2
            }
        }
    }
    if ($expected.Count) { throw "Incomplete tick recordings in $file" }
}
$results
