# Single layout for the Windows developer entry point and the standalone checks.
[CmdletBinding()]
param(
    [Parameter(Position=0,Mandatory)]
    [ValidateSet('Root','Desktop','Core','Headless','Physics','Switchyard','Managed','Tests','Staging','Benchmarks','Cache','Logs','Reports','Temporary')]
    [string] $Area,
    [Parameter(Position=1)][string] $Child
)
$base = [IO.Path]::GetFullPath((Join-Path $PSScriptRoot '..\..\out'))
$parent = switch ($Area) {
    Root { $base }
    { $_ -in 'Desktop','Core','Headless','Physics','Switchyard' } { Join-Path $base "Build\win-x64\$_" }
    default { Join-Path $base $_ }
}
if (!$Child) { return $parent }
$full = [IO.Path]::GetFullPath($Child,$parent)
if (!$full.StartsWith($parent+[IO.Path]::DirectorySeparatorChar,[StringComparison]::OrdinalIgnoreCase)) {
    throw 'Build path must be a child of the selected output directory.'
}
$full
