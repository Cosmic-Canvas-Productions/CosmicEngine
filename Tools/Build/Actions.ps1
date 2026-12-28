function Get-CosmicWorkCounts([string] $Log,[hashtable] $Before,[hashtable] $After) {
    $counts=[ordered]@{NativeSources=0; ManagedCompiles=0; Links=0; Archives=0; Shaders=0; Cooks=0; GameExports=0; CacheHits=0}
    foreach ($path in $After.Keys) {
        if ($Before[$path] -eq $After[$path]) { continue }
        switch ([IO.Path]::GetExtension($path)) {
            '.obj' { $counts.NativeSources++ }
            '.lib' {
                # An import library is part of the corresponding DLL link.
                if (!$After.ContainsKey([IO.Path]::ChangeExtension($path,'.dll'))) { $counts.Archives++ }
            }
            default { $counts.Links++ }
        }
    }
    if (Test-Path -LiteralPath $Log) {
        foreach ($line in [IO.File]::ReadLines($Log)) {
            if ($line -match 'csc\.(dll|exe)"? .*[/\-]out:') { $counts.ManagedCompiles++ }
            if ($line -match '^\s*(?:\d+>\s*)?(Generating (.+[/\\])?shaders[/\\]|Compiling shader )') { $counts.Shaders++ }
            if ($line -match '^\s*(?:\d+>\s*)?(Baking |Importing |Building sparse |Integrating GGX|Preparing Starline assets)') { $counts.Cooks++ }
            if ($line -ceq 'Exporting Starline player') { $counts.GameExports++ }
            if ($line -cmatch '^Reusing Starline (assets|player)$') { $counts.CacheHits++ }
        }
    }
    [pscustomobject]$counts
}

function Get-CosmicGameArguments([string]$Name,[string]$Bin) {
    if ($Name -eq 'Orbit') { return @('--sample','Orbit') }
    $game=Join-Path $repo "Samples/Games/$Name"
    $dll=if ($Name -eq 'Switchyard') {'Switchyard.Game'} else {$Name}
    $scene=if ($Name -eq 'MarbleRack') {"$game/Game.scene.json"} else {"$game/Assets/Game.scene.json"}
    $provider=if ($Name -in 'Relay','MarbleRack') {@('--catalog',"$repo/Templates/Gallery.json")}
              else {@('--library',"$game/Assets/Game.library.json")}
    return @('--scene',$scene)+$provider+@('--scripts',"$Bin/$dll/$managedConfig/$dll.dll")
}

function Invoke-CosmicTests([string] $TargetName) {
    $target=$TargetName
    $bin=Join-Path $paths.Managed 'bin'
    $folder=Join-Path $paths.Tests "$target-$id"
    if ($target -eq 'InstallationTests') {
        $archive=New-CosmicPackage -Core -Name "Validation-$id"
        $extract="$folder/Studio"
        [IO.Compression.ZipFile]::ExtractToDirectory($archive,$extract)
        $app="$extract/bin/Cosmic.Tools/release/Cosmic.Tools.exe"
        Invoke-CosmicCommand pwsh @('-NoProfile','-File',"$repo/Tools/TestEditableStarters.ps1",'-Tools',$app,'-Output',"$folder/Starters",'-Render')
        Invoke-CosmicCommand pwsh @('-NoProfile','-File',"$repo/Tools/TestReplayInspection.ps1",'-Kit',$extract,
            '-StudioChecks',"$bin/Cosmic.StudioChecks/release/Cosmic.StudioChecks.exe",'-Output',"$folder/ReplayInspection",'-Render')
        Invoke-CosmicCommand pwsh @('-NoProfile','-File',"$repo/Tools/TestIndependentGame.ps1",'-Kit',$extract,'-Output',"$folder/Independent",'-Motion')
        Invoke-CosmicCommand pwsh @('-NoProfile','-File',"$repo/Tools/TestLaunch.ps1",'-Kit',$extract,
            '-Fixture',"$folder/Independent",'-Output',"$folder/Launch")
        Invoke-CosmicCommand pwsh @('-NoProfile','-File',"$repo/Tools/TestArtworkReload.ps1",'-Kit',$extract,
            '-Fixture',"$folder/Independent",'-Output',"$folder/Artwork",
            '-OrbitChecks',"$bin/Cosmic.OrbitChecks/release/Cosmic.OrbitChecks.exe")
        # An installed project is pinned to its kit. Recreate the same fixture
        # with the development CLI for Studio's in-process review checks.
        Invoke-CosmicCommand pwsh @('-NoProfile','-File',"$repo/Tools/TestLighting.ps1",'-Tools',$app,
            '-Output',"$folder/Lighting",'-Render')
        Invoke-CosmicCommand pwsh @('-NoProfile','-File',"$repo/Tools/TestLighting.ps1",'-Tools',
            "$bin/Cosmic.Tools/release/Cosmic.Tools.exe",'-Output',"$folder/LightingReview",
            '-OrbitChecks',"$bin/Cosmic.OrbitChecks/release/Cosmic.OrbitChecks.exe")
        Invoke-CosmicCommand pwsh @('-NoProfile','-File',"$repo/Tools/TestUpgradeContracts.ps1",'-Kit',$extract,'-Output',"$folder/Upgrades",
            '-StudioChecks',"$bin/Cosmic.StudioChecks/release/Cosmic.StudioChecks.exe",'-DeepPaths')
        Invoke-CosmicCommand python @('-B',"$repo/Tests/Compatibility.py",'--trusted-kit',$extract,'--output',"$folder/Compatibility",
            '--development',"$bin/Cosmic.Tools/release/Cosmic.Tools.dll")
        return
    }
    if ($target -eq 'SDKTests') {
        Invoke-CosmicCommand pwsh @('-NoProfile','-File',"$repo/Tools/PackageRenderer.ps1",'-Build',$paths.Desktop,'-OutputDirectory',$folder)
        return
    }
    if ($target -eq 'PlayerTests') {
        Invoke-CosmicCommand pwsh @('-NoProfile','-File',"$repo/Tools/TestPlayerWindow.ps1",'-Tools',
            "$bin/Cosmic.Tools/$managedConfig/Cosmic.Tools.exe",'-Output',"$folder/Windows")
        Invoke-CosmicCommand python @('-B',"$repo/Tests/PlayerJournal.py","$folder/Windows/Build/Play.exe",
            "$folder/Windows/Exit.creplay","$folder/PlayerJournal")
        Invoke-CosmicCommand pwsh @('-NoProfile','-File',"$repo/Tools/TestCameraOutputs.ps1",'-Tools',
            "$bin/Cosmic.Tools/$managedConfig/Cosmic.Tools.exe",'-Output',"$folder/Cameras",'-Reference')
        Invoke-CosmicCommand pwsh @('-NoProfile','-File',"$repo/Tools/TestExportContracts.ps1",'-Tools',
            "$bin/Cosmic.Tools/$managedConfig/Cosmic.Tools.exe",'-Output',"$folder/Export",'-Render')
        Invoke-CosmicCommand pwsh @('-NoProfile','-File',"$repo/Tools/TestRuntimeContracts.ps1",'-Tools',
            "$bin/Cosmic.Tools/$managedConfig/Cosmic.Tools.exe",'-Player',
            "$bin/Cosmic.Player/$managedConfig/Cosmic.Player.exe",'-Output',"$folder/Runtime",'-Render')
        Invoke-CosmicCommand pwsh @('-NoProfile','-File',"$repo/Tools/TestExportPaths.ps1",'-Tools',
            "$bin/Cosmic.Tools/$managedConfig/Cosmic.Tools.exe",'-Output',"$folder/Paths",'-Render')
        return
    }
    if ($target -in 'Highline','Moonwake','Relay','Meridian','Switchyard','MarbleRack') {
        $null=[IO.Directory]::CreateDirectory($folder)
        $options=@(Get-CosmicGameArguments $target $bin)+@('--frames','8','--size','480x270','--raster','--validation',
            '--verify','--pipeline-cache',"$($paths.Cache)/Tests/$target",'--capture',"$folder/Last.png")
        Invoke-CosmicCommand "$bin/Cosmic.Player/$managedConfig/Cosmic.Player.exe" $options
        if (!(Test-Path -LiteralPath "$folder/Last.png" -PathType Leaf)) { throw "No rendered frame for $target" }
        return
    }
    if ($target -eq 'PerformanceTests') {
        Invoke-CosmicCommand ctest @('--test-dir',$paths.Core,'-C',$nativeConfig,'--no-tests=error','--output-on-failure','-R','^core\.telemetry$')
        Invoke-CosmicCommand python @('-B',"$repo/Tests/Performance.py",'-v')
        if ($IsWindows) {
            $probe=Join-Path $paths.Core "$nativeConfig/CosmicTelemetryTests.exe"
            Invoke-CosmicCommand python @('-B',"$repo/Tests/FailureReport.py",$probe,"$($paths.Tests)/Performance-$id")
        }
        return
    }
    if ($target -in 'Shader','BuildPolicy') {
        $check=if ($target -eq 'Shader') { 'ShaderIncremental' } else { 'BuildPolicy' }
        Invoke-CosmicCommand pwsh @('-NoProfile','-File',"$repo/Tests/$check.ps1")
        return
    }
    if ($target -in 'Orbit','Starline') {
        $folder=Join-Path $paths.Tests "$target-$id"
        $null=[IO.Directory]::CreateDirectory($folder)
        $argsForPlayer=@('--size','480x270','--raster','--validation','--verify',
            '--pipeline-cache',"$($paths.Cache)/Tests/$target",'--capture',"$folder/Last.png")
        if ($target -eq 'Orbit') {
            $program="$($paths.Managed)/bin/Cosmic.Player/$managedConfig/Cosmic.Player.exe"
            Invoke-CosmicCommand $program ($argsForPlayer+@('--sample','Orbit','--frames','8'))
        } else {
            $program=Get-CosmicStarlinePlayer
            $src="$repo/Samples/Starline"
            $ref=(Get-Content -LiteralPath "$src/Checks/Reference.json" -Raw | ConvertFrom-Json).film
            Invoke-CosmicCommand $program ($argsForPlayer+@('--no-checkpoints','--replay',"$src/Starline.creplay",
                '--audio-out',"$folder/Audio.wav"))
            $tail=Get-Content -LiteralPath $transcript -Tail 30
            foreach ($value in "world=$($ref.world)","Game UI tick=$($ref.ticks) hash=$($ref.ui)",
                    "Headless audio matched through tick $($ref.ticks) hash=$($ref.audioHash)",'Validation errors: 0') {
                if (!($tail -match [regex]::Escape($value))) { throw "Missing Starline reference result $value" }
            }
            if ((Get-FileHash -LiteralPath "$folder/Audio.wav").Hash -ne $ref.audioSha256) {
                throw 'Starline stereo export differs from the reference.'
            }
        }
        return
    }
    if ($target -eq 'ViewportTests') {
        $null=[IO.Directory]::CreateDirectory("$folder/Scenes")
        $assets="$repo/Samples/Games/Meridian/Assets"
        $checks="$bin/Cosmic.StudioChecks/$managedConfig/Cosmic.StudioChecks.exe"
        Invoke-CosmicCommand $checks @('--model-project',"$assets/Source","$folder/ModelProject")
        $ui="$bin/Cosmic.OrbitChecks/$managedConfig/Cosmic.OrbitChecks.dll"
        $viewArgs=@('--scene',"$assets/Game.scene.json",'--library',"$assets/Game.library.json",
            '--scripts',"$bin/Meridian/$managedConfig/Meridian.dll",'--reload-scripts','--cache',"$folder/Cache",
            '--save-directory',"$folder/Scenes",'--validation')
        Invoke-CosmicCommand dotnet (@($ui,'--viewport-paint')+$viewArgs+@('--check',"$folder/Paint"))
        Invoke-CosmicCommand dotnet (@($ui,'--scene-range','14')+$viewArgs+@('--check',"$folder/CameraRange"))
        # renderer.stationary is registered separately. Its constrained
        # reflection case can cause a device loss during normal desktop use.
        Write-Warning 'Separate GPU regression renderer.stationary remains open. See Documentation/PerformanceArchitectureReport.md before running it.'
        Invoke-CosmicCommand ctest @('--test-dir',$paths.Desktop,'-C',$nativeConfig,'--no-tests=error','--output-on-failure',
            '-R','^(renderer\.(graph|pressure|surface-bounces)|content\.(streaming|character-view|material-curves|native-edits|film|film-rays|film-software|attributes|attributes-rays|attributes-software|residency|reload|stream-gpu|stream-rays|prefetch-traced|many-materials))$')
        return
    }
    if ($target -in 'ManagedTests','MCPTests','StudioTests') {
        $folder=Join-Path $paths.Tests "$target-$id"
        $null=[IO.Directory]::CreateDirectory($folder)
        $bin=Join-Path $paths.Managed 'bin'
        if ($target -eq 'StudioTests') {
            Invoke-CosmicCommand ctest @('--test-dir',$paths.Desktop,'-C',$nativeConfig,'--no-tests=error','--output-on-failure','-R','^(application\.controls|studio\.controllers|ui\.(canvas|text))$')
            $check="$bin/Cosmic.StudioChecks/$managedConfig/Cosmic.StudioChecks.exe"
            Invoke-CosmicCommand $check @('--handles')
            Invoke-CosmicCommand $check @('--launch-feedback',"$folder/LaunchFeedback")
            Invoke-CosmicCommand $check @('--recovery',$bin,"$folder/Recovery")
            Invoke-CosmicCommand $check @('--png')
            Invoke-CosmicCommand $check @('--clock',$repo,$bin)
            $ui="$bin/Cosmic.OrbitChecks/$managedConfig/Cosmic.OrbitChecks.dll"
            Invoke-CosmicCommand dotnet @($ui,'--library',"$folder/Library")
            Invoke-CosmicCommand dotnet @($ui,'--scene-job-pause',"$folder/PausedJobs")
            foreach ($layout in 'flat','terraces') {
                Invoke-CosmicCommand dotnet @($ui,'--public-game',"$folder/Orchard-$layout",$layout)
            }
            Invoke-CosmicCommand dotnet @($ui,'--asset-previews',"$folder/AssetPreviews")
            Invoke-CosmicCommand dotnet @($ui,'--graphics-assembly',"$folder/GraphicsAssembly",'off')
            Invoke-CosmicCommand dotnet @($ui,'--typed-tuning',"$folder/TypedTuning")
            Invoke-CosmicCommand dotnet @($ui,'--animated-drop',"$folder/AnimatedDrop")
            Invoke-CosmicCommand dotnet @($ui,'--controller-models',"$folder/ControllerModels")
            Invoke-CosmicCommand dotnet @($ui,'--image-light-drop',"$folder/ImageLightDrop")
            Invoke-CosmicCommand dotnet @($ui,'--controller-drop',"$folder/ControllerDrop")
            Invoke-CosmicCommand dotnet @($ui,'--pose-extension',"$folder/PoseExtension")
            Invoke-CosmicCommand dotnet @($ui,'--morph-pose',"$folder/MorphPose")
            Invoke-CosmicCommand dotnet @($ui,'--morph-drop',"$folder/MorphDrop")
            Invoke-CosmicCommand dotnet @($ui,'--pose-lifetime',"$folder/PoseLifetime")
            Invoke-CosmicCommand dotnet @($ui,'--timeline-sources',"$folder/TimelineSources")
            Invoke-CosmicCommand dotnet @($ui,'--timeline-editor-sources',"$folder/TimelineEditorSources")
            Invoke-CosmicCommand dotnet @($ui,'--timeline-save-checks',"$folder/TimelineSaves")
            Invoke-CosmicCommand dotnet @($ui,'--view-timing',"$folder/ViewTiming")
            Invoke-CosmicCommand pwsh @('-NoProfile','-File',"$repo/Tools/TestObj.ps1",
                '-Importer',"$bin/Cosmic.OrbitChecks/$managedConfig/CosmicImport.exe",
                '-Tools',"$bin/Cosmic.Tools/$managedConfig/Cosmic.Tools.exe",'-Output',"$folder/ObjImport",'-Render')
            Invoke-CosmicCommand pwsh @('-NoProfile','-File',"$repo/Tests/Content/TestDropInputs.ps1",
                '-Importer',"$bin/Cosmic.OrbitChecks/$managedConfig/CosmicImport.exe",'-Output',"$folder/ObjImport")
            Invoke-CosmicCommand dotnet @($ui,'--model-drop',$repo,"$folder/ModelDrop",
                "$folder/ObjImport/Part Ω.obj","$folder/ObjImport/Panel.fbx")
            Invoke-CosmicCommand dotnet @($ui,'--model-reimport',$repo,"$folder/ModelReimport",
                "$folder/ObjImport/Part Ω.obj","$folder/ObjImport/Panel.fbx")
            Invoke-CosmicCommand pwsh @('-NoProfile','-File',"$repo/Tools/TestAssetCopy.ps1",
                '-Checks',$ui,'-Tools',"$bin/Cosmic.Tools/$managedConfig/Cosmic.Tools.exe",'-Output',"$folder/AssetCopy")
            Invoke-CosmicCommand pwsh @('-NoProfile','-File',"$repo/Tests/Content/TestEmbeddedUris.ps1",
                '-Tools',"$bin/Cosmic.Tools/$managedConfig/Cosmic.Tools.exe",'-Output',"$folder/Embedded")
            Invoke-CosmicCommand dotnet @($ui,'--source-graph-cpu',"$folder/SourceGraph")
            Invoke-CosmicCommand dotnet @($ui,'--texture-codecs',"$folder/TextureCodecs")
            Invoke-CosmicCommand dotnet @($ui,'--variant-drop',"$folder/VariantDrop")
            Invoke-CosmicCommand dotnet @($ui,'--large-library-drop',"$folder/LargeLibraryDrop")
            Invoke-CosmicCommand dotnet @($ui,'--physical-graph',"$folder/PhysicalGraph")
            Invoke-CosmicCommand dotnet @($ui,'--native-detail-raster',"$folder/NativeDetail")
            Invoke-CosmicCommand dotnet @($ui,'--pooled-timeline',"$folder/PooledTimeline")
            Invoke-CosmicCommand dotnet @($ui,'--physics-assembly',"$folder/PhysicsAssembly")
            Invoke-CosmicCommand dotnet @($ui,'--particles',"$folder/Particles")
            $assets="$repo/Samples/Games/Meridian/Assets"
            $null=[IO.Directory]::CreateDirectory("$folder/Scenes")
            Invoke-CosmicCommand dotnet @($ui,'--pair','--scene',"$assets/Game.scene.json",'--library',"$assets/Game.library.json",
                '--scripts',"$bin/Meridian/$managedConfig/Meridian.dll",'--reload-scripts','--cache',"$folder/StudioCache",
                '--save-directory',"$folder/Scenes",'--check',"$folder/Timing",'--raster','--validation')
            Invoke-CosmicCommand dotnet @($ui,'--edit',$repo,"$folder/OrbitEdit")
            Invoke-CosmicCommand pwsh @('-NoProfile','-File',"$repo/Tools/TestGamePortability.ps1",
                '-StudioChecks',$check,'-Output',"$folder/GamePortability",'-Render')
        } else {
            $checks="$bin/Cosmic.Checks/$managedConfig/Cosmic.Checks.dll"
            $entry=if ($target -eq 'MCPTests') { 'Cosmic.MCP' } else { 'Cosmic.Tools' }
            $parameters=@($checks)
            if ($target -eq 'MCPTests') { $parameters+='--mcp-host' }
            Invoke-CosmicCommand dotnet ($parameters+@("$repo/Samples/Games/Orbit/Orbit.scene.json",$folder,"$bin/$entry/$managedConfig/$entry.dll"))
            if ($target -eq 'ManagedTests') {
                Invoke-CosmicCommand dotnet @($checks,'--diagnostic-checks',$folder,"$bin/$entry/$managedConfig/$entry.dll")
                Invoke-CosmicCommand dotnet @($checks,'--fixed-batches',$folder)
                Invoke-CosmicCommand dotnet @($checks,'--component-upgrades',$folder)
            }
        }
        return
    }
    $area=switch ($target) {
        'CoreTests' {'Core'}
        'HeadlessTests' {'Headless'}
        'PhysicsTests' {'Physics'}
        default {'Desktop'}
    }
    $options=@('--test-dir',$paths[$area],'-C',$nativeConfig,'--parallel','1','--no-tests=error','--output-on-failure')
    switch ($target) {
        'RendererTests' { $options+=@('-R','^(renderer\.(graph|scene|standard)|performance\.recorder|content\.(fbx-lights|fbx-materials|character-view))$') }
        'RecorderTests' { $options+=@('-R','^player\.film$') }
        'Lightwell' { $options+=@('-R','^simulation\.lightwell$') }
    }
    Invoke-CosmicCommand ctest $options
    if ($target -eq 'HeadlessTests') {
        $tools=Join-Path $paths.Headless $nativeConfig
        Invoke-CosmicCommand pwsh @('-NoProfile','-File',"$repo/Tests/Content/TestInterchangeGeometry.ps1",
            '-Importer',"$tools/CosmicImport.exe",'-Reference',"$tools/CosmicFbxMorphReference.exe",
            '-Output',"$folder/InterchangeGeometry")
        Invoke-CosmicCommand pwsh @('-NoProfile','-File',"$repo/Tests/Content/TestInterchangeLights.ps1",
            '-Importer',"$tools/CosmicImport.exe",'-Output',"$folder/InterchangeLights")
        Invoke-CosmicCommand pwsh @('-NoProfile','-File',"$repo/Tools/TestObj.ps1",
            '-Importer',"$tools/CosmicImport.exe",'-Output',"$folder/ObjImport")
    }
}

function Invoke-CosmicVerificationRun {
    $run=if ($Resume) { $Resume } else { $id }
    $folder=Join-Path $paths.Tests "Windows-$run"
    $script:artifact=$folder
    $options=@('-NoProfile','-File',"$repo/Tools/VerifyWindows.ps1",'-Studio','-Switchyard','-Build',$paths.Desktop,
               '-PackageSource',(Get-CosmicPackages),'-OutputDirectory',$folder)
    if ($Offline) { $options+='-Offline' }
    if ($Resume) { $options+='-Resume' }
    elseif ($Offline -and (Test-Path -LiteralPath "$repo/.git") -and (Get-Command git -ErrorAction SilentlyContinue)) {
        $changed=@(git -C $repo status --porcelain --untracked-files=normal)
        if (!$LASTEXITCODE -and !$changed.Count) { $options+='-Checkpoints' }
    }
    if ($ReferenceDirectory) { $options+=@('-ReferenceDirectory',[IO.Path]::GetFullPath($ReferenceDirectory)) }
    Invoke-CosmicCommand pwsh $options
    return $folder
}

function New-CosmicPackage([switch]$Core,[string]$Name="$Target-$id") {
    $folder=Join-Path $paths.Staging $Name
    if ($Core -or (!$IncludeExamples -and $Target -ne 'SDK')) {
        Invoke-CosmicCommand pwsh @('-NoProfile','-File',"$repo/Tools/PackageManaged.ps1",
            '-OutputDirectory',"$folder/Starter",'-Physics','-PackageOnly','-Core')
        $starter="$folder/Starter/Cosmic-Managed-Windows-x64.zip"
        if (!$Core -and $Target -eq 'Player') { return $starter }
        Invoke-CosmicCommand pwsh @('-NoProfile','-File',"$repo/Tools/PackageStudio.ps1",'-StarterZip',$starter,
            '-OutputDirectory',"$folder/Studio",'-PackageOnly','-Core')
        return "$folder/Studio/Cosmic-Studio-Windows-x64.zip"
    }
    $sdk=Join-Path $folder 'SDK'
    Invoke-CosmicCommand cmake @('--install',$paths.Desktop,'--config','Release','--component','CosmicSDK','--prefix',$sdk)
    if ($Target -eq 'SDK') {
        $archive=Join-Path $folder 'Cosmic-Windows-x64-Release.zip'
        [IO.Compression.ZipFile]::CreateFromDirectory($sdk,$archive)
        return $archive
    }
    $bin=Join-Path $paths.Managed 'bin'
    $lap=Join-Path $folder 'Lap'
    $null=[IO.Directory]::CreateDirectory($lap)
    Invoke-CosmicCommand dotnet @("$bin/Cosmic.Checks/release/Cosmic.Checks.dll",'--relay',
        "$repo/Samples/Games/Relay/Assets/Game.scene.json","$repo/Samples/Games/Orbit/Orbit.assets.json","$bin/Relay/release/Relay.dll",$lap)
    Copy-CosmicBinary "$lap/Lap.creplay" "$bin/Relay/release/Lap.creplay"
    Invoke-CosmicCommand pwsh @('-NoProfile','-File',"$repo/Tools/PackageManaged.ps1",'-NativeKit',$sdk,
        '-OutputDirectory',"$folder/Starter",'-Physics','-PackageOnly')
    $starter="$folder/Starter/Cosmic-Managed-Windows-x64.zip"
    if ($Target -eq 'Player') { return $starter }
    Invoke-CosmicCommand pwsh @('-NoProfile','-File',"$repo/Tools/PackageStudio.ps1",'-StarterZip',$starter,
        '-OutputDirectory',"$folder/Studio",'-PackageOnly')
    return "$folder/Studio/Cosmic-Studio-Windows-x64.zip"
}

function Get-CosmicLaunch($Graph) {
    $bin=Join-Path $paths.Managed 'bin'
    $program="$bin/Cosmic.Player/$managedConfig/Cosmic.Player.exe"
    $cache=Join-Path $paths.Cache "Launch/$($Graph.Name)"
    $parameters=@()
    if ($Command -eq 'Studio' -or $Graph.Name -eq 'StudioKit') {
        $program="$bin/Cosmic.Studio/$managedConfig/Cosmic.Studio.exe"
        if ($TrustedProject) {
            $parameters=@('--project',(Get-Item -LiteralPath $TrustedProject).FullName,'--trust-project','--cache',$cache)
        } else {
            $parameters=@('--start')
        }
    } elseif ($Graph.Name -in 'ProjectPlayer','BuiltGame') {
        if ($Graph.Name -eq 'ProjectPlayer') {
            $directory=Join-Path $paths.Temporary "Run-$id"
            Invoke-CosmicCommand "$bin/Cosmic.Tools/$managedConfig/Cosmic.Tools.exe" @('--export-project',
                (Get-Item -LiteralPath $TrustedProject).FullName,'--destination',$directory)
        } else {
            $directory=(Get-Item -LiteralPath $Game).FullName
        }
        $program=Join-Path $directory 'Play.exe'
        if (![IO.File]::Exists((Join-Path $directory 'Game.cosmicbuild'))) {throw 'Choose an exported game folder.'}
        $parameters=@()
        if ($directory.Length -ge 248) {
            # Win32 applies a separate executable and working directory limit
            # even when the file APIs accept extended names.
            $program=(Get-Command dotnet -CommandType Application | Select-Object -First 1).Source
            $parameters+=Join-Path $directory 'Cosmic.Player.dll'
        }
        Invoke-CosmicCommand $program ($parameters+@('--verify-build'))
        $parameters+=@('--pipeline-cache',$cache)
    } elseif ($Graph.Name -eq 'LoosePlayer') {
        $parameters=@('--pipeline-cache',$cache,'--scene',(Get-Item -LiteralPath $Scene).FullName)
        if ($Catalog) { $parameters+=@('--catalog',(Get-Item -LiteralPath $Catalog).FullName) }
        else { $parameters+=@('--library',(Get-Item -LiteralPath $Library).FullName) }
        if ($Scripts) { $parameters+=@('--scripts',(Get-Item -LiteralPath $Scripts).FullName) }
    } else {
        $parameters=@('--pipeline-cache',$cache)
        switch ($Sample) {
            Lightwell { $program="$($paths.Desktop)/GalleryDemo/$nativeConfig/CosmicLightwell.exe" }
            Sponza { $program="$($paths.Desktop)/$nativeConfig/CosmicSandbox.exe" }
            { $_ -in 'Orbit','Relay','Meridian','Switchyard','Moonwake','Highline','MarbleRack' } {
                $parameters+=@(Get-CosmicGameArguments $Sample $bin)
            }
            Starline {
                $program=Get-CosmicStarlinePlayer
                $parameters=@('--no-checkpoints')
            }
        }
    }
    $start=[Diagnostics.ProcessStartInfo]::new((Get-Item -LiteralPath $program).FullName)
    $start.UseShellExecute=$false
    $start.WorkingDirectory=Split-Path -Parent $start.FileName
    if ($Graph.Name -in 'ProjectPlayer','BuiltGame' -and $directory.Length -ge 248) {
        $start.WorkingDirectory=''
    }
    foreach ($arg in $parameters) { $start.ArgumentList.Add($arg) }
    return $start
}
