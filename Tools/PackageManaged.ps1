# Local Windows x64 development preview. Run BuildManaged.ps1 -Player and
# PackageRenderer.ps1 first. Test the files inside the actual archive.
[CmdletBinding()]
param(
    [string] $NativeKit,
    [switch] $Core,
    [ValidateSet('Highline','Moonwake')] [string[]] $TemplatePacks,
    [string] $OutputDirectory = (& "$PSScriptRoot\Build\Path.ps1" Tests ("Starter-" + (Get-Date -Format 'yyyyMMdd-HHmmss'))),
    [switch] $SkipGpu,
    [switch] $PackageOnly,
    [switch] $Physics
)
Set-StrictMode -Version Latest
$ErrorActionPreference = 'Stop'
$root = (Get-Item -LiteralPath (Join-Path $PSScriptRoot '..')).FullName
$managed = (& "$PSScriptRoot\Build\Path.ps1" Managed)
$bin = Join-Path $managed 'bin'
$source = Join-Path $root 'Samples\Games\Orbit'
$meridian = Join-Path $root 'Samples\Games\Meridian'
$kit = Join-Path $PSScriptRoot 'ManagedKit'
$templates = Join-Path $root 'Templates'
$native = if ($NativeKit) { (Get-Item -LiteralPath (Join-Path $NativeKit 'share\Cosmic\licenses')).FullName }
          else { (Get-Item -LiteralPath "$managed/licenses").FullName }
if (!$PSBoundParameters.ContainsKey('TemplatePacks') -and !$Core -and $Physics) { $TemplatePacks=@('Highline','Moonwake') }
if (($null -ne $TemplatePacks) -and $TemplatePacks.Count -and !$Physics) { throw 'The selected template packs require physics.' }
if (Test-Path -LiteralPath $OutputDirectory) { throw 'Choose a new directory for the starter and its checks.' }
$out = (New-Item -ItemType Directory -Path $OutputDirectory).FullName
$stage = Join-Path $out 'stage'
$extracted = Join-Path $out ('Extracted project ' + [char]0x03a9)
$zip = Join-Path $out 'Cosmic-Managed-Windows-x64.zip'
$notices = Join-Path $stage 'licenses'
$project = Join-Path $stage 'Game'
New-Item -ItemType Directory -Path $notices | Out-Null
if (!$Core) { New-Item -ItemType Directory -Path $project | Out-Null }
function Assert-MatchingFiles([string] $First, [string] $Second) {
    if ((Get-FileHash -LiteralPath $First).Hash -ne (Get-FileHash -LiteralPath $Second).Hash) {
        throw "Files differ. Check the build and archive before using $Second"
    }
}

# Keep the preview player next to the tools. Do not copy entire output
# directories, which can include captures, private scenes and stale binaries.
$common = @('Cosmic.dll')
if ($Physics) {
    $common += 'CosmicPhysics.dll'
    Assert-MatchingFiles "$bin\Cosmic.Player\release\Jolt.txt" "$bin\Cosmic.Tools\release\Jolt.txt"
    Copy-Item -LiteralPath "$bin\Cosmic.Player\release\Jolt.txt" -Destination $notices
}
foreach ($name in 'Cosmic.Player','Cosmic.Tools') {
    $target = (New-Item -ItemType Directory -Path "$stage\bin\$name\release").FullName
    foreach ($file in $common + @('CosmicNative.dll',"$name.exe","$name.dll","$name.deps.json","$name.runtimeconfig.json")) {
        Copy-Item -LiteralPath "$bin\$name\release\$file" -Destination $target
    }
}
$player = Join-Path $stage 'bin\Cosmic.Player\release'
$tools = Join-Path $stage 'bin\Cosmic.Tools\release'
foreach ($file in 'CosmicImport.exe','Cosmic.Authoring.dll','Cosmic.UI.dll','Cosmic.Transport.dll') {
    Copy-Item -LiteralPath "$bin\Cosmic.Tools\release\$file" -Destination $tools
}
# The stdio executable reuses the CLI's dependency closure in the kit.
foreach ($file in 'Cosmic.dll','Cosmic.Authoring.dll','Cosmic.UI.dll','Cosmic.Transport.dll','CosmicNative.dll') {
    Assert-MatchingFiles "$tools\$file" "$bin\Cosmic.MCP\release\$file"
}
foreach ($file in 'Cosmic.MCP.exe','Cosmic.MCP.dll','Cosmic.MCP.deps.json','Cosmic.MCP.runtimeconfig.json') {
    Copy-Item -LiteralPath "$bin\Cosmic.MCP\release\$file" -Destination $tools
}
foreach ($projectName in $TemplatePacks) {
        $art = (New-Item -ItemType Directory -Path "$tools\Templates\$projectName").FullName
        $files = @("$projectName.gltf","$projectName.bin",'Celadon.png','Ripple.png','Spun.png','Stars.png')
        if ($projectName -eq 'Moonwake') { $files += 'Walnut.png' }
        foreach ($file in $files) {
            $inputFile = Join-Path "$bin\Cosmic.Tools\release\Templates\$projectName" $file
            Assert-MatchingFiles $inputFile "$root\Samples\Games\$projectName\Assets\Source\$file"
            Copy-Item -LiteralPath $inputFile -Destination $art
        }
        $scripts=if ($projectName -eq 'Moonwake') { 'Ferry.cs','Lantern.cs','Deck.cs' }
                 else { 'Courier.cs','WalkingMotor.cs','Costume.cs','Signals.cs' }
        foreach ($file in $scripts+@('Game.scene.json','Game.library.json')) {
            $inputFile=Join-Path "$bin/Cosmic.Tools/release/Templates/$projectName" $file
            $folder=if ($file.EndsWith('.cs')) { "$root/Samples/Games/$projectName" } else { "$root/Samples/Games/$projectName/Assets" }
            Assert-MatchingFiles $inputFile "$folder/$file"
            Copy-Item -LiteralPath $inputFile -Destination $art
        }
}
foreach ($file in $common) { Assert-MatchingFiles "$player\$file" "$tools\$file" }
foreach ($name in 'Cosmic.Player','Cosmic.Tools') {
    Assert-MatchingFiles "$stage\bin\$name\release\CosmicNative.dll" "$bin\$name\release\CosmicNative.dll"
}
New-Item -ItemType Directory -Path "$player\Assets" | Out-Null
Assert-MatchingFiles "$root\Engine\Renderer\Display.clut" "$bin\Cosmic.Player\release\Assets\Display.clut"
Copy-Item -LiteralPath "$bin\Cosmic.Player\release\Assets\Display.clut" -Destination "$player\Assets"
Copy-Item -LiteralPath "$kit\Project.ps1","$kit\NewGame.ps1","$kit\ExportGame.ps1","$kit\ImportAudio.ps1" -Destination $stage
foreach ($guide in 'CharacterGames','GameLevels','Animation','Content','AssetRevisions','AudioGames','GameUI','OfflineRecording','Particles') {
    Copy-Item -LiteralPath "$root/Documentation/$guide.md" -Destination $stage
}
New-Item -ItemType Directory -Path "$stage\Templates" | Out-Null
Copy-Item -LiteralPath "$templates\Game.csproj.in","$templates\Move.cs.in" -Destination "$stage\Templates"
if (!$Core) {
Copy-Item -LiteralPath "$bin\Cosmic.Player\release\Orbit.dll" -Destination $player
foreach ($file in 'Orbit.assets.json','Observatory.scene.json') {
    Assert-MatchingFiles "$source\$file" "$bin\Cosmic.Player\release\Assets\$file"
    Copy-Item -LiteralPath "$source\$file" -Destination "$player\Assets"
    Copy-Item -LiteralPath "$source\$file" -Destination $project
}
Copy-Item -LiteralPath "$source\Orbit.cs" -Destination $project
Copy-Item -LiteralPath "$templates\Game.csproj.in" -Destination "$project\Game.csproj"
Copy-Item -LiteralPath "$kit\Play.cmd","$kit\PlayMeridian.cmd","$kit\README.md","$kit\AddMoon.json" -Destination $stage
$example = New-Item -ItemType Directory -Path "$stage\examples\Mica"
Copy-Item -LiteralPath "$root\Tools\CharacterStudy\Mica.py","$root\Tools\CharacterStudy\Aster.py" -Destination $example.FullName
New-Item -ItemType Directory -Path "$stage\Meridian\Compiled","$stage\Meridian\Assets\Source" | Out-Null
Copy-Item -LiteralPath "$templates\Game.csproj.in" -Destination "$stage\Meridian\Game.csproj"
Copy-Item -LiteralPath "$meridian\Meridian.cs","$meridian\Unlock.input.json","$meridian\Reset.input.json","$meridian\Alternate.bindings.json" -Destination "$stage\Meridian"
Assert-MatchingFiles "$player\Cosmic.dll" "$bin\Meridian\release\Cosmic.dll"
Copy-Item -LiteralPath "$bin\Meridian\release\Meridian.dll" -Destination "$stage\Meridian\Compiled"
Copy-Item -LiteralPath "$meridian\Assets\Game.library.json","$meridian\Assets\Game.scene.json" -Destination "$stage\Meridian\Assets"
foreach ($file in 'Meridian.gltf','Meridian.bin','Celadon.png','Ripple.png','Spun.png','Stars.png','Walnut.png') {
    Copy-Item -LiteralPath "$meridian\Assets\Source\$file" -Destination "$stage\Meridian\Assets\Source"
}
if ($Physics) {
    $relay = Join-Path $root 'Samples\Games\Relay'
    $gameBin = Join-Path $bin 'Relay\release'
    Assert-MatchingFiles "$player\Cosmic.dll" "$gameBin\Cosmic.dll"
    New-Item -ItemType Directory -Path "$stage\Relay\Compiled","$stage\Relay\Assets" | Out-Null
    Copy-Item -LiteralPath "$kit\PlayRelay.cmd" -Destination $stage
    Copy-Item -LiteralPath "$templates\Game.csproj.in" -Destination "$stage\Relay\Game.csproj"
    Copy-Item -LiteralPath "$relay\Relay.cs" -Destination "$stage\Relay"
    Copy-Item -LiteralPath "$relay\Assets\Game.scene.json" -Destination "$stage\Relay\Assets"
    Copy-Item -LiteralPath "$gameBin\Relay.dll","$gameBin\Lap.creplay" -Destination "$stage\Relay\Compiled"
    $rack = Join-Path $root 'Samples\Games\MarbleRack'
    New-Item -ItemType Directory -Path "$stage\MarbleRack" | Out-Null
    Copy-Item -LiteralPath "$templates\Game.csproj.in" -Destination "$stage\MarbleRack\Game.csproj"
    Copy-Item -LiteralPath "$rack\Rack.cs","$rack\Game.scene.json" -Destination "$stage\MarbleRack"
}
}
foreach ($file in 'Display.md','GLM.txt','SDL3.txt','SPIRV-Reflect.txt','VulkanMemoryAllocator.txt','yyjson.txt',
                  'cgltf.txt','STB.txt','ufbx.txt','draco.txt','meshoptimizer.txt','TextureCodecs.txt','LICENSE_CC0') {
    Copy-Item -LiteralPath "$native\$file" -Destination $notices
}

# These four runtime assemblies are supplied by the locked MCP dependencies.
# Ship their actual package metadata and notices with the binaries.
$deps = Get-Content -LiteralPath "$managed\obj\Cosmic.Tools\project.assets.json" -Raw | ConvertFrom-Json
$packages = @($deps.libraries.PSObject.Properties | Where-Object { $_.Value.type -eq 'package' })
$allowed = @('Microsoft.Extensions.AI.Abstractions','Microsoft.Extensions.DependencyInjection.Abstractions',
             'Microsoft.Extensions.Logging.Abstractions','ModelContextProtocol.Core')
if ($packages.Count -ne $allowed.Count) { throw 'Review the managed dependency list before packaging.' }
$summary = @('Cosmic managed starter dependencies',
             'See yyjson.txt for the MIT terms and SPIRV-Reflect.txt for the Apache 2.0 terms.', '')
foreach ($entry in $packages) {
    $package = $null
    foreach ($folder in $deps.packageFolders.PSObject.Properties.Name) {
        $path = Join-Path $folder $entry.Value.path
        if (Test-Path -LiteralPath $path -PathType Container) { $package = $path; break }
    }
    if (!$package) { throw "Missing restored package $($entry.Name)" }
    $spec = (Get-ChildItem -LiteralPath $package -File -Filter '*.nuspec').FullName
    $info = ([xml](Get-Content -LiteralPath $spec -Raw -Encoding utf8)).package.metadata
    if ($info.id -notin $allowed -or "$($info.id)/$($info.version)" -ne $entry.Name -or
        $info.license.InnerText -notin 'MIT','Apache-2.0') { throw "Review package $($entry.Name)" }
    $dir = New-Item -ItemType Directory -Path "$notices\$($info.id)-$($info.version)"
    Copy-Item -LiteralPath $spec -Destination $dir
    Get-ChildItem -LiteralPath $package -File -Filter '*NOTICE*' | Copy-Item -Destination $dir
    Copy-Item -LiteralPath "$bin\Cosmic.Tools\release\$($info.id).dll" -Destination $tools
    $summary += "$($entry.Name)  $($info.license.InnerText)  $($info.copyright)"
}
$summary | Set-Content -LiteralPath "$notices\Managed.txt" -Encoding utf8

Add-Type -AssemblyName System.IO.Compression.FileSystem
[IO.Compression.ZipFile]::CreateFromDirectory($stage,$zip)
[IO.Compression.ZipFile]::ExtractToDirectory($zip,$extracted)
$files = Get-ChildItem -LiteralPath $stage -File -Recurse
if ($files.Count -ne @(Get-ChildItem -LiteralPath $extracted -File -Recurse).Count) { throw 'File count mismatch.' }
foreach ($file in $files) {
    Assert-MatchingFiles $file.FullName (Join-Path $extracted $file.FullName.Substring($stage.Length + 1))
}

if ($PackageOnly) { Write-Host "Verified archive $zip"; return }
if ($Core) {
    & "$PSScriptRoot/TestEditableStarters.ps1" -Tools "$extracted/bin/Cosmic.Tools/release/Cosmic.Tools.exe" -Output "$out/Projects" -Render:(!$SkipGpu)
    return
}
$script = Join-Path $extracted 'Project.ps1'
$game = Join-Path $extracted 'Game'
$tool = Join-Path $extracted 'bin\Cosmic.Tools\release\Cosmic.Tools'
$app = Join-Path $extracted 'bin\Cosmic.Player\release\Cosmic.Player.exe'
$checks = Join-Path $bin 'Cosmic.Checks\release\Cosmic.Checks.dll'
$mcp = Join-Path $extracted 'bin\Cosmic.Tools\release\Cosmic.MCP.dll'
$mcpWork = (New-Item -ItemType Directory -Path "$out\MCP").FullName
dotnet $checks --mcp-host "$source\Orbit.scene.json" $mcpWork $mcp
if ($LASTEXITCODE) { throw 'Extracted standalone MCP verification failed.' }
& $script -BuildOnly
& $script -Meridian -BuildOnly
& "$PSScriptRoot\TestLevelGuide.ps1" -Kit $extracted -Checks $checks -OutputDirectory "$out\LevelGuide"
& "$PSScriptRoot\TestCharacterGuide.ps1" -Kit $extracted -Checks $checks -OutputDirectory "$out\CharacterGuide"
& "$PSScriptRoot\TestAudioProject.ps1" -Runtime $extracted -OutputDirectory "$out\AudioGuide" -Packaged -ManagedOnly
& "$PSScriptRoot\TestGameUI.ps1" -Runtime $extracted -OutputDirectory "$out\UiGuide" -Packaged -ManagedOnly
if ($Physics) {
    & "$PSScriptRoot\TestRelay.ps1" -Bin $bin -OutputDirectory "$out\Relay" -StarterDirectory $extracted -Player:(!$SkipGpu)
    & "$PSScriptRoot\TestMarbleRack.ps1" -Kit $extracted -Checks $checks -OutputDirectory "$out\MarbleRack" -Player:(!$SkipGpu)
}
# Exercise the exact commands in the starter guide on the extracted script.
$sourceScene = Join-Path $extracted 'Meridian\Assets\Game.scene.json'
$sourceHash = (Get-FileHash -LiteralPath $sourceScene).Hash
$listing = & $script -Meridian -Inspect | ConvertFrom-Json
$star = @($listing.objects | Where-Object name -eq 'Pole star')
if ($star.Count -ne 1 -or $star[0].id -ne '13' -or $star[0].scripts[0] -ne '4109') {
    throw 'The component inspector did not find the Meridian jewel.'
}
$variant = Join-Path $out 'Raised jewel.scene.json'
$edited = & $script -Meridian -Inspect -ObjectId 13 -Component 4109 -Set 'Height=0.98','Reverse=true' -SaveAs $variant |
    ConvertFrom-Json
if ($edited.values.Count -ne 2 -or $edited.values[0].number -ne 0.98 -or !$edited.values[1].boolean) {
    throw 'The inspector did not save both settings.'
}
$reading = & $script -Meridian -Inspect -ObjectId 13 -Component 4109 -Scene $variant -WithoutScripts | ConvertFrom-Json
if ($reading.registered -or $reading.values.Count -ne 2) { throw 'Reading the scene required user code.' }
$cleared = & $script -Meridian -Inspect -Scene $variant -ObjectId 13 -Component 4109 -Reset 'Height','Reverse' -SaveAs "$out\Reset.scene.json" |
    ConvertFrom-Json
if ($cleared.values.Count -ne 0 -or (Get-FileHash -LiteralPath $sourceScene).Hash -ne $sourceHash) {
    throw 'Clearing fields failed or the original scene was overwritten.'
}
Write-Host 'The local script inspector listed, edited, reopened and reset both game settings.'
$utf8 = [System.Text.UTF8Encoding]::new($false)
$alternate = Join-Path $extracted 'Meridian\Alternate.bindings.json'
$controls = (& $script -Meridian -Inspect -Bindings $alternate | ConvertFrom-Json).actions
if ($controls.buttons.Count -ne 1 -or $controls.buttons[0].name -cne 'Reset' -or
    $controls.buttons[0].controls[0] -cne 'Key.Space' -or $controls.movement[0].controls[0] -cne 'Key.J') {
    throw 'The inspector lost the alternate movement layout or Reset binding.'
}
foreach ($mode in 'Inspect','Full','MeridianInspect','MeridianFull') {
    $config = Join-Path $out "$mode.json"
    $instrument = $mode.StartsWith('Meridian')
    $json = if ($mode -eq 'MeridianFull') { & $script -McpConfig -Meridian -Preview -AllowCopies -Bindings $alternate }
            elseif ($mode.EndsWith('Full')) { & $script -McpConfig -Preview -AllowCopies }
            else { & $script -McpConfig -Meridian:$instrument -WithoutScripts }
    [IO.File]::WriteAllText($config,$json,$utf8)
    dotnet $checks --starter $config
    if ($LASTEXITCODE) { throw "MCP configuration $mode failed." }
}
$dial = Join-Path $extracted 'Meridian'
$dialAssembly = Join-Path $dial 'bin\Release\net10.0\Game.dll'
dotnet $checks --import-soak "$dial\Assets" $dialAssembly "$tool.dll" 8 $out
if ($LASTEXITCODE) { throw 'Repeated imported game authoring failed.' }
# Import a completely separate game outside the kit. Attach and save
# the provided Move behaviour using the real generated MCP configuration.
$fresh = Join-Path $out ('Created game ' + [char]0x03a9)
& "$extracted\NewGame.ps1" -Source "$dial\Assets\Source\Meridian.gltf" -Destination $fresh -TextureSize 128 -ChartDensity 12
& $script -GameDirectory $fresh -BuildOnly
$index = & $script -GameDirectory $fresh -Inspect | ConvertFrom-Json
$target = $index.objects | Where-Object name -eq 'Solar dial'
$manual = Join-Path $fresh 'Edited.scene.json'
$attached = & $script -GameDirectory $fresh -Inspect -ObjectId $target.id -Component 1 -Attach -Set 'Speed=0.75' -SaveAs $manual |
    ConvertFrom-Json
if ($attached.values[0].number -ne 0.75) { throw 'Failed to attach and configure the new component.' }
$diagnostics = Join-Path $out 'Diagnostics.log'
$live = & $script -GameDirectory $fresh -Observe -Scene $manual -ObjectId $target.id -Component 1 -Ticks 43 -Diagnostics 2> $diagnostics |
    ConvertFrom-Json
$line = Get-Content -LiteralPath $diagnostics -Raw
if (!$line.StartsWith('Cosmic diagnostics ')) { throw 'New game missing diagnostics.' }
$notes = $line.Substring('Cosmic diagnostics '.Length) | ConvertFrom-Json
if ($notes.records.Count -ne 1 -or $notes.records[0].objectId -ne $target.id -or
    $notes.records[0].script -ne '1' -or $notes.records[0].tick -ne '0' -or $notes.records[0].phase -ne 'Start' -or
    $notes.records[0].message -ne 'Move ready speed=0.75') { throw 'Project diagnostic or component settings changed.' }
foreach ($invalid in @(@{BuildOnly=$true},@{McpConfig=$true;WithoutScripts=$true})) {
    try { & $script @invalid -Diagnostics; throw 'Unexpected diagnostics without script execution.' }
    catch { if ($_.Exception.Message -notlike 'Diagnostics require*') { throw } }
}
Write-Host 'New game diagnostic matched the object, component and speed at startup.'
if ($live.state.tick -ne '43' -or $live.fields.Count -ne 2 -or $live.fields[0].name -ne 'Sprinting' -or
    $live.fields[0].value.boolean -ne $false -or $live.fields[1].name -ne 'Position' -or $live.fields[1].value.vector.Count -ne 3) {
    throw 'The extracted live inspector lost a field or advanced the wrong number of ticks.'
}
Write-Host 'The live inspector read Sprinting and Position at tick 43.'
$freshConfig = Join-Path $out 'Created.json'
try { & $script -GameDirectory $fresh -McpConfig -WithoutScripts -ReloadScripts; throw 'Unexpected reload without scripts.' }
catch { if ($_.Exception.Message -notlike 'Script reload requires*') { throw } }
$json = & $script -GameDirectory $fresh -McpConfig -AllowCopies -Diagnostics -ReloadScripts
[IO.File]::WriteAllText($freshConfig,$json,$utf8)
# The check compiles the edit while the first build is still playing.
# The source and outputs are in this test's newly created game only.
$movement = Join-Path $fresh 'Move.cs'
$before = [IO.File]::ReadAllBytes($movement)
$code = [IO.File]::ReadAllText($movement)
$edited = $code.Replace('2 * Speed','4 * Speed')
if ($code -ceq $edited) { throw 'Missing sprint setting in sample.' }
try {
    [IO.File]::WriteAllText($movement,$edited,$utf8)
    dotnet $checks --starter-import $freshConfig $fresh
    if ($LASTEXITCODE) { throw 'New game script attachment, replacement or authoring failed.' }
} finally {
    [IO.File]::WriteAllBytes($movement,$before)
    & $script -GameDirectory $fresh -BuildOnly
}
$saved = @(Get-ChildItem -LiteralPath $fresh -File -Filter 'Cosmic-*.scene.json')
if ($saved.Count -ne 1) { throw 'Expected a single scene copy.' }
$human = Get-Content -LiteralPath $manual -Raw -Encoding utf8 | ConvertFrom-Json
$agent = Get-Content -LiteralPath $saved[0].FullName -Raw -Encoding utf8 | ConvertFrom-Json
# The MCP client created and undid a temporary group. The high water mark
# records those two IDs. Compare all live objects, including typed fields.
if (($human.objects | ConvertTo-Json -Depth 20 -Compress) -cne ($agent.objects | ConvertTo-Json -Depth 20 -Compress)) {
    throw 'The inspector and MCP attached different components.'
}
Write-Host 'The inspector and MCP produced the same live objects and component values.'
& "$extracted\bin\Cosmic.Tools\release\CosmicImport.exe" cook "$fresh\Assets\Game.library.json" "$out\Created.cpack"
if ($LASTEXITCODE) { throw 'Standalone content cook failed.' }
$portable = Join-Path $out ('Deployed & ' + [char]0x03a9)
$receipt = & "$extracted\ExportGame.ps1" -TrustedProject $fresh -Scene $saved[0].FullName -Destination $portable
if (!$receipt.Packed -or $receipt.Physics -ne [bool]$Physics -or !$receipt.Verification.Contains($receipt.Name)) {
    throw 'The packaged game reported an incorrect runtime configuration.'
}
$receipt | ConvertTo-Json | Set-Content -LiteralPath "$out\GameBuild.json" -Encoding utf8NoBOM
Assert-MatchingFiles "$out\Created.cpack" "$portable\Assets\Game.cpack"
$standalone = Join-Path $out ('Moved game ' + [char]0x03a9)
[IO.Directory]::Move($portable,$standalone)
& "$standalone\Play.exe" --verify-build
if ($LASTEXITCODE) { throw 'Relocated game verification failed.' }
$forbidden = @(Get-ChildItem -LiteralPath $standalone -File -Recurse |
    Where-Object { $_.Extension -in '.cs','.csproj','.pdb','.gltf','.glb','.ps1','.bak' -or
                   $_.Name -in 'Orbit.dll','Cosmic.Tools.dll','Cosmic.Authoring.dll','Cosmic.Transport.dll','Cosmic.MCP.dll','Cosmic.Studio.dll','CosmicImport.exe','Game.library.json' })
if ($forbidden.Count) { throw "Unexpected files in the exported game. $forbidden" }
$options = @('--scene',"$game\Observatory.scene.json",'--scripts',"$game\bin\Release\net10.0\Game.dll",
             '--catalog',"$game\Orbit.assets.json")
$result = & "$tool.exe" @options --ticks 60
if ($LASTEXITCODE) { throw 'Headless startup with custom components failed.' }
$report = ($result | ConvertFrom-Json).State
if ($report.Tick -ne '60' -or $report.ObjectCount -ne 138 -or !$report.Playing) { throw 'Unexpected starter scene.' }

if ($SkipGpu) {
    dotnet $checks --meridian "$dial\Assets" $dialAssembly "$tool.dll" $out
    if ($LASTEXITCODE) { throw 'Standalone Meridian headless checks failed.' }
} else {
    dotnet $checks --imported-player "$dial\Assets" $dialAssembly "$tool.dll" "$dial\Unlock.input.json" $out
    if ($LASTEXITCODE) { throw 'Standalone imported player checks failed.' }
    $settingsLog = Join-Path $out 'Raised.log'
    & $app --scene $variant --library "$dial\Assets\Game.library.json" --scripts $dialAssembly --frames 100 --input "$dial\Unlock.input.json" --size 960x540 --pipeline-cache "$extracted\Cache" --verify --validation --diagnostics --capture "$out\Raised.png" 2>&1 |
        Out-File -LiteralPath $settingsLog -Encoding utf8
    $original = @(Get-ChildItem -LiteralPath $out -Directory -Filter 'Meridian-*')
    if ($LASTEXITCODE -or $original.Count -ne 1 -or
        !(Select-String -LiteralPath $settingsLog -SimpleMatch 'Headless replay matched all 22 world matrices at tick 400' -Quiet) -or
        !(Select-String -LiteralPath $settingsLog -SimpleMatch 'Validation errors: 0' -Quiet) -or
        (Select-String -LiteralPath $settingsLog -SimpleMatch 'VUID-' -Quiet) -or
        (Get-FileHash -LiteralPath "$out\Raised.png").Hash -eq (Get-FileHash -LiteralPath "$($original[0].FullName)\Source.png").Hash) {
        throw "The inspector variant failed to render or match headless replay. Inspect $settingsLog"
    }
    # Read a real recording with the generated configuration. Keep the
    # game at its edit pose and check the Reset event at tick 401.
    $replay = Join-Path $original[0].FullName 'ResetTap.creplay'
    $config = Join-Path $out 'MeridianReplay.json'
    $json = & $script -McpConfig -Meridian -Preview -AllowCopies -Replay $replay
    [IO.File]::WriteAllText($config,$json,$utf8)
    dotnet $checks --starter $config
    if ($LASTEXITCODE) { throw 'The packaged MCP server did not expose the selected recording.' }
    $dialLog = Join-Path $out 'Meridian.log'
    & "$extracted\PlayMeridian.cmd" --check 2>&1 | Out-File -LiteralPath $dialLog -Encoding utf8
    if ($LASTEXITCODE -or !(Select-String -LiteralPath $dialLog -SimpleMatch 'Headless replay matched all 22 world matrices at tick 400' -Quiet)) {
        throw "Meridian launcher failed. Inspect $dialLog"
    }
    $freshLog = Join-Path $out 'Created.log'
    & $app --scene $saved[0].FullName --library "$out\Created.cpack" --scripts "$fresh\bin\Release\net10.0\Game.dll" --frames 30 --size 640x360 --input "$dial\Unlock.input.json" --pipeline-cache "$extracted\Cache" --verify --validation --diagnostics --capture "$out\Created.png" 2>&1 |
        Out-File -LiteralPath $freshLog -Encoding utf8
    if ($LASTEXITCODE -or !(Select-String -LiteralPath $freshLog -SimpleMatch 'Headless replay matched all 18 world matrices at tick 120' -Quiet) -or
        !(Select-String -LiteralPath $freshLog -SimpleMatch 'Validation errors: 0' -Quiet) -or
        (Select-String -LiteralPath $freshLog -SimpleMatch 'VUID-' -Quiet)) {
        throw "New game replay failed. Inspect $freshLog"
    }
    & "$standalone\Play.exe" --frames 30 --size 640x360 --input "$dial\Unlock.input.json" --pipeline-cache "$extracted\Cache" --verify --validation --diagnostics --capture "$out\Exported.png" 2>&1 |
        Out-File -LiteralPath "$out\Exported.log" -Encoding utf8
    if ($LASTEXITCODE -or !(Select-String -LiteralPath "$out\Exported.log" -SimpleMatch 'Headless replay matched all 18 world matrices at tick 120' -Quiet) -or
        !(Select-String -LiteralPath "$out\Exported.log" -SimpleMatch 'Validation errors: 0' -Quiet) -or
        (Select-String -LiteralPath "$out\Exported.log" -SimpleMatch 'VUID-' -Quiet)) {
        throw 'Relocated imported game failed replay.'
    }
    Assert-MatchingFiles "$out\Created.png" "$out\Exported.png"
    Write-Host 'The exported game matched the independent pack, inspector scene and 120-tick player capture.'
    & (Join-Path $PSScriptRoot 'CheckManagedPlayer.ps1') -Executable $app -ToolHost "$tool.dll" -CreationExample "$extracted\AddMoon.json" -OutputDirectory "$out\Checks"
    # Exercise the actual command file, including its paths with spaces and
    # Unicode. Pipeline persistence is optional on the local Vulkan driver.
    $launcher = Join-Path $extracted 'Play.cmd'
    foreach ($pass in 1,2) {
        $check = Join-Path $out "Launcher-$pass.log"
        & $launcher --check 2>&1 | Out-File -LiteralPath $check -Encoding utf8
        $code = $LASTEXITCODE
        $text = Get-Content -LiteralPath $check -Raw
        if ($code -or $text -notmatch 'Headless replay matched all 138 world matrices at tick 60\b' -or
            $text -notmatch 'Orbit frames=15 ticks=60 retries=0 droppedTicks=0 world=([0-9a-f]{16})') {
            throw "Bundled launcher verification failed. Inspect $check"
        }
        if ($pass -eq 1) { $digest = $Matches[1] }
        elseif ($digest -ne $Matches[1]) { throw 'Launcher world digest changed between runs.' }
    }
    Write-Host "Both bundled launcher replays matched at tick 60 with world digest $digest"
    $image = Join-Path $extracted 'External.png'
    $log = Join-Path $out 'External.log'
    & $app @options --frames 15 --size 640x360 --validation --diagnostics --capture $image 2>&1 |
        Out-File -LiteralPath $log -Encoding utf8
    if ($LASTEXITCODE -or !(Select-String -LiteralPath $log -SimpleMatch 'Validation errors: 0' -Quiet) -or
        (Select-String -LiteralPath $log -SimpleMatch 'VUID-' -Quiet) -or
        !(Select-String -LiteralPath $log -SimpleMatch 'Managed fixed callback bytes=0' -Quiet)) {
        throw "Rendered starter component checks failed. Inspect $log"
    }
    Assert-MatchingFiles "$out\Checks\Automatic.png" $image
    Write-Host 'The rebuilt game produced an identical image to the bundled player.'
    & "$PSScriptRoot\TestGameSaves.ps1" -Kit $extracted -OutputDirectory "$out\Checkpoints"
    if ($LASTEXITCODE) {throw 'Checkpoint tests failed in the extracted starter.'}
}
Write-Host "Verified $($files.Count) starter files. Archive at $zip"
