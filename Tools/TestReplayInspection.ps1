# Exercise the extracted kit independently of the bundled examples.
[CmdletBinding()]
param(
    [Parameter(Mandatory)][string]$Kit,
    [Parameter(Mandatory)][string]$StudioChecks,
    [Parameter(Mandatory)][string]$Output,
    [switch]$Render
)
Set-StrictMode -Version Latest
$ErrorActionPreference='Stop'
$root=[IO.Path]::GetFullPath($Output)
if (Test-Path -LiteralPath $root) { throw 'Choose an unused directory for recording checks.' }
$null=[IO.Directory]::CreateDirectory($root)
$kit=(Get-Item -LiteralPath $Kit).FullName
$app=Join-Path $kit 'bin/Cosmic.Tools/release/Cosmic.Tools.exe'
$launch=Join-Path $kit 'Project.ps1'
$fresh=Join-Path $root 'Wind Ω'
$created=& $app --create-project $fresh --name 'Wind' --template empty
if ($LASTEXITCODE) {throw "Project creation failed. $created"}
$id=($created | ConvertFrom-Json).id
$scene="$fresh/Assets/Game.scene.json"
$source=Get-Content -LiteralPath $scene -Raw | ConvertFrom-Json -AsHashtable
$source.objects[0].scripts=@('807')
[IO.File]::WriteAllText($scene,($source|ConvertTo-Json -Depth 40))
[IO.File]::WriteAllText("$fresh/Scripts/Wind.cs",@'
using Cosmic;
[Script(807)]
public class Wind : Behaviour, IReplayState
{
    [Observe(1)] public int Clock;
    [Observe(2)] public int Gust;
    [Observe(3)] public int Initial;
    public ulong ReplayChecksum => (ulong)(Clock+Gust+Initial);
    public override void OnStart(ScriptContext item) => Initial=(int)item.ReplaySeed;
    public override void FixedUpdate(ScriptContext item)
    {
        Clock=(int)item.Time.Tick;
        Gust+=(int)item.Move.X;
        item.Local.M41=Gust;
    }
}
'@)
& $launch -GameDirectory $fresh -BuildOnly
if ($LASTEXITCODE) {throw 'Build failed'}
$files=Join-Path $root 'Recordings'
& $StudioChecks --record-inspection $fresh $files
if ($LASTEXITCODE) {throw 'Could not record the inspection fixture.'}
$recording="$files/Project Ω.creplay"
$other="$files/Other.creplay"
$loose="$files/Loose.replay"
$truncated="$files/Truncated.replay"
$bytes=[IO.File]::ReadAllBytes($recording)
[IO.File]::WriteAllBytes($truncated,$bytes[0..1023])
$baseArgs=@('--scene',$scene,'--library',"$fresh/Assets/Game.library.json",
            '--scripts',"$fresh/bin/Release/net10.0/Game.dll")

$projectArgs=$baseArgs+@('--game-id',$id)
$watch=@('--observe','1','807')
$wrapper=@('-NoProfile','-File',$launch,'-GameDirectory',$fresh,'-Observe','-ObjectId','1','-Component','807')

function Invoke-RecordingCase([string]$Name,[string]$Command,[string[]]$Arguments,[string]$ExpectedError='') {
    $err="$root/$Name.err"
    $text=(& $Command @Arguments 2> $err) -join [Environment]::NewLine
    $exitCode=$LASTEXITCODE
    [IO.File]::WriteAllText("$root/$Name.log",$text)
    $diagnostic=[IO.File]::ReadAllText($err)
    if ($ExpectedError) {
        if (!$exitCode -or $text -or $diagnostic -notmatch $ExpectedError) {
            throw "$Name accepted bad input or failed for another reason. $text $diagnostic"
        }
    } elseif ($exitCode) {throw "$Name failed. $text $diagnostic"}
    return $text
}

function Assert-Reading([string]$Name,[string]$Text,[int]$Tick,[int]$Wind,[int]$Seed=237,[int]$End=65540) {
    $result=$Text|ConvertFrom-Json
    $trace=[IO.File]::ReadAllText("$root/$Name.err")
    if ($result.state.tick -ne "$Tick" -or $result.id -ne '1' -or $result.script -ne '807' -or
        $result.fields[0].value.integer -ne $Tick -or $result.fields[1].value.integer -ne $Wind -or
        $result.fields[2].value.integer -ne $Seed) {throw "$Name read the wrong gameplay state. $Text"}
    if ($Tick -eq $End) {
        if ($trace -notmatch "Replay matched 1 matrices at tick $End world=") {throw "$Name did not verify the end. $trace"}
    } elseif ($trace -notmatch "Replay at tick $Tick of $End\." -or $trace -match 'matched') {
        throw "$Name reported an incorrect partial replay. $trace"
    }
}

foreach ($point in @(0,0),@(65536,-1),@(65538,1),@(65540,-1)) {
    $tick,$wind=$point
    $name="Wrapper-$tick"
    $text=Invoke-RecordingCase $name pwsh ($wrapper+@('-Replay',$recording,'-AtTick',$tick))
    Assert-Reading $name $text $tick $wind
}
$text=Invoke-RecordingCase 'Cli' $app ($projectArgs+@('--replay',$recording,'--at-tick','65537')+$watch)
Assert-Reading 'Cli' $text 65537 0
$text=Invoke-RecordingCase 'End' $app ($projectArgs+@('--replay',$recording)+$watch)
Assert-Reading 'End' $text 65540 -1
$text=Invoke-RecordingCase 'Unbound' pwsh ($wrapper+@('-Replay',$loose))
Assert-Reading 'Unbound' $text 65540 -1
$text=Invoke-RecordingCase 'Legacy' pwsh ($wrapper+@('-Replay',"$files/Legacy.creplay"))
Assert-Reading 'Legacy' $text 8 0 0 8

$null=Invoke-RecordingCase 'Overrun' pwsh ($wrapper+@('-Replay',$recording,'-AtTick','65541')) 'ends at tick 65540'
$null=Invoke-RecordingCase 'PastDay' $app ($projectArgs+@('--replay',$recording,'--at-tick','10368001')+$watch) 'Supply a replay tick'
$null=Invoke-RecordingCase 'Foreign' pwsh ($wrapper+@('-Replay',$other)) 'another game'
$null=Invoke-RecordingCase 'MissingId' $app ($baseArgs+@('--replay',$recording)+$watch) 'another game'
$null=Invoke-RecordingCase 'EmptyId' $app ($baseArgs+@('--game-id',[guid]::Empty,'--replay',$recording)+$watch) 'nonempty'
$null=Invoke-RecordingCase 'Truncated' pwsh ($wrapper+@('-Replay',$truncated)) 'Invalid paged input recording'
$null=Invoke-RecordingCase 'Saves' $app ($projectArgs+@('--replay',$recording,
    '--checkpoint-directory',$root,'--checkpoint-slot','0','--resume-checkpoint')+$watch) 'checkpoint'
$config=& $launch -GameDirectory $fresh -McpConfig -Replay $recording -ReloadScripts | ConvertFrom-Json
$params=$config.mcpServers.cosmic.args
$index=[array]::IndexOf($params,'--game-id')
if ($index -lt 0 -or $params[$index+1] -ne $id) {throw 'The MCP launcher lost the project ID.'}
if ($config.mcpServers.cosmic.command -ne 'dotnet') {throw 'The MCP launcher changed the host.'}
& $StudioChecks --inspect-recording @params
if ($LASTEXITCODE) {throw 'The installed MCP configuration did not replay the game.'}
Write-Output 'Verified named, loose and legacy recordings, partial reads through tick 65,538, final verification at tick 65,540, and rejections for invalid seeks, IDs, files and save options.'

if ($Render) {
    $player="$kit/bin/Cosmic.Player/release/Cosmic.Player.exe"
    $clip="$root/Player.replay"
    $run=$projectArgs+@('--mute','--raster','--size','384x216','--verify','--no-checkpoints','--pipeline-cache',"$root/Cache")
    $record=Invoke-RecordingCase 'Player' $player ($run+@('--record',$clip,'--frames','2','--seed','237'))
    $null=Invoke-RecordingCase 'PlayerForeign' $player ($run+@('--replay',$other)) 'another game'
    $null=Invoke-RecordingCase 'PlayerMissingId' $player ($baseArgs+@('--replay',$clip,'--mute')) 'another game'
    $repeat=Invoke-RecordingCase 'Repeat' $player ($run+@('--replay',$clip))
    foreach ($log in $record,$repeat) {
        if ($log -notmatch 'Headless replay matched .*tick 8\b') {throw "Player failed independent replay. $log"}
    }
    $null=Invoke-RecordingCase 'PlayerUnowned' $app ($baseArgs+@('--replay',$clip)+$watch) 'another game'
    $text=Invoke-RecordingCase 'PlayerRead' pwsh ($wrapper+@('-Replay',$clip))
    Assert-Reading 'PlayerRead' $text 8 0 237 8
    Write-Output 'Verified a Player recording against the same project in the installed kit.'
}
