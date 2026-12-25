# Create an editable C# game in a new folder. Generating the project does
# not build or execute it. The glTF path uses the normal content importer.
[CmdletBinding(DefaultParameterSetName='Import')]
param(
    [Parameter(Mandatory,ParameterSetName='Import')] [string] $Source,
    [Parameter(Mandatory,ParameterSetName='Character')] [string] $Character,
    [Parameter(ParameterSetName='Character')] [uint32] $NodeIndex,
    [Parameter(ParameterSetName='Character')] [ValidateRange('Positive')] [uint64] $FirstMeshId,
    [Parameter(ParameterSetName='Character')] [ValidateRange(1,4096)] [int] $PoseSlots,
    [Parameter(ParameterSetName='Character')] [switch] $Scenery,
    [Parameter(Mandatory,ParameterSetName='Template')] [ValidateSet('DeskFan','Balance','Highline','Moonwake','Empty')] [string] $Template,
    [string] $Name,
    [Parameter(Mandatory)] [string] $Destination,
    [Parameter(ParameterSetName='Import')] [string[]] $Mesh,
    [Parameter(ParameterSetName='Import')][Parameter(ParameterSetName='Character')] [uint32] $SceneIndex,
    [Parameter(ParameterSetName='Import')][Parameter(ParameterSetName='Character')] [int] $TextureSize = 512,
    [Parameter(ParameterSetName='Import')][Parameter(ParameterSetName='Character')] [float] $ChartDensity = 16,
    [Parameter(ParameterSetName='Import')][Parameter(ParameterSetName='Character')] [switch] $Approximate
)
Set-StrictMode -Version Latest
$ErrorActionPreference = 'Stop'
$target = $ExecutionContext.SessionState.Path.GetUnresolvedProviderPathFromPSPath($Destination)
if (Test-Path -LiteralPath $target) { throw 'Choose a new game directory.' }
if (!$Name) { $Name = Split-Path -Leaf $target }
if (!$Name.Trim() -or $Name.Length -gt 80 -or $Name -ne $Name.Trim() -or $Name -match '\p{Cc}') {
    throw 'Choose a name of 1 to 80 characters without surrounding spaces or control characters.'
}
if ($PSCmdlet.ParameterSetName -eq 'Template') {
    if ($Template -in 'Balance','Highline','Moonwake' -and !(Test-Path -LiteralPath "$PSScriptRoot\bin\Cosmic.Tools\release\CosmicPhysics.dll" -PathType Leaf)) {
        throw "$Template needs the Studio kit or a managed kit built with -Physics."
    }
    $id = switch ($Template) {
        'Empty' { 'empty' }
        'Balance' { 'balance' }
        'Highline' { 'highline' }
        'Moonwake' { 'moonwake' }
        'DeskFan' { 'desk-fan' }
    }
    $tool = Join-Path $PSScriptRoot 'bin\Cosmic.Tools\release\Cosmic.Tools.dll'
    $created = dotnet $tool --create-project $target --name $Name --template $id
    if ($LASTEXITCODE) { throw 'Could not create the starter project.' }
    $created | ConvertFrom-Json | Write-Output
    return
}
$tool = Join-Path $PSScriptRoot 'bin\Cosmic.Tools\release\Cosmic.Tools.dll'
if ($PSCmdlet.ParameterSetName -eq 'Character') {
    $file = (Get-Item -LiteralPath $Character).FullName
    $options = @('--create-project',$target,'--name',$Name,'--character',$file,'--size',$TextureSize)
    if ($PSBoundParameters.ContainsKey('NodeIndex')) { $options += @('--node',$NodeIndex) }
    if ($PSBoundParameters.ContainsKey('FirstMeshId')) { $options += @('--mesh-id',$FirstMeshId.ToString([Globalization.CultureInfo]::InvariantCulture)) }
    if ($PSBoundParameters.ContainsKey('PoseSlots')) { $options += @('--pose-slots',$PoseSlots) }
    if ($Scenery) { $options += '--scenery' }
} else {
    $file = (Get-Item -LiteralPath $Source).FullName
    $options = @('--create-project',$target,'--name',$Name,'--source',$file,'--size',$TextureSize)
    foreach ($part in $Mesh) { $options += @('--mesh',$part) }
}
$options += @('--density',$ChartDensity.ToString([Globalization.CultureInfo]::InvariantCulture))
if ($PSBoundParameters.ContainsKey('SceneIndex')) { $options += @('--scene',$SceneIndex) }
if ($Approximate) { $options += '--approximate' }
$created = dotnet $tool @options
if ($LASTEXITCODE) { throw 'Import failed. No game was published.' }
$project = $created | ConvertFrom-Json
Write-Host $project.report
if ($PSCmdlet.ParameterSetName -eq 'Character') {
    Write-Host "Created $target. Open this trusted project with Project.ps1 -Studio -TrustedProject and the project path."
} else {
    Write-Host "Created $target. Build the trusted scripts with Project.ps1 -GameDirectory and the project path."
}
