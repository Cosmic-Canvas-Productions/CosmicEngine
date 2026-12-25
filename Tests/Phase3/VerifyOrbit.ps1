# Reuse the focused Release build. Each test writes a private workspace.
# Run from a Windows desktop with Vulkan validation and the reviewed fixtures
# described in Documentation/OrbitVerification.md. Never start parallel GPUs.
[CmdletBinding()]
param(
    [Parameter(Mandatory)][string]$Destination,
    [ValidateSet('Edit','UI','Packages','Extensions','Recovery','Shell','Views','Hierarchy','Assets','World','Play',
        'Materials','Animation','Physics','Designer','Agent','Load','Projects','Checkout','Features','Source','Build','Profiler','Timing','Launch')]
    [string[]]$Group,
    [ValidateRange(2048,262144)][int]$Objects=262144,
    [ValidateRange(1,2000)][int]$Cycles=120,
    [ValidateRange(120,216000)][int]$Frames=3600,
    [ValidateSet('Raster','High','Performance')][string]$TimingProfile='Raster',
    [switch]$InteractiveDesktop
)
Set-StrictMode -Version Latest
$ErrorActionPreference='Stop'
$PSNativeCommandUseErrorActionPreference=$false
$root=[IO.Path]::GetFullPath("$PSScriptRoot/../..")
$dest=[IO.Path]::GetFullPath($Destination)
if ([IO.Path]::Exists($dest) -or !$dest.StartsWith("$root\out\",[StringComparison]::OrdinalIgnoreCase)) {
    throw 'Select a fresh verification folder under out.'
}
$env:DOTNET_CLI_HOME="$root/out/Cache/Home"
$env:NUGET_PACKAGES="$root/out/Cache/Packages"
$env:DOTNET_CLI_TELEMETRY_OPTOUT='1'
$env:DOTNET_NOLOGO='1'
$bin="$root/out/Managed/bin"
$driver="$bin/Cosmic.OrbitChecks/release/Cosmic.OrbitChecks.dll"
$orbit="$bin/Cosmic.Studio/release"
$fixture="$root/out/Phase3/External"
$events=[Collections.Generic.List[object]]::new()
$issues=[Collections.Generic.List[string]]::new()
$drive=[IO.DriveInfo]::new([IO.Path]::GetPathRoot($dest))
$start=$drive.AvailableFreeSpace
$timer=[Diagnostics.Stopwatch]::StartNew()
$null=New-Item -ItemType Directory -Path "$dest/Logs"
$files=@($driver,"$bin/Cosmic.Player/release/Cosmic.Player.dll")
foreach ($leaf in 'Cosmic.Studio.dll','CosmicNative.dll','CosmicImport.exe','Cosmic.Authoring.dll','Cosmic.dll','Cosmic.UI.dll',
    'Cosmic.Editor.UI.dll','Cosmic.Editor.Avalonia.dll','CosmicPhysics.dll','Cosmic.Transport.dll') {
    $runtime="$orbit/$leaf"
    $underTest="$bin/Cosmic.OrbitChecks/release/$leaf"
    if ((Get-FileHash -LiteralPath $runtime).Hash -cne (Get-FileHash -LiteralPath $underTest).Hash) {
        throw "Rebuild the Studio suite. Different runtime in the check folder for $leaf"
    }
    $files+=@($runtime,$underTest)
}
$inputs=foreach ($path in $files) {
    $file=Get-Item -LiteralPath $path
    [pscustomobject]@{path=$file.FullName;bytes=$file.Length;hash=(Get-FileHash -LiteralPath $path).Hash}
}
$inputs | ConvertTo-Json | Set-Content -LiteralPath "$dest/Inputs.json" -Encoding utf8
$asset="$root/Samples/Games/Meridian/Assets"
$common=@('--scene',"$asset/Game.scene.json",'--library',"$asset/Game.library.json",
    '--scripts',"$bin/Meridian/release/Meridian.dll",'--reload-scripts',
    '--save-directory',"$dest/Scenes",'--cache',"$root/out/Phase3/Cache",'--raster')
$null=[IO.Directory]::CreateDirectory("$dest/Scenes")

function Invoke-OrbitCase([string]$Label,[string[]]$Arguments,[int]$Expected=0,[string]$Program='dotnet') {
    $log="$dest/Logs/$Label.log"
    Write-Host ("{0,6:N1}s  {1}" -f $timer.Elapsed.TotalSeconds,$Label)
    $clock=[Diagnostics.Stopwatch]::StartNew()
    $run=if ($Arguments[0].StartsWith('--') -and $Program -eq 'dotnet') {@($driver)+$Arguments} else {$Arguments}
    $previous=$env:COSMIC_CHECK_DESKTOP
    try {
        $env:COSMIC_CHECK_DESKTOP=if ($InteractiveDesktop) {'interactive'} else {'separate'}
        & $Program @run *> $log
        $code=$LASTEXITCODE
    }
    finally {$env:COSMIC_CHECK_DESKTOP=$previous}
    $events.Add([pscustomobject]@{stage=$Label;exitCode=$code;expected=$Expected;seconds=$clock.Elapsed.TotalSeconds
        freeBytes=$drive.AvailableFreeSpace;log=$log;program=$Program;arguments=$run})
    $events.ToArray() | ConvertTo-Json -AsArray -Depth 4 | Set-Content -LiteralPath "$dest/Stages.json" -Encoding utf8
    if ($code -ne $Expected) {
        Get-Content -LiteralPath $log -Tail 10 | Write-Host
        throw "$Label exited with $code, expected $Expected. See $log"
    }
}

function Invoke-OrbitPlayer([string]$Label,[string]$Player,[int]$Width=1280) {
    $exe=[IO.Path]::GetFullPath($Player)
    if (!$exe.StartsWith("$dest\",[StringComparison]::OrdinalIgnoreCase) -or [IO.Path]::GetFileName($exe) -ne 'Play.exe') {
        throw 'Only run the standalone player produced in this verification folder.'
    }
    $arguments=@('--frames','120','--verify','--validation','--diagnostics','--raster','--size',"${Width}x720",
        '--no-checkpoints','--capture',"$dest/$Label.png",'--pipeline-cache',"$dest/$Label.pipeline")
    Invoke-OrbitCase $Label $arguments 0 $exe
    $log=Get-Content -LiteralPath "$dest/Logs/$Label.log" -Raw
    foreach ($term in 'Validation errors: 0','droppedTicks=0','Headless replay matched','ticks=480') {
        if (!$log.Contains($term)) {throw "$Label is missing $term"}
    }
}

function Invoke-OrbitGroup([string]$Name,[scriptblock]$Run) {
    if ($Group -and $Name -notin $Group) {return}
    try { & $Run }
    catch {
        $message="$Name failed. $($_.Exception.Message)"
        Write-Warning $message
        $issues.Add($message)
        $issues.ToArray() | Set-Content -LiteralPath "$dest/Issues.txt" -Encoding utf8
    }
}

Push-Location -LiteralPath $root
try {
    Invoke-OrbitGroup Edit {
        Invoke-OrbitCase Edit @('--edit',$root,"$dest/Edit")
        # Native pointer messages are only for a test-owned window on a
        # private desktop. An interactive run still checks routed drops.
        if (!$InteractiveDesktop) {
            Invoke-OrbitCase Drag (@('--reference-gesture')+$common+@('--check',"$dest/Drag"))
        }
    }
    Invoke-OrbitGroup UI {Invoke-OrbitCase UI @('--ui',$root,"$dest/UI")}
    Invoke-OrbitGroup Packages {
        Invoke-OrbitCase Packages @('--packages',$root,"$dest/Packages")
        Invoke-OrbitCase PackageStudio @('--package-studio',$root,"$dest/PackageStudio")
        Invoke-OrbitCase Isolation @('--isolation',"$dest/Isolation",'20')
        Invoke-OrbitCase DecoderBrowser @('--model-decoder',$root,"$dest/DecoderBrowser")
    }
    Invoke-OrbitGroup Extensions {
        Invoke-OrbitCase EditorAuthoring @('--editor-authoring',$root,"$dest/EditorAuthoring")
        foreach ($mode in 'unknown','safe','limited','standard','full') {
            Invoke-OrbitCase "Extension-$mode" @('--extensions',$root,"$dest/Ext-$mode",$mode)
        }
    }
    Invoke-OrbitGroup Recovery {
        Invoke-OrbitCase ToolInterrupted @('--tools',$root,"$dest/Tools",'interrupt') 37
        foreach ($step in 'repair','promote') { Invoke-OrbitCase "Tool-$step" @('--tools',$root,"$dest/Tools",$step) }
        Invoke-OrbitCase SceneInterrupted @('--recovery-test',$root,"$dest/Recovery",'interrupt') 73
        Invoke-OrbitCase Restore @('--recovery-test',$root,"$dest/Recovery",'restore')
    }
    Invoke-OrbitGroup Shell {
        Invoke-OrbitCase Dock (@('--dock')+$common+@('--check',"$dest/Dock"))
        Invoke-OrbitCase Guide (@('--guide')+$common+@('--check',"$dest/Guide"))
        foreach ($step in 'design','copy','restart','recover','recheck') {
            Invoke-OrbitCase "Workspace-$step" @('--workspace',$root,"$dest/Workspace",$step)
        }
    }
    Invoke-OrbitGroup Views {
        $rig="$dest/Lighting-import"
        Invoke-OrbitCase LightingImport @('--lighting',$root,$rig,'import')
        $null=[IO.Directory]::CreateDirectory("$rig/Player")
        Invoke-OrbitCase ImportedPlayer @('--authored','--scene',"$rig/Rig/Assets/Game.scene.json",
            '--library',"$rig/Rig/Assets/Game.library.json",'--size','1280x720','--frames','8',
            '--capture',"$rig/Player/Rig.png",'--pipeline-cache',"$root/out/Phase3/Cache",
            '--validation','--diagnostics') 0 "$bin/Cosmic.Player/release/Cosmic.Player.exe"
        Invoke-OrbitCase ImportedMatch @('--compare-frames',"$rig/Frames","$rig/Player","$rig/Match.json")
        foreach ($mode in 'raster','auto','legacy') {
            $lighting="$dest/Lighting-$mode"
            Invoke-OrbitCase "Lighting-$mode" @('--lighting',$root,$lighting,$mode)
            $library=if ($mode -eq 'legacy') { "$lighting/Game.library.json" } else { "$asset/Game.library.json" }
            $null=[IO.Directory]::CreateDirectory("$lighting/Frames")
            $null=[IO.Directory]::CreateDirectory("$lighting/Player")
            $tiers=@('High','Performance','Balanced','Ultra','Weather','Spotlight')
            if ($mode -eq 'auto') { $tiers+=@('Volume','QHD','UltraHD','ThreeQuarters','ScaledQHD') }
            if (Test-Path -LiteralPath "$lighting/Studio/Reference.screen.png") {
                $tiers+=@('Reference','ReferenceWeather')
            }
            foreach ($tier in $tiers) {
                Copy-Item -LiteralPath "$lighting/Studio/$tier.screen.png" -Destination "$lighting/Frames/$tier.png"
                $lightingScene=if ($tier -eq 'ReferenceWeather') { 'Weather' }
                    elseif ($tier -in 'Weather','Spotlight') { $tier } else { 'Golden' }
                $size=switch ($tier) {
                    {$_ -in 'QHD','ScaledQHD'} {'2560x1440'}
                    'UltraHD' {'3840x2160'}
                    default {'1280x720'}
                }
                $capture=@('--authored','--scene',"$lighting/$lightingScene.scene.json",'--library',$library,
                    '--size',$size,'--frames','8','--capture',"$lighting/Player/$tier.png",
                    '--pipeline-cache',"$root/out/Phase3/Cache",'--validation','--diagnostics')
                if ($mode -eq 'raster') { $capture+='--raster' }
                if ($tier -like 'Reference*') { $capture+='--path-trace' }
                elseif ($tier -eq 'ThreeQuarters') { $capture+=@('--render-scale','0.75') }
                elseif ($tier -eq 'ScaledQHD') { $capture+=@('--render-scale','0.6666667') }
                elseif ($tier -eq 'Volume') { $capture+=@('--gi','volume') }
                elseif ($tier -eq 'UltraHD') { $capture+=@('--quality','performance') }
                elseif ($tier -notin 'High','Weather','Spotlight','QHD') { $capture+=@('--quality',$tier.ToLowerInvariant()) }
                Invoke-OrbitCase "LightingPlayer-$mode-$tier" $capture 0 "$bin/Cosmic.Player/release/Cosmic.Player.exe"
                if ($tier -like 'Reference*') {
                    $exr="$lighting/Player/$tier.exr"
                    $capture[$capture.IndexOf('--capture')+1]=$exr
                    Invoke-OrbitCase "Linear-$mode-$tier" $capture 0 "$bin/Cosmic.Player/release/Cosmic.Player.exe"
                    if ((Get-FileHash -LiteralPath $exr).Hash -ne
                        (Get-FileHash -LiteralPath "$lighting/Studio/$tier.exr").Hash) {
                        throw "The $tier EXR in Studio differs from Player."
                    }
                }
            }
            Copy-Item -LiteralPath "$lighting/Studio/Raster.screen.png" -Destination "$lighting/Frames/Raster.png"
            Copy-Item -LiteralPath "$dest/Lighting-raster/Player/High.png" -Destination "$lighting/Player/Raster.png"
            Invoke-OrbitCase "LightingMatch-$mode" @('--compare-frames',"$lighting/Frames","$lighting/Player","$lighting/Match.json")
        }
        Invoke-OrbitCase SceneNavigation (@('--scene-navigation')+$common+@('--validation','--check',"$dest/SceneNavigation"))
        Invoke-OrbitCase ViewportPaint (@('--viewport-paint')+$common+@('--validation','--check',"$dest/ViewportPaint"))
        Invoke-OrbitCase Views (@('--views')+$common+@('--validation','--check',"$dest/Views"))
        Invoke-OrbitCase SelectionEdits @('--selection-edit',$root,"$dest/SelectionEdits")
        Invoke-OrbitCase Cadence (@('--cadence')+$common+@('--check',"$dest/Cadence"))
        Invoke-OrbitCase ViewTiming @('--view-timing',"$dest/ViewTiming")
    }
    Invoke-OrbitGroup Hierarchy {Invoke-OrbitCase Inspector @('--inspector',$root,"$dest/Inspector",$Objects)}
    Invoke-OrbitGroup Assets {
        Invoke-OrbitCase DropInputs @('-NoProfile','-File',"$root/Tools/TestObj.ps1",
            '-Importer',"$orbit/CosmicImport.exe",'-Output',"$dest/DropInputs") 0 'pwsh'
        Invoke-OrbitCase DropFbx @('-NoProfile','-File',"$root/Tests/Content/TestDropInputs.ps1",
            '-Importer',"$orbit/CosmicImport.exe",'-Output',"$dest/DropInputs") 0 'pwsh'
        Invoke-OrbitCase ModelDrop @('--model-drop',$root,"$dest/ModelDrop","$dest/DropInputs/Part Ω.obj",
            "$dest/DropInputs/Panel.fbx")
        Invoke-OrbitCase ModelReimport @('--model-reimport',$root,"$dest/ModelReimport","$dest/DropInputs/Part Ω.obj",
            "$dest/DropInputs/Panel.fbx")
        Invoke-OrbitCase Content @('--content',$root,"$dest/Content")
        Invoke-OrbitCase Capacity @('--preview-cache',"$dest/Capacity")
    }
    Invoke-OrbitGroup World {
        foreach ($step in 'create','reopen','damaged') {Invoke-OrbitCase "World-$step" @('--world',$root,"$dest/World",$step)}
    }
    Invoke-OrbitGroup Play {
        Invoke-OrbitCase Debug @('--debug',$root,"$dest/Debug")
        Invoke-OrbitCase TypedTuning @('--typed-tuning',"$dest/TypedTuning")
        Invoke-OrbitCase EffectiveControls @('--effective-controls',"$dest/EffectiveControls")
    }
    Invoke-OrbitGroup Materials {
        Invoke-OrbitCase AssetPreviews @('--asset-previews',"$dest/AssetPreviews")
        Invoke-OrbitCase Shader @('--shader',"$fixture/DCC01/First/Image_0.png","$dest/Shader")
        foreach ($step in 'create','ui','reopen') {Invoke-OrbitCase "Material-$step" @('--materials',$root,"$dest/Materials",$step)}
    }
    Invoke-OrbitGroup Animation {
        Invoke-OrbitCase AnimatedDrop @('--animated-drop',"$dest/AnimatedDrop")
        Invoke-OrbitCase ControllerModels @('--controller-models',"$dest/ControllerModels")
        Invoke-OrbitCase ControllerDrop @('--controller-drop',"$dest/ControllerDrop")
        Invoke-OrbitCase PoseExtension @('--pose-extension',"$dest/PoseExtension")
        Invoke-OrbitCase PoseLifetime @('--pose-lifetime',"$dest/PoseLifetime")
        Invoke-OrbitCase TimelineSources @('--timeline-sources',"$dest/TimelineSources")
        Invoke-OrbitCase TimelineEditorSources @('--timeline-editor-sources',"$dest/TimelineEditorSources")
        foreach ($step in 'create','reopen') {Invoke-OrbitCase "Timeline-$step" @('--timeline',$root,"$dest/Timeline",$step)}
    }
    Invoke-OrbitGroup Physics {
        foreach ($step in 'create','reopen','relay') {Invoke-OrbitCase "Physics-$step" @('--physics',$root,"$dest/Physics",$step)}
    }
    Invoke-OrbitGroup Designer {
        foreach ($step in 'create','reopen','profile','tool') {Invoke-OrbitCase "Designer-$step" @('--designer',$root,"$dest/Designer",$step)}
        foreach ($width in 1280,1680) {
            Invoke-OrbitPlayer "Museum-$width" "$dest/Designer/Standalone/Play.exe" $width
            Invoke-OrbitCase "Overlay-$width" @('--overlay',"$dest/Designer/reopen/Native$width.screen.png","$dest/Museum-$width.png","$dest/Museum-$width.json")
        }
    }
    Invoke-OrbitGroup Agent {
        Invoke-OrbitCase Agent @('--agent',$root,"$dest/Agent")
        $export=Get-Content -LiteralPath "$dest/Agent/Export.json" -Raw | ConvertFrom-Json
        Invoke-OrbitPlayer AgentPlayer "$dest/Agent/Meridian/$($export.directory)/Play.exe"
    }
    Invoke-OrbitGroup Load {Invoke-OrbitCase Load @('--agent-load',$root,"$dest/AgentLoad")}
    Invoke-OrbitGroup Projects {
        Invoke-OrbitCase Health @('--health',"$dest/Health")
        Invoke-OrbitCase Startup @('--start-test',"$dest/Startup")
    }
    Invoke-OrbitGroup Launch {
        $folder="$dest/Launch"
        $null=[IO.Directory]::CreateDirectory($folder)
        Invoke-OrbitCase Home @('--launch-home',$folder)
        foreach ($i in 0..5) {Invoke-OrbitCase "Open-$i" @('--launch-project',$folder,$i)}
        $opens=@(foreach ($i in 0..5) {Get-Content -LiteralPath "$folder/Session-$i/Arrival.json" -Raw | ConvertFrom-Json})
        $opens | ConvertTo-Json -Depth 6 | Set-Content -LiteralPath "$folder/Launch.json" -Encoding utf8
        if (@($opens.active | Sort-Object -Unique).Count -ne 1) {throw 'The open project changed across sessions.'}
    }
    Invoke-OrbitGroup Checkout {
        Invoke-OrbitCase Checkout @('--portability',$root,"$dest/Checkout")
        Invoke-OrbitCase Unborn @('--git-unborn',"$dest/Unborn")
    }
    Invoke-OrbitGroup Features {
        foreach ($step in 'folder','package') {Invoke-OrbitCase "Feature-$step" @('--feature',$root,"$dest/Feature",$step)}
        $checkout="$dest/Feature/package/Checkout"
        $cli="$bin/Cosmic.Tools/release/Cosmic.Tools.dll"
        $scriptBuild=@($cli,'--build-project-scripts',$checkout)
        Invoke-OrbitCase 'Feature-trust-required' $scriptBuild 1
        $scriptBuild+=@('--trust-project','--profile')
        Invoke-OrbitCase 'Feature-grant-required' ($scriptBuild+@("$dest/Feature/NoGrant")) 1
        if (Test-Path -LiteralPath "$checkout/bin/Release/net10.0/Game.dll") {throw 'An unapproved build produced an assembly.'}
        Invoke-OrbitCase 'Feature-kit' ($scriptBuild+@("$dest/Feature/package/Profile"))
        $assembly="$checkout/bin/Release/net10.0"
        if (!(Test-Path -LiteralPath "$assembly/Game.dll" -PathType Leaf) -or
            (Get-FileHash -LiteralPath "$assembly/Cosmic.UI.dll").Hash -ne (Get-FileHash -LiteralPath "$checkout/API/Cosmic.UI.dll").Hash) {
            throw 'Missing game assembly or mismatched UI reference after package build.'
        }
        # Run both negative builds against the disposable checkout only.
        # A successful MSBuild with an unexpected name must not accept a
        # stale Game.dll. A locked entry must roll back earlier replacements.
        function Get-KitBuildFiles {
            Get-ChildItem -LiteralPath $assembly -File | Sort-Object Name | ForEach-Object {
                '{0} {1}' -f $_.Name,(Get-FileHash -LiteralPath $_.FullName).Hash
            }
        }
        $good=@(Get-KitBuildFiles)
        $file="$checkout/Game.csproj"
        $original=[IO.File]::ReadAllBytes($file)
        $withGrant=$scriptBuild+@("$dest/Feature/package/Profile")
        try {
            $renamed=[IO.File]::ReadAllText($file).Replace('<PropertyGroup>','<PropertyGroup><AssemblyName>Renamed</AssemblyName>')
            [IO.File]::WriteAllText($file,$renamed)
            Invoke-OrbitCase 'Feature-fresh-output' $withGrant 1
            if (!(Get-Content -LiteralPath "$dest/Logs/Feature-fresh-output.log" -Raw).Contains('did not produce Game.dll')) {
                throw 'Expected an explicit diagnostic for a missing fresh assembly.'
            }
        }
        finally { [IO.File]::WriteAllBytes($file,$original) }
        if (Compare-Object $good @(Get-KitBuildFiles)) {throw 'Mismatched assembly changed a previous build.'}
        $locked=[IO.File]::Open("$assembly/Game.dll",'Open','Read','Read')
        try {
            [IO.File]::WriteAllText($file,[IO.File]::ReadAllText($file).Replace('<PropertyGroup>','<PropertyGroup><Version>3.1.7</Version>'))
            Invoke-OrbitCase 'Feature-publish-in-use' $withGrant 1
        }
        finally { $locked.Dispose(); [IO.File]::WriteAllBytes($file,$original) }
        if (Compare-Object $good @(Get-KitBuildFiles)) {throw 'A failed publish changed the last good library or its sidecars.'}
        Invoke-OrbitCase 'Feature-rebuild' $withGrant
        if (@(Get-ChildItem -LiteralPath "$checkout/Library/ScriptBuilds" -Force -Filter '.kit-*').Count) {
            throw 'Temporary launcher files were left behind.'
        }
    }
    Invoke-OrbitGroup Source {Invoke-OrbitCase Source @('--source-test',$root,"$dest/Source")}
    Invoke-OrbitGroup Build {
        Invoke-OrbitCase Build @('--profiles-test',$root,"$dest/Builds")
        $builds=Get-Content -LiteralPath "$dest/Builds/Builds.json" -Raw | ConvertFrom-Json
        Invoke-OrbitPlayer ProfilePlayer "$dest/Builds/Profile game/$($builds.result.directory)/Play.exe"
    }
    Invoke-OrbitGroup Profiler {Invoke-OrbitCase Profiler @('--profiler-test',$root,"$dest/Profiler")}
    Invoke-OrbitGroup Timing {
        Invoke-OrbitCase Orbit (@('--pair')+$common+@('--check',"$dest/Orbit"))
        $run=@('--lifetime',$Cycles,$Frames)+$common
        if ($TimingProfile -ne 'Raster') {
            $quality=if ($TimingProfile -eq 'High') {'High'} else {'Performance'}
            $run=@('--lifetime-qhd',$quality,$Cycles,$Frames)+@($common -ne '--raster')
        }
        Invoke-OrbitCase Lifetime ($run+@('--validation','--check',"$dest/Lifetime"))
    }
}
finally {Pop-Location}
foreach ($entry in $inputs) {
    if ((Get-FileHash -LiteralPath $entry.path).Hash -cne $entry.hash) {$issues.Add("Changed during verification. $($entry.path)")}
}
$size=(Get-ChildItem -LiteralPath $dest -Recurse -File | Measure-Object -Property Length -Sum).Sum
$summary=[pscustomobject]@{status=if ($issues.Count) {'Failed'} else {'Passed'};seconds=$timer.Elapsed.TotalSeconds
    stages=$events.Count;requested=$Group;interactive=$InteractiveDesktop.IsPresent
    issues=$issues.ToArray();bytes=$size;freeBefore=$start;freeAfter=$drive.AvailableFreeSpace}
$summary | ConvertTo-Json -Depth 4 | Set-Content -LiteralPath "$dest/Summary.json" -Encoding utf8
$summary
if ($issues.Count) {throw "Review $dest/Summary.json"}
