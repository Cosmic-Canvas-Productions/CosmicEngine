# Verify loose gameplay reload with multi-level game state, a mixer, a
# checkpoint and a different artwork revision. Input is a generated fixture.
[CmdletBinding()]
param(
    [Parameter(Mandatory)][string]$Kit,
    [Parameter(Mandatory)][string]$Fixture,
    [Parameter(Mandatory)][string]$Output,
    [string]$OrbitChecks
)
Set-StrictMode -Version Latest
$ErrorActionPreference='Stop'
$root=[IO.Path]::GetFullPath($Output)
if (Test-Path -LiteralPath $root) { throw 'Choose a new artwork evidence directory.' }
$null=[IO.Directory]::CreateDirectory($root)
$bin=Join-Path $Kit 'bin'
$tools=(Get-Item -LiteralPath "$bin/Cosmic.Tools/release/Cosmic.Tools.exe").FullName
$player=(Get-Item -LiteralPath "$bin/Cosmic.Player/release/Cosmic.Player.exe").FullName
$game=Join-Path $root 'Preview'
Copy-Item -LiteralPath "$Fixture/First draft" -Destination $game -Recurse
$assets="$game/Assets"
$display="$Fixture/Game folder"
$manifest=Get-Content -LiteralPath "$display/Game.cosmicbuild" -Raw | ConvertFrom-Json
$variant=Join-Path $root 'Blue'
Copy-Item -LiteralPath "$assets" -Destination $variant -Recurse
$gltf="$variant/Source/Sail.gltf"
$source=Get-Content -LiteralPath $gltf -Raw | ConvertFrom-Json -AsHashtable
$source.materials[0].pbrMetallicRoughness.baseColorFactor=@(.02,.21,.92,1)
[IO.File]::WriteAllText($gltf,($source|ConvertTo-Json -Depth 20))
# A silent PCM fixture exercises loading, mixing and saving without an
# output device. All gameplay runs explicitly mute the playback device.
$wav=[IO.BinaryWriter]::new([IO.File]::Create("$root/Test.wav"))
try {
    $wav.Write([Text.Encoding]::ASCII.GetBytes('RIFF'))
    $wav.Write([int]1636)
    $wav.Write([Text.Encoding]::ASCII.GetBytes('WAVEfmt '))
    $wav.Write([int]16)
    $wav.Write([int16]1)
    $wav.Write([int16]1)
    $wav.Write([int]48000)
    $wav.Write([int]96000)
    $wav.Write([int16]2)
    $wav.Write([int16]16)
    $wav.Write([Text.Encoding]::ASCII.GetBytes('data'))
    $wav.Write([int]1600)
    $wav.Write([byte[]]::new(1600))
} finally { $wav.Dispose() }
[IO.File]::WriteAllText("$root/Bank.json",'{"cosmicAudio":1,"voices":4,"sounds":[{"id":"5","file":"Test.wav","name":"Channel"}]}')
& $tools --import-audio $game --source "$root/Bank.json"
if ($LASTEXITCODE) {throw 'Could not prepare the sound bank.'}
$checkpoint=[IO.Directory]::CreateDirectory("$root/Progress").FullName
$common=@('--scene',"$assets/Game.scene.json",'--library',"$assets/Game.library.json",
    '--scripts',"$display/Scripts/Game.dll",'--title','Crossing preview','--audio',"$assets/Audio/Game.caudio",
    '--raster','--size','384x216','--mute','--verify','--diagnostics','--pipeline-cache',"$root/Cache")
$save=@('--game-id',$manifest.id,'--checkpoint-directory',$checkpoint,'--use-save-profile')
function Run-Preview([string]$Name,[string[]]$Options) {
    $log=& $player @common @Options --capture "$root/$Name.png" 2>&1
    $message=$log -join [Environment]::NewLine
    [IO.File]::WriteAllText("$root/$Name.log",$message)
    if ($LASTEXITCODE -ne 0 -or $message -notmatch 'Headless replay matched' -or
        $message -notmatch 'Artwork reload enabled') { throw "$Name failed. $message" }
    return $message
}
$null=Run-Preview 'Control' @('--frames','5','--no-checkpoints')
foreach ($frame in 1,4) {
    [string[]]$options=if ($frame -eq 1) {@('--no-checkpoints')} else {$save}
    $name="Swap-$frame"
    $log=Run-Preview $name ($options+@('--frames','5','--apply-at',$frame,'--reload-from',"$variant/Game.library.json"))
    if ($log -notmatch "Asset reload .+ frame=$frame" -or $log -notmatch 'Library accepted digest=' -or
        $log -notmatch 'Game level id=27 tick=8 result=Entered' -or $log -notmatch 'Island data ready') {
        throw "Artwork did not survive the crossing. $log"
    }
    if ((Get-FileHash "$root/Control.png").Hash -eq (Get-FileHash "$root/$name.png").Hash) {
        throw 'The new artwork was not drawn.'
    }
}
$log=Run-Preview 'Resume' ($save+@('--frames','2','--apply-at','2','--reload-from',"$variant/Game.library.json"))
if ($log -notmatch 'Island progress restored' -or $log -notmatch 'Library accepted digest=') {
    throw "Artwork failed to reload in a restored level. $log"
}
if ($OrbitChecks) {
    & $OrbitChecks --artwork-check $game $gltf "$root/Studio"
    if ($LASTEXITCODE) {
        Get-ChildItem "$root/Studio" -Filter 'Failed.txt' -Recurse | ForEach-Object {Get-Content -LiteralPath $_.FullName}
        throw 'Studio artwork check failed.'
    }
}
Write-Output 'Verified artwork reload before and after travel, plus restart with audio and checkpoints.'
