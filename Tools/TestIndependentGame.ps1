# End-to-end evidence for a new game without publishing any sample project.
# Use an extracted trusted Studio kit and a new folder for the artifacts.
[CmdletBinding()]
param(
    [Parameter(Mandatory)][string]$Kit,
    [Parameter(Mandatory)][string]$Output,
    [switch]$Motion
)
Set-StrictMode -Version Latest
$ErrorActionPreference='Stop'
$root=[IO.Path]::GetFullPath($Output)
if (Test-Path -LiteralPath $root) { throw 'Choose an unused directory for the game and its evidence.' }
$null=[IO.Directory]::CreateDirectory($root)
$kit=(Get-Item -LiteralPath $Kit).FullName
$app=Join-Path $kit 'bin/Cosmic.Tools/release/Cosmic.Tools.exe'
$times=[ordered]@{}
function Invoke-GameCheck([string]$Step,[string]$File,[string[]]$Arguments,[int]$Expected=0) {
    $timer=[Diagnostics.Stopwatch]::StartNew()
    $output=& $File @Arguments 2>&1
    $status=$LASTEXITCODE
    $times[$Step]=[math]::Round($timer.Elapsed.TotalMilliseconds,2)
    $log=$output -join [Environment]::NewLine
    [IO.File]::WriteAllText("$root/$Step.log",$log)
    if ($status -ne $Expected -or $log -match 'Unhandled exception|Fatal error|VUID-') {
        throw "$Step exited $status. $log"
    }
    return $log
}
function Write-GameJson([string]$File,$Data) {
    [IO.File]::WriteAllText($File,($Data|ConvertTo-Json -Depth 40))
}
function Read-GameImage([string]$Path) {
    $pe=[Reflection.PortableExecutable.PEReader]::new([IO.File]::OpenRead($Path))
    try {
        $metadata=[Reflection.Metadata.PEReaderExtensions]::GetMetadataReader($pe)
        $module=$metadata.GetGuid($metadata.GetModuleDefinition().Mvid)
        if ($module -eq [guid]::Empty) {throw "Missing script module identity in $Path"}
        foreach ($entry in $pe.ReadDebugDirectory()) {
            if ($entry.Type -eq 'CodeView') {
                $symbols=$pe.ReadCodeViewDebugDirectoryData($entry).Path.Replace('\','/')
                if ($symbols -notlike '/_/gamebuild/*' -and $symbols -ne 'Game.pdb') {
                    throw "Build-specific path in script image. $symbols"
                }
            }
        }
        return [ordered]@{module=$module.ToString();sha256=(Get-FileHash -LiteralPath $Path).Hash}
    } finally { $pe.Dispose() }
}
function Build-GameImage([string]$Step,[string]$Folder) {
    $null=Invoke-GameCheck $Step $app @('--build-project-scripts',$Folder,'--trust-project')
    Read-GameImage "$Folder/bin/Release/net10.0/Game.dll"
}
$source=Join-Path $root 'Sail.gltf'
$project=Join-Path $root 'First draft'
$reviewed=Join-Path $root 'Published sources Ω'
$published=Join-Path $root 'Game folder'
$pilot=Join-Path $root 'External working directory'
$null=[IO.Directory]::CreateDirectory($pilot)
[IO.File]::WriteAllText($source,@'
{
  "asset":{"version":"2.0"},"scene":0,"scenes":[{"nodes":[0]}],
  "nodes":[{"mesh":0,"name":"Glider"}],
  "materials":[{"name":"Coral","pbrMetallicRoughness":{"baseColorFactor":[1,0.12,0.06,1],"metallicFactor":0}}],
  "meshes":[{"name":"Sail","primitives":[{"attributes":{"POSITION":0},"material":0}]}],
  "buffers":[{"uri":"Sail.bin","byteLength":36}],
  "bufferViews":[{"buffer":0,"byteLength":36}],
  "accessors":[{"bufferView":0,"componentType":5126,"count":3,"type":"VEC3","min":[-1,0,0],"max":[1,2,0]}]
}
'@)
$writer=[IO.BinaryWriter]::new([IO.File]::Create("$root/Sail.bin"))
try { foreach ($n in -1,0,0,1,0,0,0,2,0) {$writer.Write([single]$n)} } finally { $writer.Dispose() }
$created=Invoke-GameCheck 'Create' $app @('--create-project',$project,'--name','Night Crossing','--source',$source,
    '--size','32','--density','1') | ConvertFrom-Json
$assets="$project/Assets"
$null=[IO.Directory]::CreateDirectory("$assets/Levels")
$scene=Get-Content -LiteralPath "$assets/Game.scene.json" -Raw|ConvertFrom-Json -AsHashtable
$ship=$scene.objects|Where-Object {$_.ContainsKey('mesh')}|Select-Object -First 1
if (!$ship) {throw 'The glTF produced no mesh object.'}
$ship.scripts=@('713')
if ($Motion) {
    $scene.cosmicScene=6
    $ship.mesh.motion=@{kind='cloth';axis=@(0,-1,0);gravity=@(0,-9.81,0);wind=@(0,0,3.2);
        gust=.2;contacts=@(@{normal=@(0,0,1);offset=-.02},@{center=@(0,0,-.8);radius=.4})}
}
Write-GameJson "$assets/Game.scene.json" $scene
$ship.name='Beacon'
if ($Motion) {
    $ship.mesh.motion=@{kind='wind';axis=@(0,1,0);wind=@(3,0,-4);flexibility=.06;gust=.35}
}
Write-GameJson "$assets/Levels/27.scene.json" $scene
Write-GameJson "$assets/Game.levels.json" @{cosmicLevels=1;levels=@(@{id=27;name='Island'})}
[IO.File]::WriteAllText("$assets/Dialogue.txt",'Depart')
[IO.File]::WriteAllText("$assets/Arrival.txt",'Landfall')
[IO.File]::WriteAllBytes("$assets/Decisions.bin",[byte[]]@(1,8,27))
Write-GameJson "$assets/Game.data.json" @{cosmicData=1;files=@(
    @{source='Dialogue.txt';target='Locales/en/Begin.txt';bytes=6},
    @{source='Arrival.txt';target='Locales/en/End.txt';sha256=(Get-FileHash "$assets/Arrival.txt").Hash},
    @{source='Decisions.bin';target='Logic/Route.bin'})}
[IO.File]::WriteAllText("$project/Scripts/Crossing.cs",@'
using Cosmic;
using System.IO;
using System.Numerics;

[assembly: SaveOnExit(0)]

[Script(713)]
public sealed class Crossing : Behaviour,ISaveState,IReplayState
{
    private uint steps;
    private ulong credits;
    public ulong ReplayChecksum=>unchecked(credits*1000003+steps);
    private Matrix4x4 origin;
    public uint StateVersion=>1;
    public void WriteState(StateWriter writer)=>writer.Write(steps);
    public void ReadState(ref StateReader reader,uint version,ulong savedTick)
    {
        steps=reader.ReadUInt32();
        if (version!=1 || steps>savedTick) throw new InvalidDataException("Invalid checkpoint");
    }
    public override void OnStart(ScriptContext item)
    {
        // Vary private gameplay state in the test without changing the
        // assembly, checkpoint or transforms.
        credits=unchecked(item.ReplaySeed+(System.Environment.GetEnvironmentVariable("COSMIC_TEST_BALANCE")=="changed" ? 75UL : 20UL));
        origin=item.Local;
        bool start=item.Levels.Current==0;
        using var text=new StreamReader(item.OpenGameData(start ? "Locales/en/Begin.txt" : "Locales/en/End.txt"));
        using var route=item.OpenGameData("Logic/Route.bin");
        if (route.ReadByte()!=1 || route.ReadByte()!=8 || route.ReadByte()!=27 ||
            text.ReadToEnd()!=(start ? "Depart" : "Landfall"))
            throw new InvalidDataException("Incorrect game files");
        if (start) item.Log("Departure data ready");
        else if (item.IsRestoring) item.Log("Island progress restored");
        else item.Log("Island data ready");
    }
    public override void FixedUpdate(ScriptContext item)
    {
        steps++;
        item.Local=Matrix4x4.CreateRotationZ(.01f*steps)*origin;
        if (item.Levels.Current==0 && steps==8 && !item.Levels.TryEnter(27))
            throw new System.InvalidOperationException("No route to the island");
    }
}
'@)
# Replay identity follows the compiled code. A second checkout and an export
# have different working directories, but must produce the same image.
$file="$project/Scripts/Crossing.cs"
$baseline=Build-GameImage 'BuildOriginal' $project
$written=[IO.File]::GetLastWriteTimeUtc($file)
$sourceText=[IO.File]::ReadAllText($file)
try {
    [IO.File]::WriteAllText($file,$sourceText.Replace('20UL','21UL'))
    [IO.File]::SetLastWriteTimeUtc($file,$written)
    $changedImage=Build-GameImage 'BuildChanged' $project
    if ($changedImage.module -eq $baseline.module -or $changedImage.sha256 -eq $baseline.sha256) {
        throw 'A gameplay edit with unchanged file size and timestamp reused the old module.'
    }
} finally {
    [IO.File]::WriteAllText($file,$sourceText)
    [IO.File]::SetLastWriteTimeUtc($file,$written)
}
$restored=Build-GameImage 'BuildRestored' $project
# Model an earlier checkout without deleting the original association.
[IO.File]::Move("$project/Game.cosmicversion","$root/OriginalPin.json")
$code=(Get-FileHash -LiteralPath "$project/Scripts/Crossing.cs").Hash
$review=@($project,'--kit',$kit,'--destination',$reviewed)
$plan=Invoke-GameCheck 'Plan' $app (@('--plan-upgrade')+$review) | ConvertFrom-Json
$copy=Invoke-GameCheck 'Upgrade' $app (@('--upgrade-copy')+$review+@('--confirm',$plan.planId,'--trust-project')) | ConvertFrom-Json
if ($copy.status -ne 'published' -or $copy.result.projectId -ne $created.id -or
    $code -ne (Get-FileHash -LiteralPath "$project/Scripts/Crossing.cs").Hash -or
    $code -ne (Get-FileHash -LiteralPath "$reviewed/Scripts/Crossing.cs").Hash) {
    throw 'The verified copy lost project identity or authored code.'
}
$null=Invoke-GameCheck 'Export' $app @('--export-project',$reviewed,'--destination',$published)
$moved=Build-GameImage 'BuildAfterUpgrade' $reviewed
$shipped=Read-GameImage "$published/Scripts/Game.dll"
foreach ($candidate in $restored,$moved,$shipped) {
    if ($candidate.module -ne $baseline.module -or $candidate.sha256 -ne $baseline.sha256) {
        throw 'Unchanged game code produced a different script identity after restoring, moving or exporting.'
    }
}
if (Test-Path -LiteralPath "$published/Scripts/Game.pdb") {throw 'Export published a private symbol file.'}
$play="$published/Play.exe"
if ($Motion) {
    $build=Get-Content -LiteralPath "$published/Game.cosmicbuild" -Raw | ConvertFrom-Json
    if ($build.cosmicBuild -ne 8 -or $build.meshMotion.Count -ne 1 -or $build.meshMotion[0].instances -ne 1) {
        throw 'Two levels using the same mesh should share one reserved motion slot.'
    }
}
$common=@('--raster','--size','384x216','--mute','--verify','--diagnostics',
    '--pipeline-cache',"$root/Isolated.cache")
$progress="$root/Progress"
$null=[IO.Directory]::CreateDirectory($progress)
$save=@('--checkpoint-directory',$progress,'--use-save-profile')
$read=@('--checkpoint-directory',$progress,'--checkpoint-slot','0','--checkpoint-info')
Push-Location -LiteralPath $pilot
try {
    $inspected=Invoke-GameCheck 'Integrity' $play @('--verify-build')
    if ($inspected -notmatch 'Verified 1 additional levels') {throw "Missing second level. $inspected"}
    foreach ($pass in 'Cold','Warm') {
        $log=Invoke-GameCheck $pass $play ($common+@('--frames','1','--capture',"$root/$pass.png",
            '--trace',"$root/$pass.json",'--no-checkpoints'))
        if ($log -notmatch 'Departure data ready' -or $log -notmatch 'frames=1' -or
            $log -notmatch 'Headless replay matched') {throw "Incomplete first frame. $log"}
    }
    if ((Get-FileHash -LiteralPath "$root/Cold.png").Hash -ne (Get-FileHash -LiteralPath "$root/Warm.png").Hash) {
        throw 'Cold and warm launch drew different images.'
    }
    $entry=Invoke-GameCheck 'Travel' $play ($common+$save+@('--frames','5','--trace',"$root/Travel.json"))
    if ($entry -notmatch 'Game level id=27 tick=8 result=Entered' -or $entry -notmatch 'Island data ready' -or
        $entry -notmatch 'Headless replay matched') {throw "Failed to settle after travel. $entry"}
    $first=Invoke-GameCheck 'Saved' $play $read|ConvertFrom-Json
    if ($first.LevelId -ne '27' -or $first.Tick -ne '20' -or $first.Selected -ne '1' -or
        $first.Latest -ne $first.Selected -or $first.Recovered) {throw 'Wrong departure checkpoint.'}
    $resumeArgs=$common+@('--checkpoint-directory',$progress,'--checkpoint-slot','0','--resume-checkpoint')
    $trace="$root/From island Ω.replay"
    $record=Invoke-GameCheck 'RecordResume' $play ($resumeArgs+@('--seed','34567','--record',$trace,'--frames','31'))
    $repeat=Invoke-GameCheck 'ReplayResume' $play ($resumeArgs+@('--replay',$trace))
    foreach ($run in $record,$repeat) {
        if ($run -notmatch 'Replay checks=3 seed=34567 contributors=1 gameplay=[0-9a-f]+ startTick=20' -or
            $run -notmatch 'Headless replay matched .*tick 124') { throw "Resumed replay lost seed or checks. $run" }
    }
    $wrongSeed=Invoke-GameCheck 'ReplaySeed' $play ($resumeArgs+@('--seed','34568','--replay',$trace)) 1
    $missing=Invoke-GameCheck 'MissingStart' $play ($common+@('--no-checkpoints','--replay',$trace)) 1
    if ($wrongSeed -notmatch 'seed differs' -or $missing -notmatch 'starting checkpoint') {throw 'Expected seed and checkpoint refusals.'}
    $before=[Environment]::GetEnvironmentVariable('COSMIC_TEST_BALANCE','Process')
    try {
        $env:COSMIC_TEST_BALANCE='changed'
        $changed=Invoke-GameCheck 'GameplayChange' $play ($resumeArgs+@('--replay',$trace)) 1
        if ($changed -notmatch 'Replay diverged at tick 0' -or $changed -notmatch 'gameplay') {
            throw "A change to private credits did not fail at the start. $changed"
        }
    } finally { [Environment]::SetEnvironmentVariable('COSMIC_TEST_BALANCE',$before,'Process') }
    $afterReplay=Invoke-GameCheck 'StillReadOnly' $play $read|ConvertFrom-Json
    if ($afterReplay.Latest -ne $first.Latest -or $afterReplay.Tick -ne $first.Tick) {throw 'Replay wrote the user checkpoint.'}
    $resume=Invoke-GameCheck 'Continue' $play ($common+$save+@('--frames','2','--trace',"$root/Continue.json"))
    if ($resume -notmatch 'Island progress restored' -or $resume -notmatch 'Headless replay matched') {
        throw "The second process did not restore the island. $resume"
    }
    $second=Invoke-GameCheck 'Recovered' $play $read|ConvertFrom-Json
    if ($second.LevelId -ne '27' -or $second.Tick -ne '28' -or $second.Selected -ne '2' -or
        $second.Latest -ne $second.Selected -or $second.Recovered) {throw 'Unexpected restored progress.'}
    $replaced=Invoke-GameCheck 'ReplacedStart' $play ($resumeArgs+@('--replay',$trace)) 1
    if ($replaced -notmatch 'starting checkpoint') {throw "Changed checkpoint was accepted. $replaced"}
    Write-GameJson "$root/Evidence.json" ([ordered]@{
        project=$created.id;engine=$copy.result.contentId;code=$code;image=$shipped;changedImage=$changedImage
        clock='Process launch to exit in milliseconds. Cold starts with no per-game pipeline cache, warm reuses it.'
        milliseconds=$times;first=$first;second=$second
    })
    Write-Output ("Verified creation, upgrade, export, two launches, travel and recovery. "+($times|ConvertTo-Json -Compress))
} finally { Pop-Location }
