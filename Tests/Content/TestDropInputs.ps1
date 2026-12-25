# Run after TestObj.ps1. Reuse its linked PNG to exercise two different
# importers against the same dependency without requiring an installed DCC.
[CmdletBinding()]
param(
    [Parameter(Mandatory)][string]$Output,
    [Parameter(Mandatory)][string]$Importer,
    [switch]$FullSize
)
$ErrorActionPreference='Stop'
Set-StrictMode -Version Latest
$folder=(Get-Item -LiteralPath $Output).FullName
$file=Join-Path $folder 'Panel.fbx'
$linked=Join-Path $folder 'Maps/Original shade.png'
if (!(Test-Path -LiteralPath $linked -PathType Leaf) -or (Test-Path -LiteralPath $file)) {
    throw 'Use a fresh OBJ test directory with the linked texture.'
}
[IO.File]::WriteAllText($file,@'
; FBX 7.4.0 project file
FBXHeaderExtension:  {
    FBXHeaderVersion: 1003
    FBXVersion: 7400
}
Objects:  {
    Geometry: 1, "Geometry::Panel", "Mesh" {
        Vertices: *9 {
            a: -100,0,0,100,0,0,0,100,0
        }
        PolygonVertexIndex: *3 {
            a: 0,1,-3
        }
        LayerElementUV: 0 {
            Version: 101
            Name: "Paint"
            MappingInformationType: "ByPolygonVertex"
            ReferenceInformationType: "Direct"
            UV: *6 {
                a: 0,0,1,0,0.5,1
            }
        }
        LayerElementMaterial: 0 {
            Version: 101
            Name: ""
            MappingInformationType: "AllSame"
            ReferenceInformationType: "IndexToDirect"
            Materials: *1 {
                a: 0
            }
        }
        Layer: 0 {
            Version: 100
            LayerElement:  {
                Type: "LayerElementMaterial"
                TypedIndex: 0
            }
            LayerElement:  {
                Type: "LayerElementUV"
                TypedIndex: 0
            }
        }
    }
    Model: 2, "Model::Panel", "Mesh" {
        Version: 232
    }
    Material: 3, "Material::Glaze", "" {
        Version: 102
        ShadingModel: "phong"
        Properties70: {
            P: "DiffuseColor", "Color", "", "A",1,1,1
        }
    }
    Texture: 4, "Texture::Linked", "" {
        Type: "TextureVideoClip"
        Version: 202
        TextureName: "Texture::Linked"
        FileName: "Maps/Original shade.png"
        RelativeFilename: "Maps/Original shade.png"
        ModelUVTranslation: 0,0
        ModelUVScaling: 1,1
    }
}
Connections:  {
    C: "OO",1,2
    C: "OO",2,0
    C: "OO",3,2
    C: "OP",4,3,"DiffuseColor"
}
'@)
$check=Join-Path $folder 'CheckFbx'
& $Importer convert-fbx $file $check --size 64
if($LASTEXITCODE){throw 'FBX fixture import failed.'}
$archive=Get-Content -LiteralPath "$check/Originals.json" -Raw | ConvertFrom-Json
$doc=Get-Content -LiteralPath "$check/Source.gltf" -Raw | ConvertFrom-Json
if ($archive.files.Count -ne 2 -or $doc.images.Count -ne 1 -or $doc.meshes.Count -ne 1 -or
    (Get-FileHash -LiteralPath $linked).Hash -ne (Get-FileHash -LiteralPath "$check/$($doc.images[0].uri)").Hash) {
    throw 'Missing linked FBX image or geometry.'
}
Write-Output 'FBX fixture retained its linked PNG and geometry.'
& "$PSScriptRoot/TestInterchangeImages.ps1" -Inputs $folder -Importer $Importer -FullSize:$FullSize
