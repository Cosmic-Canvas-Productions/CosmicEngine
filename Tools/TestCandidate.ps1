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
    & "$out\Play Starline.cmd" --check
    if($LASTEXITCODE){throw 'Player launcher failed'}
    & "$out\Open Starline.cmd" --check *> "$out\Launch.log"
    if($LASTEXITCODE){Get-Content -LiteralPath "$out\Launch.log" -Tail 10;throw 'Editor launcher failed'}
    $launch=Get-Content -LiteralPath "$out\Launch.log" -Raw
    if(!$launch.Contains('Studio ready') -or $launch -match 'Opened for repair|VUID-|Unhandled exception|Validation Error\b'){throw "Check editor output $launch"}
    Get-Item -LiteralPath "$out\UserData\Review\Studio.png" | Select-Object Name,Length
    $project="$out\Projects\Starline"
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
    $export=@(Get-ChildItem -LiteralPath "$out\Export" -File -Recurse)
    if ($export.Count -ne 24){throw 'Wrong file count'}
    foreach ($file in $export) {
        $path=[IO.Path]::GetRelativePath("$out\Export",$file.FullName).Replace('\','/')
        Assert-CandidateDigest $file.FullName $meta.archives['Starline-Windows-x64.zip'].files["Starline/$path"]
    }
    Write-Host 'All 24 exported files match the player ZIP'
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
