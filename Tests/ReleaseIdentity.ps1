#requires -Version 7.4
# A different local checkout path must not force a scripting API upgrade.
[CmdletBinding()]
param([string] $CompareTo)
$ErrorActionPreference='Stop'
Set-StrictMode -Version Latest
$repo=Split-Path -Parent $PSScriptRoot
$fixture=& "$repo/Tools/Build/Path.ps1" Tests "Identity-$([guid]::NewGuid().ToString('N'))"
$inputs=@(git -C $repo ls-files -- Engine/Scripting Tools/Build/Cosmic.Managed.props)
if ($LASTEXITCODE -or !$inputs.Count) { throw 'Run this probe in a source checkout.' }
$hashes=foreach ($name in 'Original','Moved & Ω') {
    $project=Join-Path $fixture $name
    foreach ($path in $inputs) {
        $file=[IO.Path]::GetFullPath($path,$project)
        if (!$file.StartsWith("$project\",[StringComparison]::Ordinal)) { throw "Invalid fixture input $path" }
        $null=[IO.Directory]::CreateDirectory([IO.Path]::GetDirectoryName($file))
        [IO.File]::Copy((Join-Path $repo $path),$file)
    }
    $log=Join-Path $project 'Build.log'
    dotnet build "$project/Engine/Scripting/Cosmic.csproj" --source $project -c Release -m:1 `
        --disable-build-servers -p:UseSharedCompilation=false -p:NuGetAudit=false *> $log
    if ($LASTEXITCODE) { throw "API build failed. See $log" }
    $assembly="$project/out/Managed/bin/Cosmic/release/Cosmic.dll"
    $debug=[IO.Path]::ChangeExtension($assembly,'.pdb')
    $bytes=[Text.Encoding]::UTF8.GetString([IO.File]::ReadAllBytes($assembly))
    if ($bytes.Contains($project)) { throw 'Release assembly contains its original checkout path.' }
    [pscustomobject]@{
        Assembly=(Get-FileHash -LiteralPath $assembly).Hash
        Symbols=(Get-FileHash -LiteralPath $debug).Hash
    }
}
if ($hashes[0].Assembly -cne $hashes[1].Assembly -or $hashes[0].Symbols -cne $hashes[1].Symbols) {
    throw "Relocated Release artifacts differ in $fixture"
}
if ($CompareTo) {
    $current=(Get-Item -LiteralPath $CompareTo).FullName
    if ($hashes[0].Assembly -cne (Get-FileHash -LiteralPath $current).Hash -or
        $hashes[0].Symbols -cne (Get-FileHash -LiteralPath ([IO.Path]::ChangeExtension($current,'.pdb'))).Hash) {
        throw "The supplied Release build differs from the private source copies in $fixture"
    }
    Write-Output "Matched existing Release API at $current"
}
Write-Output "Identical scripting DLL and symbols under both roots at $fixture"
$hashes[0]
