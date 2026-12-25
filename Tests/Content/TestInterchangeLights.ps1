# Static and disabled FBX lights are part of the asset, including emitters
# whose distribution cannot be represented by KHR_lights_punctual alone.
[CmdletBinding()]
param(
    [Parameter(Mandatory)][string]$Importer,
    [Parameter(Mandatory)][string]$Output
)
Set-StrictMode -Version Latest
$ErrorActionPreference='Stop'
$root=[IO.Path]::GetFullPath($Output)
if (Test-Path -LiteralPath $root) { throw 'Choose a new light test directory.' }
$null=[IO.Directory]::CreateDirectory($root)
$types=@('Point','Directional','Spot','Rectangle','Sphere','Volume')
$exponents=@('constant','linear','quadratic','cubic')
$expected=@{}
$objects=[Text.StringBuilder]::new()
$connections=[Text.StringBuilder]::new()
for ($i=0;$i -lt 24;$i++) {
    $kind=[int][Math]::Floor($i/4)
    $type=@(0,1,2,3,3,4)[$kind]
    $shape=[int]($kind -eq 4)
    $decay=$i%4
    $enabled=[int]($i%4 -ne 3)
    $shadow=[int]($i%2 -ne 0)
    $name=$types[$kind]+$decay
    $id=10+2*$i
    $binding=$id+1
    $expected[$name]=@{
        Shape=if ($kind -lt 3) {'punctual'} else {$types[$kind].ToLowerInvariant()}
        Decay=$exponents[$decay]
        Shadows=[bool]$shadow
        Enabled=[bool]$enabled
        Type=$types[$kind]
    }
    $null=$objects.AppendLine(@"
    NodeAttribute: $id, "NodeAttribute::$name", "Light" {
        TypeFlags: "Light"
        Properties70: {
            P: "LightType", "enum", "", "",$type
            P: "AreaLightShape", "enum", "", "",$shape
            P: "Color", "Color", "", "A",1,0.25,0.125
            P: "Intensity", "double", "Number", "A",800
            P: "InnerAngle", "double", "Number", "A",30
            P: "OuterAngle", "double", "Number", "A",60
            P: "DecayType", "enum", "", "",$decay
            P: "CastLight", "bool", "", "",$enabled
            P: "CastShadows", "bool", "", "",$shadow
        }
    }
    Model: $binding, "Model::$name", "Light" {
        Version: 232
        Properties70: {
            P: "Lcl Translation", "Lcl Translation", "", "A",$i,2,1
            P: "Lcl Scaling", "Lcl Scaling", "", "A",4,2,3
        }
    }
"@)
    $null=$connections.AppendLine("    C: `"OO`",$id,$binding")
    $null=$connections.AppendLine("    C: `"OO`",$binding,0")
}
$source="$root/Luminaries.fbx"
[IO.File]::WriteAllText($source,@"
; FBX 7.4.0 project file
FBXHeaderExtension: {
    FBXHeaderVersion: 1003
    FBXVersion: 7400
}
GlobalSettings: {
    Properties70: {
        P: "UnitScaleFactor", "double", "Number", "",100
    }
}
Objects: {
    Geometry: 1, "Geometry::Card", "Mesh" {
        Vertices: *9 { a: 0,0,0,1,0,0,0,1,0 }
        PolygonVertexIndex: *3 { a: 0,1,-3 }
    }
    Model: 2, "Model::Card", "Mesh" {
        Version: 232
    }
$objects
}
Connections: {
    C: "OO",1,2
    C: "OO",2,0
$connections
}
"@)
$hash=(Get-FileHash -LiteralPath $source).Hash
$log=& $Importer convert-fbx $source "$root/Lights" 2>&1
if ($LASTEXITCODE) {throw "FBX lighting conversion failed. $log"}
$log=& $Importer create "$root/Lights/Source.gltf" "$root/Project" --density 1 2>&1
if ($LASTEXITCODE) {throw "Creating a lit scene failed. $log"}
$scene=Get-Content -LiteralPath "$root/Project/Game.scene.json" -Raw | ConvertFrom-Json -AsHashtable
$seen=0
foreach ($node in $scene.objects) {
    if (!$node.ContainsKey('light')) {continue}
    $name=$node.name
    $light=$node.light
    $want=$expected[$name]
    if (!$want) {throw "Unexpected or duplicated light $name"}
    $seen++
    $expected.Remove($name)
    $state=if ($light.ContainsKey('emission')) {$light.emission}
           else {@{shape='punctual';decay='quadratic';enabled=$true;shadows=$true}}
    if ($state.shape -cne $want.Shape -or $state.decay -cne $want.Decay -or
        $state.enabled -ne $want.Enabled -or $state.shadows -ne $want.Shadows) {
        throw "$name changed emission. $($light | ConvertTo-Json -Compress)"
    }
    $radius=if ($want.Shape -eq 'punctual') {0} else {0.5}
    if ($light.range -ne 0 -or $light.radius -ne $radius -or
        $light.intensity[0] -ne 8 -or $light.intensity[1] -ne 2 -or $light.intensity[2] -ne 1 -or
        $light.ContainsKey('directional') -ne ($want.Type -eq 'Directional') -or
        $light.ContainsKey('spot') -ne ($want.Type -eq 'Spot')) {throw "Changed intensity, kind or dimensions on $name"}
    if ($want.Type -eq 'Spot' -and ([Math]::Abs($light.spot.innerRadians-[Math]::PI/12) -gt 1e-6 -or
        [Math]::Abs($light.spot.outerRadians-[Math]::PI/6) -gt 1e-6)) {throw "Changed beam on $name"}
}
if ($seen -ne 24) {throw "Lost FBX lights. $($expected.Keys -join ', ')"}
$log=& $Importer cook "$root/Project/Game.library.json" "$root/Light.cpack" 2>&1
if ($LASTEXITCODE) {throw "Cooking the lit scene failed. $log"}
$log=& $Importer check "$root/Light.cpack" --repeat 2 2>&1
if ($LASTEXITCODE) {throw "Reloading the lit scene failed. $log"}
if ((Get-FileHash -LiteralPath $source).Hash -cne $hash) {throw 'Modified FBX source.'}
Write-Output 'All 24 FBX light shapes, exponents, shadow flags and enabled states verified.'
