# Import sounds without executing game scripts. To update an existing
# bank, edit Assets\Audio\Sources and supply the reviewed file hash.
[CmdletBinding(DefaultParameterSetName='New')]
param(
    [Parameter(Mandatory)] [string] $GameDirectory,
    [Parameter(Mandatory,ParameterSetName='New')] [string] $Source,
    [Parameter(Mandatory,ParameterSetName='Rebuild')] [ValidatePattern('^[0-9A-Fa-f]{64}$')] [string] $ExpectedHash
)
Set-StrictMode -Version Latest
$ErrorActionPreference='Stop'
$tool=Join-Path $PSScriptRoot 'bin\Cosmic.Tools\release\Cosmic.Tools.dll'
$target=(Get-Item -LiteralPath $GameDirectory).FullName
if ($PSCmdlet.ParameterSetName -eq 'New') {
    $sourceFile=(Get-Item -LiteralPath $Source).FullName
    $report=dotnet $tool --import-audio $target --source $sourceFile
} else {
    $report=dotnet $tool --recook-audio $target --expected $ExpectedHash.ToLowerInvariant()
}
if ($LASTEXITCODE) { throw 'Cosmic audio import failed.' }
$report | ConvertFrom-Json
