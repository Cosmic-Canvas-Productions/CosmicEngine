# Verify automatic framing, explicit camera selection and independent projections
# against pixels produced by an exported game. No example assets are required.
[CmdletBinding()]
param(
    [Parameter(Mandatory)][string]$Tools,
    [Parameter(Mandatory)][string]$Output,
    [switch]$Reference
)
Set-StrictMode -Version Latest
$ErrorActionPreference='Stop'
$app=(Get-Item -LiteralPath $Tools).FullName
$root=[IO.Path]::GetFullPath($Output)
if (Test-Path -LiteralPath $root) { throw 'Choose a new camera evidence directory.' }
$null=[IO.Directory]::CreateDirectory($root)
Add-Type -AssemblyName System.Drawing
$source="$root/Signal.gltf"
$writer=[IO.BinaryWriter]::new([IO.File]::Create("$root/Panel.bin"))
try {
    foreach ($value in -1,-1,0, 1,-1,0, 1,1,0, -1,1,0) { $writer.Write([single]$value) }
    foreach ($value in 0,1,2, 0,2,3) { $writer.Write([uint16]$value) }
} finally { $writer.Dispose() }
function New-CameraProject([string]$Name,[string]$Scale) {
    $game="$root/$Name"
    [IO.File]::WriteAllText($source,@"
{
  "asset":{"version":"2.0"},"scene":0,"scenes":[{"nodes":[0]}],
  "nodes":[{"mesh":0,"name":"Signal","scale":[$Scale,$Scale,$Scale]}],
  "buffers":[{"uri":"Panel.bin","byteLength":60}],
  "bufferViews":[{"buffer":0,"byteLength":48},{"buffer":0,"byteOffset":48,"byteLength":12}],
  "accessors":[{"bufferView":0,"count":4,"componentType":5126,"type":"VEC3","min":[-1,-1,0],"max":[1,1,0]},
    {"bufferView":1,"count":6,"componentType":5123,"type":"SCALAR"}],
  "materials":[{"name":"Beacon","pbrMetallicRoughness":{"baseColorFactor":[1,0,0,1]}}],
  "meshes":[{"name":"Lamp","primitives":[{"attributes":{"POSITION":0},"indices":1,"material":0}]}]
}
"@)
    $log=& $app --create-project $game --name $Name --source $source --size 32 --density 0 2>&1
    if ($LASTEXITCODE) {throw "Unable to import $Name. $log"}
    $body="$game/Assets/Game.library.json"
    $library=Get-Content -LiteralPath $body -Raw | ConvertFrom-Json -AsHashtable
    $library.sources[0].materials[0].surface=@{model='emitter';nits=200}
    [IO.File]::WriteAllText($body,($library|ConvertTo-Json -Depth 30))
    return $game
}
function Test-CameraGame([string]$Game,[string]$Case,[switch]$Split) {
    $target="$root/Build-$Case"
    $log=& $app --export-project $Game --destination $target 2>&1
    if ($LASTEXITCODE) {throw "Cannot export $Case. $log"}
    foreach ($conflict in @(
        @{Modes=@('--rays','off'); Expect='Surface GI requires rays'},
        @{Modes=@('--rays','software','--path-trace'); Expect='real-time lighting only'}
    )) {
        $incompatible=$conflict.Modes
        $result=& "$target/Play.exe" @incompatible --gi cache --mute --no-checkpoints --frames 1 2>&1
        if ($LASTEXITCODE -ne 1 -or "$result" -notmatch $conflict.Expect) {
            throw "$Case failed to reject incompatible surface lighting arguments. $result"
        }
    }
    $modes=if ($Reference) {'Raster','Reference'} else {'Raster'}
    foreach ($mode in $modes) {
        $path="$root/$Case-$mode"
        $switches=if ($mode -eq 'Reference') { @('--rays','software','--path-trace') } else { @('--rays','off') }
        $log=& "$target/Play.exe" @switches --frames 2 --verify --mute --validation --diagnostics --no-checkpoints --size 384x192 --pipeline-cache "$root/Cache" --capture "$path.png" 2>&1
        [IO.File]::WriteAllText("$path.log",($log -join [Environment]::NewLine))
        if ($LASTEXITCODE -or "$log" -match 'VUID-' -or "$log" -notmatch 'Headless replay matched') {
            throw "$Case $mode failed. $log"
        }
        $image=[Drawing.Bitmap]::new("$path.png")
        try {
            $left=0
            $right=0
            for ($y=2;$y -lt $image.Height;$y+=4) {
                for ($x=2;$x -lt $image.Width;$x+=4) {
                    $value=$image.GetPixel($x,$y)
                    if ($value.R -gt $value.B+35 -and $value.R -gt $value.G+35) {
                        if ($x -lt $image.Width/2) { $left++ } else { $right++ }
                    }
                }
            }
        } finally { $image.Dispose() }
        Write-Output "$Case $mode red samples left=$left right=$right"
        if ($left -lt 50 -or $right -lt 50) {throw "Missing signal in $Case $mode."}
        if ($Split -and $left -lt $right*1.6) {throw "The two projections were not independent in $Case $mode."}
    }
}
Test-CameraGame (New-CameraProject 'Small' '0.01') 'Small'
$large=New-CameraProject 'Large' '500'
Test-CameraGame $large 'Large'
$scene="$large/Assets/Game.scene.json"
$doc=Get-Content -LiteralPath $scene -Raw | ConvertFrom-Json -AsHashtable
$camera=$doc.objects|Where-Object {$_.ContainsKey('camera')}|Select-Object -First 1
if ($camera.camera.farClip -le 150) {throw 'The new camera does not include large subjects.'}
# The original camera stays first, now pointing away. A selected gameplay
# camera sees the lamp on the left. An orthographic overlay sees it on the right.
$camera.local=@(-1,0,0,0,0,1,0,0,0,0,-1,0,0,0,1300,1)
$camera.camera.output='primary'
$camera.camera.priority=1
$pose=@(1,0,0,0,0,1,0,0,0,0,1,0,0,0,1300,1)
$id=[int]$doc.lastId+1
$main=@{id="$id";parent='0';name='Forward';local=$pose;camera=@{
    verticalFovRadians=1.047;nearClip=1;farClip=1800;output='primary';priority=2;viewport=@(0,0,0.5,1)}}
$id++
$map=@{id="$id";parent='0';name='Chart';local=$pose;camera=@{
    verticalFovRadians=1;nearClip=0;farClip=1800;orthographicHeight=3200;output='overlay';viewport=@(0.5,0,0.5,1)}}
$doc.lastId="$id"
$doc.objects+=@($main,$map)
[IO.File]::WriteAllText($scene,($doc|ConvertTo-Json -Depth 30))
Test-CameraGame $large 'Split' -Split
[Array]::Reverse($doc.objects)
[IO.File]::WriteAllText($scene,($doc|ConvertTo-Json -Depth 30))
Test-CameraGame $large 'Reordered' -Split

foreach ($capture in Get-ChildItem -LiteralPath $root -File -Filter 'Split-*.png') {
    $reordered=Join-Path $root $capture.Name.Replace('Split-','Reordered-')
    if ((Get-FileHash -LiteralPath $capture.FullName).Hash -ne (Get-FileHash -LiteralPath $reordered).Hash) {
        throw "Camera output changed with object order for $($capture.Name)."
    }
}
