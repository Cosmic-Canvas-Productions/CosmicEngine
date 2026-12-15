# Retain the single-game entry point for existing Highline test scripts.
[CmdletBinding()]
param(
    [Parameter(Mandatory)] [string] $Kit,
    [Parameter(Mandatory)] [string] $Checks,
    [Parameter(Mandatory)] [string] $OutputDirectory
)
& "$PSScriptRoot\TestGameTemplate.ps1" @PSBoundParameters -Template Highline
