# Verify both ordinary model creation and character cooking. The bundled
# ASCII fixture also runs under CTest without an installed art tool.
[CmdletBinding()]
param(
    [Parameter(Mandatory)][string]$Importer,
    [Parameter(Mandatory)][string]$Output,
    [string]$Blender,
    [string]$Reference
)
$ErrorActionPreference='Stop'
Set-StrictMode -Version Latest
$root=[IO.Path]::GetFullPath($Output)
if (Test-Path -LiteralPath $root) { throw 'Choose a new FBX morph test directory.' }
if (!$Reference) {
    $candidate=Join-Path (Split-Path (Get-Item -LiteralPath $Importer).FullName) 'CosmicFbxMorphReference.exe'
    if (Test-Path -LiteralPath $candidate -PathType Leaf) { $Reference=$candidate }
}
if ($Blender) {
    & $Blender --background --factory-startup --disable-autoexec --python-exit-code 1 --python "$PSScriptRoot/FbxMorphFixture.py" -- $root
    if ($LASTEXITCODE) {throw 'Could not produce the FBX shape keys.'}
} else {
    $null=New-Item -ItemType Directory -Path $root
}
Copy-Item -LiteralPath "$PSScriptRoot/FbxMorphCurves.fbx" -Destination "$root/Curves.fbx"
Copy-Item -LiteralPath "$PSScriptRoot/FbxMorphTransforms.fbx" -Destination "$root/Transforms.fbx"
$cases=@('Curves','Transforms')
if ($Blender) { $cases+=@('Rest','Linked','Skin') }
foreach ($name in $cases) {
    $source="$root/$name.fbx"
    $target="$root/$name"
    $digest=(Get-FileHash -LiteralPath $source).Hash
    $log=& $Importer convert-fbx $source $target --size 64
    if ($LASTEXITCODE -or "$log" -match 'Warning:') {throw "Shape conversion failed. $log"}
    $doc=Get-Content -LiteralPath "$target/Source.gltf" -Raw | ConvertFrom-Json
    $expected=@()
    if ($name -ne 'Transforms') {
        $mesh=$doc.meshes[0]
        $width=if ($name -eq 'Curves') {5} else {7}
        if ($doc.meshes.Count -ne 1 -or $mesh.weights.Count -ne $width -or
            $mesh.extras.targetNames.Count -ne $width -or $mesh.primitives.Count -ne 2) {
            throw "$name lost shapes, names or material sections"
        }
        foreach ($section in $mesh.primitives) {
            if ($section.targets.Count -ne $width) {throw "$name lost a shape on a material section"}
            foreach ($delta in $section.targets) {
                if ($doc.accessors[$delta.POSITION].count -ne $doc.accessors[$section.attributes.POSITION].count) {
                    throw "$name lost a corner displacement"
                }
            }
        }
        if ($name -ne 'Curves') {
            $expected=@("$target.json")
            if ($mesh.weights[2] -ne -0.5 -or $mesh.weights[5] -ne 1.25) {throw "$name clamped the rest pose"}
        }
    } elseif ($doc.meshes.Count -ne 1 -or $doc.meshes[0].primitives.Count -ne 2) {
        throw 'Transform animation lost material sections'
    }
    $entry="$target/Source.gltf"
    & $Importer create $entry "$target-Project" --size 64 --density 0
    if ($LASTEXITCODE) {throw "$name failed ordinary model creation"}
    $keyProof=if ($name -eq 'Transforms') { '\btransformKeys=8\b' } elseif ($name -in 'Linked','Skin') { '\bweightKeys=175\b' }
    if ($Reference) {
        $proof=& $Reference $source "$target-Project" @expected
        if ($LASTEXITCODE) {throw "$name reference mismatch in an editable project"}
        Write-Output $proof
        if ($keyProof -and "$proof" -notmatch $keyProof) {throw "$name changed the exported key count"}
    }
    if ($name -ne 'Rest') {
        $clip=$doc.animations[0]
        if ($name -in 'Transforms','Skin') {
            if ($doc.extensionsRequired -cnotcontains 'COSMIC_transform_curves') {
                throw "$name lost its joint transform evaluator"
            }
        }
        if ($name -eq 'Transforms') {
            $simple=@($clip.channels | Where-Object { $_.target.path -eq 'translation' -and $_.target.node -eq 1 })
            # The holder's translation uses non-binary clock times. Its
            # native track retains all five translation and three scale
            # keys while the glTF sampler binds only the two endpoints.
            if ($simple.Count -ne 1 -or $doc.accessors[$clip.samplers[$simple[0].sampler].input].count -ne 2 -or
                $null -eq $simple[0].extensions.COSMIC_transform_curves.bufferView) {
                throw 'Independent linear translation lost its authored clock'
            }
            if (@($clip.channels | Where-Object { $_.target.path -eq 'weights' }).Count) {
                throw 'Unexpected weights on transform-only animation'
            }
        } else {
            $channels=@($clip.channels | Where-Object { $_.target.path -eq 'weights' })
            $instances=if ($name -eq 'Linked') {2} else {1}
            if ($channels.Count -ne $instances) {throw "$name lost an animated shape instance"}
            $sampler=$clip.samplers[$channels[0].sampler]
            if ($name -eq 'Curves') {
                if ($doc.extensionsRequired -cnotcontains 'COSMIC_morph_curves' -or
                    $doc.extensionsRequired -cnotcontains 'COSMIC_morph_normals' -or
                    $doc.accessors[$sampler.input].count -ne 2) {
                    throw 'Progressive, layered, weighted or stepped motion was replaced with samples'
                }
            } else {
                # Blender's 24 Hz grid needs an exact clock for intermediate
                # times. Validate each instance, then all 175 exported keys
                # and the evaluated geometry through the native reference.
                foreach ($channel in $channels) {
                    $sampler=$clip.samplers[$channel.sampler]
                    if ($sampler.interpolation -ne 'LINEAR' -or $doc.accessors[$sampler.input].count -ne 2 -or
                        $doc.accessors[$sampler.output].count -ne 14 -or
                        $null -eq $channel.extensions.COSMIC_morph_curves.bufferView) {
                        throw "$name lost its exported shape clock"
                    }
                }
            }
        }
        & $Importer character $entry "$target-Cooked" --size 64 --density 0
        if ($LASTEXITCODE) {throw "$name character cook failed"}
        $report=& $Importer check-character "$target-Cooked" --details
        if ($LASTEXITCODE -or "$report" -notmatch 'clips=1' -or "$report" -notmatch 'duration=1 seconds') {
            throw "$name lost animation during cook. $report"
        }
        if ($Reference) {
            $proof=& $Reference $source "$target-Cooked" @expected
            if ($LASTEXITCODE) {throw "$name reference mismatch after packed reload"}
            Write-Output $proof
            if ($keyProof -and "$proof" -notmatch $keyProof) {throw "$name changed the packed key count"}
        }
    }
    if ($digest -cne (Get-FileHash -LiteralPath $source).Hash) {throw "$name changed the artist's original"}
}
if (!$Reference) {Write-Output 'Native reference executable absent. Only conversion, creation and pack checks ran.'}
Write-Output "FBX shape checks passed for $($cases -join ', ')."
