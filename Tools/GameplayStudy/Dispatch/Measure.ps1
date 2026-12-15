# Compare private copies of the same Switchyard scripts and their original
# game data. Each process can see just its own Switchyard.dll.
[CmdletBinding()]
param(
    [Parameter(Mandatory)][string]$Build,
    [Parameter(Mandatory)][string]$ManagedBin,
    [Parameter(Mandatory)][string]$Assets,
    [Parameter(Mandatory)][string]$Checks,
    [Parameter(Mandatory)][string]$OutputDirectory,
    [ValidateRange(1,12)][int]$Blocks=1,
    [ValidateRange(1,512)][int]$Rounds=64,
    [ValidateRange(1,6)][int]$Orders=6,
    [switch]$VerifyGame,
    [switch]$Render
)
Set-StrictMode -Version Latest
$ErrorActionPreference='Stop'
if(Test-Path -LiteralPath $OutputDirectory){throw 'Use a new report directory.'}
$out=(New-Item -ItemType Directory -Path $OutputDirectory).FullName
$test=Join-Path $ManagedBin 'Cosmic.Checks/release/Cosmic.Checks.dll'
$studio=Join-Path $ManagedBin 'Cosmic.Tools/release/Cosmic.Tools.dll'
$player=Join-Path $ManagedBin 'Cosmic.Player/release/Cosmic.Player.exe'
$original=Join-Path $ManagedBin 'Switchyard.Game/release/Switchyard.Game.dll'
$trace=Join-Path $Checks 'Express.creplay'
$pack=Join-Path $Checks 'Switchyard.cpack'
$scene=Join-Path $Assets 'Game.scene.json'
$cache=Join-Path $out 'Cache'
$variants=@('Systems','Query','Slots')
$games=@{}
$probes=@{}
$inputs=@($test,$studio,$original,$trace,$scene,$pack,(Join-Path $Assets 'Game.library.json'))
if($Render){$inputs+=$player}
foreach($id in $variants){
    $base=if($id -eq 'Systems'){'shipping/Release/Switchyard'}else{"Release/Switchyard$id"}
    $stem=Join-Path $Build $base
    $dir=(New-Item -ItemType Directory -Path "$out/$id").FullName
    $games[$id]=Join-Path $dir 'Switchyard.Game.dll'
    $probes[$id]=$stem+'Probe.exe'
    [IO.File]::Copy($original,$games[$id])
    [IO.File]::Copy($stem+'.dll',"$dir/Switchyard.dll")
    if((Get-FileHash $original).Hash -cne (Get-FileHash $games[$id]).Hash -or
       (Get-FileHash ($stem+'.dll')).Hash -cne (Get-FileHash "$dir/Switchyard.dll").Hash){
        throw 'Staging modified a module.'
    }
    $inputs+=@($games[$id],"$dir/Switchyard.dll",$probes[$id])
    if($VerifyGame){
        $run=(New-Item -ItemType Directory -Path "$dir/Checks").FullName
        dotnet $test --switchyard $Assets $games[$id] $studio $run *> "$dir/verify.log"
        if($LASTEXITCODE -or (Get-FileHash $trace).Hash -cne (Get-FileHash "$run/Express.creplay").Hash){
            Get-Content "$dir/verify.log" -Tail 10
            throw "Checkpoints, edits, MCP or replay failed on $id."
        }
    }
}
$hashes=Get-FileHash -LiteralPath $inputs
$hashes|Export-Csv "$out/Inputs.csv" -NoTypeInformation
# Every backend occupies each position twice and follows the other two
# equally often. Keep the order, raw observations and allocation counters.
$permutations='012','120','201','210','102','021'
$runNumber=0
$frame=$null
$world=$null
for($block=0;$block -lt $Blocks;++$block){
    foreach($order in $permutations[0..($Orders-1)]){
        foreach($index in $order.ToCharArray()){
            $id=$variants[[int][string]$index]
            $base="$out/$id/Run$runNumber"
            $native=[Math]::Max(16,$Rounds)
            & $probes[$id] $native "$base.csv" *> "$base-native.log"
            if($LASTEXITCODE){throw "Native allocation or simulation error in $base"}
            dotnet $test --switchyard-soak $Assets $games[$id] $trace $Rounds "$base.json" *> "$base-managed.log"
            if($LASTEXITCODE){
                Get-Content "$base-managed.log" -Tail 10
                throw "Managed simulation error in $base"
            }
            $image=''
            if($Render){
                & $player --scene $scene --library $pack --scripts $games[$id] --replay $trace --verify --validation --diagnostics --size 960x540 --pipeline-cache $cache --capture "$base.png" --profile scripts --profile-csv "$base-scripts.csv" --benchmark-csv "$base-frames.csv" *> "$base-player.log"
                $log=Get-Content "$base-player.log" -Raw
                if($LASTEXITCODE -or $log -notmatch 'ticks=2160 retries=0 droppedTicks=0 world=([a-f0-9]+)' -or
                   !$log.Contains('Validation errors: 0') -or !$log.Contains('Managed fixed callback bytes=0') -or
                   $log.Contains('VUID-')){
                    Get-Content "$base-player.log" -Tail 9
                    throw "Rendered trace failed in $base"
                }
                $image=(Get-FileHash "$base.png").Hash
                if(!$frame){$frame=$image;$world=$Matches[1]}
                if($frame -cne $image -or $world -cne $Matches[1]){throw 'Different final image or gameplay hash.'}
            }
            [pscustomobject]@{Run=$runNumber;Block=$block;Order=$order;Variant=$id;Rounds=$Rounds;Probe=$native;
                Image=$image;World=$world}|Export-Csv "$out/Results.csv" -Append -NoTypeInformation
            Write-Host "Finished run $runNumber with $id"
            ++$runNumber
        }
    }
}
foreach($entry in $hashes){
    if((Get-FileHash -LiteralPath $entry.Path).Hash -cne $entry.Hash){throw "Input changed $($entry.Path)"}
}
"Verified $runNumber runs, $($runNumber*$Rounds) play sessions and $($runNumber*$Rounds*2160) measured managed ticks."
