# Re-run on the locally built combined review ZIP. No external dependencies.
[CmdletBinding()]
param(
    [Parameter(Mandatory)][ValidatePattern('^[0-9a-zA-Z_-]+$')][string]$Review,
    [Parameter(Mandatory)][ValidatePattern('^[0-9a-zA-Z_-]+$')][string]$Name,
    [switch]$ReadOnlyMcp,
    [switch]$Collaboration
)
$ErrorActionPreference='Stop'
if($Collaboration -and $ReadOnlyMcp){throw 'Use a separate run for each role.'}
Set-StrictMode -Version Latest
$root=[IO.Path]::GetFullPath("$PSScriptRoot/../../..")
$manifest=Get-Content -LiteralPath "$root/out/Phase3/$Review/Review.json" -Raw | ConvertFrom-Json
$zip="$root/out/Staging/$Review.zip"
$d="$root/out/Phase3/$Name"
$hash=(Get-FileHash -LiteralPath $zip).Hash
if($hash -cne $manifest.bundle -or $manifest.sources -ne 36 -or $manifest.objects -ne 349) {
    throw 'Expected the ZIP verified by StageReview.ps1'
}
if([IO.Path]::Exists($d)){throw 'Choose a new results directory'}
$env:DOTNET_CLI_HOME="$root/out/Cache/Home"
$env:NUGET_PACKAGES="$root/out/Cache/Packages"
$env:DOTNET_CLI_TELEMETRY_OPTOUT='1'
$env:DOTNET_NOLOGO='1'
$null=New-Item $d -ItemType Directory
[IO.Compression.ZipFile]::ExtractToDirectory($zip,"$d/Fresh")
$cli="$d/Fresh/Studio/bin/Cosmic.Tools/release/Cosmic.Tools.dll"
function Test-VerificationKit {
    $metadata=dotnet $cli --engine-info | ConvertFrom-Json
    if($LASTEXITCODE -or $metadata.status -ne 'verified' -or $metadata.installation.contentId -cne $manifest.installation){
        throw 'Installation changed'
    }
}
Test-VerificationKit
$driver="$PSScriptRoot/bin/Release/net10.0-windows/Cosmic.Studio.ExternalChecks.exe"
[ordered]@{
    bundle=$hash
    kit=$manifest.installation
    driver=(Get-FileHash -LiteralPath "$PSScriptRoot/bin/Release/net10.0-windows/Cosmic.Studio.ExternalChecks.dll").Hash
    title='Cosmic Studio'
    startUTC=[datetime]::UtcNow
} | ConvertTo-Json | Set-Content -LiteralPath "$d/Verified.json" -Encoding utf8
if($Collaboration){'Isolated edit test'|Set-Content -LiteralPath "$d/Collaboration.txt" -Encoding ascii}
if($ReadOnlyMcp) {
    Push-Location -LiteralPath "$d/Fresh"
    try {
        $json=& ".\Studio\Project.ps1" -Studio -Avalonia -TrustedProject "$PWD\Bellwater" -McpConfig -McpReadOnly -StudioProfile "$d/MCP Profile" -StudioCache "$d/Viewport Cache"
        $json|Set-Content -LiteralPath "$d/Mcp.json" -Encoding utf8
    }
    finally{Pop-Location}
}
Push-Location -LiteralPath $d
try {
    & $driver *> "$d/Driver.log"
    $code=$LASTEXITCODE
    if($code){
        if(Test-Path -LiteralPath "$d/Failure.txt"){Get-Content -LiteralPath "$d/Failure.txt" -First 10}
        Get-Content -LiteralPath "$d/Driver.log" -Tail 10
        throw "Accessibility run failed with code $code"
    }
    if($Collaboration){
        $test=Get-Content -LiteralPath "$d/Shared.json" -Raw|ConvertFrom-Json
        if($test.status -ne 'Passed' -or $test.objects -ne 349 -or $test.rejected -ne 3 -or !$test.reopened){throw 'Check the shared session'}
        Test-VerificationKit
        $test|Add-Member -NotePropertyName kit -NotePropertyValue $manifest.installation
        $test|Add-Member -NotePropertyName bundle -NotePropertyValue $hash
        $test|ConvertTo-Json|Tee-Object -FilePath "$d/Summary.json"
        return
    }
    if($ReadOnlyMcp){
        $test=Get-Content -LiteralPath "$d/Client.json" -Raw|ConvertFrom-Json
        if($test.status -ne 'Passed' -or $test.objects -ne 349 -or $test.rejected -ne 4){throw 'Check the read-only client'}
        Test-VerificationKit
        $test|Add-Member -NotePropertyName kit -NotePropertyValue $manifest.installation
        $test|Add-Member -NotePropertyName bundle -NotePropertyValue $hash
        $test|ConvertTo-Json|Tee-Object -FilePath "$d/Summary.json"
        return
    }
    $events=Get-Content -LiteralPath "$d/Transcript.json" -Raw | ConvertFrom-Json
    $invoked=@($events|Where-Object {$_.action -like 'Invoked*'})
    if($events[-1].action -ne 'Passed' -or $invoked.Count -ne 6) {throw 'Expected all six control actions'}
    Test-VerificationKit
    [pscustomobject]@{
        status='Passed'
        steps=$events.Count
        seconds=$events[-1].seconds
        interactions=$invoked.action
        kit=$manifest.installation
        bundle=$hash
    }|ConvertTo-Json|Tee-Object -FilePath "$d/Summary.json"
}
finally{Pop-Location}
