function Invoke-CosmicCommand([string] $Program,[string[]] $Arguments) {
    $script:steps.Add([pscustomobject]@{program=$Program;arguments=$Arguments})
    $watch=[Diagnostics.Stopwatch]::StartNew()
    $caption="$Program $($Arguments -join ' ')"
    if (!$Json -and $Explain) { Write-Host $caption }
    Add-Content -LiteralPath $transcript -Value $caption
    & $Program @Arguments >> $transcript 2>&1
    if ($LASTEXITCODE) {
        $tail = Get-Content -LiteralPath $transcript -Tail 16 |
            ForEach-Object { if ($_.Length -gt 700) { $_.Substring(0,700)+'…' } else { $_ } }
        throw "$Program failed ($LASTEXITCODE) in $transcript`n$($tail -join [Environment]::NewLine)"
    }
    $script:steps[-1] | Add-Member NoteProperty seconds $watch.Elapsed.TotalSeconds
}

function Get-CosmicNativePlan($Graph,[string] $Area) {
    $build = & "$PSScriptRoot/Path.ps1" $Area
    $cache = Join-Path $build 'CMakeCache.txt'
    $old = @{}
    if (Test-Path -LiteralPath $cache -PathType Leaf) {
        foreach ($line in [IO.File]::ReadLines($cache)) {
            if ($line -match '^(\w+):\w+=(.*)$') { $old[$Matches[1]]=$Matches[2] }
        }
    }
    $source = switch ($Area) {
        Physics { Join-Path $repo 'Engine/Physics' }
        Switchyard { Join-Path $repo 'Samples/Switchyard' }
        default { $repo }
    }
    if ($old.Count -and ($old.CMAKE_HOME_DIRECTORY.Replace('/','\') -ne $source.Replace('/','\') -or
        $old.CMAKE_GENERATOR_PLATFORM -ne 'x64')) { throw "Incompatible CMake cache in $build" }
    $flags = [ordered]@{}
    if ($Area -ne 'Core') { $flags.COSMIC_OFFLINE = if ($Offline) {'ON'} else {'OFF'} }
    if ($Area -in 'Physics','Switchyard') { $flags.BUILD_TESTING='ON' }
    else {
        $flags.COSMIC_BUILD_TESTS='ON'
        $flags.COSMIC_CORE_ONLY=if ($Area -eq 'Core') {'ON'} else {'OFF'}
        $flags.COSMIC_SCENE_ONLY=if ($Area -eq 'Headless') {'ON'} else {'OFF'}
        $flags.COSMIC_BUILD_SAMPLES='OFF'
        if ($Area -eq 'Headless') { $flags.COSMIC_MANAGED='ON' }
        if ($Area -eq 'Desktop') {
            # Keep the existing graph on an incremental host request. Targets still
            # select only their prerequisites. Configure explicitly to narrow it.
            $keep = $Command -ne 'Configure'
            $art = $Sponza -or $Graph.Name -eq 'Sponza' -or
                ($keep -and $old['COSMIC_SPONZA'] -eq 'ON' -and [IO.File]::Exists("$($old['SPONZA_DIR'])/NewSponza_Main_Yup_003.fbx"))
            if ($Graph.Samples -or $art -or ($keep -and $old['COSMIC_BUILD_SAMPLES'] -eq 'ON' -and [IO.Directory]::Exists("$repo/Samples"))) {
                $flags.COSMIC_BUILD_SAMPLES='ON'
            }
            $flags.COSMIC_DESKTOP_HOSTS='ON'
            $flags.COSMIC_SDK_EXAMPLES=if ($Command -eq 'Package' -and $IncludeExamples) {'ON'} else {'OFF'}
            $flags.COSMIC_SPONZA=if ($art) {'ON'} else {'OFF'}
            if ($SponzaSource) { $flags.SPONZA_DIR=$SponzaSource.Replace('\','/') }
            if ($flags.COSMIC_BUILD_SAMPLES -eq 'ON') { $flags.COSMIC_COOK_BC7=$flags.COSMIC_SPONZA }
            if ($comparison -and !$comparison.Compressed) { $flags.COSMIC_COOK_BC7='OFF' }
        }
    }
    $reasons = @(foreach ($key in $flags.Keys) {
        if ($old[$key] -ne $flags[$key]) { "$key=$($flags[$key])" }
    })
    $options = @(foreach ($key in $flags.Keys) { "-D$key=$($flags[$key])" })
    [pscustomobject]@{area=$Area; source=$source; build=$build; flags=$options; changes=$reasons; targets=$Graph.Native[$Area]}
}

function Invoke-CosmicNative($Plan,[switch] $ConfigureOnly) {
    if ($ConfigureOnly -or $Plan.changes.Count -or !(Test-Path -LiteralPath "$($Plan.build)/CMakeCache.txt")) {
        Invoke-CosmicCommand cmake (@('-S',$Plan.source,'-B',$Plan.build,'-A','x64')+$Plan.flags)
    }
    if ($ConfigureOnly) { return }
    $options = @('--build',$Plan.build,'--config',$nativeConfig,'--parallel','1')
    if ($Plan.targets.Count) { $options += @('--target') + $Plan.targets }
    Invoke-CosmicCommand cmake $options
}

function Get-CosmicPackages([switch]$AuthoringOnly) {
    $source = Join-Path $paths.Cache 'Dependencies/NuGet'
    $inventory = Get-Content -LiteralPath "$repo/Dependencies/Inputs.json" -Raw | ConvertFrom-Json -AsHashtable
    $complete = $true
    foreach ($key in $inventory.Keys) {
        if (!$key.StartsWith('NuGet/')) { continue }
        if ($AuthoringOnly -and $inventory[$key].consumer -ne 'Authoring') { continue }
        $file = Join-Path $paths.Cache "Dependencies/$key"
        if (!(Test-Path -LiteralPath $file -PathType Leaf)) {
            if ($Offline) { throw "Missing pinned offline package $file" }
            $complete = $false
        } elseif ((Get-FileHash -LiteralPath $file).Hash -ne $inventory[$key].sha256) {
            throw "Damaged cached package $file"
        }
    }
    if ($complete) { return $source }
    'https://api.nuget.org/v3/index.json'
}

function Copy-CosmicBinary([string] $InputFile,[string] $Destination) {
    if ((Test-Path -LiteralPath $Destination -PathType Leaf) -and
        (Get-FileHash -LiteralPath $Destination).Hash -eq (Get-FileHash -LiteralPath $InputFile).Hash) { return }
    $temp = "$Destination.$([guid]::NewGuid().ToString('N')).part"
    [IO.File]::Copy($InputFile,$temp)
    [IO.File]::Move($temp,$Destination,$true)
}

function Invoke-CosmicManaged($Graph) {
    if (!$Graph.Managed.Count) { return }
    $packages = if ($Graph.Headless -or $Graph.Studio) { Get-CosmicPackages -AuthoringOnly:(!$Graph.Studio) } else { $repo }
    foreach ($key in $Graph.Managed.Keys) {
        $file = Join-Path $repo $Graph.Managed[$key]
        $options = @('build',$file,'--configuration',$Configuration,'--source',$packages,'-m:1',
            '--disable-build-servers','-p:UseSharedCompilation=false','-p:NuGetAudit=false','--verbosity','normal')
        if (Test-Path -LiteralPath (Join-Path (Split-Path -Parent $file) 'packages.lock.json')) {
            $options += '-p:RestoreLockedMode=true'
        }
        if ($key -eq 'Cosmic.Player' -and !$Graph.Demo) { $options += '-p:CosmicBundleOrbit=false' }
        Invoke-CosmicCommand dotnet $options
        $dest = "$($paths.Managed)/bin/$key/$managedConfig"
        $hostName = switch ($key) {
            'Cosmic.Player' { 'CosmicOrbitHost' }
            { $_ -in 'Cosmic.Studio','Cosmic.StudioChecks','Cosmic.OrbitChecks' } { 'CosmicStudioHost' }
            { $_ -in 'Cosmic.Tools','Cosmic.Checks','Cosmic.MCP' } { 'CosmicNative' }
        }
        if ($hostName) {
            $native = if ($hostName -eq 'CosmicNative') { $paths.Headless } else { $paths.Desktop }
            Copy-CosmicBinary "$native/$nativeConfig/$hostName.dll" "$dest/CosmicNative.dll"
            if ($Graph.Physics) {
                Copy-CosmicBinary "$($paths.Physics)/$nativeConfig/CosmicPhysics.dll" "$dest/CosmicPhysics.dll"
                Copy-CosmicBinary "$($paths.Physics)/Jolt.txt" "$dest/Jolt.txt"
            }
            if ($key -ne 'Cosmic.Player' -and $key -ne 'Cosmic.Checks') {
                Copy-CosmicBinary "$native/$nativeConfig/CosmicImport.exe" "$dest/CosmicImport.exe"
                if ((Get-FileHash -LiteralPath "$dest/CosmicImport.exe").Hash -ne
                    (Get-FileHash -LiteralPath "$native/$nativeConfig/CosmicImport.exe").Hash) {
                    throw "Mismatched importer staged for $key"
                }
            }
            Invoke-CosmicCommand pwsh @('-NoProfile','-File',"$repo/Tools/Build/ValidateHosts.ps1",
                '-HostName',$key,'-Directory',$dest,'-ExpectedNative',"$native/$nativeConfig/$hostName.dll",
                '-Report',"$($paths.Reports)/$id-$key.json")
        }
        if ($key -eq 'Switchyard.Game') {
            Copy-CosmicBinary "$($paths.Switchyard)/$nativeConfig/Switchyard.dll" "$dest/Switchyard.dll"
            Copy-CosmicBinary "$($paths.Switchyard)/Flecs.txt" "$dest/Flecs.txt"
        }
    }
    if ($Graph.Player) {
        Invoke-CosmicCommand cmake @('--install',$paths.Desktop,'--config',$nativeConfig,'--component','CosmicGameData','--prefix',$paths.Managed)
        if ($Graph.Physics) { Copy-CosmicBinary "$($paths.Physics)/Jolt.txt" "$($paths.Managed)/licenses/Jolt.txt" }
        $identities = @(foreach ($key in $Graph.Managed.Keys) {
            if ($key -in 'Cosmic.Player','Cosmic.Studio','Cosmic.Tools','Cosmic.MCP','Cosmic.Checks','Cosmic.StudioChecks','Cosmic.OrbitChecks') {
                (Get-FileHash -LiteralPath "$($paths.Managed)/bin/$key/$managedConfig/Cosmic.dll").Hash
            }
        })
        if (@($identities | Sort-Object -Unique).Count -ne 1) { throw 'Editor, tools and Player APIs differ.' }
    }
}
