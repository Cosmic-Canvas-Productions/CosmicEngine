#requires -Version 7.4
# Runs native executables and C# code from the candidate. A check of local
# file hashes tests integrity and does not establish trust in their origin.
[CmdletBinding()]
param(
    [Parameter(Mandatory)] [string] $TrustedCandidate,
    [Parameter(Mandatory)] [string] $OutputDirectory,
    [string] $StarlineVerification,
    [switch] $CompareReferenceImages
)
Set-StrictMode -Version Latest
$ErrorActionPreference='Stop'
$root=(Get-Item -LiteralPath $TrustedCandidate).FullName
if (Test-Path -LiteralPath $OutputDirectory) {throw 'Use a fresh destination.'}
$out=(New-Item -ItemType Directory -Path $OutputDirectory).FullName
$meta=Get-Content -LiteralPath "$root\Manifest.json" -Raw | ConvertFrom-Json -AsHashtable
function Assert-CandidateDigest([string]$Path,[string]$Expected) {
    if ((Get-FileHash -LiteralPath $Path -Algorithm SHA256).Hash -ne $Expected) {throw "Mismatch in $Path"}
}
# Re-export normally, even when the SDK sees another checkout. The SDK
# can put that checkout's revision in the game assembly. In that case also
# reproduce the original build input in a second, test-only directory.
function Get-ExportDescription([string] $Folder) {
    $data = Get-Content -LiteralPath "$Folder\Game.cosmicbuild" -Raw | ConvertFrom-Json -AsHashtable
    $row = @($data.files | Where-Object { $_.path -ceq 'Scripts/Game.dll' })
    $dll = Get-Item -LiteralPath "$Folder\Scripts\Game.dll"
    if ($row.Count -ne 1 -or $row[0].bytes -ne $dll.Length -or $row[0].sha256 -cne $data.scripts) {
        throw "Invalid game script record in $Folder"
    }
    Assert-CandidateDigest $dll.FullName $data.scripts
    # Compare everything else, including the complete source fingerprint.
    $row[0].bytes = $row[0].sha256 = $data.scripts = $null
    $data | ConvertTo-Json -Depth 20 -Compress
}
function Confirm-ExportFiles([string] $Folder, [switch] $DifferentRevision) {
    $files = @(Get-ChildItem -LiteralPath $Folder -File -Recurse -Force)
    $expected = $meta.archives['Starline-Windows-x64.zip'].files
    if ($files.Count -ne $expected.Count) { throw "Wrong file count in $Folder" }
    foreach ($file in $files) {
        $path = [IO.Path]::GetRelativePath($Folder,$file.FullName).Replace('\','/')
        if ($DifferentRevision -and $path -cin 'Scripts/Game.dll','Game.cosmicbuild') { continue }
        Assert-CandidateDigest $file.FullName $expected["Starline/$path"]
    }
}
function Confirm-ExportRevision([string] $Original, [string] $Actual) {
    $before = [Diagnostics.FileVersionInfo]::GetVersionInfo("$Original\Scripts\Game.dll").ProductVersion
    $after = [Diagnostics.FileVersionInfo]::GetVersionInfo("$Actual\Scripts\Game.dll").ProductVersion
    if ($before -ceq $after) {
        Confirm-ExportFiles $Actual
        return
    }
    $version = '^(\d+\.\d+\.\d+)(?:\+([0-9a-f]{40}))?$'
    if ($before -cnotmatch $version) { throw "Unexpected game version $before" }
    $baseVersion = $Matches[1]
    $revision = $Matches[2]
    if ($after -cnotmatch $version -or $Matches[1] -cne $baseVersion) { throw "Different game version $after" }
    Confirm-ExportFiles $Actual -DifferentRevision
    if ((Get-ExportDescription $Actual) -cne (Get-ExportDescription $Original)) {
        throw 'Re-export changed more than script build metadata.'
    }
    Write-Host "SDK version stamp changed from $before to $after. Reproducing original metadata in a separate test export."
    $oldRevision = $env:SourceRevisionId
    $oldInclude = $env:IncludeSourceRevisionInInformationalVersion
    try {
        $env:SourceRevisionId = $revision
        $env:IncludeSourceRevisionInInformationalVersion = if ($revision) { 'true' } else { 'false' }
        & "$out\Studio\ExportGame.ps1" -TrustedProject $project -Destination "$out\ReferenceExport" | Out-Null
        if ($LASTEXITCODE) { throw 'Reference export failed' }
    } finally {
        $env:SourceRevisionId = $oldRevision
        $env:IncludeSourceRevisionInInformationalVersion = $oldInclude
    }
    Confirm-ExportFiles "$out\ReferenceExport"
}
function Test-CandidateManifest {
    $rows = @(Get-Content -LiteralPath "$root\SHA256SUMS.txt")
    $remaining = @('Manifest.json','README.md','Open Starline.cmd','Play Starline.cmd') +
        @($meta.archives.Keys | ForEach-Object { "Archives/$_" })
    if ($meta.archives.Count -ne 7) { throw 'Incomplete candidate manifest.' }
    foreach ($row in $rows) {
        $expected,$file = $row -split '  ',2
        if ($file -cnotin $remaining) { throw "Unexpected checksum path $file" }
        $remaining = @($remaining | Where-Object { $_ -cne $file })
        Assert-CandidateDigest (Join-Path $root $file) $expected
    }
    if ($remaining.Count) { throw "Missing checksums for $remaining" }
    foreach ($entry in $meta.archives.GetEnumerator()){
        Assert-CandidateDigest "$root\Archives\$($entry.Key)" $entry.Value.sha256
    }
}
Test-CandidateManifest
foreach ($item in @{'Cosmic-Studio-Windows-x64.zip'='Studio';'Starline-Windows-x64.zip'='Games';'Starline-Editable.zip'='Projects'}.GetEnumerator()) {
    $location=Join-Path $out $item.Value
    [System.IO.Compression.ZipFile]::ExtractToDirectory("$root\Archives\$($item.Key)",$location)
    $files=$meta.archives[$item.Key].files
    if (@(Get-ChildItem -LiteralPath $location -File -Recurse -Force).Count -ne $files.Count){throw "Wrong file count in $location"}
    foreach ($file in $files.GetEnumerator()){
        Assert-CandidateDigest "$location\$($file.Key)" $file.Value
        Assert-CandidateDigest "$root\$($item.Value)\$($file.Key)" $file.Value
    }
}
Write-Host 'Revalidated archives, release files and relocated extractions'
Copy-Item -LiteralPath "$root\Open Starline.cmd","$root\Play Starline.cmd" -Destination $out
$previousHome = $env:DOTNET_CLI_HOME
$previousPackages = $env:NUGET_PACKAGES
try {
    $env:NUGET_PACKAGES = (New-Item -ItemType Directory -Path "$out\Fresh packages").FullName
    $env:DOTNET_CLI_HOME = (New-Item -ItemType Directory -Path "$out\First run").FullName
    & "$PSScriptRoot\StudioInfo.ps1" -Kit "$out\Studio" -Verify
    $project="$out\Projects\Starline"
    if ($meta.Contains('engine') -or [IO.File]::Exists("$out\Studio\bin\Cosmic.Engine.json") -or
        [IO.File]::Exists("$project\Game.cosmicversion")) {
        $tool="$out\Studio\bin\Cosmic.Tools\release\Cosmic.Tools.dll"
        $check=dotnet $tool --check-compatibility $project --kit "$out\Studio" --operation record | ConvertFrom-Json
        if ($LASTEXITCODE -or $check.protocol -ne 1 -or $check.status -cne 'exact' -or !$check.result.canOpen -or
            $check.installation.contentId -cne $meta.engine.contentId -or
            $check.installation.engine.version -cne $meta.engine.version -or
            $check.installation.engine.provenance.revision -cne $meta.engine.revision) {
            throw 'The relocated project does not match the candidate engine.'
        }
        $check | ConvertTo-Json -Depth 12 | Set-Content -LiteralPath "$out\Compatibility.json" -Encoding utf8NoBOM
        Write-Host "Verified relocated project pin for $($meta.engine.version) at $($meta.engine.contentId)"
    }
    & "$out\Play Starline.cmd" --check
    if($LASTEXITCODE){throw 'Player launcher failed'}
    & "$out\Open Starline.cmd" --check *> "$out\Launch.log"
    if($LASTEXITCODE){Get-Content -LiteralPath "$out\Launch.log" -Tail 10;throw 'Editor launcher failed'}
    $launch=Get-Content -LiteralPath "$out\Launch.log" -Raw
    if(!$launch.Contains('Studio ready') -or $launch -match 'Opened for repair|VUID-|Unhandled exception|Validation Error\b'){throw "Check editor output $launch"}
    Get-Item -LiteralPath "$out\UserData\Review\Studio.png" | Select-Object Name,Length
    if ($StarlineVerification) {
        $StarlineVerification=(Get-Item -LiteralPath $StarlineVerification).FullName
        $trace=New-Item -ItemType Directory -Path "$out\Motion Δ"
        Copy-Item -LiteralPath "$StarlineVerification\Proof\clean\Motion.bin" -Destination "$($trace.FullName)\Δ.bin"
        & "$StarlineVerification\Contact\Release\Contact.exe" "$project\Assets" "$($trace.FullName)\Δ.bin" *> "$out\Contact.log"
        if($LASTEXITCODE){throw 'Unicode contact check failed.'}
        Assert-CandidateDigest "$($trace.FullName)\Δ-Contacts.csv" (Get-FileHash -LiteralPath "$StarlineVerification\Proof\clean\Motion-Contacts.csv").Hash
        Write-Host 'Unicode folder and trace names reproduced all 6420 foot contact rows'
    }
    $server = & "$out\Studio\Project.ps1" -Studio -TrustedProject $project -McpConfig | ConvertFrom-Json
    $config=$server.mcpServers.cosmic
    if($config.command -cne 'dotnet' -or ($config.args -match '^--allow-|^--checkpoint-')) {throw 'Unexpected MCP grant'}
    $expected=@("$out\Studio\bin\Cosmic.Studio\release\Cosmic.Studio.dll",'--project',"$project\Game.cosmicproject",'--trust-project','--cache',"$out\Studio\StudioCache",'--stdio')
    if (Compare-Object $config.args $expected -SyncWindow 0){throw 'Unexpected MCP configuration'}
    $server | ConvertTo-Json -Depth 6 | Set-Content -LiteralPath "$out\Mcp.json"
    Write-Host 'Trusted project opened and default MCP configuration used only relocated files'
    & "$out\Studio\ExportGame.ps1" -TrustedProject $project -Destination "$out\Export"
    if($LASTEXITCODE){throw 'Standalone export failed'}
    Confirm-ExportRevision "$out\Games\Starline" "$out\Export"
    Write-Host 'Reproduced all 24 player ZIP files byte for byte. Replaying the normal export.'
    & "$out\Export\Play.exe" --replay "$project\Starline.creplay" --size 1280x720 --pipeline-cache "$out\Pipeline" --verify --validation --diagnostics --no-checkpoints --capture "$out\Finish.png" *> "$out\Player.log"
    if($LASTEXITCODE){Get-Content -LiteralPath "$out\Player.log" -Tail 12;throw 'Replay failed'}
    $reference=Get-Content -LiteralPath "$project\Checks\Reference.json" -Raw | ConvertFrom-Json
    if ($CompareReferenceImages) {
        Assert-CandidateDigest "$out\Finish.png" $reference.player.direct
    } elseif (!(Test-Path -LiteralPath "$out\Finish.png" -PathType Leaf)) {
        throw 'Missing finish image.'
    }
    $text=Get-Content -LiteralPath "$out\Player.log" -Raw
    foreach ($marker in 'Starline frames=1605 ticks=6420 retries=0 droppedTicks=0 world=855d044b8be0ca72','Validation errors: 0','Managed fixed callback bytes=0','Game UI tick=6420 hash=4973812069183f4c','Audio ticks=6420 hash=0721557e73ea6d14','Headless replay matched all 315 world matrices at tick 6420'){
        if (!$text.Contains($marker)){throw "No $marker in player log"}
    }
    Test-CandidateManifest
    Write-Host "Release checks passed in $out"
} finally {
    $env:DOTNET_CLI_HOME = $previousHome
    $env:NUGET_PACKAGES = $previousPackages
}
