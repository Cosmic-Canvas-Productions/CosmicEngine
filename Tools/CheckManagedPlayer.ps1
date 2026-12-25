# Exercise the C# player against an independently replayed native scene.
[CmdletBinding()]
param(
    [string] $Executable = (& "$PSScriptRoot\Build\Path.ps1" Managed 'bin\Cosmic.Player\release\Cosmic.Player.exe'),
    [string] $ToolHost = (& "$PSScriptRoot\Build\Path.ps1" Managed 'bin\Cosmic.Tools\release\Cosmic.Tools.dll'),
    [string] $CreationExample = (Join-Path $PSScriptRoot 'ManagedKit\AddMoon.json'),
    [string] $OutputDirectory = (& "$PSScriptRoot\Build\Path.ps1" Tests ("checks-" + (Get-Date -Format 'yyyyMMdd-HHmmss')))
)
Set-StrictMode -Version Latest
$ErrorActionPreference = 'Stop'
$app = (Get-Item -LiteralPath $Executable).FullName
$output = (New-Item -ItemType Directory -Path $OutputDirectory).FullName
$bin = (& "$PSScriptRoot\Build\Path.ps1" Managed 'bin')
$source = Join-Path (Split-Path -Parent $app) 'Assets\Observatory.scene.json'
$copy = dotnet "$bin\Cosmic.Checks\release\Cosmic.Checks.dll" --author $source $output $ToolHost
if ($LASTEXITCODE -or !(Test-Path -LiteralPath $copy -PathType Leaf)) { throw 'MCP scene authoring failed.' }
# Reorder both catalog arrays and change two stable IDs together with the
# scene references. The exact same provider resources must reach the GPU.
$catalog = Join-Path (Split-Path -Parent $source) 'Orbit.assets.json'
$manifest = Get-Content -Raw -LiteralPath $catalog | ConvertFrom-Json
$scene = Get-Content -Raw -LiteralPath $source | ConvertFrom-Json
[Array]::Reverse($manifest.meshes)
[Array]::Reverse($manifest.materials)
$utf8 = [System.Text.UTF8Encoding]::new($false)
$alternateScene = Join-Path $output 'Remapped.scene.json'
$alternateCatalog = Join-Path $output 'Remapped.assets.json'
# Object, mesh, material and script IDs have independent namespaces.
# Observatory's object 305 shares its number with the lapis material.
$sphere = '18446744073709551612'
$lapis = '18446744073709551611'
($manifest.meshes | Where-Object id -eq '202').id = $sphere
($manifest.materials | Where-Object id -eq '305').id = $lapis
$remappedMeshes = $remappedMaterials = 0
foreach ($object in $scene.objects) {
    if (!$object.PSObject.Properties['mesh']) { continue }
    if ($object.mesh.asset -eq '202') { $object.mesh.asset = $sphere; ++$remappedMeshes }
    for ($i = 0; $i -lt $object.mesh.materials.Count; ++$i) {
        if ($object.mesh.materials[$i] -eq '305') {
            $object.mesh.materials[$i] = $lapis
            ++$remappedMaterials
        }
    }
}
if (!$remappedMeshes -or !$remappedMaterials) { throw 'No matching mesh or material references to remap.' }
[IO.File]::WriteAllText($alternateScene, ($scene | ConvertTo-Json -Depth 10), $utf8)
[IO.File]::WriteAllText($alternateCatalog, ($manifest | ConvertTo-Json -Depth 6), $utf8)
$checks = @{}
foreach ($test in 'Automatic','Window','Raster','Repeat','Authored','Remapped') {
    $log = Join-Path $output "$test.log"
    $image = Join-Path $output "$test.png"
    $options = @('--sample','Orbit','--frames','15','--size','640x360','--verify','--validation','--diagnostics',
                 '--pipeline-cache',(Join-Path $output 'Cache'),'--capture',$image)
    $ticks = 60
    if ($test -eq 'Window') { $options += '--window-check'; $ticks = 53 }
    if ($test -eq 'Raster') { $options += '--raster' }
    if ($test -eq 'Authored') { $options += @('--scene',$copy) }
    if ($test -eq 'Remapped') { $options += @('--scene',$alternateScene,'--catalog',$alternateCatalog) }
    & $app @options 2>&1 | Out-File -LiteralPath $log -Encoding utf8
    $code = $LASTEXITCODE
    $message = Get-Content -LiteralPath $log -Raw
    if ($code -or $message -match 'VUID-' -or $message -notmatch 'Validation errors: 0' -or
        $message -notmatch "Headless replay matched all \d+ world matrices at tick $ticks\b" -or
        $message -notmatch 'Managed fixed callback bytes=0\b' -or
        $message -notmatch "Orbit frames=15 ticks=$ticks retries=\d+ droppedTicks=0 world=([0-9a-f]{16})" -or
        !(Test-Path -LiteralPath $image -PathType Leaf)) {
        throw "$test player verification failed. Inspect $log"
    }
    $checks[$test] = [pscustomobject]@{
        World = $Matches[1]
        Image = (Get-FileHash -LiteralPath $image -Algorithm SHA256).Hash
    }
    Write-Host "$test passed at tick $ticks with world digest $($checks[$test].World)"
}
if ($checks.Automatic.World -ne $checks.Raster.World -or $checks.Automatic.World -ne $checks.Repeat.World -or
    $checks.Automatic.Image -ne $checks.Repeat.Image -or $checks.Automatic.World -eq $checks.Window.World) {
    throw "Divergent replay, unstable capture or missed window input. Inspect $output"
}
if ($checks.Automatic.World -ne $checks.Authored.World -or $checks.Automatic.Image -eq $checks.Authored.Image) {
    throw "The material edit changed transforms or failed to reach the image. Inspect $output"
}
if ($checks.Automatic.World -ne $checks.Remapped.World -or $checks.Automatic.Image -ne $checks.Remapped.Image) {
    throw "A change to logical IDs or catalog order changed the rendered image. Inspect $output"
}

# Reject an unresolved provider before publishing any requested output.
$badCatalog = Join-Path $output 'Missing.assets.json'
$badLog = Join-Path $output 'Missing.log'
$badImage = Join-Path $output 'Missing.png'
$badCsv = Join-Path $output 'Missing.csv'
[IO.File]::WriteAllText($badCatalog, (Get-Content -Raw -LiteralPath $catalog).Replace('gallery/globe','gallery/missing'), $utf8)
& $app --frames 1 --catalog $badCatalog --capture $badImage --benchmark-csv $badCsv 2>&1 | Out-File -LiteralPath $badLog -Encoding utf8
if (!$LASTEXITCODE -or !(Select-String -LiteralPath $badLog -SimpleMatch 'Unknown provider resource' -Quiet) -or
    (Test-Path -LiteralPath $badImage) -or (Test-Path -LiteralPath $badCsv)) {
    throw "An invalid catalog was accepted or left output behind. Inspect $badLog"
}
dotnet "$bin\Cosmic.Checks\release\Cosmic.Checks.dll" --previews $source $output $ToolHost $CreationExample
if ($LASTEXITCODE) { throw 'MCP preview verification failed.' }
Write-Host "Verified C# playback, SDL input, repeatability, raster fallback, MCP editing, asset binding and previews in $output"
