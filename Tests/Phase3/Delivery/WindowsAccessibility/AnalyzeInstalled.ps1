[CmdletBinding()]
param([Parameter(Mandatory)][string]$Run)
Set-StrictMode -Version Latest
$ErrorActionPreference="Stop"
$root=(Get-Item -LiteralPath $Run).FullName
$output="$root/Comparison.json"
if(Test-Path -LiteralPath $output){throw 'Use a fresh comparison folder.'}
function Measure-Distribution([double[]]$Values){
    [array]::Sort($Values)
    $n=$Values.Length
    if($n -eq 0){throw 'No timing samples.'}
    [pscustomobject]@{
        n=$n
        median=($Values[[int][math]::Floor(($n-1)/2)]+$Values[[int][math]::Floor($n/2)])/2
        p99=if($n -ge 100){$Values[[int][math]::Ceiling($n*.99)-1]}
        max=$Values[-1]
    }
}
$state=Get-Content -LiteralPath "$root/Status.json" -Raw |ConvertFrom-Json
$order=Get-Content -LiteralPath "$root/Runs.json" -Raw|ConvertFrom-Json
if($state.status -ne 'Completed' -or $state.runs -ne 4 -or ($order.trial -join ',') -ne '1,2,3,4' -or
    @($order|Where-Object host -ne 'Avalonia').Count -or @($order.scale|Select-Object -Unique).Count -ne 1){
    throw 'Expected four runs of the installed editor at one display scale.'
}
$result=[ordered]@{
    info=$state
    note='Four fresh Studio processes. Per process 20 warmups and 120 trials per gesture, 4 idle seconds, 30 Play warmups and 240 measured intervals. Pooled median and nearest-rank p99. Idle and memory use per-process values.'
}
$runs=$order
$raw=@(foreach($row in $runs){
    $path="$root/$($row.trial)-Avalonia/Samples/Raw.json"
    $data=Get-Content -LiteralPath $path -Raw|ConvertFrom-Json
    if($data.selections.Count -ne 120 -or $data.edits.Count -ne 120 -or $data.intervals.Count -ne 270) {throw 'Incomplete samples.'}
    $data
})
$summary=[ordered]@{}
foreach($group in 'selections','edits'){
    $events=@($raw|ForEach-Object {$_.$group})
    $summary[$group]=[ordered]@{
        uiMs=Measure-Distribution $events.UiMs
        arrivalMs=Measure-Distribution $events.ArrivalMs
        uiBytes=Measure-Distribution $events.Bytes
    }
}
$intervals=@($raw|ForEach-Object {$_.intervals[30..269]})
$summary.intervalsMs=Measure-Distribution $intervals
$summary.above25ms=@($intervals|Where-Object {$_ -gt 25}).Count
$summary.idlePercent=Measure-Distribution $runs.idlePercent
$summary.peakBytes=Measure-Distribution $runs.peakBytes
$summary.redraws=($runs|Measure-Object -Property redraws -Sum).Sum
$summary.drops=($runs|Measure-Object -Property dropped -Sum).Sum
$result.Avalonia=$summary
$result|ConvertTo-Json -Depth 9|Set-Content -LiteralPath $output -Encoding utf8
Get-Content -LiteralPath $output -Raw|ConvertFrom-Json|Select-Object -ExpandProperty info
