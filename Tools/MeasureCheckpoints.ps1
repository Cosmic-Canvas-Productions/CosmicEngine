# Verify gameplay snapshots and measure capture, disk access and startup
# separately. Supply a built Tools runtime or one from an extracted kit.
[CmdletBinding()]
param(
    [Parameter(Mandatory)] [string] $OutputDirectory,
    [string] $Runtime = (& "$PSScriptRoot\Build\Path.ps1" Managed 'bin\Cosmic.Tools\release'),
    [ValidateRange(1,65536)] [int[]] $Instances = @(1,1024,8192,65536),
    [ValidateRange(2,100)] [int] $Warmup = 4,
    [ValidateRange(1,1000)] [int] $Repeat = 30,
    [switch] $Reverse
)
$ErrorActionPreference='Stop'
Set-StrictMode -Version Latest
if (Test-Path -LiteralPath $OutputDirectory) {throw 'Use a new checkpoint measurement folder.'}
$bin=(Get-Item -LiteralPath $Runtime).FullName
$files=@("$bin/Cosmic.dll","$bin/CosmicNative.dll")
$before=@($files | ForEach-Object {Get-FileHash -LiteralPath $_})
$root=(New-Item -ItemType Directory -Path $OutputDirectory).FullName
$before | Export-Csv -LiteralPath "$root/Binaries.csv" -NoTypeInformation
$project=Join-Path $PSScriptRoot 'CheckpointStudy/Cosmic.CheckpointStudy.csproj'
$tools=(New-Item -ItemType Directory -Path "$root/Driver").FullName
$isolated=(New-Item -ItemType Directory -Path "$root/Packages").FullName
& dotnet build $project -c Release -m:1 --source $isolated --disable-build-servers -p:UseSharedCompilation=false --artifacts-path $tools "-p:CosmicRuntime=$bin"
if ($LASTEXITCODE) {throw 'Checkpoint study did not compile.'}
$app=(Get-Item -LiteralPath "$tools/bin/Cosmic.CheckpointStudy/release/Cosmic.CheckpointStudy.dll").FullName
function Assert-MeterFiles {
    foreach ($row in $before) {
        $copy=Join-Path (Split-Path -Parent $app) (Split-Path -Leaf $row.Path)
        if ((Get-FileHash -LiteralPath $row.Path).Hash -ne $row.Hash -or
            (Get-FileHash -LiteralPath $copy).Hash -ne $row.Hash) {throw "Runtime changed during study. $($row.Path)"}
    }
}
Assert-MeterFiles
$runs=@(foreach($n in ($Instances|Sort-Object -Unique)) {
    foreach($layout in ('ordered','striped')) {
        [pscustomobject]@{Instances=$n;Layout=$layout;Folder="$layout-$n"}
    }
})
if ($Reverse) { [array]::Reverse($runs) }
$verdict=@{}
foreach($run in $runs) {
    $out=Join-Path $root $run.Folder
    & dotnet $app $out $run.Instances $run.Layout $Warmup $Repeat
    if ($LASTEXITCODE) {throw "Continuation failed for $($run.Folder)"}
    $rows=@(Import-Csv -LiteralPath "$out/Samples.csv")
    if ($rows.Count -ne ($Warmup+$Repeat)*7) {throw 'Missing samples'}
    $worlds=($rows|Where-Object Phase -eq 'Restore').World -join ','
    if ($verdict.ContainsKey($run.Instances) -and $verdict[$run.Instances] -ne $worlds) {
        throw 'Equivalent script layouts produced different poses'
    }
    $verdict[$run.Instances]=$worlds
}
Assert-MeterFiles
function Get-SampleValue([double[]] $Values,[double] $Quantile) {
    return $Values[[int][Math]::Ceiling($Values.Length*$Quantile)-1]
}
$summary=foreach($run in $runs) {
    $rows=@(Import-Csv -LiteralPath (Join-Path $root "$($run.Folder)/Samples.csv") | Where-Object Warm -eq '0')
    foreach ($group in ($rows | Group-Object Phase)) {
        if ($group.Count -ne $Repeat) {throw "Wrong sample count for $($group.Name)"}
        $milliseconds=[double[]]$group.Group.Milliseconds
        $bytes=[double[]]$group.Group.ThreadBytes
        [Array]::Sort($milliseconds)
        [Array]::Sort($bytes)
        [pscustomobject]@{
            Layout=$run.Layout
            Instances=$run.Instances
            Phase=$group.Name
            SampleCount=$Repeat
            StoredBytes=$group.Group[0].StoredBytes
            MedianMs=Get-SampleValue $milliseconds .5
            P95Ms=Get-SampleValue $milliseconds .95
            MaxMs=$milliseconds[-1]
            MedianThreadBytes=Get-SampleValue $bytes .5
            MaximumThreadBytes=$bytes[-1]
            Gen2=($group.Group|Measure-Object -Sum Gen2).Sum
        }
    }
}
$summary | Export-Csv -LiteralPath "$root/Summary.csv" -NoTypeInformation -Encoding utf8
$summary | Format-Table -Property Layout,Instances,Phase,MedianMs,P95Ms,MaxMs,MedianThreadBytes,Gen2
Write-Host "Verified $($runs.Length) cases. Results in $root"
