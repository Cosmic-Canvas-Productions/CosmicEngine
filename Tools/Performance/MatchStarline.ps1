#requires -Version 7.4
# A private timing fixture. The engine is the candidate and the game is
# exactly the reference. Never use this output as a release or as a project.
[CmdletBinding()]
param(
    [Parameter(Mandatory)][string] $TrustedReference,
    [Parameter(Mandatory)][string] $TrustedCandidate,
    [Parameter(Mandatory)][string] $TrustedProject,
    [Parameter(Mandatory)][ValidatePattern('^[a-zA-Z0-9][a-zA-Z0-9_-]{0,62}$')][string] $Name,
    [string] $TrustedRuntime="$PSScriptRoot/../../out/Managed"
)
Set-StrictMode -Version Latest
$ErrorActionPreference='Stop'
$root=(Get-Item -LiteralPath "$PSScriptRoot/../..").FullName
$reference=(Get-Item -LiteralPath $TrustedReference).FullName
$candidate=(Get-Item -LiteralPath $TrustedCandidate).FullName
$source=(Get-Item -LiteralPath $TrustedProject).FullName
$tool=(Get-Item -LiteralPath "$TrustedRuntime/bin/Cosmic.Tools/release/Cosmic.Tools.dll").FullName
$dest=Join-Path $root "out/Benchmarks/$Name"
foreach ($path in "$root/out","$root/out/Benchmarks",$source,$reference,$candidate) {
    if ((Test-Path -LiteralPath $path) -and ((Get-Item -LiteralPath $path -Force).Attributes -band [IO.FileAttributes]::ReparsePoint)) {
        throw 'Use ordinary local inputs and destinations.'
    }
}
if (Test-Path -LiteralPath $dest) { throw 'Choose a new timing folder.' }
if ([IO.DriveInfo]::new($root).AvailableFreeSpace -lt 1GB) { throw 'Allow 1 GiB free for export.' }

function Get-VerifiedStarlineFiles([string] $Folder) {
    $manifest=Get-Content -LiteralPath "$Folder/Game.cosmicbuild" -Raw | ConvertFrom-Json
    if ($manifest.name -cne 'Starline' -or $manifest.cosmicBuild -ne 5) { throw 'Expected a Starline export.' }
    $files=@{}
    foreach ($item in $manifest.files) {
        $path=$item.path
        if ($path -match '(^|/)\.\.?(/|$)|^/|:|\\' -or $files.ContainsKey($path)) { throw 'Unexpected manifest path.' }
        $file=Get-Item -LiteralPath "$Folder/$path"
        if ($file.Length -ne $item.bytes -or (Get-FileHash -LiteralPath $file.FullName).Hash -ne $item.sha256) {
            throw "Incorrect file identity for $path"
        }
        $files[$path]=$item.sha256
    }
    $all=@(Get-ChildItem -LiteralPath $Folder -Force -Recurse)
    if (@($all | Where-Object { $_.Attributes -band [IO.FileAttributes]::ReparsePoint }).Count -or
        @($all | Where-Object { !$_.PSIsContainer }).Count -ne $files.Count+1) { throw 'Use a pristine export.' }
    return [pscustomobject]@{ Manifest=$manifest; Files=$files; Sha256=(Get-FileHash -LiteralPath "$Folder/Game.cosmicbuild").Hash }
}

$base=Get-VerifiedStarlineFiles $reference
$normal=Get-VerifiedStarlineFiles $candidate
foreach ($key in 'sources','id','content','native','physics') {
    if ($base.Manifest.$key -cne $normal.Manifest.$key) { throw "Different game $key" }
}
foreach ($key in $base.Files.Keys) {
    if (($key.StartsWith('Assets/') -or $key -eq 'Cosmic.dll') -and $base.Files[$key] -ne $normal.Files[$key]) {
        throw "Different game input $key"
    }
}
& "$root/Tests/GameMethods.ps1" -TrustedBaseline "$reference/Scripts/Game.dll" -TrustedCandidate "$candidate/Scripts/Game.dll"
$version=(Get-Item -LiteralPath "$reference/Scripts/Game.dll").VersionInfo.ProductVersion
if ($version -notmatch '\+([a-f0-9]{40})$') { throw 'Expected a game source revision in the reference assembly.' }
$gameRevision=$Matches[1]
$project=Join-Path $dest 'Project'
$player=Join-Path $dest 'Player'
$null=New-Item -ItemType Directory -Path $dest
$null=New-Item -ItemType Directory -Path $project
foreach ($folder in 'Assets','API','Scripts','Scenes') {
    $dir=Get-Item -LiteralPath "$source/$folder"
    if ($dir.Attributes -band [IO.FileAttributes]::ReparsePoint -or
        @(Get-ChildItem -LiteralPath $dir.FullName -Recurse -Force -Attributes ReparsePoint).Count) { throw 'Redirected project input.' }
    Copy-Item -LiteralPath $dir.FullName -Destination "$project/$folder" -Recurse
}
foreach ($namePart in 'Game.cosmicproject','Game.csproj') {
    [IO.File]::Copy("$source/$namePart","$project/$namePart",$false)
}
# The managed script compiler uses the enclosing checkout's revision by
# default. Pin only this private script compilation and verify every byte.
$prior=$env:SourceRevisionId
try {
    $env:SourceRevisionId=$gameRevision
    dotnet $tool --export-project $project --destination $player
    if ($LASTEXITCODE) { throw 'Could not build timing fixture.' }
} finally { $env:SourceRevisionId=$prior }
$fixture=Get-VerifiedStarlineFiles $player
if ($fixture.Manifest.scripts -cne $base.Manifest.scripts -or $fixture.Manifest.sources -cne $base.Manifest.sources -or
    $fixture.Files.Count -ne $normal.Files.Count) { throw 'Game identity differs. Do not compare this fixture.' }
foreach ($key in $normal.Files.Keys) {
    $expected=if ($key.StartsWith('Scripts/')) { $base.Files[$key] } else { $normal.Files[$key] }
    if ($fixture.Files[$key] -ne $expected) { throw "Unexpected timing input $key" }
}
& "$player/Play.exe" --verify-build
if ($LASTEXITCODE) { throw 'Player verification failed.' }
$proof=[ordered]@{
    schema=1; purpose='Private benchmark only'; gameRevision=$gameRevision; sources=$base.Manifest.sources
    referenceManifest=$base.Sha256; candidateManifest=$normal.Sha256; fixtureManifest=$fixture.Sha256
    referenceScripts=$base.Manifest.scripts; candidateScripts=$normal.Manifest.scripts; fixtureScripts=$fixture.Manifest.scripts
    files=$fixture.Files.Count; nativePlayer=$fixture.Files['CosmicNative.dll']; managedPlayer=$fixture.Files['Cosmic.Player.dll']
}
$proof | ConvertTo-Json | Set-Content -LiteralPath "$dest/Verified.json" -Encoding utf8NoBOM
Write-Host "Verified reference game and candidate engine in $player"
