# Local Switchyard pilot. Use only a trusted starter built from this tree.
[CmdletBinding()]
param(
    [Parameter(Mandatory)] [string] $StarterZip,
    [string] $OutputDirectory = (& "$PSScriptRoot\Build\Path.ps1" Tests ("YardKit-" + (Get-Date -Format 'yyyyMMdd-HHmmss'))),
    [switch] $SkipGpu
)
Set-StrictMode -Version Latest
$ErrorActionPreference = 'Stop'
$root = (Get-Item -LiteralPath (Join-Path $PSScriptRoot '..')).FullName
$bin = (& "$PSScriptRoot\Build\Path.ps1" Managed 'bin')
$scripts = Join-Path $bin 'Switchyard.Game\release'
$source = Join-Path $root 'Samples\Games\Switchyard'
$kit = Join-Path $PSScriptRoot 'SwitchyardKit'
if (Test-Path -LiteralPath $OutputDirectory) { throw 'Choose a new directory for the game and its tests.' }
$out = (New-Item -ItemType Directory -Path $OutputDirectory).FullName
$stage = Join-Path $out 'stage'
$extracted = Join-Path $out ('Dispatch yard ' + [char]0x03a9)
$zip = Join-Path $out 'Switchyard-Windows-x64.zip'
$starter = Join-Path $out 'Starter'
$game = Join-Path $stage 'Switchyard'
function Confirm-SameFile([string] $First, [string] $Second) {
    if ((Get-FileHash -LiteralPath $First).Hash -ne (Get-FileHash -LiteralPath $Second).Hash) {
        throw "The files differ. Check $First and $Second"
    }
}

# Stage only the player, developer tools, notices and this game's files.
Add-Type -AssemblyName System.IO.Compression.FileSystem
[IO.Compression.ZipFile]::ExtractToDirectory((Get-Item -LiteralPath $StarterZip).FullName,$starter)
foreach ($file in 'Cosmic.Player\release\Cosmic.dll','Cosmic.Player\release\CosmicNative.dll',
                  'Cosmic.Player\release\Cosmic.Player.dll','Cosmic.Tools\release\Cosmic.Tools.dll',
                  'Cosmic.Tools\release\Cosmic.Authoring.dll','Cosmic.Tools\release\Cosmic.Transport.dll',
                  'Cosmic.Tools\release\Cosmic.dll','Cosmic.Tools\release\CosmicNative.dll') {
    Confirm-SameFile "$starter\bin\$file" "$bin\$file"
}
Confirm-SameFile "$starter\Project.ps1" "$PSScriptRoot\ManagedKit\Project.ps1"
New-Item -ItemType Directory -Path "$game\Assets\Source","$game\Compiled" | Out-Null
Copy-Item -LiteralPath "$starter\bin","$starter\licenses" -Destination $stage -Recurse
Copy-Item -LiteralPath "$starter\Project.ps1","$root\PlaySwitchyard.cmd","$kit\README.md" -Destination $stage
Copy-Item -LiteralPath "$scripts\Flecs.txt" -Destination "$stage\licenses"
Copy-Item -LiteralPath "$scripts\Switchyard.dll","$scripts\Switchyard.Game.dll" -Destination "$game\Compiled"
Copy-Item -LiteralPath "$kit\Game.csproj.in" -Destination "$game\Game.csproj"
foreach ($file in 'Components.cs','Dispatch.cs','Track.cs','Express.input.json') {
    Copy-Item -LiteralPath "$source\$file" -Destination $game
}
Copy-Item -LiteralPath "$source\Assets\Game.library.json","$source\Assets\Game.scene.json" -Destination "$game\Assets"
foreach ($file in 'Switchyard.gltf','Switchyard.bin','Ripple.png','Spun.png','Walnut.png') {
    Copy-Item -LiteralPath "$source\Assets\Source\$file" -Destination "$game\Assets\Source"
}

[IO.Compression.ZipFile]::CreateFromDirectory($stage,$zip)
[IO.Compression.ZipFile]::ExtractToDirectory($zip,$extracted)
$files = @(Get-ChildItem -LiteralPath $stage -File -Recurse)
if ($files.Count -ne @(Get-ChildItem -LiteralPath $extracted -File -Recurse).Count) { throw 'File count mismatch.' }
foreach ($file in $files) {
    Confirm-SameFile $file.FullName (Join-Path $extracted $file.FullName.Substring($stage.Length+1))
}

$project = Join-Path $extracted 'Project.ps1'
$yard = Join-Path $extracted 'Switchyard'
$test = Join-Path $out 'Checks'
$run = !$SkipGpu
& "$PSScriptRoot\TestSwitchyard.ps1" -Bin "$extracted\bin" -Scripts "$yard\Compiled\Switchyard.Game.dll" -Assets "$yard\Assets" -InputFile "$yard\Express.input.json" -OutputDirectory $test -Player:$run
& $project -GameDirectory $yard -BuildOnly
Confirm-SameFile "$yard\Compiled\Switchyard.dll" "$yard\bin\Release\net10.0\Switchyard.dll"
$recording = Join-Path $test 'Express.creplay'
foreach ($tick in 0,287,288,575,576,2159,2160) {
    $read = & $project -GameDirectory $yard -Observe -ObjectId 1 -Component 5101 -Replay $recording -AtTick $tick |
        ConvertFrom-Json
    $delivered = [Math]::Max(0,[int][Math]::Floor($tick/144)-3)
    if ($read.state.tick -ne [string]$tick -or $read.fields[1].value.integer -ne $delivered -or
        $read.fields[2].value.integer -ne $delivered -or $read.fields[8].value.integer -ne $tick) {
        throw "The recorded delivery ledger differs at tick $tick."
    }
}
Write-Host 'The inspector matched seven recorded checkpoints from startup to the final delivery.'
$replay = & $project -GameDirectory $yard -Observe -ObjectId 1 -Component 5101 -Replay $recording | ConvertFrom-Json
if ($replay.state.tick -ne '2160' -or $replay.fields[1].value.integer -ne 12) { throw 'Rebuilt game replay failed.' }
$variant = Join-Path $out 'Express.scene.json'
$edited = & $project -GameDirectory $yard -Inspect -ObjectId 1 -Component 5101 -Set 'Period=60','Pattern=4' -SaveAs $variant |
    ConvertFrom-Json
if ($edited.values.Count -ne 2) { throw 'Missing dispatch settings.' }
$fast = & $project -GameDirectory $yard -Observe -Scene $variant -ObjectId 1 -Component 5101 -Ticks 1 | ConvertFrom-Json
if ($fast.fields[9].value.integer -ne 60 -or $fast.fields[10].value.integer -ne 4 -or $fast.fields[5].value.integer -ne 120) {
    throw 'The packaged inspector did not apply both settings.'
}
$config = Join-Path $out 'Dispatch.json'
$json = & $project -GameDirectory $yard -McpConfig -Replay $recording -Preview:$run -Diagnostics -ReloadScripts
[IO.File]::WriteAllText($config,$json,[Text.UTF8Encoding]::new($false))
$world = Get-Content -LiteralPath "$test\World.txt" -Raw
dotnet "$bin\Cosmic.Checks\release\Cosmic.Checks.dll" --switchyard-config $config "$out\Rebuilt" $world
if ($LASTEXITCODE) { throw 'Rebuilt game MCP check failed.' }
if ($run) {
    foreach ($view in 'Board','Cached','Midway','Complete','Neutral','Restored','Replay') {
        Confirm-SameFile "$test\$view.png" "$out\Rebuilt\$view.png"
    }
    $log = Join-Path $out 'Launcher.log'
    & "$extracted\PlaySwitchyard.cmd" --check 2>&1 | Out-File -LiteralPath $log -Encoding utf8
    if ($LASTEXITCODE -or !(Select-String -LiteralPath $log -SimpleMatch "world=$world" -Quiet) -or
        !(Select-String -LiteralPath $log -SimpleMatch 'Managed fixed callback bytes=0' -Quiet)) {
        throw "Packaged game launcher failed. See $log"
    }
}
Write-Host "Verified $($files.Count) Switchyard files. Archive at $zip"
