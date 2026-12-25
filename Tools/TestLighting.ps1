# Cross-check full and indexed export admission with authored and mesh lights.
[CmdletBinding()]
param(
    [Parameter(Mandatory)][string]$Tools,
    [Parameter(Mandatory)][string]$Output,
    [string]$OrbitChecks,
    [switch]$Render
)
Set-StrictMode -Version Latest
$ErrorActionPreference='Stop'
$app=(Get-Item -LiteralPath $Tools).FullName
$root=[IO.Path]::GetFullPath($Output)
if (Test-Path -LiteralPath $root) { throw 'Choose a new lighting evidence directory.' }
$null=[IO.Directory]::CreateDirectory($root)
$game="$root/Stage"
$scene="$game/Assets/Game.scene.json"
$body="$game/Assets/Game.library.json"
# The two sections share positions and have independent luminous materials.
$points=@(-1,-1,-1, 1,-1,-1, 1,1,-1, -1,1,-1,-1,-1,1, 1,-1,1, 1,1,1, -1,1,1)
$indices=@(4,5,6,4,6,7, 0,3,2,0,2,1, 1,2,6,1,6,5,
           0,4,7,0,7,3, 3,7,6,3,6,2, 0,1,5,0,5,4)
$writer=[IO.BinaryWriter]::new([IO.File]::Create("$root/Shape.bin"))
try {
    foreach ($value in $points) {$writer.Write([single]$value)}
    foreach ($value in $indices) {$writer.Write([uint16]$value)}
} finally { $writer.Dispose() }
$source="$root/Light box.gltf"
[IO.File]::WriteAllText($source,@'
{
  "asset":{"version":"2.0"},"scene":0,"scenes":[{"nodes":[0,1]}],
  "extensionsUsed":["KHR_lights_punctual"],
  "extensions":{"KHR_lights_punctual":{"lights":[{"type":"point","name":"Fill","intensity":2}]}},
  "nodes":[{"mesh":0,"name":"Lantern"},{"name":"Fill","translation":[0,3,2],
     "extensions":{"KHR_lights_punctual":{"light":0}}}],
  "buffers":[{"uri":"Shape.bin","byteLength":168}],
  "bufferViews":[{"buffer":0,"byteLength":96},{"buffer":0,"byteOffset":96,"byteLength":72}],
  "accessors":[{"bufferView":0,"count":8,"componentType":5126,"type":"VEC3","min":[-1,-1,-1],"max":[1,1,1]},
    {"bufferView":1,"count":18,"componentType":5123,"type":"SCALAR"},
    {"bufferView":1,"byteOffset":36,"count":18,"componentType":5123,"type":"SCALAR"}],
  "materials":[{"name":"Hot","pbrMetallicRoughness":{"baseColorFactor":[1,0,0,1]}},
    {"name":"Cold","pbrMetallicRoughness":{"baseColorFactor":[0,0,1,1]}}],
  "meshes":[{"name":"Panels","primitives":[{"attributes":{"POSITION":0},"indices":1,"material":0},
    {"attributes":{"POSITION":0},"indices":2,"material":1}]}]
}
'@)
$null=& $app --create-project $game --name 'Studio lamps' --source $source --size 32 --density 0
if ($LASTEXITCODE) {throw 'Failed to create a two-sided light.'}
$doc=Get-Content -LiteralPath $scene -Raw | ConvertFrom-Json -AsHashtable
$library=Get-Content -LiteralPath $body -Raw | ConvertFrom-Json -AsHashtable
$lamp=$doc.objects|Where-Object {$_.ContainsKey('light')}|Select-Object -First 1
$cube=$doc.objects|Where-Object {$_.ContainsKey('mesh')}|Select-Object -First 1
if (!$lamp -or !$cube -or $cube.mesh.materials.Count -ne 2) {throw 'Missing the point light or the two material slots.'}
foreach ($m in $library.sources[0].materials) { $m.surface=@{model='emitter';nits=300} }
[IO.File]::WriteAllText($body,($library|ConvertTo-Json -Depth 30))
$cube.scripts=@('89212')
[IO.File]::WriteAllText("$game/Scripts/Reveal.cs",@'
using Cosmic;
[Script(89212)]
public sealed class Reveal : Behaviour
{
    public override void OnStart(ScriptContext item) { item.Visible=false; }
    public override void FixedUpdate(ScriptContext item)
    {
        if (item.GameTick!=6) return;
        item.Visible=true;
        item.Log("Panels visible");
    }
}
'@)
$shape=$doc|ConvertTo-Json -Depth 30
function Test-LightBudget([string]$Case,[int]$Explicit,[switch]$Indexed,[switch]$Shared,[switch]$Pooled) {
    $target="$root/$Case"
    $edit=$shape|ConvertFrom-Json -AsHashtable
    $serial=[int]$edit.lastId
    for ($i=1;$i -lt $Explicit;$i++) {
        $more=($lamp|ConvertTo-Json -Depth 20)|ConvertFrom-Json -AsHashtable
        $serial++
        $more.id="$serial"
        $more.local[12]=$i/5.0
        $edit.objects+=$more
    }
    if ($Pooled) {
        $panel=$edit.objects|Where-Object {$_.ContainsKey('mesh')}|Select-Object -First 1
        $panel.scripts=@('89213')
        # A pool owns root visibility. Exercise its actual activation path,
        # with two separate instances and all four emissive material slots.
        $controller=$edit.objects|Where-Object {$_.ContainsKey('light')}|Select-Object -First 1
        $controller.scripts=@('89214')
        $controller.scriptFields=@(@{script='89214';id=1;type='object';value=$panel.id})
        [IO.File]::WriteAllText("$game/Scripts/PooledPanel.cs",@'
using Cosmic;
using System.Numerics;
[Script(89213,PoolSize=2)]
public sealed class PooledPanel : Behaviour {}
[Script(89214)]
public sealed class ActivatePanels : Behaviour
{
    [Expose(1)] public ObjectReference Panels;
    public override void FixedUpdate(ScriptContext item)
    {
        if (item.GameTick==6 &&
            (!item.Spawns.TrySpawn(Panels,new(-1.1f,0,0),Quaternion.Identity,out _) ||
             !item.Spawns.TrySpawn(Panels,new(1.1f,0,0),Quaternion.Identity,out _)))
            throw new System.InvalidOperationException("Failed to activate both panel instances");
        if (item.GameTick!=7) return;
        if (!item.Spawns.TryGetStats(Panels,out var pool) || pool.Active!=2)
            throw new System.InvalidOperationException("A pooled panel is missing");
        item.Log("Panels visible");
    }
}
'@)
    }
    if ($Shared) {
        $panel=$edit.objects|Where-Object {$_.ContainsKey('mesh')}|Select-Object -First 1
        $panel.mesh.materials[1]=$panel.mesh.materials[0]
    }
    $edit.lastId="$serial"
    [IO.File]::WriteAllText($scene,($edit|ConvertTo-Json -Depth 30))
    if ($OrbitChecks -and !$Indexed) {
        & $OrbitChecks --light-check $game "$root/Review-$Case" $Case
        if ($LASTEXITCODE) {
            Get-ChildItem "$root/Review-$Case" -Recurse -Filter Failed.txt | ForEach-Object {Get-Content -LiteralPath $_.FullName}
            throw "Studio failed build review for $Case."
        }
    }
    $argsList=@('--export-project',$game,'--destination',$target)
    if ($Indexed) {$argsList+='--stream'}
    $output=& $app @argsList 2>&1
    $status=$LASTEXITCODE
    [IO.File]::WriteAllText("$root/$Case.log",($output -join [Environment]::NewLine))
    if ($status -ne 0) {throw "$Case export failed. $output"}
    $play="$target/Play.exe"
    $inspect=& $play --verify-build 2>&1
    if ($LASTEXITCODE) {throw "$Case inspection failed. $inspect"}
    if ($Render) {
        foreach ($n in 1,2) {
            $frame=& $play --no-checkpoints --raster --verify --validation --mute --diagnostics --pipeline-cache "$root/Cache" --frames $n --size 320x180 --capture "$root/$Case-$n.png" 2>&1
            if ($LASTEXITCODE -ne 0 -or "$frame" -notmatch 'Headless replay matched' -or
                ("$frame" -match 'Panels visible') -ne ($n -eq 2) -or "$frame" -match 'VUID-') {
                throw "$Case failed at frame $n. $frame"
            }
        }
        if ((Get-FileHash "$root/$Case-1.png").Hash -eq (Get-FileHash "$root/$Case-2.png").Hash) {
            throw "$Case never displayed the revealed panels."
        }
    }
    Write-Output "Verified $Case."
}
Test-LightBudget 'Separate' 62
Test-LightBudget 'Shared' 63 -Shared
Test-LightBudget 'PageBoundary' 63
Test-LightBudget 'Explicit' 65
Test-LightBudget 'Indexed' 62 -Indexed
Test-LightBudget 'IndexedMultiple' 257 -Indexed
Test-LightBudget 'Pooled' 61 -Pooled
