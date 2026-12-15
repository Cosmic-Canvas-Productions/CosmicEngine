# Fresh process per trial. Each native store can start first, second or
# third under the same .NET and Cosmic binaries. One counted cell consists
# of a scripted update, publication to the hierarchy and all host overhead.
[CmdletBinding()]
param(
    [Parameter(Mandatory)][string]$Bin,
    [Parameter(Mandatory)][string]$OutputDirectory,
    [ValidateRange(1,16)][int]$Blocks=1,
    [ValidateSet(1,3,6)][int]$Orders=6,
    [ValidateRange(1024,65536)][int]$Count=65536,
    [ValidateRange(1,256)][int]$Warmup=64,
    [ValidateRange(2,3840)][int]$Ticks=192,
    [switch]$Profile
)
Set-StrictMode -Version Latest
$ErrorActionPreference='Stop'
if(($Count -band ($Count-1)) -or ($Ticks%2) -or ($Profile -and $Ticks -gt 256)){
    throw 'Use a power of two for actors, even ticks, and at most 256 profiled ticks.'
}
if(Test-Path -LiteralPath $OutputDirectory){throw 'Use a new report directory.'}
$bin=(Get-Item -LiteralPath $Bin).FullName
$app=Join-Path $bin 'Components.exe'
if(!(Test-Path -LiteralPath $app)){throw 'Build the component study first.'}
$out=(New-Item -ItemType Directory -Path $OutputDirectory).FullName
$programs=Get-ChildItem -LiteralPath $bin -File|Get-FileHash
$programs|Export-Csv "$out/Programs.csv" -NoTypeInformation
$check=if($Profile){'profile'}else{'audit'}
$ordersList='012','120','201','210','102','021'
$iteration=0
$identity=@{}
for($block=0;$block -lt $Blocks;++$block) {
    for($i=0;$i -lt $Orders;++$i) {
        $order=$ordersList[$i]
        for($step=0;$step -lt 4;++$step){
            $mode=($step+$i+$block)%4
            $cohorts=if(($mode+$i+$block)%2){3,0}else{0,3}
            foreach($offset in $cohorts){
                foreach($choice in $order.ToCharArray()){
                    $store=$offset+[int][string]$choice
                    $dir="$out/Run$iteration"
                    & $app $mode $store $Count $Warmup $Ticks $check $dir *> "$dir.log"
                    if($LASTEXITCODE){Get-Content "$dir.log" -Tail 10;throw "Validation failed in $dir"}
                    $data=Get-Content "$dir/Report.json" -Raw|ConvertFrom-Json
                    if($data.Source.Variant -ne $store -or $data.Source.Mode -ne $mode -or $data.Source.Count -ne $Count -or
                        $data.Destination -ne $offset+(($store+1)%3) -or !$data.Audit -or
                        $data.CallerBytes -ne 0 -or $data.CallbackBytes -ne 0 -or $data.RepeatCallbackBytes -ne 0 -or
                        $data.Repeat.Count -ne $Ticks/2 -or $data.Samples.Count -ne ($Warmup+$Ticks) -or
                        ($Profile -and $data.History.Count -ne $Ticks)){
                        throw "Incorrect plan, allocations, save checks or sample count in $dir"
                    }
                    $scene=(Get-FileHash -LiteralPath "$dir/Yard.scene.json").Hash
                    $hash=($scene,$data.Edit,$data.Mid,$data.End,$data.Payload,$data.SaveBytes,$data.Scripts,$data.Objects)-join ','
                    if(!$identity.ContainsKey($mode)){$identity[$mode]=$hash}
                    if($hash -cne $identity[$mode]){throw "Published poses or checkpoint changed in $dir"}
                    [pscustomobject]@{Run=$iteration;Block=$block;Order=$order;Mode=$mode;Store=$store;Workers=1+$offset;
                        Actors=$Count;Warmup=$Warmup;Ticks=$Ticks;Scene=$scene;World=$data.End;Payload=$data.Payload}|
                        Export-Csv "$out/Runs.csv" -NoTypeInformation -Append
                    "Passed $iteration $mode $store"
                    ++$iteration
                }
            }
        }
    }
}
foreach($entry in $programs){
    if((Get-FileHash -LiteralPath $entry.Path).Hash -cne $entry.Hash){throw "Changed input $($entry.Path)"}
}
"Verified $iteration processes with $($iteration*$Ticks) measured ticks and $($iteration*$Ticks/2) restored ticks."
