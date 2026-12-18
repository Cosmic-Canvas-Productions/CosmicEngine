# Run against a trusted installation just verified by VerifyCreators.ps1.
[CmdletBinding()]
param(
    [Parameter(Mandatory)][ValidatePattern('^[0-9a-zA-Z_-]+$')][string]$Creators,
    [Parameter(Mandatory)][ValidatePattern('^[0-9a-zA-Z_-]+$')][string]$Name
)
$ErrorActionPreference='Stop'
Set-StrictMode -Version Latest
$PSNativeCommandUseErrorActionPreference=$false
$root=[IO.Path]::GetFullPath("$PSScriptRoot/../../..")
$env:DOTNET_CLI_HOME="$root/out/Cache/Home"
$env:NUGET_PACKAGES="$root/out/Cache/Packages"
$env:DOTNET_CLI_TELEMETRY_OPTOUT='1'
$env:DOTNET_NOLOGO='1'
$env:COSMIC_CHECK_DESKTOP='separate'
$kit="$root/out/Phase3/$Creators/Installed"
$proof=Get-Content -LiteralPath "$kit/Verification/Matched.json" -Raw|ConvertFrom-Json
$driver="$kit/Verification/OrbitChecks/release/Cosmic.OrbitChecks.dll"
$cli="$kit/bin/Cosmic.Tools/release/Cosmic.Tools.dll"
function Test-InstalledFiles {
    if((Get-FileHash -LiteralPath $driver).Hash -cne $proof.driver) {throw 'Driver changed.'}
    foreach($file in $proof.binaries) {
        $path=[IO.Path]::GetFullPath("$kit/Verification/OrbitChecks/release/$($file.path)")
        if((Get-FileHash -LiteralPath $path).Hash -cne $file.sha256) {throw "Driver input changed at $($file.path)"}
    }
    $meta=dotnet $cli --engine-info|ConvertFrom-Json
    if($LASTEXITCODE -or $meta.status -ne 'verified' -or $meta.installation.contentId -cne $proof.after -or
       $proof.before -cne $proof.after){throw 'Kit verification failed.'}
}
Test-InstalledFiles
$dest="$root/out/Phase3/$Name"
$null=New-Item $dest -ItemType Directory
$rows=[Collections.Generic.List[object]]::new()
function Invoke-InstalledCase([string]$Stage,[string[]]$Arguments) {
    $clock=[Diagnostics.Stopwatch]::StartNew()
    & dotnet $driver @Arguments *> "$dest/$Stage.log"
    $rc=$LASTEXITCODE
    $rows.Add([pscustomobject]@{stage=$Stage;seconds=$clock.Elapsed.TotalSeconds;exitCode=$rc})
    $rows.ToArray()|ConvertTo-Json -AsArray |Set-Content "$dest/Stages.json" -Encoding utf8
    if($rc){Get-Content "$dest/$Stage.log" -Tail 6|Write-Host}
}
Invoke-InstalledCase 'Packages' @('--packages',$root,"$dest/Packages")
Invoke-InstalledCase 'Manager' @('--package-studio',$root,"$dest/Manager")
Invoke-InstalledCase 'Worker' @('--isolation',"$dest/Worker",'20')
Invoke-InstalledCase 'Folder' @('--feature',$root,"$dest/Feature",'folder')
if($rows[-1].exitCode -eq 0){Invoke-InstalledCase 'Embedded' @('--feature',$root,"$dest/Feature",'package')}
Test-InstalledFiles
$rows
if($rows.Count -ne 5 -or @($rows|Where-Object exitCode -ne 0).Count){throw 'Review the failed stages.'}
