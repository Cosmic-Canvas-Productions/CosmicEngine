# The pilot is a client of the managed API. Only this game needs Flecs.
# Run BuildManaged.ps1 first, with -Player for the graphics checks.
[CmdletBinding()]
param(
    [string] $NativeBuild = (& "$PSScriptRoot\Build\Path.ps1" Switchyard),
    [string] $FlecsSource,
    [string] $OutputDirectory = (& "$PSScriptRoot\Build\Path.ps1" Tests ("Dispatch-" + (Get-Date -Format 'yyyyMMdd-HHmmss'))),
    [switch] $VerifyAssets,
    [switch] $Player,
    [switch] $Offline
)
Set-StrictMode -Version Latest
$ErrorActionPreference = 'Stop'
$root = (Get-Item -LiteralPath (Join-Path $PSScriptRoot '..')).FullName
$bin = (& "$PSScriptRoot\Build\Path.ps1" Managed 'bin')
$game = Join-Path $root 'Samples\Games\Switchyard'
$assets = Join-Path $game 'Assets'
$scriptBin = Join-Path $bin 'Switchyard.Game\release'
$importer = Join-Path $bin 'Cosmic.Tools\release\CosmicImport.exe'
if (!(Test-Path -LiteralPath $importer -PathType Leaf) -or
    ($Player -and !(Test-Path -LiteralPath "$bin\Cosmic.Player\release\CosmicNative.dll" -PathType Leaf))) {
    throw 'Build the managed tools with Tools\BuildManaged.ps1 first. Include -Player for the graphics checks.'
}
if (Test-Path -LiteralPath $OutputDirectory) { throw 'Choose a new validation directory.' }
$out = (New-Item -ItemType Directory -Path $OutputDirectory).FullName
$extra = @()
if ($FlecsSource) {
    $directory = (Get-Item -LiteralPath $FlecsSource).FullName
    $extra += "-DFETCHCONTENT_SOURCE_DIR_FLECS=$directory"
}
$networkFlags=@()
if ($PSBoundParameters.ContainsKey('Offline')) {
    $networkFlags+=if ($Offline) { '-DCOSMIC_OFFLINE=ON' } else { '-DCOSMIC_OFFLINE=OFF' }
}
cmake -S "$root\Samples\Switchyard" -B $NativeBuild -A x64 @networkFlags -DBUILD_TESTING=ON @extra
if ($LASTEXITCODE) { throw 'Switchyard configuration failed.' }
cmake --build $NativeBuild --config Release --parallel 1
if ($LASTEXITCODE) { throw 'Switchyard module build failed.' }
ctest --test-dir $NativeBuild -C Release --parallel 1 --no-tests=error --output-on-failure --output-junit "$out\Native.xml"
if ($LASTEXITCODE) { throw 'Dispatch simulation checks failed.' }
$suite = ([xml](Get-Content -LiteralPath "$out\Native.xml" -Raw -Encoding utf8)).testsuite
$cases = @($suite.testcase)
if ($cases.Count -ne [int]$suite.tests -or [int]$suite.failures -or [int]$suite.skipped -or [int]$suite.disabled) {
    throw 'Incomplete Switchyard tests.'
}
foreach ($name in 'switchyard.simulation','switchyard.parallel','switchyard.client','switchyard.probe') {
    if ($cases.name -notcontains $name) { throw "Missing Switchyard test $name" }
}
$native = (Get-Item -LiteralPath "$NativeBuild\Release\Switchyard.dll").FullName
dotnet build "$game\Switchyard.Game.csproj" --source $game -c Release -m:1 --disable-build-servers -p:UseSharedCompilation=false "-p:SwitchyardNative=$native"
if ($LASTEXITCODE) { throw 'Switchyard script build failed.' }
if ((Get-FileHash -LiteralPath $native).Hash -ne (Get-FileHash -LiteralPath "$scriptBin\Switchyard.dll").Hash) {
    throw 'The compiled game did not receive the current native module.'
}
Copy-Item -LiteralPath "$NativeBuild\Flecs.txt" -Destination $scriptBin
if ($VerifyAssets) {
    $author = Join-Path $root 'Tools\SwitchyardSource'
    dotnet build "$author\SwitchyardSource.csproj" --source $author -c Release -m:1 --disable-build-servers -p:UseSharedCompilation=false
    if ($LASTEXITCODE) { throw 'Model generator build failed.' }
    $generated = Join-Path $out 'Generated'
    dotnet "$bin\SwitchyardSource\release\SwitchyardSource.dll" $importer $generated
    if ($LASTEXITCODE) { throw 'Model generation failed.' }
    $files = @(Get-ChildItem -LiteralPath $generated -File -Recurse)
    if ($files.Count -ne @(Get-ChildItem -LiteralPath $assets -File -Recurse).Count) { throw 'Model file set changed.' }
    foreach ($file in $files) {
        $other = Join-Path $assets $file.FullName.Substring($generated.Length+1)
        if ((Get-FileHash -LiteralPath $file.FullName).Hash -ne (Get-FileHash -LiteralPath $other).Hash) {
            throw "Generated file differs from $other"
        }
    }
    Write-Host "Verified all $($files.Count) generated asset files."
}
& "$PSScriptRoot\TestSwitchyard.ps1" -Bin $bin -Scripts "$scriptBin\Switchyard.Game.dll" -Assets $assets -InputFile "$game\Express.input.json" -OutputDirectory "$out\Checks" -Player:$Player
Write-Host "Verified Switchyard. Results are in $out"
