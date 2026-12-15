# Run the same authored workload in separate processes. Rotate order between
# rounds. Keep the executable identity, setup costs and every frame sample.
[CmdletBinding()]
param(
    [Parameter(Mandatory)] [string] $Executable,
    [Parameter(Mandatory)] [string] $OutputDirectory,
    [ValidateRange(1,20)] [int] $Repeat = 3
)
$ErrorActionPreference = 'Stop'
Set-StrictMode -Version Latest
$exe = (Get-Item -LiteralPath $Executable).FullName
if (Test-Path -LiteralPath $OutputDirectory) { throw 'Choose a new scene study output folder.' }
$root = (New-Item -ItemType Directory -Path $OutputDirectory).FullName
$identity = (Get-FileHash -LiteralPath $exe -Algorithm SHA256).Hash
$stores = @('dense','parent','childof','cosmic','cosmic4')
$all = [System.Collections.Generic.List[object]]::new()
function Get-ScenePercentile($series, [double] $p) {
    $values = @($series | ForEach-Object { [double] $_ } | Sort-Object)
    [math]::Round($values[[math]::Ceiling($p*$values.Count)-1],4)
}
$setups = foreach ($round in 1..$Repeat) {
    for ($i = 0; $i -lt $stores.Length; ++$i) {
        $backend = $stores[($i+$round-1)%$stores.Length]
        Write-Host "Measuring $backend, round $round"
        $lines = @(& $exe $backend)
        if ($LASTEXITCODE -or $lines.Count -ne 482) { throw "$backend returned incomplete results." }
        $info = [ordered]@{ round=$round; sha256=$identity }
        foreach ($item in $lines[0].Split(' ')) {
            $name, $value = $item.Split('=')
            $info[$name] = $value
        }
        if ($info.backend -ne $backend -or $info.parts -ne 65536 -or $info.nodes -ne 81920 -or $info.workers -ne 4) {
            throw "$backend used different workload settings or worker count."
        }
        $timings = $lines | Select-Object -Skip 1
        $timings | Set-Content -LiteralPath "$root/$backend-$round.csv" -Encoding utf8
        foreach ($frame in ($timings | ConvertFrom-Csv)) {
            if ($frame.Backend -ne $backend) { throw "Unexpected backend in $backend-$round.csv" }
            $all.Add($frame)
        }
        [pscustomobject] $info
    }
}
$setups | Export-Csv -NoTypeInformation -LiteralPath "$root/setup.csv"
$summary = foreach ($backend in $stores) {
    $setup = @($setups | Where-Object backend -eq $backend)
    $samples = @($all | Where-Object Backend -eq $backend)
    foreach ($case in 'still','sparse','dense','reparent') {
        $rows = @($samples | Where-Object Case -eq $case)
        if ($rows.Count -ne 120*$Repeat) { throw "Missing $backend $case samples." }
        [pscustomobject]@{
            Backend = $backend
            Case = $case
            Samples = $rows.Count
            Changed = $rows[0].Changed
            PrivateMiB = [math]::Round((Get-ScenePercentile $setup.privateBytesDelta .5)/1MB,2)
            Tables = $setup[0].tables
            Build50 = Get-ScenePercentile $setup.buildMs .5
            Edit50 = Get-ScenePercentile $rows.EditMs .5
            Propagate50 = Get-ScenePercentile $rows.PropagateMs .5
            Extract50 = Get-ScenePercentile $rows.ExtractMs .5
            History50 = Get-ScenePercentile $rows.HistoryMs .5
            Total50 = Get-ScenePercentile $rows.TotalMs .5
            Total95 = Get-ScenePercentile $rows.TotalMs .95
            Total99 = Get-ScenePercentile $rows.TotalMs .99
            Worst = Get-ScenePercentile $rows.TotalMs 1
        }
    }
}
$summary | Export-Csv -NoTypeInformation -LiteralPath "$root/summary.csv"
$summary | Format-Table Backend,Case,Changed,PrivateMiB,Build50,Edit50,Propagate50,Extract50,Total50,Total95,Total99,Worst
