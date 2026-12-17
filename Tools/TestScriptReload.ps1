# Rebuild a trusted game and a separate managed dependency without
# closing the project or overwriting anything in the source directory.
[CmdletBinding()]
param(
    [string] $Bin = (& "$PSScriptRoot\Build\Path.ps1" Managed 'bin'),
    [string] $OutputDirectory = (& "$PSScriptRoot\Build\Path.ps1" Tests ("Rebuild-" + [guid]::NewGuid().ToString('N'))),
    [ValidateRange(1,10000)] [int] $Cycles = 48,
    [ValidateRange(0,128)] [int] $ResourceMiB = 0
)
$ErrorActionPreference = 'Stop'
Set-StrictMode -Version Latest
$here = (Get-Item -LiteralPath (Join-Path $PSScriptRoot '..\Tests\Reload')).FullName
$checks = (Get-Item -LiteralPath "$Bin\Cosmic.Checks\release\Cosmic.Checks.dll").FullName
$tool = (Get-Item -LiteralPath "$Bin\Cosmic.Tools\release\Cosmic.Tools.dll").FullName
$root = (New-Item -ItemType Directory -Path $OutputDirectory).FullName
$api = "$Bin\Cosmic.Checks\release\Cosmic.dll"
Copy-Item -LiteralPath $api -Destination $root
if ($ResourceMiB) {
    $stream = [IO.File]::Open("$root\Resource.bin",'CreateNew','Write','None')
    try { $stream.SetLength($ResourceMiB * 1MB) } finally { $stream.Dispose() }
}
foreach ($version in 'STANDARD','FAST','FIRST','REVISED','NARROW','OTHER_INPUT','DUPLICATE','FAULT','BATCH','CONFLICT') {
    $project = (New-Item -ItemType Directory -Path "$root\$version").FullName
    Copy-Item -LiteralPath "$here\Probe.csproj.in" -Destination "$project\Probe.csproj"
    Copy-Item -LiteralPath "$here\Gear.cs","$here\Drive.cs" -Destination $project
    $helper = $version -in 'STANDARD','FAST'
    $log = "$root\$version.log"
    dotnet build "$project\Probe.csproj" --source $project -c Release -o "$project\out" -m:1 --disable-build-servers -p:UseSharedCompilation=false "-p:Variant=$version" "-p:Helper=$helper" *> $log
    if ($LASTEXITCODE) { throw "Could not build the script fixture. See $log" }
}
dotnet $checks --reload-checks $root $tool $Cycles
if ($LASTEXITCODE) { throw "Script replacement failed. See $root" }
Write-Host "Verified script replacement in $root"
