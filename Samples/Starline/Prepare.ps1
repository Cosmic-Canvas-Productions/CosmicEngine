# Rebuild from source with one explicitly selected Windows kit. Inputs may
# include trusted game code. All compiler output goes into a fresh directory.
[CmdletBinding()]
param(
    [Parameter(Mandatory)] [string] $Runtime,
    [Parameter(Mandatory)] [string] $OutputDirectory,
    [string] $CharacterTools,
    [string] $Python = 'python',
    [switch] $Install,
    [switch] $Development
)
Set-StrictMode -Version Latest
$ErrorActionPreference = 'Stop'
if ($Development -and $Install) { throw 'Use -Development only for a private build mirror.' }
$kit = (Get-Item -LiteralPath $Runtime).FullName
$tools = "$kit\bin\Cosmic.Tools\release"
if (!$CharacterTools) { $CharacterTools = "$kit\examples\Mica" }
$art = (Get-Item -LiteralPath $CharacterTools).FullName
$reference = Get-Content -LiteralPath "$PSScriptRoot\Checks\Reference.json" -Raw | ConvertFrom-Json
$manifest = Get-Content -LiteralPath "$PSScriptRoot\Game.cosmicproject" -Raw | ConvertFrom-Json
if ($manifest.id -cne $reference.id -or $manifest.name -cne 'Starline') { throw 'Unexpected Starline identity.' }
function Assert-StarlineFile([string] $Path, [string] $Expected) {
    $file = Get-Item -LiteralPath $Path
    if ($file.PSIsContainer -or ($file.Attributes -band [IO.FileAttributes]::ReparsePoint) -or
        (Get-FileHash -LiteralPath $file.FullName).Hash -ne $Expected) {
        throw "Unexpected file or checksum at $Path"
    }
}
foreach ($file in 'Aster.py','Mica.py') { Get-Item -LiteralPath "$art\$file" | Out-Null }
$api = (Get-FileHash -LiteralPath "$tools\Cosmic.dll").Hash
Assert-StarlineFile "$kit\bin\Cosmic.Player\release\Cosmic.dll" $api
if (Test-Path -LiteralPath "$kit\bin\Cosmic.Studio") {
    Assert-StarlineFile "$kit\bin\Cosmic.Studio\release\Cosmic.dll" $api
}
Assert-StarlineFile "$PSScriptRoot\Starline.creplay" $reference.film.inputSha256
if (Test-Path -LiteralPath $OutputDirectory) { throw 'Choose a new Starline output folder.' }
$out = (New-Item -ItemType Directory -Path $OutputDirectory).FullName
$work = (New-Item -ItemType Directory -Path "$out\Generated").FullName
$game = Join-Path $out 'Starline'
# The authored filename is part of the asset and rig fingerprints.
$glb = Join-Path $work 'Starline.glb'
& $Python -B "$PSScriptRoot\Art\Station.py" $art $glb
if ($LASTEXITCODE) { throw 'Station modeling or gait checks failed.' }
dotnet "$tools\Cosmic.Tools.dll" --create-project $game --name Starline --character $glb --size 32 --pose-slots 1 --scenery
if ($LASTEXITCODE) { throw 'Starline character import failed.' }
Assert-StarlineFile "$game\API\Cosmic.dll" $api
Assert-StarlineFile "$game\Game.csproj" (Get-FileHash -LiteralPath "$PSScriptRoot\Game.csproj").Hash
& $Python -B "$PSScriptRoot\Art\Setup.py" $game
if ($LASTEXITCODE) { throw 'Station setup failed.' }
if (!$Development) {
    Assert-StarlineFile "$work\Boots.cs" (Get-FileHash -LiteralPath "$PSScriptRoot\Scripts\Boots.cs").Hash
    Assert-StarlineFile "$game\Scripts\Route.cs" (Get-FileHash -LiteralPath "$PSScriptRoot\Scripts\Route.cs").Hash
    Assert-StarlineFile "$game\Assets\Game.scene.json" (Get-FileHash -LiteralPath "$PSScriptRoot\Assets\Game.scene.json").Hash
}
# Only the freshly created project receives the original identity and scripts.
Copy-Item -LiteralPath "$PSScriptRoot\Game.cosmicproject","$PSScriptRoot\Starline.creplay" -Destination $game
# The private import now represents the existing game. Keep an installed
# kit's new pin consistent with the preserved Starline identity.
$versionPath=Join-Path $game 'Game.cosmicversion'
if (Test-Path -LiteralPath $versionPath -PathType Leaf) {
    $pin=Get-Content -LiteralPath $versionPath -Raw | ConvertFrom-Json
    $pin.projectId=$manifest.id
    $pin.requirements.sceneFormat=(Get-Content -LiteralPath "$game\Assets\Game.scene.json" -Raw | ConvertFrom-Json -AsHashtable).cosmicScene
    $pin.requirements.required=@('audio','character','game-ui')
    $pin | ConvertTo-Json -Depth 8 | Set-Content -LiteralPath $versionPath -Encoding utf8NoBOM
}
foreach ($script in Get-ChildItem -LiteralPath "$PSScriptRoot\Scripts" -File -Filter '*.cs') {
    Copy-Item -LiteralPath $script.FullName -Destination "$game\Scripts"
}

dotnet build "$PSScriptRoot\Score\Starline.Score.csproj" -c Release --source $work --artifacts-path "$work\Score" -m:1 -p:UseSharedCompilation=false --disable-build-servers
if ($LASTEXITCODE) { throw 'Score compiler failed.' }
dotnet "$work\Score\bin\Starline.Score\release\Starline.Score.dll" "$work\Music"
if ($LASTEXITCODE) { throw 'Score synthesis failed.' }
dotnet "$tools\Cosmic.Tools.dll" --import-audio $game --source "$work\Music\Bank.json"
if ($LASTEXITCODE) { throw 'Starline audio import failed.' }
$generated = [ordered]@{'API/Cosmic.dll'=$api}
foreach ($entry in $reference.assets.PSObject.Properties) {
    Assert-StarlineFile (Join-Path $game $entry.Name) $entry.Value
    if ($entry.Name -ne 'Assets/Game.scene.json') { $generated[$entry.Name]=$entry.Value }
}
if ($Development) { Write-Host "Verified $($generated.Count-1) generated assets and API $api for development" }
else { Write-Host "Verified $($generated.Count-1) regenerated assets, the authored scene, both generated scripts and API $api" }

if ($Install) {
    # Install only generated inputs. Refuse an inconsistent API or local
    # edits before copying anything. Do not follow a redirected directory.
    foreach ($folder in 'API','Assets','Assets\Audio','Assets\Audio\Sources') {
        $path = Join-Path $PSScriptRoot $folder
        if ((Test-Path -LiteralPath $path) -and
            ((Get-Item -LiteralPath $path).Attributes -band [IO.FileAttributes]::ReparsePoint)) {
            throw "Choose a regular sample folder. Found a link at $path"
        }
    }
    foreach ($relative in $generated.Keys) {
        $path = Join-Path $PSScriptRoot $relative
        if (Test-Path -LiteralPath $path) { Assert-StarlineFile $path $generated[$relative] }
    }
    foreach ($relative in $generated.Keys) {
        $path = Join-Path $PSScriptRoot $relative
        if (!(Test-Path -LiteralPath $path)) {
            [IO.Directory]::CreateDirectory([IO.Path]::GetDirectoryName($path)) | Out-Null
            [IO.File]::Copy((Join-Path $game $relative),$path,$false)
        }
        Assert-StarlineFile $path $generated[$relative]
    }
    Write-Host "Installed generated inputs for $PSScriptRoot\Game.cosmicproject"
}
Write-Host "Editable copy ready at $game\Game.cosmicproject"
