# Standalone C17 client, C++ simulation and allocation probes.
# No renderer, .NET runtime or Vulkan SDK is required.
[CmdletBinding()]
param(
    [string] $NativeBuild = (& "$PSScriptRoot\Build\Path.ps1" Physics),
    [string] $JoltSource,
    [ValidateSet('Debug','Release')] [string] $Configuration = 'Release',
    [string] $OutputDirectory = (& "$PSScriptRoot\Build\Path.ps1" Tests ("PhysicsChecks-" + (Get-Date -Format 'yyyyMMdd-HHmmss'))),
    [switch] $Offline
)
Set-StrictMode -Version Latest
$ErrorActionPreference = 'Stop'
if (Test-Path -LiteralPath $OutputDirectory) { throw 'Choose a new physics results directory.' }
$out = (New-Item -ItemType Directory -Path $OutputDirectory).FullName
$root = (Get-Item -LiteralPath "$PSScriptRoot\..").FullName
$extra = @()
if ($JoltSource) {
    $source = (Get-Item -LiteralPath $JoltSource).FullName
    $extra += "-DFETCHCONTENT_SOURCE_DIR_JOLTPHYSICS=$source"
} else {
    # Clear a previous local override when reusing the build directory.
    $extra += '-DFETCHCONTENT_SOURCE_DIR_JOLTPHYSICS='
}
$networkFlags=@()
if ($PSBoundParameters.ContainsKey('Offline')) {
    $networkFlags+=if ($Offline) { '-DCOSMIC_OFFLINE=ON' } else { '-DCOSMIC_OFFLINE=OFF' }
}
cmake -S "$root\Engine\Physics" -B $NativeBuild -A x64 @networkFlags -DBUILD_TESTING=ON @extra
if ($LASTEXITCODE) { throw 'Physics configuration failed.' }
cmake --build $NativeBuild --config $Configuration --parallel 1
if ($LASTEXITCODE) { throw 'Physics module build failed.' }
$bin = (Get-Item -LiteralPath "$NativeBuild\$Configuration").FullName
$paths = "$bin\CosmicPhysics.dll","$bin\CosmicPhysicsTests.exe","$bin\CosmicPhysicsClient.exe",
         "$bin\CosmicPhysicsProbe.exe","$NativeBuild\Jolt.txt"
$hashes = Get-FileHash -LiteralPath $paths
ctest --test-dir $NativeBuild -C $Configuration --parallel 1 --no-tests=error --output-on-failure --output-junit "$out\Native.xml"
if ($LASTEXITCODE) { throw 'Physics checks failed.' }
$suite = ([xml](Get-Content -LiteralPath "$out\Native.xml" -Raw -Encoding utf8)).testsuite
$cases = @($suite.testcase)
if ($cases.Count -ne [int]$suite.tests -or [int]$suite.failures -or [int]$suite.skipped -or [int]$suite.disabled) {
    throw 'Incomplete physics test run.'
}
foreach ($name in 'client','validation','mechanics','collision','sphere','limits','sleep','membership','bulk','delta','storage','queries','motion','determinism','parallel','allocations') {
    if ($cases.name -notcontains "physics.$name") { throw "Missing physics test $name" }
}
foreach ($file in $hashes) {
    if ((Get-FileHash -LiteralPath $file.Path).Hash -ne $file.Hash) {
        throw "Changed during test run. $($file.Path)"
    }
}
$hashes | Select-Object Path,Hash | Export-Csv -LiteralPath "$out\Binaries.csv" -NoTypeInformation
Write-Host "Verified $($cases.Count) physics tests. Results in $out"
