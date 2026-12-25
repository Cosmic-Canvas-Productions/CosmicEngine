# Windows x64 development kit. Start with the already tested managed starter
# and add a separate editor process. The game and tools keep their own hosts.
[CmdletBinding()]
param(
    [Parameter(Mandatory)] [string] $StarterZip,
    [switch] $Core,
    [switch] $PackageOnly,
    [string] $GraphicsBuild = (& "$PSScriptRoot\Build\Path.ps1" Desktop),
    [string] $OutputDirectory = (& "$PSScriptRoot\Build\Path.ps1" Tests ("StudioKit-" + (Get-Date -Format 'yyyyMMdd-HHmmss')))
)
Set-StrictMode -Version Latest
$ErrorActionPreference = 'Stop'
$root = (Get-Item -LiteralPath (Join-Path $PSScriptRoot '..')).FullName
$bin = (& "$PSScriptRoot\Build\Path.ps1" Managed 'bin')
$source = Join-Path $bin 'Cosmic.Studio\release'
$starter = (Get-Item -LiteralPath $StarterZip).FullName
if (Test-Path -LiteralPath $OutputDirectory) { throw 'Choose a new directory for the Studio kit and checks.' }
$out = (New-Item -ItemType Directory -Path $OutputDirectory).FullName
$stage = Join-Path $out 'stage'
$extracted = Join-Path $out ('Studio & games ' + [char]0x03a9)
$zip = Join-Path $out 'Cosmic-Studio-Windows-x64.zip'
Add-Type -AssemblyName System.IO.Compression.FileSystem
[IO.Compression.ZipFile]::ExtractToDirectory($starter,$stage)
if (!(Test-Path -LiteralPath "$stage/bin/Cosmic.Player/release/CosmicPhysics.dll")) { throw 'Build the managed starter with -Physics.' }
function Assert-StudioFiles([string] $First, [string] $Second) {
    if ((Get-FileHash -LiteralPath $First).Hash -ne (Get-FileHash -LiteralPath $Second).Hash) {
        throw "Files differ. Check the build and archive before using $Second"
    }
}

# Restrict inputs to the application, its dependencies and the display table.
$shared = 'Cosmic.dll','CosmicPhysics.dll','Cosmic.Authoring.dll','Cosmic.UI.dll','Cosmic.Transport.dll','ModelContextProtocol.Core.dll',
          'Microsoft.Extensions.AI.Abstractions.dll','Microsoft.Extensions.DependencyInjection.Abstractions.dll',
          'Microsoft.Extensions.Logging.Abstractions.dll'
foreach ($file in $shared) {
    Assert-StudioFiles "$source\$file" "$stage\bin\Cosmic.Tools\release\$file"
}
Assert-StudioFiles "$source\Jolt.txt" "$stage\licenses\Jolt.txt"
Assert-StudioFiles "$source\Assets\Display.clut" "$root\Engine\Renderer\Display.clut"
Assert-StudioFiles "$stage\Project.ps1" "$PSScriptRoot\ManagedKit\Project.ps1"
Assert-StudioFiles "$stage\NewGame.ps1" "$PSScriptRoot\ManagedKit\NewGame.ps1"
Assert-StudioFiles "$stage\ExportGame.ps1" "$PSScriptRoot\ManagedKit\ExportGame.ps1"
Assert-StudioFiles "$stage\ImportAudio.ps1" "$PSScriptRoot\ManagedKit\ImportAudio.ps1"
Assert-StudioFiles "$stage\AudioGames.md" "$root\Documentation\AudioGames.md"
Assert-StudioFiles "$stage\GameUI.md" "$root\Documentation\GameUI.md"
Assert-StudioFiles "$stage\OfflineRecording.md" "$root\Documentation\OfflineRecording.md"
Assert-StudioFiles "$source\CosmicNative.dll" "$GraphicsBuild\Release\CosmicStudioHost.dll"
& "$PSScriptRoot\StudioKit\StageStudio.ps1" -Stage $stage -Bin $bin
$covers=Join-Path $stage 'bin\Cosmic.Tools\release\Previews'
New-Item -ItemType Directory -Path $covers | Out-Null
$installed=& "$stage/bin/Cosmic.Tools/release/Cosmic.Tools.exe" --list-templates | ConvertFrom-Json
if ($LASTEXITCODE) {throw 'Could not discover installed templates.'}
foreach ($id in $installed.id) {
    $preview="$PSScriptRoot/StudioKit/Previews/$id.png"
    if (Test-Path -LiteralPath $preview) {Copy-Item -LiteralPath $preview -Destination $covers}
}
& "$PSScriptRoot\StudioInfo.ps1" -Kit $stage -GraphicsBuild $GraphicsBuild
[IO.Compression.ZipFile]::CreateFromDirectory($stage,$zip)
[IO.Compression.ZipFile]::ExtractToDirectory($zip,$extracted)
$files = @(Get-ChildItem -LiteralPath $stage -File -Recurse)
if ($files.Count -ne @(Get-ChildItem -LiteralPath $extracted -File -Recurse).Count) { throw 'Studio file count mismatch.' }
foreach ($file in $files) {
    Assert-StudioFiles $file.FullName (Join-Path $extracted $file.FullName.Substring($stage.Length + 1))
}

& "$PSScriptRoot\StudioInfo.ps1" -Kit $extracted -Verify
if ($PackageOnly) { Write-Host "Verified archive $zip"; return }
if ($Core) {
    & "$PSScriptRoot/TestEditableStarters.ps1" -Tools "$extracted/bin/Cosmic.Tools/release/Cosmic.Tools.exe" -Output "$out/Projects" -Render
    return
}

# Validate the actual launcher with its prebuilt game before any rebuild.
# The --check variant writes an offscreen render without taking desktop focus.
$script = Join-Path $extracted 'Project.ps1'
& "$extracted\OpenStudio.cmd" --check
if ($LASTEXITCODE -or !(Test-Path -LiteralPath "$extracted\Launch\Studio.png")) { throw 'Studio launcher failed.' }
$checks = "$bin\Cosmic.StudioChecks\release\Cosmic.StudioChecks.exe"
$desk = Join-Path $out ('Generated fan & ' + [char]0x03a9)
& "$extracted\NewGame.ps1" -Template DeskFan -Destination $desk -Name 'Agent game' | Out-Null
$base = & $script -Studio -TrustedProject $desk -McpConfig | ConvertFrom-Json
if ($base.mcpServers.cosmic.args -contains '--allow-project-authoring' -or
    $base.mcpServers.cosmic.args -contains '--allow-prefab-writes' -or
    $base.mcpServers.cosmic.args -contains '--allow-project-export' -or
    $base.mcpServers.cosmic.args -contains '--allow-project-copies') { throw 'Unexpected project permissions.' }
$readOnly=& $script -Studio -TrustedProject $desk -McpConfig -McpReadOnly | ConvertFrom-Json
$compat=& $script -Studio -Avalonia -TrustedProject $desk -McpConfig -McpReadOnly | ConvertFrom-Json
if ($readOnly.mcpServers.cosmic.args -notcontains '--mcp-read-only' -or
    ($readOnly.mcpServers.cosmic.args -join [char]0) -cne ($compat.mcpServers.cosmic.args -join [char]0) -or
    $readOnly.mcpServers.cosmic.args[0] -ne "$extracted\bin\Cosmic.Studio\release\Cosmic.Studio.dll") {
    throw 'The default read-only Studio configuration must select the single installed editor.'
}
$copies = & $script -Studio -TrustedProject "$desk\Game.cosmicproject" -McpConfig -AllowCopies | ConvertFrom-Json
if ($copies.mcpServers.cosmic.args -notcontains '--allow-project-copies' -or
    $copies.mcpServers.cosmic.args -contains '--allow-project-export' -or
    $copies.mcpServers.cosmic.args -contains '--allow-project-authoring') { throw 'Copies must not enable source access.' }
$area=Join-Path $out 'Level authoring'
& "$extracted\NewGame.ps1" -Template DeskFan -Destination $area -Name 'Levels' | Out-Null
if ($LASTEXITCODE) { throw 'Could not create the level authoring project.' }
$readArea=Join-Path $out 'ReadLevels.json'
$writeArea=Join-Path $out 'EditLevels.json'
& $script -Studio -TrustedProject $area -McpConfig | Set-Content -LiteralPath $readArea -Encoding utf8
& $script -Studio -TrustedProject $area -McpConfig -AllowLevelWrites | Set-Content -LiteralPath $writeArea -Encoding utf8
& $checks --level-project-kit $readArea $writeArea "$out\LevelProject"
if ($LASTEXITCODE) { throw 'The packaged level authoring controls failed.' }
$shift=Join-Path $out 'Night shift'
& "$extracted\NewGame.ps1" -Template DeskFan -Destination $shift -Name 'Shift' | Out-Null
if ($LASTEXITCODE) { throw 'Could not create the level test project.' }
$readRoute=Join-Path $out 'PlayShift.json'
$writeRoute=Join-Path $out 'ExportShift.json'
& $script -Studio -TrustedProject $shift -McpConfig | Set-Content -LiteralPath $readRoute -Encoding utf8
& $script -Studio -TrustedProject $shift -McpConfig -AllowProjectExport | Set-Content -LiteralPath $writeRoute -Encoding utf8
& $checks --route-kit $readRoute $writeRoute "$out\Route"
if ($LASTEXITCODE) { throw 'The packaged game and Studio disagreed across levels.' }
$stream=Join-Path $out 'Evening course'
& "$extracted\NewGame.ps1" -Template Highline -Destination $stream -Name 'Evening' | Out-Null
if ($LASTEXITCODE) { throw 'Could not create the model streaming project.' }
$readStream=Join-Path $out 'PlayCourse.json'
$writeStream=Join-Path $out 'ExportCourse.json'
& $script -Studio -TrustedProject $stream -McpConfig | Set-Content -LiteralPath $readStream -Encoding utf8
& $script -Studio -TrustedProject $stream -McpConfig -AllowProjectExport | Set-Content -LiteralPath $writeStream -Encoding utf8
& $checks --streaming-kit $readStream $writeStream "$out\StreamAgent"
if ($LASTEXITCODE) { throw 'Packaged streaming checks failed.' }
$course=& "$extracted\ExportGame.ps1" -TrustedProject $stream -Destination "$out\StreamCLI" -Stream -AssetLimitMiB 320 -UploadLimitMiB 256 -GpuLimitMiB 1024 -PreloadLimitMiB 0
if (!$course.packed -or $course.streaming.assetMiB -ne 320 -or $course.streaming.uploadMiB -ne 256 -or
    $course.streaming.gpuMiB -ne 1024 -or $course.streaming.preloadMiB -ne 0 -or
    !(Test-Path -LiteralPath "$out\StreamCLI\Assets\Game.cindex")) { throw 'The packaged command lost the selected limits.' }
function Test-CharacterProject([string]$name,[string]$folder,[string]$kind,[uint32]$id,[uint32]$slots) {
    $actor=Join-Path $out $folder
    $fixture=& $checks "--$kind-fixture" "$out\$name-Model"
    if ($LASTEXITCODE) { throw "Could not prepare $name." }
    $scenery=$kind -eq 'scenery'
    & "$extracted\NewGame.ps1" -Character $fixture -Name $name -Destination $actor -TextureSize 32 -PoseSlots $slots -Scenery:$scenery
    if ($LASTEXITCODE) { throw "Could not import $name with the extracted tools." }
    & $script -GameDirectory $actor -BuildOnly
    if ($LASTEXITCODE) { throw "Could not build $name." }
    & $script -GameDirectory $actor -Inspect -ObjectId $id | Out-Null
    if ($LASTEXITCODE) { throw "Could not inspect the actor in $name." }
    $readActor=Join-Path $out "Play-$name.json"
    $writeActor=Join-Path $out "Export-$name.json"
    & $script -Studio -TrustedProject $actor -McpConfig | Set-Content -LiteralPath $readActor -Encoding utf8
    & $script -Studio -TrustedProject $actor -McpConfig -AllowProjectExport | Set-Content -LiteralPath $writeActor -Encoding utf8
    $label=if ($scenery) { 'SceneryAgent' } else { 'CharacterAgent' }
    & $checks "--$kind-kit" $readActor $writeActor "$out\$label"
    if ($LASTEXITCODE) { throw "Packaged $name checks failed." }
}
Test-CharacterProject Sail 'Cloth sail' character 1 3
Test-CharacterProject Harbor 'Harbor & kites' scenery 4 1
& "$PSScriptRoot\TestAudioProject.ps1" -Runtime $extracted -OutputDirectory $out -Packaged
& "$PSScriptRoot\TestGameUI.ps1" -Runtime $extracted -OutputDirectory $out -Packaged
$exportGame = Join-Path $out 'Windows fan'
& "$extracted\NewGame.ps1" -Template DeskFan -Destination $exportGame -Name 'Workshop' | Out-Null
$exportConfig = Join-Path $out 'ExportConfig.json'
& $script -Studio -TrustedProject $exportGame -McpConfig -AllowProjectExport | Set-Content -LiteralPath $exportConfig -Encoding utf8
& $checks --export-kit $exportConfig "$out\ExportAgent"
if ($LASTEXITCODE) { throw 'Could not verify the Windows export permission.' }
$progress = Join-Path $out 'Local Progress'
& "$extracted\NewGame.ps1" -Template DeskFan -Destination $progress -Name 'Workshop' | Out-Null
if ($LASTEXITCODE) { throw 'Could not create the save test project.' }
$readConfig = Join-Path $out 'CheckpointRead.json'
$writeConfig = Join-Path $out 'CheckpointWrite.json'
& $script -Studio -TrustedProject $progress -McpConfig -CheckpointSlot 0 | Set-Content -LiteralPath $readConfig -Encoding utf8
& $script -Studio -TrustedProject $progress -McpConfig -CheckpointSlot 0 -AllowCheckpointWrites | Set-Content -LiteralPath $writeConfig -Encoding utf8
& $checks --checkpoint-kit $writeConfig $readConfig "$out\CheckpointAgent"
if ($LASTEXITCODE) { throw 'Could not verify local checkpoint permissions.' }
$library = Join-Path $out 'Prefab Library'
& "$extracted\NewGame.ps1" -Template DeskFan -Destination $library -Name 'Workshop' | Out-Null
if ($LASTEXITCODE) { throw 'Could not create the prefab test project.' }
$readConfig = Join-Path $out 'PrefabRead.json'
$writeConfig = Join-Path $out 'PrefabWrite.json'
& $script -Studio -TrustedProject $library -McpConfig | Set-Content -LiteralPath $readConfig -Encoding utf8
& $script -Studio -TrustedProject $library -McpConfig -AllowPrefabWrites | Set-Content -LiteralPath $writeConfig -Encoding utf8
& $checks --prefab-kit $writeConfig $readConfig "$out\PrefabAgent"
if ($LASTEXITCODE) { throw 'Could not verify local prefab permissions.' }
$models = Join-Path $out 'Model Studio'
$art = Join-Path $extracted 'Meridian\Assets\Source'
& "$extracted\NewGame.ps1" -Source "$art\Meridian.gltf" -Destination $models -Name 'Clock' -TextureSize 128 -ChartDensity 12 -SceneIndex 0 -Mesh 'Walnut instrument case','Engraved bezel' | Out-Null
if ($LASTEXITCODE) { throw 'Could not create an editable source project.' }
$readConfig = Join-Path $out 'ModelRead.json'
$writeConfig = Join-Path $out 'ModelWrite.json'
& $script -Studio -TrustedProject $models -McpConfig | Set-Content -LiteralPath $readConfig -Encoding utf8
& $script -Studio -TrustedProject $models -McpConfig -AllowModelImports | Set-Content -LiteralPath $writeConfig -Encoding utf8
$modelExport = Join-Path $out 'ModelExport.json'
& $script -Studio -TrustedProject $models -McpConfig -AllowProjectExport | Set-Content -LiteralPath $modelExport -Encoding utf8
& $checks --model-kit $art $writeConfig $readConfig $modelExport "$out\ModelAgent"
if ($LASTEXITCODE) { throw 'Could not verify local model permissions.' }
$config = Join-Path $out 'Authoring.json'
& $script -Studio -TrustedProject $desk -McpConfig -AllowProjectAuthoring | Set-Content -LiteralPath $config -Encoding utf8
& $checks --project-kit $config "$out\ProjectAgent" "$out\StudioCache"
if ($LASTEXITCODE) { throw 'Failed to create, edit, build and run a game with the extracted editor.' }
$balance = Join-Path $out ('Balance & ' + [char]0x0398)
& "$extracted\NewGame.ps1" -Template Balance -Destination $balance -Name 'Balance' | Out-Null
$settings = Join-Path $out 'Balance.json'
& $script -Studio -TrustedProject $balance -McpConfig | Set-Content -LiteralPath $settings -Encoding utf8
& $checks --balance-kit $settings "$out\Balance"
if ($LASTEXITCODE) { throw 'The packaged physics project and the editor disagreed.' }
$published = Join-Path $out 'Balance player'
$shipment = & "$extracted\ExportGame.ps1" -TrustedProject $balance -Destination $published
if ($shipment.Packed -or !$shipment.Physics) { throw 'Expected a gallery game with physics.' }
$shipment | ConvertTo-Json | Set-Content -LiteralPath "$out\Balance\Build.json" -Encoding utf8NoBOM
$inputs = Get-Content -LiteralPath "$out\Balance\Run.json" -Raw | ConvertFrom-Json
$stamp = (Get-FileHash -LiteralPath "$published\Game.cosmicbuild").Hash
if ($stamp -ne $shipment.Manifest) { throw 'Export manifest digest differs.' }
$playLog = Join-Path $out 'Balance\Standalone.log'
& "$published\Play.exe" --replay "$out\Balance\Run.creplay" --verify --validation --diagnostics --size 1920x1080 --pipeline-cache "$out\StudioCache" --capture "$out\Balance\Standalone.png" 2>&1 |
    Out-File -LiteralPath $playLog -Encoding utf8
if ($LASTEXITCODE -or !(Select-String -LiteralPath $playLog -SimpleMatch "world=$($inputs.World)" -Quiet) -or
    !(Select-String -LiteralPath $playLog -SimpleMatch "world matrices at tick $($inputs.Ticks)" -Quiet) -or
    !(Select-String -LiteralPath $playLog -SimpleMatch 'Validation errors: 0' -Quiet) -or
    (Select-String -LiteralPath $playLog -SimpleMatch 'VUID-' -Quiet)) {
    throw "The exported game disagreed with the Studio run. Inspect $playLog"
}
Write-Host "The exported Balance player matched $($inputs.Ticks) ticks and the Studio world."
& "$PSScriptRoot\TestStationSaves.ps1" -Player "$published\Play.exe" -Pilot "$out\Balance" -OutputDirectory "$out\Balance\Checkpoints" -Cache "$out\StudioCache"
if ($LASTEXITCODE) {throw 'The exported game failed station saves.'}
& "$PSScriptRoot\TestGameTemplate.ps1" -Kit $extracted -Checks $checks -OutputDirectory $out -Template Highline
if ($LASTEXITCODE) { throw 'Highline export failed.' }
& "$PSScriptRoot\TestGameTemplate.ps1" -Kit $extracted -Checks $checks -OutputDirectory $out -Template Moonwake
if ($LASTEXITCODE) { throw 'Moonwake export failed.' }
& "$PSScriptRoot\TestAuthored.ps1" -Kit $extracted -OutputDirectory "$out\Thumbnails" -Cache "$out\StudioCache" -GamePlayer "$out\Moonwake player\Play.exe"
$new = Join-Path $out ('Blank game ' + [char]0x03a9)
& "$extracted\NewGame.ps1" -Template Empty -Destination $new | Out-Null
& $script -GameDirectory $new -BuildOnly
$first = & $script -GameDirectory $new -Inspect | ConvertFrom-Json
if ($first.objects.Count -ne 1 -or $first.objects[0].name -ne 'Camera') { throw 'Empty project did not start with one camera.' }
$import = Join-Path $out 'Imported project'
& "$extracted\NewGame.ps1" -Source "$extracted\Meridian\Assets\Source\Meridian.gltf" -Destination $import -TextureSize 128 -ChartDensity 12
$profile = & $script -Studio -TrustedProject $import -McpConfig | ConvertFrom-Json
$entry = $profile.mcpServers.cosmic.args[0]
dotnet $entry --project $import --trust-project --cache "$out\StudioCache" --check "$out\Imported" --validation
if ($LASTEXITCODE -or !(Test-Path -LiteralPath "$out\Imported\Studio.png") -or
    !(Test-Path -LiteralPath "$import\Library\ScriptBuilds\Accepted.json")) { throw 'Imported Studio project did not start.' }
foreach ($name in 'Relay','Orbit','Meridian') {
    $project = @{}
    if ($name -eq 'Relay') {
        $project.GameDirectory = Join-Path $extracted 'Relay'
        $project.Catalog = Join-Path $extracted 'Game\Orbit.assets.json'
    }
    if ($name -eq 'Meridian') { $project.Meridian = $true }
    & $script @project -BuildOnly
    $config = "$out\$name.json"
    & $script @project -Studio -McpConfig -AllowCopies -ReloadScripts | Set-Content -LiteralPath $config -Encoding utf8
    & $checks --kit $config "$out\$name" $name
    if ($LASTEXITCODE) { throw "Studio MCP configuration failed for $name." }
}
$minimal = & $script -Studio -McpConfig -WithoutScripts | ConvertFrom-Json
foreach ($flag in '--scripts','--save-directory','--reload-scripts') {
    if ($minimal.mcpServers.cosmic.args -contains $flag) { throw "Unrequested configuration option $flag" }
}
foreach ($options in @(@{AllowProjectExport=$true},@{Preview=$true},@{Diagnostics=$true},@{Replay='unused'},@{WithoutScripts=$true;ReloadScripts=$true})) {
    $rejected=$false
    try { & $script -Studio -McpConfig @options | Out-Null }
    catch {
        if ($_.Exception.Message -notmatch 'Studio uses its own|requires a trusted assembly|Game export requires') { throw }
        $rejected=$true
    }
    if (!$rejected) { throw 'Accepted an incompatible Studio argument.' }
}
Write-Host "Verified $($files.Count) Studio files. Archive at $zip"
