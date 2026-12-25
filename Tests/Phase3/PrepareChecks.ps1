# Run only against a locally built, trusted Studio ZIP. Leave the packaged
# installation intact. Use its binaries for all product code in the UI driver.
[CmdletBinding()]
param(
    [Parameter(Mandatory)][string]$Archive,
    [Parameter(Mandatory)][string]$Destination,
    [string]$ChecksDirectory
)
Set-StrictMode -Version Latest
$ErrorActionPreference='Stop'
$root=[IO.Path]::GetFullPath("$PSScriptRoot/../..")
$dest=[IO.Path]::GetFullPath($Destination)
$file=(Get-Item -LiteralPath $Archive).FullName
if ([IO.Path]::Exists($dest) -or !$dest.StartsWith("$root\out\",[StringComparison]::OrdinalIgnoreCase)) {
    throw 'Use an unused directory beneath out.'
}
$checks=if ($ChecksDirectory) {(Get-Item -LiteralPath $ChecksDirectory).FullName} else {"$root/out/Managed/bin/Cosmic.OrbitChecks/release"}
$driver='Cosmic.OrbitChecks.dll','Cosmic.OrbitChecks.deps.json','Cosmic.OrbitChecks.runtimeconfig.json'
foreach ($name in $driver) {
    if (![IO.File]::Exists("$checks/$name")) {throw 'Build Release OrbitChecks first.'}
}
[IO.Compression.ZipFile]::ExtractToDirectory($file,$dest)
$cli="$dest/bin/Cosmic.Tools/release/Cosmic.Tools.dll"
function Read-VerifiedKit {
    $metadata=dotnet $cli --engine-info
    if ($LASTEXITCODE) {throw "Invalid installation $metadata"}
    $report=$metadata | ConvertFrom-Json
    if ($report.status -ne 'verified') {throw 'Expected a versioned kit.'}
    return $report.installation.contentId
}
$before=Read-VerifiedKit
$orbit=[IO.Path]::GetFullPath("$dest/bin/Cosmic.Studio/release")
$target=[IO.Path]::GetFullPath("$dest/Verification/OrbitChecks/release")
$entries=@()
foreach ($item in (Get-ChildItem -LiteralPath $orbit -File -Recurse)) {
    $relative=[IO.Path]::GetRelativePath($orbit,$item.FullName)
    $publish=[IO.Path]::Combine($target,$relative)
    $null=[IO.Directory]::CreateDirectory([IO.Path]::GetDirectoryName($publish))
    [IO.File]::Copy($item.FullName,$publish)
    $hash=(Get-FileHash -LiteralPath $item.FullName).Hash
    if ((Get-FileHash -LiteralPath $publish).Hash -ne $hash) {throw "Mismatch in $relative"}
    $entries+=[pscustomobject]@{path=$relative;bytes=$item.Length;sha256=$hash}
}
foreach ($name in $driver) {
    [IO.File]::Copy("$checks/$name","$target/$name")
}
$after=Read-VerifiedKit
if ($before -ne $after) {throw 'Kit identity changed.'}
$evidence=[ordered]@{
    archive=$file
    sha256=(Get-FileHash -LiteralPath $file).Hash
    before=$before
    after=$after
    driver=(Get-FileHash -LiteralPath "$target/Cosmic.OrbitChecks.dll").Hash
    binaries=$entries
}
$evidence | ConvertTo-Json -Depth 6 | Set-Content -LiteralPath "$dest/Verification/Matched.json" -Encoding utf8
[pscustomobject]@{kit=$after;binaries=$entries.Count;checks="$target/Cosmic.OrbitChecks.dll"}
