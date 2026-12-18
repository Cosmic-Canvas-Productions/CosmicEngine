# Opt-in Avalonia frontend. The WPF launcher remains OpenStudio.cmd.
[CmdletBinding(DefaultParameterSetName='Start')]
param(
    [Parameter(Mandatory,ParameterSetName='Sample')][ValidateSet('Meridian','Relay','Orbit')][string]$Sample,
    [Parameter(Mandatory,ParameterSetName='Project')][string]$TrustedProject,
    [Parameter(Mandatory,ParameterSetName='Inspect')][string]$InspectProject,
    [string]$Profile,
    [switch]$NoUserPackages,
    [switch]$SafeMode,
    [switch]$Validation,
    [switch]$Raster
)
Set-StrictMode -Version Latest
$ErrorActionPreference='Stop'
$bin=Join-Path $PSScriptRoot 'out/Managed/bin'
$exe=Join-Path $bin 'Cosmic.Orbit/release/Cosmic.Studio.exe'
if (!(Test-Path -LiteralPath $exe -PathType Leaf)) { throw 'Build the Release Studio target first. See Documentation/OrbitStudio.md.' }
$arguments=@()
if ($TrustedProject) {
    $arguments+=@('--project',(Resolve-Path -LiteralPath $TrustedProject).Path,'--trust-project')
} elseif ($InspectProject) {
    $arguments+=@('--inspect',(Resolve-Path -LiteralPath $InspectProject).Path)
} elseif ($Sample) {
    $games=Join-Path $PSScriptRoot 'Samples/Games'
    $work=Join-Path $PSScriptRoot "out/Phase3/Interactive/$Sample"
    $null=[IO.Directory]::CreateDirectory("$work/Scenes")
    if ($Sample -eq 'Meridian') {
        $arguments+=@('--scene',"$games/Meridian/Assets/Game.scene.json",'--library',"$games/Meridian/Assets/Game.library.json")
    } else {
        $scene=if ($Sample -eq 'Relay') { "$games/Relay/Assets/Game.scene.json" } else { "$games/Orbit/Observatory.scene.json" }
        $arguments+=@('--scene',$scene,'--catalog',"$games/Orbit/Orbit.assets.json")
    }
    $arguments+=@('--scripts',"$bin/$Sample/release/$Sample.dll",'--reload-scripts',
        '--save-directory',"$work/Scenes",'--cache',"$work/Viewport")
} else { $arguments+='--start' }
if ($Profile) { $arguments+=@('--profile',[IO.Path]::GetFullPath($Profile)) }
if ($NoUserPackages) { $arguments+='--no-user-packages' }
if ($SafeMode) { $arguments+='--safe-mode' }
if ($Validation) { $arguments+='--validation' }
if ($Raster) { $arguments+='--raster' }
& $exe @arguments
