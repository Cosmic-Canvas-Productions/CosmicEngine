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

function Invoke-CosmicTests([string] $TargetName) {
    $target=$TargetName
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
            Invoke-CosmicCommand $program ($argsForPlayer+@('--frames','8'))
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
            $assets="$repo/Samples/Games/Meridian/Assets"
            $null=[IO.Directory]::CreateDirectory("$folder/Scenes")
            Invoke-CosmicCommand dotnet @($ui,'--pair','--scene',"$assets/Game.scene.json",'--library',"$assets/Game.library.json",
                '--scripts',"$bin/Meridian/$managedConfig/Meridian.dll",'--reload-scripts','--cache',"$folder/StudioCache",
                '--save-directory',"$folder/Scenes",'--check',"$folder/Timing",'--raster','--validation')
            Invoke-CosmicCommand dotnet @($ui,'--edit',$repo,"$folder/OrbitEdit")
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
        'RendererTests' { $options+=@('-R','^(renderer\.(graph|scene|standard)|performance\.recorder)$') }
        'RecorderTests' { $options+=@('-R','^player\.film$') }
        'Lightwell' { $options+=@('-R','^simulation\.lightwell$') }
    }
    Invoke-CosmicCommand ctest $options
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

function New-CosmicPackage {
    $folder=Join-Path $paths.Staging "$Target-$id"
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
    if ($Command -eq 'Studio') {
        $program="$bin/Cosmic.Studio/$managedConfig/Cosmic.Studio.exe"
        if ($TrustedProject) {
            $parameters=@('--project',(Get-Item -LiteralPath $TrustedProject).FullName,'--trust-project','--cache',$cache)
        } else {
            $parameters=@('--start')
        }
    } else {
        $parameters=@('--pipeline-cache',$cache)
        switch ($Sample) {
            Lightwell { $program="$($paths.Desktop)/GalleryDemo/$nativeConfig/CosmicLightwell.exe" }
            Sponza { $program="$($paths.Desktop)/$nativeConfig/CosmicSandbox.exe" }
            Orbit { }
            Relay {
                $parameters+=@('--scene',"$repo/Samples/Games/Relay/Assets/Game.scene.json",'--catalog',"$repo/Samples/Games/Orbit/Orbit.assets.json",
                    '--scripts',"$bin/Relay/$managedConfig/Relay.dll")
            }
            { $_ -in 'Meridian','Switchyard' } {
                $assembly=if ($Sample -eq 'Switchyard') {'Switchyard.Game'} else {'Meridian'}
                $parameters+=@('--scene',"$repo/Samples/Games/$Sample/Assets/Game.scene.json",'--library',"$repo/Samples/Games/$Sample/Assets/Game.library.json",
                    '--scripts',"$bin/$assembly/$managedConfig/$assembly.dll")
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
    foreach ($arg in $parameters) { $start.ArgumentList.Add($arg) }
    return $start
}
