# Export a trusted saved project. This runs its build, compiles C# and
# verifies the result in a child process before publishing a new directory.
[CmdletBinding()]
param(
    [Parameter(Mandatory)] [string] $TrustedProject,
    [Parameter(Mandatory)] [string] $Destination,
    [string] $StudioProfile,
    [string] $BuildProfile,
    [string] $Scene,
    [switch] $Stream,
    [ValidatePattern('^[0-9]+$')] [string] $AssetLimitMiB,
    [ValidatePattern('^[0-9]+$')] [string] $UploadLimitMiB,
    [ValidatePattern('^[0-9]+$')] [string] $GpuLimitMiB,
    [ValidatePattern('^[0-9]+$')] [string] $PreloadLimitMiB
)
Set-StrictMode -Version Latest
$ErrorActionPreference = 'Stop'
$tool = Join-Path $PSScriptRoot 'bin\Cosmic.Tools\release\Cosmic.Tools.dll'
$project = (Get-Item -LiteralPath $TrustedProject).FullName
$output = $ExecutionContext.SessionState.Path.GetUnresolvedProviderPathFromPSPath($Destination)
$options = @('--export-project',$project,'--destination',$output)
if ($StudioProfile) { $options+=@('--profile',(Get-Item -LiteralPath $StudioProfile).FullName) }
if ($BuildProfile) { $options+=@('--build-profile',$BuildProfile) }
if ($PSBoundParameters.ContainsKey('Scene')) { $options += @('--scene',(Get-Item -LiteralPath $Scene).FullName) }
if ($Stream) { $options += '--stream' }
foreach ($kind in 'Asset','Upload','Gpu','Preload') {
    $key = $kind+'LimitMiB'
    if ($PSBoundParameters.ContainsKey($key)) {
        if (!$Stream) { throw 'Asset limits require -Stream.' }
        $options += @(('--'+$kind.ToLowerInvariant()+'-limit-mib'), $PSBoundParameters[$key])
    }
}
$json = & dotnet $tool @options
if ($LASTEXITCODE) { throw 'Cosmic could not export the game.' }
$json | ConvertFrom-Json
