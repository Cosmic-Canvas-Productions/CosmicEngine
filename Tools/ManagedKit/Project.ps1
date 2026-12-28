# Work from the extracted directory. No registry entries or client settings are changed.
[CmdletBinding(DefaultParameterSetName='Play')]
param(
    [Parameter(ParameterSetName='Play')] [switch] $BuildOnly,
    [Parameter(ParameterSetName='Play')] [string] $Record,
    [Parameter(ParameterSetName='Play')] [Parameter(ParameterSetName='Config')] [Parameter(ParameterSetName='Observe')] [string] $Replay,
    [Parameter(ParameterSetName='Play')] [Parameter(ParameterSetName='Config')] [Parameter(ParameterSetName='Observe')] [switch] $Diagnostics,
    [Parameter(Mandatory,ParameterSetName='Config')] [switch] $McpConfig,
    [Parameter(Mandatory,ParameterSetName='Studio')] [Parameter(ParameterSetName='Config')] [switch] $Studio,
    # Accepted for scripts made before the single Studio launcher.
    # Accepted for scripts that selected the Avalonia preview explicitly.
    # All Studio invocations use the same installed editor.
    [Parameter(ParameterSetName='Studio')] [Parameter(ParameterSetName='Config')] [switch] $Avalonia,
    [Parameter(ParameterSetName='Studio')] [Parameter(ParameterSetName='Config')] [string] $StudioCache,
    [Parameter(ParameterSetName='Config')] [switch] $McpReadOnly,
    [Parameter(ParameterSetName='Studio')] [Parameter(ParameterSetName='Config')] [switch] $ReloadScripts,
    [Parameter(ParameterSetName='Studio')] [Parameter(ParameterSetName='Config')] [string] $TrustedProject,
    [Parameter(ParameterSetName='Config')] [switch] $AllowProjectAuthoring,
    [Parameter(ParameterSetName='Config')] [switch] $AllowProjectExport,
    [Parameter(ParameterSetName='Config')] [switch] $AllowLevelWrites,
    [Parameter(ParameterSetName='Config')] [switch] $AllowPrefabWrites,
    [Parameter(ParameterSetName='Config')] [switch] $AllowModelImports,
    [Parameter(ParameterSetName='Config')] [uint32] $CheckpointSlot,
    [Parameter(ParameterSetName='Config')] [switch] $AllowCheckpointWrites,
    [Parameter(ParameterSetName='Config')] [switch] $Preview,
    [Parameter(ParameterSetName='Config')] [switch] $AllowCopies,
    [Parameter(ParameterSetName='Studio')] [Parameter(ParameterSetName='Config')] [Parameter(ParameterSetName='Inspect')] [switch] $WithoutScripts,
    [Parameter(Mandatory,ParameterSetName='Inspect')] [switch] $Inspect,
    [Parameter(Mandatory,ParameterSetName='Observe')] [switch] $Observe,
    [Parameter(ParameterSetName='Observe')] [ValidateRange(1,65536)] [int] $Ticks,
    [Parameter(ParameterSetName='Play')] [Parameter(ParameterSetName='Observe')] [ValidateSet('phases','scripts')] [string] $TickProfile,
    [Parameter(ParameterSetName='Play')] [Parameter(ParameterSetName='Observe')] [string] $TickCsv,
    [Parameter(ParameterSetName='Observe')] [ValidateRange(0,[int]::MaxValue)] [int] $AtTick,
    [Parameter(ParameterSetName='Inspect')] [Parameter(Mandatory,ParameterSetName='Observe')] [string] $ObjectId,
    [Parameter(ParameterSetName='Inspect')] [Parameter(Mandatory,ParameterSetName='Observe')] [string] $Component,
    [Parameter(ParameterSetName='Inspect')] [switch] $Attach,
    [Parameter(ParameterSetName='Inspect')] [switch] $Detach,
    [Parameter(ParameterSetName='Inspect')] [string[]] $Set,
    [Parameter(ParameterSetName='Inspect')] [string[]] $Reset,
    [Parameter(ParameterSetName='Inspect')] [string] $SaveAs,
    [switch] $Meridian,
    [string] $StudioProfile,
    [string] $GameDirectory,
    [string] $Scene,
    [string] $Bindings,
    [string] $Library,
    [string] $Catalog
)
Set-StrictMode -Version Latest
$ErrorActionPreference = 'Stop'
if ($Meridian -and $GameDirectory) { throw 'Choose -Meridian or -GameDirectory.' }
if (($Avalonia -or $StudioCache) -and !$Studio) {throw 'Use -Avalonia or -StudioCache with -Studio.'}
if ($McpReadOnly -and !($Studio -and $McpConfig)) {throw 'Use -McpReadOnly with -Studio -McpConfig.'}
if ($StudioProfile -and !$Studio -and (!$GameDirectory -or $McpConfig -or $Inspect -or $Observe -or $WithoutScripts)) {
    throw 'Use -StudioProfile FOLDER with -Studio or when building a trusted -GameDirectory.'
}
if ($Studio) {
    $editor=Join-Path $PSScriptRoot "bin\Cosmic.Studio\release\Cosmic.Studio.exe"
    if (!(Test-Path -LiteralPath $editor -PathType Leaf)) { throw 'Use the Studio archive to run the Windows editor.' }
    $cache=if ($StudioCache) {$ExecutionContext.SessionState.Path.GetUnresolvedProviderPathFromPSPath($StudioCache)}
           else {Join-Path $PSScriptRoot 'StudioCache'}
    $editorArgs=@('--cache',$cache)
    if ($StudioProfile) {
        $editorArgs+=@('--profile',$ExecutionContext.SessionState.Path.GetUnresolvedProviderPathFromPSPath($StudioProfile))
    }
    if ($McpReadOnly) { $editorArgs+='--mcp-read-only' }
}
if ($Library -and $Catalog) { throw 'Choose a library or catalog.' }
if ($Studio -and ($Replay -or $Preview -or $Diagnostics)) {
    throw 'Studio uses its own viewport and diagnostics. Use the headless tools for replay.'
}
if ($TickCsv -and !$TickProfile) { throw 'Choose -TickProfile phases or scripts with -TickCsv.' }
if ($TickProfile -and ($BuildOnly -or $Studio)) { throw 'Use -TickProfile when playing or observing a game.' }
if ($Diagnostics -and ($BuildOnly -or $WithoutScripts)) { throw 'Diagnostics require a game running trusted scripts.' }
if ($ReloadScripts -and $WithoutScripts) { throw 'Script reload requires a trusted assembly.' }
if (($Record -and $Replay) -or ($BuildOnly -and ($Record -or $Replay))) {
    throw 'Choose one of -BuildOnly, -Record and -Replay.'
}
$readCheckpoint = $PSBoundParameters.ContainsKey('CheckpointSlot')
if ($readCheckpoint -and (!$McpConfig -or !$TrustedProject -or !$Studio)) {
    throw 'Checkpoint access requires -Studio -TrustedProject PATH -McpConfig.'
}
if ($AllowCheckpointWrites -and !$readCheckpoint) {
    throw 'Choose -CheckpointSlot N before allowing writes.'
}
if ($AllowPrefabWrites -and (!$McpConfig -or !$TrustedProject -or !$Studio)) {
    throw 'Prefab writes require -Studio -TrustedProject PATH -McpConfig.'
}
if ($AllowModelImports -and (!$McpConfig -or !$TrustedProject -or !$Studio)) {
    throw 'Model imports require -Studio -TrustedProject PATH -McpConfig.'
}
if ($AllowLevelWrites -and (!$McpConfig -or !$TrustedProject -or !$Studio)) {
    throw 'Level editing requires -Studio -TrustedProject PATH -McpConfig.'
}
if ($AllowProjectExport -and (!$McpConfig -or !$TrustedProject -or !$Studio)) {
    throw 'Game export requires -Studio -TrustedProject PATH -McpConfig.'
}
if ($AllowProjectAuthoring -and (!$McpConfig -or !$TrustedProject -or !$Studio)) {
    throw 'Source access and compilation require -Studio -TrustedProject PATH -McpConfig.'
}
if ($TrustedProject) {
    if (!$Studio -or $WithoutScripts -or $ReloadScripts -or $GameDirectory -or $Meridian -or $Scene -or $Catalog -or $Library) {
        throw 'Use -Studio -TrustedProject PATH with its own scripts, scene and content.'
    }
    $file = Get-Item -LiteralPath $TrustedProject
    if ($file.PSIsContainer) { $file = Get-Item -LiteralPath (Join-Path $file.FullName 'Game.cosmicproject') }
    if ($file.Name -ne 'Game.cosmicproject' -or $file.PSIsContainer) { throw 'Choose a Game.cosmicproject file.' }
    $arguments = @('--project',$file.FullName,'--trust-project') + $editorArgs
    if ($Bindings) { $arguments += @('--bindings',(Get-Item -LiteralPath $Bindings).FullName) }
    if ($McpConfig) {
        $arguments += '--stdio'
        if ($AllowCopies) { $arguments += '--allow-project-copies' }
        if ($AllowProjectAuthoring) { $arguments += '--allow-project-authoring' }
        if ($AllowLevelWrites) { $arguments += '--allow-level-writes' }
        if ($AllowProjectExport) { $arguments += '--allow-project-export' }
        if ($AllowPrefabWrites) { $arguments += '--allow-prefab-writes' }
        if ($AllowModelImports) { $arguments += '--allow-model-imports' }
        if ($readCheckpoint) {
            $arguments += @('--checkpoint-slot',$CheckpointSlot.ToString([Globalization.CultureInfo]::InvariantCulture))
        }
        if ($AllowCheckpointWrites) { $arguments += '--allow-checkpoint-writes' }
        $entry = [IO.Path]::ChangeExtension($editor,'.dll')
        @{ mcpServers = @{ cosmic = @{ command = 'dotnet'; args = @($entry) + $arguments } } } | ConvertTo-Json -Depth 5
    } else {
        & $editor @arguments | Out-Host
        if ($LASTEXITCODE) { throw 'Studio exited with an error.' }
    }
    return
}
$imported = $Meridian -or $GameDirectory
$game = if ($GameDirectory) { (Get-Item -LiteralPath $GameDirectory).FullName }
        elseif ($Meridian) { Join-Path $PSScriptRoot 'Meridian' }
        else { Join-Path $PSScriptRoot 'Game' }
if (!$Scene) {
    $Scene = if ($imported) { Join-Path $game 'Assets\Game.scene.json' } else { Join-Path $game 'Observatory.scene.json' }
}
$actor=$null
$sourceCharacter=$false
$projectLibrary=$false
$projectFile = Join-Path $game 'Game.cosmicproject'
$manifest=if ($GameDirectory -and ($Replay -or $Record -or (!$Library -and !$Catalog)) -and
              (Test-Path -LiteralPath $projectFile -PathType Leaf)) {
    Get-Content -LiteralPath $projectFile -Raw -Encoding utf8 | ConvertFrom-Json
}
if (!$Library -and !$Catalog) {
    if ($manifest -and $manifest.content -cin 'character','characterLibrary') {
        if ($manifest.cosmicProject -ne 1) { throw 'Unexpected character manifest.' }
        $sourceCharacter=$manifest.content -ceq 'characterLibrary'
        $actor=$manifest.animation
        if ($Studio) { throw 'Open a character project with -Studio -TrustedProject and the project path.' }
        if ($Preview) { throw 'Use -Studio -TrustedProject and -McpConfig to preview animated characters.' }
        $Library=if ($sourceCharacter) {Join-Path $game 'Assets\Game.library.json'} else {Join-Path $game 'Assets\Game.cpack'}
    } elseif ($GameDirectory -and (Test-Path -LiteralPath $projectFile -PathType Leaf) -and
        (Test-Path -LiteralPath "$game\Assets\Game.assets.json" -PathType Leaf) -and
        !(Test-Path -LiteralPath "$game\Assets\Game.library.json" -PathType Leaf)) {
        $Catalog = Join-Path $game 'Assets\Game.assets.json'
    } elseif ($imported) {
        $Library = Join-Path $game 'Assets\Game.library.json'
        $projectLibrary=$manifest -and $manifest.cosmicProject -eq 1 -and $manifest.content -ceq 'library'
    }
    else { $Catalog = Join-Path $game 'Orbit.assets.json' }
}
$sceneFile = (Get-Item -LiteralPath $Scene).FullName
$provider = if ($Library) { @('--library',(Get-Item -LiteralPath $Library).FullName) }
            else { @('--catalog',(Get-Item -LiteralPath $Catalog).FullName) }
if ($null -ne $actor) {
    if ($sourceCharacter) { $provider+='--character-source' }
    else { $provider += @('--motion',(Get-Item -LiteralPath "$game\Assets\Game.crig").FullName) }
    foreach ($key in 'motion','solver','upload','gpu','slots') {
        $property=if ($key -eq 'slots') { 'slots' } else { $key+'MiB' }
        $value=[string]$actor.$property
        if ($value -cnotmatch '^(0|[1-9][0-9]{0,4})$') { throw "Invalid character limit $property" }
        if ($key -notin 'motion','slots' -and $PSCmdlet.ParameterSetName -ne 'Play') { continue }
        if ($key -eq 'slots') {
            if ($value -ne '0') { $provider += @('--pose-slots',$value) }
        } else { $provider += @(('--'+$key+'-limit-mib'),$value) }
    }
}
if ($GameDirectory -and (Test-Path -LiteralPath "$game\Assets\Audio")) {
    if ($Studio) { throw 'Open a sound project with -Studio -TrustedProject and the project path.' }
    $provider += @('--audio',(Get-Item -LiteralPath "$game\Assets\Audio\Game.caudio").FullName)
}
if ($Bindings) { $provider += @('--bindings',(Get-Item -LiteralPath $Bindings).FullName) }
if ($manifest -and ($Replay -or $Record)) {
    if ($manifest.cosmicProject -ne 1) {throw 'Expected a version 1 game project for recording.'}
    $provider += @('--game-id',[string]$manifest.id)
}
if ($Replay) { $provider += @('--replay',(Get-Item -LiteralPath $Replay).FullName) }
if ($Record) { $provider += @('--record',$Record) }
if ($Diagnostics) { $provider += '--diagnostics' }
if ($TickProfile) { $provider += @('--profile',$TickProfile.ToLowerInvariant()) }
if ($TickCsv) { $provider += @('--profile-csv',$TickCsv) }
$assembly = Join-Path $game 'bin\Release\net10.0\Game.dll'
function Build-CosmicProjectScripts {
    if (Test-Path -LiteralPath "$game\Game.cosmicproject" -PathType Leaf) {
        # A build already executes trusted project code. Include the same
        # locked runtime sources and optional UI API as Studio and export.
        $compilerArgs=@('--build-project-scripts',$game,'--trust-project')
        if ($StudioProfile) { $compilerArgs+=@('--profile',(Get-Item -LiteralPath $StudioProfile).FullName) }
        dotnet "$PSScriptRoot\bin\Cosmic.Tools\release\Cosmic.Tools.dll" @compilerArgs
    } else {
        dotnet build (Join-Path $game 'Game.csproj') --source $game -c Release -m:1 --disable-build-servers -p:UseSharedCompilation=false
    }
    if ($LASTEXITCODE) { throw 'The C# project did not build.' }
}
if ($Studio) {
    $options = @('--scene',$sceneFile) + $provider + $editorArgs
    if (!$WithoutScripts) {
        if (!$McpConfig) {
            Build-CosmicProjectScripts
        }
        if (!(Test-Path -LiteralPath $assembly -PathType Leaf)) { throw 'Run .\Project.ps1 -BuildOnly or request -WithoutScripts.' }
        $options += @('--scripts',$assembly)
        if ($ReloadScripts) { $options += '--reload-scripts' }
    }
    if ($McpConfig) {
        $options += '--stdio'
        if ($AllowCopies) { $options += @('--save-directory',$game) }
        # Keep the application path inside the argument vector too. Some
        # Windows clients route a direct command through a shell.
        $studioDll = [IO.Path]::ChangeExtension($editor,'.dll')
        @{ mcpServers = @{ cosmic = @{ command = 'dotnet'; args = @($studioDll) + $options } } } | ConvertTo-Json -Depth 5
    } else {
        $scenes = Join-Path $PSScriptRoot 'Scenes'
        [IO.Directory]::CreateDirectory($scenes) | Out-Null
        $options += @('--save-directory',$scenes)
        & $editor @options | Out-Host
        if ($LASTEXITCODE) { throw 'Studio exited with an error.' }
    }
    return
}
if ($McpConfig -or $Inspect -or $Observe) {
    # Keep paths in the argument vector. Some Windows MCP clients pass
    # the command name through a shell and split it at the first space.
    $tool = (Get-Item -LiteralPath (Join-Path $PSScriptRoot 'bin\Cosmic.Tools\release\Cosmic.Tools.dll')).FullName
    $options = @($tool,'--scene',$sceneFile) + $provider
    if (!$WithoutScripts) {
        if (!(Test-Path -LiteralPath $assembly -PathType Leaf)) { throw 'Run .\Project.ps1 -BuildOnly or request -WithoutScripts.' }
        $options += @('--scripts',$assembly)
    }
    if ($Observe) {
        if ([bool]$Ticks -eq [bool]$Replay) { throw 'Use -Observe with either -Ticks COUNT or -Replay FILE.' }
        if ($Ticks) { $options += @('--ticks',$Ticks) }
        if ($PSBoundParameters.ContainsKey('AtTick')) {
            if (!$Replay) { throw 'Use -AtTick with -Replay FILE.' }
            $options += @('--at-tick',$AtTick)
        }
        $options += @('--observe',$ObjectId,$Component)
        dotnet @options
        if ($LASTEXITCODE) { throw 'The live inspector failed.' }
        return
    }
    if ($Inspect) {
        $options += '--inspect'
        if ($ObjectId) { $options += @('--object',$ObjectId) }
        if ($Component) { $options += @('--component',$Component) }
        if ($Attach) { $options += '--attach' }
        if ($Detach) { $options += '--detach' }
        foreach ($value in $Set) { $options += @('--set',$value) }
        foreach ($key in $Reset) { $options += @('--reset',$key) }
        if ($SaveAs) { $options += @('--save-as',$SaveAs) }
        dotnet @options
        if ($LASTEXITCODE) { throw 'The component inspector failed.' }
        return
    }
    $options += '--stdio'
    if ($ReloadScripts) { $options += '--reload-scripts' }
    if ($Preview) { $options += @('--preview','--preview-cache',(Join-Path $PSScriptRoot 'Cache')) }
    if ($AllowCopies) { $options += @('--save-directory',$game) }
    @{ mcpServers = @{ cosmic = @{ command = 'dotnet'; args = $options } } } | ConvertTo-Json -Depth 5
    return
}

Build-CosmicProjectScripts
if ($BuildOnly) { return }
# The script build above already established trust for this project. A
# custom library or a data-only launch must not inherit that trust.
if ($projectLibrary -and [IO.File]::Exists((Join-Path $game 'Library\Content.cosmiccache'))) {
    $provider += @('--content-cache',(Join-Path $game 'Library'))
}
$player = Join-Path $PSScriptRoot 'bin\Cosmic.Player\release\Cosmic.Player.exe'
& $player --scene $sceneFile @provider --scripts $assembly --pipeline-cache (Join-Path $PSScriptRoot 'Cache')
if ($LASTEXITCODE) { throw 'The game exited with an error.' }
