# Launch the Windows Studio build without rebuilding it.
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
$studio=Join-Path $bin 'Cosmic.Studio/release'
$exe=Join-Path $studio 'Cosmic.Studio.exe'
# An earlier checkout may still have the retired launcher at the same path.
if (![IO.File]::Exists($exe) -or ![IO.File]::Exists("$studio/Avalonia.Win32.dll") -or
    ![IO.File]::Exists("$studio/Cosmic.Studio.deps.json") -or
    ![IO.File]::ReadAllText("$studio/Cosmic.Studio.deps.json").Contains('Avalonia.Win32/')) {
    throw 'Run .\Cosmic.ps1 Build -Target StudioKit -Configuration Release from the repository root in PowerShell 7.4 or newer. See Documentation/BuildingFromGit.md.'
}
$arguments=@()
if ($TrustedProject) {
    $arguments+=@('--project',(Resolve-Path -LiteralPath $TrustedProject).Path,'--trust-project')
} elseif ($InspectProject) {
    $arguments+=@('--inspect',(Resolve-Path -LiteralPath $InspectProject).Path)
} elseif ($Sample) {
    if (![IO.File]::Exists("$bin/$Sample/release/$Sample.dll")) {
        throw "Build the sample with Cosmic.ps1 Build -Target $Sample -Configuration Release first."
    }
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
# A GUI application can otherwise detach before PowerShell receives its exit code.
& $exe @arguments | Out-Host
if ($LASTEXITCODE) {throw "Studio stopped with exit code $LASTEXITCODE."}
