# Package-time descriptor. Only run this script on a trusted Studio build.
# A launcher can read CosmicStudio.json without loading the editor or CLI.
[CmdletBinding()]
param(
    [Parameter(Mandatory)] [string] $Kit,
    [string] $GraphicsBuild = (& "$PSScriptRoot\Build\Path.ps1" Desktop),
    [switch] $Verify
)
Set-StrictMode -Version Latest
$ErrorActionPreference = 'Stop'
$root = (Get-Item -LiteralPath $Kit).FullName
$output = Join-Path $root 'CosmicStudio.json'
$tool = Join-Path $root 'bin\Cosmic.Tools\release\Cosmic.Tools.dll'
$contracts=foreach ($hostName in 'Cosmic.Player','Cosmic.Studio','Cosmic.Tools','Cosmic.MCP') {
    $folder=if ($hostName -eq 'Cosmic.MCP') {'Cosmic.Tools'} else {$hostName}
    & "$PSScriptRoot/Build/ValidateHosts.ps1" -Directory "$root/bin/$folder/release" -HostName $hostName -PassThru
}
$raw = dotnet $tool --list-templates
if ($LASTEXITCODE) { throw 'Could not list templates from the packaged tool.' }
$templates = @($raw | ConvertFrom-Json)
$ids = [Collections.Generic.HashSet[string]]::new([StringComparer]::OrdinalIgnoreCase)
foreach ($entry in $templates) {
    if ($entry.id -cnotmatch '^[a-z][a-z0-9-]{0,47}$' -or !$ids.Add($entry.id) -or
        !$entry.name -or !$entry.description -or $entry.content -cnotin 'catalog','library' -or
        $entry.requiresPhysics -isnot [bool] -or $entry.available -isnot [bool] -or !$entry.available) {
        throw 'Studio must include a complete, unambiguous set of working templates.'
    }
}
if (!$ids.Contains('empty')) { throw 'The core editable project template is missing.' }

$metadataPath=Join-Path $root 'bin/Cosmic.Engine.json'
$player=Join-Path $root 'bin/Cosmic.Player/release/Cosmic.Player.dll'
# Check the actual managed/native pair in this trusted kit, independent of
# the JSON version record embedded in the authoring tool.
$compiled=dotnet $player --check-layout | ConvertFrom-Json
if ($LASTEXITCODE -or !$compiled) { throw 'The packaged Player could not validate its compiled layout.' }
$profile=dotnet $tool --engine-profile | ConvertFrom-Json -AsHashtable
if ($LASTEXITCODE -or $profile.cosmicEngine -ne 1) { throw 'Could not load packaged engine metadata.' }
foreach ($contract in $contracts) {
    if ($contract.scriptAbi -ne $profile.scriptAbi -or $contract.physicsAbi -ne $profile.physicsAbi) {
        throw "$($contract.host) was built for script ABI $($contract.scriptAbi) and physics ABI $($contract.physicsAbi). Rebuild the kit against the same engine profile."
    }
}
if ($profile.playerSettingsBytes -ne $compiled.playerSettingsBytes -or $profile.scriptAbi -ne $compiled.scriptAbi) {
    throw "The packaged Player requires ABI $($compiled.scriptAbi) with $($compiled.playerSettingsBytes) settings bytes. Update Engine/Version.json and rebuild the kit."
}
if (!$Verify) {
    . "$PSScriptRoot/Build/Provenance.ps1"
    $profile.provenance=Get-CosmicProvenance (Split-Path -Parent $PSScriptRoot) $GraphicsBuild
    $profile.templates=$templates
    $profileBytes=[Text.Encoding]::UTF8.GetBytes(($profile | ConvertTo-Json -Depth 10))
    if ($profileBytes.Length -gt 65536) { throw 'The engine record exceeded 64 KiB.' }
    $record=[IO.File]::Open($metadataPath,'CreateNew','Write','None')
    try { $record.Write($profileBytes,0,$profileBytes.Length); $record.Flush($true) }
    finally { $record.Dispose() }
}

# Fingerprint the installed hosts, tools and launch scripts. The example
# projects are editable and are deliberately outside this identity.
[string[]]$paths = @('Project.ps1','NewGame.ps1','ExportGame.ps1','OpenStudio.cmd')
if ($profile.capabilities -contains 'checked-distribution') {
    $paths+='ImportAudio.ps1'
    foreach ($notice in Get-ChildItem -LiteralPath "$root/licenses" -Recurse -File -Force) {
        $relative=[IO.Path]::GetRelativePath($root,$notice.FullName).Replace('\','/')
        if ($relative -cnotmatch '^licenses/[-_.a-zA-Z0-9/]+$' -or ($notice.Attributes -band [IO.FileAttributes]::ReparsePoint)) {
            throw "Unexpected kit distribution file $relative"
        }
        $paths+=$relative
    }
}
foreach ($file in Get-ChildItem -LiteralPath (Join-Path $root 'bin') -File -Recurse -Force) {
    $relative = [IO.Path]::GetRelativePath($root,$file.FullName).Replace('\','/')
    if ($relative -cnotmatch '^bin/[-_.a-zA-Z0-9/]+$' -or ($file.Attributes -band [IO.FileAttributes]::ReparsePoint)) {
        throw "Unexpected kit binary path $relative"
    }
    $paths += $relative
}
[Array]::Sort($paths,[StringComparer]::Ordinal)
$catalog = [Text.StringBuilder]::new()
$files = @(foreach ($path in $paths) {
    $full = Join-Path $root $path
    $hash = (Get-FileHash -LiteralPath $full -Algorithm SHA256).Hash
    [void]$catalog.Append($hash).Append('  ').Append($path).Append([char]10)
    [ordered]@{ path=$path; bytes=(Get-Item -LiteralPath $full).Length; sha256=$hash }
})
foreach ($endpoint in 'Cosmic.Studio/release/Cosmic.Studio.exe','Cosmic.Studio/release/Cosmic.dll',
         'Cosmic.Tools/release/CosmicImport.exe','Cosmic.Tools/release/Cosmic.Tools.dll',
         'Cosmic.Studio/release/CosmicPhysics.dll','Cosmic.Studio/release/CosmicNative.dll',
         'Cosmic.Player/release/Cosmic.Player.exe','Cosmic.Player/release/CosmicNative.dll') {
    if ($paths -cnotcontains "bin/$endpoint") { throw "Missing Studio file $endpoint" }
}

# Preserve inspection of archived manifests while requiring the current
# authoring kit to contain a single .NET Core Avalonia host.
if (!$Verify -or ([IO.File]::Exists($metadataPath) -and
    (Get-Content -LiteralPath $metadataPath -Raw | ConvertFrom-Json).capabilities -contains 'studio-avalonia')) {
    if (@($paths -match '/Cosmic\.Studio\.(exe|dll)$').Count -ne 2 -or
        ($paths -match '^bin/Cosmic\.Orbit/|/ICSharpCode\.AvalonEdit\.dll$')) {throw 'Expected one editor in the Studio kit.'}
    foreach ($leaf in 'Cosmic.Studio.dll','Avalonia.Win32.dll','Avalonia.Skia.dll','Cosmic.Editor.UI.dll',
        'Cosmic.Editor.Avalonia.dll','CosmicGuard.dll','Packages/Kit/com.cosmic.bitmap/Worker/CosmicBitmap.exe') {
        if ($paths -cnotcontains "bin/Cosmic.Studio/release/$leaf") {throw "Missing Studio dependency $leaf"}
    }
    if ($profile.capabilities -contains 'studio-model-decoders') {
        foreach ($leaf in 'package.json','Worker/CosmicStl.exe') {
            if ($paths -cnotcontains "bin/Cosmic.Studio/release/Packages/Kit/com.cosmic.stl/$leaf") {
                throw "Missing Studio decoder dependency $leaf"
            }
        }
    }
    $options=(Get-Content -LiteralPath "$root/bin/Cosmic.Studio/release/Cosmic.Studio.runtimeconfig.json" -Raw | ConvertFrom-Json).runtimeOptions
    if ($options.framework.name -cne 'Microsoft.NETCore.App' -or $options.PSObject.Properties['frameworks']) {
        throw 'Studio must use only the .NET runtime.'
    }
}

# Previews are optional and still covered by the installation fingerprint.
foreach ($template in $templates) {
    $path="bin/Cosmic.Tools/release/Previews/$($template.id).png"
    $file=Join-Path $root $path
    if ($paths -cnotcontains $path) { continue }
    if ((Get-Item -LiteralPath $file).Length -gt 2097152) {
        throw "Oversized template image $path"
    }
    $png=[IO.File]::ReadAllBytes($file)
    if ($png.Length -lt 33 -or
        [Convert]::ToHexString($png,0,24) -cne '89504E470D0A1A0A0000000D494844520000028000000168') {
        throw "Expected a 640 by 360 PNG at $path"
    }
}

$encoding = [Text.UTF8Encoding]::new($false,$true)
$hash = [Security.Cryptography.SHA256]::HashData($encoding.GetBytes($catalog.ToString()))
$contentId = [Convert]::ToHexString($hash)
$json = [ordered]@{
    cosmicStudio=1
    platform='win-x64'
    dotnetMajor=10
    projectFormats=@(1)
    contentId=$contentId
    supportsModelImport=$true
    supportsAuthoredCapture=$true
    templates=$templates
    files=$files
} | ConvertTo-Json -Depth 6
$bytes = $encoding.GetBytes($json)
if ($bytes.Length -gt 65536) { throw 'The Studio descriptor exceeded 64 KiB.' }
if ($Verify) {
    if ((Get-Item -LiteralPath $output).Length -ne $bytes.Length -or
        ![string]::Equals($encoding.GetString([IO.File]::ReadAllBytes($output)),$json,[StringComparison]::Ordinal)) {
        throw 'The Studio descriptor differs from the extracted kit.'
    }
    if ([IO.File]::Exists($metadataPath)) {
        $inspection=dotnet $tool --engine-info --kit $root | ConvertFrom-Json
        if ($LASTEXITCODE -or $inspection.status -cne 'verified' -or $inspection.installation.contentId -cne $contentId) {
            throw 'Independent engine and Studio payload checks disagree.'
        }
    } elseif ($contentId -cnotin '194AD1739B008AC9E1EBCB189C4CB01EA5850DB19B5D1EC69B7764FBD6CEAAE6',
                            'D2EB348E0C71A897D5DAEC86BDFDA6258F69EA716E1D6D2CF76142EB159332CA') {
        # Only the two known five-template payloads predate --engine-info.
        throw 'Missing engine metadata for a versioned or unknown Studio installation.'
    }
    Write-Host "Verified Studio content $contentId with $($templates.Count) templates and $($files.Count) file hashes."
} else {
    $stream = [IO.File]::Open($output,[IO.FileMode]::CreateNew,[IO.FileAccess]::Write,[IO.FileShare]::None)
    try { $stream.Write($bytes,0,$bytes.Length); $stream.Flush($true) }
    finally { $stream.Dispose() }
}
