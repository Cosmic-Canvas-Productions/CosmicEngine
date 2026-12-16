#requires -Version 7.4
# Combine trusted, completed verification runs. No compiler, project builds,
# historical inputs, saved games, or loose files from the build tree.
[CmdletBinding()]
param(
    [Parameter(Mandatory)] [string] $WindowsVerification,
    [Parameter(Mandatory)] [string] $StarlineVerification,
    [Parameter(Mandatory)] [string] $Destination
)
Set-StrictMode -Version Latest
$ErrorActionPreference = 'Stop'
$windows = (Get-Item -LiteralPath $WindowsVerification).FullName
$sample = (Get-Item -LiteralPath $StarlineVerification).FullName
$target = [IO.Path]::TrimEndingDirectorySeparator($ExecutionContext.SessionState.Path.GetUnresolvedProviderPathFromPSPath($Destination))
$parent = [IO.Path]::GetDirectoryName($target)
if (!$parent -or ![IO.Directory]::Exists($parent) -or (Test-Path -LiteralPath $target)) {
    throw 'Choose a new candidate folder under an existing directory.'
}
function Get-CandidateHash([string] $File) {
    (Get-FileHash -LiteralPath $File -Algorithm SHA256).Hash.ToLowerInvariant()
}
function Confirm-CandidateFile([string] $File, [string] $Expected) {
    if ((Get-CandidateHash $File) -ne $Expected) { throw "File mismatch in $File" }
}
function Read-CandidateJson([string] $File) {
    Get-Content -LiteralPath $File -Raw | ConvertFrom-Json -AsHashtable
}

# Use the Windows verifier's checksums and require the complete distribution.
$paths = @('Native/Cosmic-Windows-x64-Release.zip','Native/Lightwell-Windows-x64.zip',
    'Starter/Cosmic-Managed-Windows-x64.zip','StudioKit/Cosmic-Studio-Windows-x64.zip',
    'Switchyard/Switchyard-Windows-x64.zip')
$report = Get-Content -LiteralPath "$windows\Verification.md" -Raw
if (!$report.Contains('**Local checks passed**')) { throw 'Windows verification is incomplete.' }
$inputs = [ordered]@{}
foreach ($line in Get-Content -LiteralPath "$windows\SHA256SUMS.txt") {
    $expected,$relative = $line -split '  ',2
    if ($relative -cnotin $paths) { throw "Unexpected Windows archive $relative" }
    $source = Join-Path $windows $relative
    Confirm-CandidateFile $source $expected
    $inputs.Add([IO.Path]::GetFileName($relative), $source)
}
if ($inputs.Count -ne $paths.Count) { throw 'Verify Windows with -Studio and -Switchyard.' }
$stages = @(Import-Csv -LiteralPath "$sample\Stages.csv" | ForEach-Object { $_.Stage })
$required = 'Prepare Compile Checks Headless-clean Headless-practice Headless-pause Headless-miss ' +
    'Studio-clean Studio-practice Studio-pause Studio-miss Editing Assemblies Trace Cold Runs Again ' +
    'Performance Course StationFilm StationAudit Film FilmAudit'
if (($stages -join ' ') -cne $required) { throw 'Complete Starline verification with -Record before packaging.' }
$course = Read-CandidateJson "$sample\Course.json"
$film = Read-CandidateJson "$sample\Film.json"
$ref = Read-CandidateJson "$sample\Editable\Starline\Checks\Reference.json"
if ($course.diskRestores -ne 668 -or $course.mcp.checks -ne 40 -or $film.frameCount -ne $ref.film.frameCount) {
    throw 'Incomplete Starline proof.'
}
Confirm-CandidateFile "$sample\Film\Film.json" $film.manifest
$inputs.Add('Starline-Editable.zip', "$sample\Starline-Editable.zip")
$inputs.Add('Starline-Windows-x64.zip', "$sample\Candidate\Starline-Windows-x64.zip")
$locations = @{
    'Cosmic-Studio-Windows-x64.zip' = 'Studio'
    'Starline-Editable.zip' = 'Projects'
    'Starline-Windows-x64.zip' = 'Games'
}
# Read every entry, including those in the four archive-only kits. Record
# the uncompressed hashes and compare the extracted copies independently.
function Read-CandidateArchive([string] $Archive, [string] $ExtractTo) {
    $zip = [IO.Compression.ZipFile]::OpenRead($Archive)
    try {
        $files = [ordered]@{}
        foreach ($entry in $zip.Entries) {
            $name = $entry.FullName.Replace('\','/')
            if ($name -match '(^/|:|//|(?:^|/)\.{1,2}(?:/|$)|[. ](?:/|$))') {
                throw "Invalid entry $name in $Archive"
            }
            if ($name.EndsWith('/')) { continue }
            $stream = $entry.Open()
            try { $hash = [Convert]::ToHexString([Security.Cryptography.SHA256]::HashData($stream)).ToLowerInvariant() }
            finally { $stream.Dispose() }
            $files.Add($name,$hash)
        }
        if (!$files.Count) { throw "Empty package $Archive" }
        if ($ExtractTo) {
            [IO.Compression.ZipFileExtensions]::ExtractToDirectory($zip,$ExtractTo,$false)
            foreach ($entry in $files.GetEnumerator()) {
                Confirm-CandidateFile (Join-Path $ExtractTo $entry.Key) $entry.Value
            }
        }
        return $files
    } finally { $zip.Dispose() }
}

# Stage beside the requested folder and publish only a completely checked kit.
$stage = Join-Path $parent ('.cosmic-candidate-' + [Guid]::NewGuid().ToString('N'))
$archives = (New-Item -ItemType Directory -Path "$stage\Archives").FullName
try {
    $manifest = [ordered]@{
        platform = 'Windows x64 Release'
        managedVersion = $null
        apiSha256 = $null
        stages = $stages
        archives = [ordered]@{}
    }
    foreach ($item in $inputs.GetEnumerator()) {
        $name = $item.Key
        $copy = Join-Path $archives $name
        $sha = Get-CandidateHash $item.Value
        [IO.File]::Copy($item.Value,$copy)
        Confirm-CandidateFile $copy $sha
        $location = if ($locations.ContainsKey($name)) { Join-Path $stage $locations[$name] }
        $files = Read-CandidateArchive $copy $location
        $manifest.archives.Add($name, [ordered]@{
            sha256 = $sha
            bytes = (Get-Item -LiteralPath $copy).Length
            files = $files
        })
        Write-Host "$name verified $($files.Count) files"
    }

    $project = "$stage\Projects\Starline"
    $game = "$stage\Games\Starline"
    $player = "$stage\Studio\bin\Cosmic.Player\release"
    $manifest.managedVersion = [Diagnostics.FileVersionInfo]::GetVersionInfo("$player\Cosmic.dll").ProductVersion
    $manifest.apiSha256 = Get-CandidateHash "$player\Cosmic.dll"
    # Read the completed archives as data. A second kit can expose an
    # identical scripting API without being the project's selected engine.
    $metadata="$stage\Studio\bin\Cosmic.Engine.json"
    $version="$project\Game.cosmicversion"
    if ([IO.File]::Exists($metadata) -or [IO.File]::Exists($version)) {
        $profile=Read-CandidateJson $metadata
        $pin=Read-CandidateJson $version
        $kit=Read-CandidateJson "$stage\Studio\CosmicStudio.json"
        if ($profile.cosmicEngine -ne 1 -or $pin.cosmicVersion -ne 1 -or $pin.policy -cne 'pinned' -or
            $pin.projectId -cne $ref.id -or $pin.requirements.apiHash -ne $manifest.apiSha256 -or
            $kit.contentId -cnotmatch '^[A-F0-9]{64}$' -or $pin.preferredEngine.contentId -cne $kit.contentId -or
            $pin.preferredEngine.version -cne $profile.version) {
            throw 'The verified editable project and Studio archive select different installations.'
        }
        $manifest.engine=[ordered]@{
            version=$profile.version; channel=$profile.channel; build=$profile.build
            revision=$profile.provenance.revision; tree=$profile.provenance.tree
            contentId=$kit.contentId; hubProtocol=$profile.hubProtocol
        }
    }
    foreach ($api in "$project\API","$game","$stage\Studio\bin\Cosmic.Studio\release","$stage\Studio\bin\Cosmic.Tools\release") {
        Confirm-CandidateFile "$api\Cosmic.dll" $manifest.apiSha256
    }
    $tested = @(Import-Csv -LiteralPath "$windows\Binaries.csv" | ForEach-Object { $_.Hash })
    foreach ($file in 'Cosmic.dll','Cosmic.Player.dll','CosmicNative.dll','CosmicPhysics.dll') {
        $fingerprint = Get-CandidateHash "$player\$file"
        if ($fingerprint -notin $tested) { throw "Untested player binary $file" }
        Confirm-CandidateFile "$game\$file" $fingerprint
    }
    foreach ($item in $manifest.archives['Starline-Editable.zip'].files.GetEnumerator()) {
        Confirm-CandidateFile (Join-Path "$sample\Editable" $item.Key) $item.Value
    }
    $published = $manifest.archives['Starline-Windows-x64.zip'].files
    $exports = @(Import-Csv -LiteralPath "$sample\Candidate\RepeatExport.csv")
    if ($published.Count -ne $exports.Count) { throw 'Unexpected player file count.' }
    foreach ($row in $exports) {
        if ($published["Starline/$($row.File)"] -ne $row.SHA256) { throw "Different export file $($row.File)" }
        Confirm-CandidateFile (Join-Path "$sample\Candidate\Starline" $row.File) $row.SHA256
    }
    foreach ($item in $ref.assets.GetEnumerator()) {
        Confirm-CandidateFile (Join-Path $project $item.Key) $item.Value
    }
    foreach ($file in "$project\Game.cosmicproject","$game\Game.cosmicbuild") {
        if ((Read-CandidateJson $file).id -ne $ref.id) { throw "Wrong project identity in $file" }
    }
    Confirm-CandidateFile "$project\Starline.creplay" $ref.film.inputSha256
    if ($film.inputSha256 -ne $ref.film.inputSha256 -or $film.world -ne $ref.film.world -or
        $film.audioSha256 -ne $ref.film.audioSha256 -or $film.ui -ne $ref.film.ui) {
        throw 'Recording does not match the project.'
    }
    foreach ($name in 'Open Starline.cmd','Play Starline.cmd','README.md') {
        [IO.File]::Copy("$PSScriptRoot\Candidate\$name","$stage\$name")
    }
    $manifest | ConvertTo-Json -Depth 8 | Set-Content -LiteralPath "$stage\Manifest.json" -Encoding utf8NoBOM
    $sums = foreach ($file in Get-ChildItem -LiteralPath $stage,$archives -File | Sort-Object FullName) {
        $path = [IO.Path]::GetRelativePath($stage,$file.FullName).Replace('\','/')
        "$(Get-CandidateHash $file.FullName)  $path"
    }
    $sums | Set-Content -LiteralPath "$stage\SHA256SUMS.txt" -Encoding utf8NoBOM
    [IO.Directory]::Move($stage,$target)
} catch {
    Write-Warning "Candidate was not published. Inspect the partial output in $stage"
    throw
}
Write-Host "Candidate ready in $target"
Write-Host "SHA256SUMS.txt $(Get-CandidateHash "$target\SHA256SUMS.txt")"
