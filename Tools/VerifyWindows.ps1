# Run the local Windows build, package tests and full native suite in series.
# Start from a configured Release-capable x64 build with samples and tests.
[CmdletBinding()]
param(
    [string] $Build = (& "$PSScriptRoot\Build\Path.ps1" Desktop),
    [string] $OutputDirectory = (& "$PSScriptRoot\Build\Path.ps1" Tests ("Windows-" + (Get-Date -Format 'yyyyMMdd-HHmmss'))),
    [string] $ReferenceDirectory,
    [switch] $Managed,
    [string] $PackageSource = 'https://api.nuget.org/v3/index.json',
    [ValidateRange(1,1000)] [int] $Cycles = 4,
    [switch] $Switchyard,
    [switch] $Physics,
    [switch] $Studio,
    [string] $JoltSource,
    [string] $FlecsSource,
    [switch] $Offline,
    [switch] $Checkpoints,
    [switch] $Resume
)
Set-StrictMode -Version Latest
$ErrorActionPreference = 'Stop'
if ($Studio) { $Physics = $true }
if ($Switchyard -or $Physics) { $Managed = $true }
if ($JoltSource) {
    if (!$Physics) { throw 'Use -JoltSource with -Physics.' }
    $JoltSource = (Get-Item -LiteralPath $JoltSource).FullName
    if (!(Test-Path -LiteralPath "$JoltSource\Jolt\Jolt.h" -PathType Leaf)) { throw 'Missing Jolt headers.' }
}
if ($FlecsSource) {
    if (!$Switchyard) { throw 'Use -FlecsSource with -Switchyard.' }
    $FlecsSource = (Get-Item -LiteralPath $FlecsSource).FullName
    if (!(Test-Path -LiteralPath "$FlecsSource\include\flecs.h" -PathType Leaf)) { throw 'Missing Flecs headers.' }
}
$root = (Get-Item -LiteralPath "$PSScriptRoot\..").FullName
$graphics = (Get-Item -LiteralPath $Build).FullName
if (!(Test-Path -LiteralPath "$graphics\CMakeCache.txt" -PathType Leaf)) { throw 'Configure the engine build first.' }
if ($ReferenceDirectory) {
    . "$PSScriptRoot/Build/Reference.ps1"
    $comparison=Get-CosmicReference $ReferenceDirectory
    $reference=$comparison.Directory
    Assert-CosmicReferenceBuild $comparison $graphics
}
if ($Offline -and $Managed -and !(Test-Path -LiteralPath $PackageSource -PathType Container -ErrorAction SilentlyContinue)) {
    throw 'Offline verification requires a local NuGet package directory.'
}
if ($Managed -and (Test-Path -LiteralPath $PackageSource -PathType Container -ErrorAction SilentlyContinue)) {
    $PackageSource = (Get-Item -LiteralPath $PackageSource).FullName
}
if ($Resume) { $Checkpoints=$true }
if ($Checkpoints -and (!$Offline -or $JoltSource -or $FlecsSource)) {
    throw 'Checkpointed verification requires offline input archives and the standard build layout.'
}
if ($Resume) {
    $out=(Get-Item -LiteralPath $OutputDirectory).FullName
    $logs=(Get-Item -LiteralPath "$out\Logs").FullName
} else {
    if (Test-Path -LiteralPath $OutputDirectory) { throw 'Choose a new directory for the verification records.' }
    $out = (New-Item -ItemType Directory -Path $OutputDirectory).FullName
    $logs = (New-Item -ItemType Directory -Path "$out\Logs").FullName
}
$report = Join-Path $out 'Verification.md'
$steps = [System.Collections.Generic.List[object]]::new()
$results = [System.Collections.Generic.List[string]]::new()
$started = [DateTimeOffset]::Now.ToString('yyyy-MM-dd HH:mm zzz')
$encoding = [Text.UTF8Encoding]::new($false)
$history=[Collections.Generic.List[object]]::new()
$progress=$null
if ($Checkpoints) {
    . "$PSScriptRoot/Build/Checkpoints.ps1"
    $out=Assert-VerificationRoot $out
    $checkpoint=Join-Path $out 'Checkpoint.json'
    $inputId=Get-VerificationInputs
    if ($Resume) {
        $progress=Read-VerificationProgress
        $started=$progress.started
    }
}

function Write-CosmicReport([string] $Status) {
    $lines = @(
        '# Cosmic Windows verification', '',
        "**$Status** · Windows x64 Release · Started $started", '',
        'This report covers one local machine. The package checks use extracted copies. Timings include setup and test execution.', '',
        '| Check | Result | Seconds | Log |', '| --- | --- | ---: | --- |'
    )
    foreach ($step in $steps) {
        $lines += "| $($step.Title) | $($step.State) | $($step.Seconds) | [Open](Logs/$($step.Log)) |"
    }
    $lines += ''
    $lines += $results.ToArray()
    [IO.File]::WriteAllLines($report,[string[]]$lines,$encoding)
}

function Invoke-CosmicVerification([string] $Title, [string] $Name, [scriptblock] $Action) {
    if ($progress -and $history.Count -lt $progress.passed.Count) {
        $saved=$progress.passed[$history.Count]
        if ($saved.name -cne $Name -or $saved.record.Title -cne $Title -or $saved.record.Log -cne "$Name.log") {
            throw 'Verification stage sequence changed. Start a fresh run.'
        }
        Write-Host "Verified previous evidence for $Title"
        $steps.Add([pscustomobject]$saved.record)
        foreach ($note in $saved.notes) { $results.Add($note) }
        $history.Add($saved)
        switch ($Name) {
            Native {
                Register-CosmicArchive 'Native\Cosmic-Windows-x64-Release.zip'
                Register-CosmicArchive 'Native\Lightwell-Windows-x64.zip'
            }
            Starter { Register-CosmicArchive 'Starter\Cosmic-Managed-Windows-x64.zip' }
            StudioKit { Register-CosmicArchive 'StudioKit\Cosmic-Studio-Windows-x64.zip' }
            Switchyard { Register-CosmicArchive 'Switchyard\Switchyard-Windows-x64.zip' }
        }
        return
    }
    if ($progress -and $history.Count -eq $progress.passed.Count) {
        if ($progress.current -cne $Name) { throw 'Wrong verification checkpoint stage.' }
        Save-VerificationAttempt $Name
    }
    if ($Checkpoints) { Save-VerificationProgress $Name }
    $firstNote=$results.Count
    $record = [pscustomobject]@{ Title=$Title; State='Running'; Seconds=''; Log="$Name.log" }
    $steps.Add($record)
    Write-CosmicReport 'In progress'
    Write-Host "Checking $Title"
    $clock = [Diagnostics.Stopwatch]::StartNew()
    $log = Join-Path $logs $record.Log
    try {
        & $Action *> $log
        $record.State = 'Passed'
    } catch {
        $record.State = 'Failed'
        $_ | Out-String | Add-Content -LiteralPath $log
        throw "Failed $Title. See $log. $($_.Exception.Message)"
    } finally {
        $record.Seconds = $clock.Elapsed.TotalSeconds.ToString('F1',[cultureinfo]::InvariantCulture)
        if ($record.State -eq 'Failed') { Write-CosmicReport 'Verification failed' }
        else { Write-CosmicReport 'In progress' }
    }
    if ($Checkpoints) {
        $history.Add([ordered]@{
            name=$Name; digest=Get-VerificationStageDigest $Name; record=$record
            notes=$results.GetRange($firstNote,$results.Count-$firstNote).ToArray()
        })
    }
}

# Record actual binaries after compilation. A rebuild or local edit while
# the suite is in progress must not silently mix verification evidence.
function Get-CosmicBinaries {
    $files = @(
        "$graphics\Release\CosmicImport.exe",
        "$graphics\Release\CosmicContentRendererTests.exe",
        "$graphics\GalleryDemo\Release\CosmicLightwell.exe"
    )
    if ($ReferenceDirectory) { $files += "$graphics\Release\CosmicSandbox.exe" }
    if ($Managed) {
        $bin = (& "$PSScriptRoot\Build\Path.ps1" Managed 'bin')
        foreach ($target in 'Cosmic.Player','Cosmic.Tools','Cosmic.MCP','Cosmic.Checks') {
            foreach ($file in 'Cosmic.dll','CosmicNative.dll',"$target.dll") {
                $files += "$bin\$target\release\$file"
            }
            if ($Physics) { $files += "$bin\$target\release\CosmicPhysics.dll" }
        }
        foreach ($target in 'Cosmic.Tools','Cosmic.MCP') {
            foreach ($file in 'Cosmic.Authoring.dll','Cosmic.Transport.dll') { $files += "$bin\$target\release\$file" }
        }
        foreach ($file in 'Cosmic.Player.exe','Cosmic.Player.deps.json','Cosmic.Player.runtimeconfig.json','Assets\Display.clut') {
            $files += "$bin\Cosmic.Player\release\$file"
        }
        $files += "$bin\Cosmic.Player\release\Orbit.dll",
                  "$bin\Cosmic.Tools\release\CosmicImport.exe","$bin\Meridian\release\Meridian.dll"
        $files += "$bin\Cosmic.Checks\release\Cosmic.StateChecks.dll","$bin\Cosmic.Checks\release\Orbit.dll"
        if ($Physics) { $files += "$bin\Relay\release\Relay.dll" }
        if ($Studio) {
            foreach ($target in 'Cosmic.Studio','Cosmic.StudioChecks') {
                foreach ($file in 'Cosmic.dll','CosmicNative.dll','CosmicPhysics.dll','Cosmic.Authoring.dll','Cosmic.Transport.dll',"$target.dll","$target.exe") {
                    $files += "$bin\$target\release\$file"
                }
            }
            $files += "$bin\Cosmic.StudioChecks\release\Cosmic.Studio.dll","$bin\Orbit\release\Orbit.dll"
            foreach ($target in 'Cosmic.Orbit','Cosmic.OrbitChecks') {
                foreach ($file in 'Cosmic.dll','CosmicNative.dll','CosmicPhysics.dll','Cosmic.Authoring.dll','Cosmic.Transport.dll',
                    'CosmicGuard.dll','Cosmic.Studio.dll','Cosmic.UI.dll','Cosmic.Editor.UI.dll','Cosmic.Editor.Avalonia.dll','Avalonia.Win32.dll') {
                    $files += "$bin\$target\release\$file"
                }
            }
            $files += "$bin\Cosmic.Orbit\release\Cosmic.Studio.exe","$bin\Cosmic.OrbitChecks\release\Cosmic.OrbitChecks.dll"
        }
        if ($Switchyard) {
            $files += "$bin\Switchyard.Game\release\Switchyard.Game.dll","$bin\Switchyard.Game\release\Switchyard.dll"
        }
    }
    # Retain hashes for the complete native test group, including the
    # program that exercises GPU allocation failures. A linker map lets
    # an access-violation trace be resolved against the same executable.
    $nativeTests = @(Get-ChildItem -LiteralPath "$graphics\Release" -Filter 'Cosmic*Tests.exe' -File | Sort-Object Name)
    if ($nativeTests.Name -notcontains 'CosmicStandardTests.exe') { throw 'Missing standard renderer tests' }
    foreach ($test in $nativeTests) {
        if ($test.FullName -notin $files) { $files += $test.FullName }
    }
    $map = Join-Path $graphics 'Release\CosmicStandardTests.map'
    if (Test-Path -LiteralPath $map -PathType Leaf) { $files += $map }
    Get-FileHash -LiteralPath $files -Algorithm SHA256 | Select-Object Path,Hash
}

Invoke-CosmicVerification 'Native build' 'Build' {
    cmake --build $graphics --config Release --parallel 1
    if ($LASTEXITCODE) { throw 'Release build failed' }
}
if ($Physics) {
    Invoke-CosmicVerification 'Native physics and C17 consumer' 'Physics' {
        & "$PSScriptRoot\BuildPhysics.ps1" -Offline:$Offline -JoltSource $JoltSource -OutputDirectory "$out\Physics"
    }
    $results.Add('The [physics module](Physics/Native.xml) passed its native and allocation checks.')
    $results.Add('')
}
if ($Managed) {
    Invoke-CosmicVerification 'Managed player and MCP' 'Managed' {
        & "$PSScriptRoot\BuildManaged.ps1" -Offline:$Offline -Player -GraphicsBuild $graphics -PackageSource $PackageSource -Physics:$Physics -RelayOutput "$out\Relay"
        $playerHash = (Get-FileHash -LiteralPath "$graphics\Release\CosmicOrbitHost.dll").Hash
        if ((Get-FileHash -LiteralPath (& "$PSScriptRoot\Build\Path.ps1" Managed "bin\Cosmic.Player\release\CosmicNative.dll")).Hash -ne $playerHash) {
            throw 'Mismatched native player module'
        }
        if ($Physics) {
            $expected = (Get-FileHash -LiteralPath (& "$PSScriptRoot\Build\Path.ps1" Physics "Release\CosmicPhysics.dll")).Hash
            foreach ($target in 'Cosmic.Player','Cosmic.Tools','Cosmic.MCP','Cosmic.Checks') {
                if ((Get-FileHash -LiteralPath (& "$PSScriptRoot\Build\Path.ps1" Managed "bin\$target\release\CosmicPhysics.dll")).Hash -ne $expected) {
                    throw "Mismatched physics module in $target"
                }
            }
        }
    }
    if ($Physics) {
        Invoke-CosmicVerification 'Native and managed physics tick agreement' 'PhysicsRows' {
            & "$PSScriptRoot\TestPhysicsRows.ps1" -OutputDirectory "$out\Physics\Rows"
        }
        $results.Add('C# components and the native physics driver agreed on every tick in [eight workloads](Physics/Rows/Results.csv). Six native and C# [shape query traces](Physics/Rows/ShapeQueries.csv) returned identical closest hits.')
        $results.Add('')
    }
}
if ($Switchyard) {
    Invoke-CosmicVerification 'Switchyard gameplay and assets' 'Gameplay' {
        & "$PSScriptRoot\BuildSwitchyard.ps1" -Offline:$Offline -OutputDirectory "$out\Gameplay" -Player -VerifyAssets -FlecsSource $FlecsSource
    }
    $results.Add('The [game module](Gameplay/Native.xml) passed its native tests. See the [delivery ledger](Gameplay/Checks/Result.json).')
    $results.Add('')
}
if ($Studio) {
    Invoke-CosmicVerification 'Studio controls, viewport and shared MCP sessions' 'Studio' {
        & "$PSScriptRoot\BuildStudio.ps1" -GraphicsBuild $graphics -PackageSource $PackageSource -OutputDirectory "$out\Studio" -Switchyard:$Switchyard
        $bin = (& "$PSScriptRoot\Build\Path.ps1" Managed 'bin')
        foreach ($target in 'Cosmic.Studio','Cosmic.StudioChecks') {
            foreach ($file in 'Cosmic.dll','CosmicPhysics.dll','Cosmic.Authoring.dll','Cosmic.Transport.dll') {
                $expected = (Get-FileHash -LiteralPath "$bin\Cosmic.Tools\release\$file").Hash
                if ((Get-FileHash -LiteralPath "$bin\$target\release\$file").Hash -ne $expected) {
                    throw "Mismatched $file in $target"
                }
            }
            $expected = (Get-FileHash -LiteralPath "$graphics\Release\CosmicStudioHost.dll").Hash
            if ((Get-FileHash -LiteralPath "$bin\$target\release\CosmicNative.dll").Hash -ne $expected) {
                throw "Mismatched editor host in $target"
            }
        }
    }
    $results.Add('The [Studio window](Studio/Relay/Review/Studio.png), [transform handles](Studio/Shell/Dragging.png) and MCP connection passed the editor checks.')
    $results.Add('The [physics probe](Studio/Probe/Marble.png) measured the Relay marble in the [live viewport](Studio/Probe/Viewport.png), inspected a [trigger](Studio/Probe/Overlap.png) and rejected stale actions.')
    $results.Add('The [physics inspector](Studio/BodyPanel/Committed.png) edited a saved body and [fit a box](Studio/BodyPanel/Fit.png) to a scaled branch. A [Windows export](Studio/ProjectEditor/Published.png) retained the open scene. Tests also covered cancellation, the saved files and MCP export permissions.')
    $results.Add('A [new project](Studio/ProjectEditor/Initial.png) passed [C# editing](Studio/ProjectEditor/Code.png), [diagnostic navigation](Studio/ProjectEditor/Diagnostic.png), [play](Studio/ProjectEditor/Play.png) and [attachment](Studio/ProjectEditor/Attached.png).')
    $results.Add('')
}
Invoke-CosmicVerification 'Binary identities' 'Identity' {
    Get-CosmicBinaries | Export-Csv -LiteralPath "$out\Binaries.csv" -NoTypeInformation
}
$archives = [ordered]@{}
function Register-CosmicArchive([string] $Archive) {
    $archives.Add($Archive,(Get-FileHash -LiteralPath (Join-Path $out $Archive) -Algorithm SHA256).Hash)
}
Invoke-CosmicVerification 'Native SDK and Lightwell' 'Native' {
    & "$PSScriptRoot\PackageRenderer.ps1" -Build $graphics -OutputDirectory "$out\Native" -Cycles $Cycles
    Register-CosmicArchive 'Native\Cosmic-Windows-x64-Release.zip'
    Register-CosmicArchive 'Native\Lightwell-Windows-x64.zip'
}
if ($Managed) {
    Invoke-CosmicVerification 'Managed starter and external game' 'Starter' {
        & "$PSScriptRoot\PackageManaged.ps1" -NativeKit "$out\Native\Extracted kit" -OutputDirectory "$out\Starter" -Physics:$Physics
        Register-CosmicArchive 'Starter\Cosmic-Managed-Windows-x64.zip'
        $results.Add('The [two-room example](Starter/stage/GameLevels.md) compiled directly from the shipped guide. The component kept a held action across a level change, saved the clock and visit count on the night shift, and reproduced the final rotor pose after a restore.')
        if ($Physics) {
            foreach ($file in 'Live.png','Recorded.png','Finish.png','Midway.png','Replay.png',
                              'Lap.creplay','Recorded.creplay','Lap.json','Lap.input.json') {
                $local = (Get-FileHash -LiteralPath "$out\Relay\$file").Hash
                $copy = (Get-FileHash -LiteralPath "$out\Starter\Relay\$file").Hash
                if ($local -ne $copy) { throw "Packaged Relay differs from development in $file" }
                Write-Host "$local  $file"
            }
            $results.Add('The [rebuilt physics game](Starter/Relay/Midway.png) reproduced the [development lap](Relay/Lap.json), recordings and images.')
        $results.Add('The [Marble Rack recording](Starter/MarbleRack/Recorded.png) matched [playback](Starter/MarbleRack/Views.csv) after switching marbles. Both marbles [repeated their motion](Starter/MarbleRack/36000.json) across 200 turns.')
            $results.Add('')
        }
    }
}
if ($Studio) {
    Invoke-CosmicVerification 'Extracted Studio and generated MCP settings' 'StudioKit' {
        & "$PSScriptRoot\PackageStudio.ps1" -GraphicsBuild $graphics -StarterZip "$out\Starter\Cosmic-Managed-Windows-x64.zip" -OutputDirectory "$out\StudioKit"
        Register-CosmicArchive 'StudioKit\Cosmic-Studio-Windows-x64.zip'
        & "$PSScriptRoot\CompareStudio.ps1" -Development "$out\Studio" -Packaged "$out\StudioKit" -OutputDirectory "$out\StudioComparison"
        $compared = Get-Content -LiteralPath "$out\StudioComparison\Summary.json" -Raw | ConvertFrom-Json
        if ($compared.Images -ne 134 -or $compared.OtherFiles -ne 41 -or $compared.LiveSteps -ne 300) {
            throw 'The packaged Studio comparison did not cover all recorded cases.'
        }
        foreach ($file in 'Landing.png','Peak.png','Arc.png','Jump.png') {
            if (!(Test-Path -LiteralPath "$out\Studio\Trajectory\$file" -PathType Leaf)) {
                throw "No Highline trajectory image for $file"
            }
        }
        $results.Add('The [local checkpoint panel](Studio/ProjectEditor/Paused.png) saved a paused game and [offered recovery](Studio/ProjectEditor/Recovery.png) after a damaged write. Two MCP sessions with distinct permissions reproduced [saved](StudioKit/CheckpointAgent/First.png) and [continued](StudioKit/CheckpointAgent/Continuous.png) poses before and after restoring progress.')
        $results.Add('The [project prefab checks](Logs/Studio.log) exercised capture and guarded replacement. Two MCP sessions built the same [fan assembly](StudioKit/PrefabAgent/WriteOriginal.png), [placed two more copies](StudioKit/PrefabAgent/ReadPlaced.png) and reproduced [play at tick 87](StudioKit/PrefabAgent/ReadRunning.png).')
        $results.Add('The [project import form](Studio/ModelEditor/Import.png) created a new game from glTF. The [model library](Studio/ModelLibrary/Review.png) staged a second assembly and [placed two copies](Studio/ModelLibrary/Placed.png) in one edit. The packaged editor [reopened the model](StudioKit/ModelAgent/ReadPlaced.png) and [ran its C# script](StudioKit/ModelAgent/ReadRunning.png) without the import grant. A third session [exported the edited scene](StudioKit/ModelAgent/Build.json). The [standalone player](StudioKit/ModelAgent/Player.png) and the [replay](StudioKit/ModelAgent/Playback.png) reproduced the Studio pose at tick 92.')
        $results.Add('The [scene settings panel](Studio/BodyPanel/Simulation.png) saved solver settings and preserved concurrent edits. The [editor](Studio/ProjectEditor/Migrated.png) upgraded stored script keys, kept undo and redo usable and left the old file untouched until an explicit save.')
        $results.Add('The [Highline course](StudioKit/Highline/Jump.png) exercised slopes, steps, three jumps, a moving platform and three sensors. Its [path preview](Studio/Trajectory/Arc.png) and [landing](Studio/Trajectory/Landing.png) used a frozen physics tick. The C# and MCP runs matched the [exported game](StudioKit/Highline/Standalone.png), [simulation trace](StudioKit/Highline/Run.json) and [recording](StudioKit/Highline/Player.creplay). The [Studio installation descriptor](StudioKit/stage/CosmicStudio.json) lists all five templates and the files used to identify the installed kit.')
        $results.Add('The [Moonwake harbor](StudioKit/Moonwake/Pair.png) reused four lanterns for eighteen catches. [MCP](StudioKit/Moonwake/ReturnPool.json) and C# agreed on every sampled lifetime, score, pose and visibility flag. The [exported player](StudioKit/Moonwake/Standalone.png) reproduced the [input](StudioKit/Moonwake/Player.creplay), [result](StudioKit/Moonwake/Run.json) and [physics transitions](StudioKit/Moonwake/Player.csv).')
        $results.Add('The [Balance project](StudioKit/Balance/Tilt.png) reproduced the [input recording](StudioKit/Balance/Run.creplay), [result](StudioKit/Balance/Run.json) and five editor images. The [exported player](StudioKit/Balance/Standalone.png) replayed it at 1080p. A [glTF export](Starter/Exported.png) matched the edited project at tick 120.')
        $results.Add("The [extracted editor](StudioKit/Relay/Review/Studio.png) reproduced [$($compared.Images) fixed captures and $($compared.OtherFiles) data files](StudioComparison/Sequence.csv). A [migrated script](StudioKit/ProjectAgent/Migrated.png) reproduced the game after changing the speed field from a float to an integer. The [glTF project](StudioKit/Imported/Studio.png) started with compiled scripts.")
        $results.Add("The [level manager](Studio/LevelEditor/Select.png) and [shared game values](Studio/GameProgress/Restored.png) passed the editor checks. The [second level](StudioKit/Route/Resume/Restored.png) reopened in a separate session. The exported player preserved the shared credit counter across a restart and returned to Start. The player matched the Studio world after each live replay and [$($compared.LiveSteps) committed steps](StudioComparison/Live.csv) agreed between builds. Real-time loading can change the number of frames presented while waiting.")
        $results.Add('The [streaming panel](Studio/StreamPanel/Stream.png) measured the selected content. The [installed editor](StudioKit/StreamAgent/Return/Estimate.json) and development build agreed on the minimum CPU and upload limits. A checkpoint with a pending return opened directly on the [saved level](StudioKit/StreamAgent/Return/FirstFrame.png). Camera and pose hashes agreed at game tick 64. The [return image](StudioKit/StreamAgent/Return/Resume.png) and both save records matched continuous play at tick 240.')
        $results.Add('The [character importer](Studio/CharacterEditor/Character.png) opened a translated skeleton. The [live inspector](Studio/CharacterEditor/Blend.png) and [MCP agent](StudioKit/CharacterAgent/Cursors.json) read both clips during a paused blend. The [standalone player](StudioKit/CharacterAgent/Player.png) and [replay](StudioKit/CharacterAgent/Replay.png) agreed at tick 76. Both character files were checked against the selected project revision.')
        $results.Add('The [scenery importer](Studio/SceneryEditor/Performer.png) kept the actor and two rigid props in an editable hierarchy. The [agent](StudioKit/SceneryAgent/Cursors.json) played a [half blend](StudioKit/SceneryAgent/Blend.png) with one pose slot. The [game](StudioKit/SceneryAgent/Player.png) and [replay](StudioKit/SceneryAgent/Replay.png) matched at tick 80.')
        $results.Add('The [audio monitor](Studio/AudioEditor/Playing.png) and MCP checked two sounds. The exported player and replay produced identical [48 kHz stereo samples](StudioKit/AudioAgent/Player.wav). Saving at tick 68 and reopening during a gain ramp reproduced all 64,000 frames. [Audio checks](StudioKit/AudioAgent/After.log) include the independent headless comparison.')
        $results.Add('The [game controls](Studio/UiEditor/Active.png) changed with C# state in Studio. An agent read the [commands](StudioKit/UiAgent/Commands.json) and operated both buttons. A [hidden player](StudioKit/UiAgent/Window.png) accepted a pointer tap and [replay](StudioKit/UiAgent/Replay.png) reproduced the final UI and world hashes.')
    }
    Invoke-CosmicVerification 'Offline recording with the extracted Studio players' 'Film' {
        $kit = Join-Path "$out\StudioKit" ('Studio & games ' + [char]0x03a9)
        & "$PSScriptRoot\TestFilm.ps1" -Runtime $kit -OutputDirectory "$out\StudioKit"
        $results.Add('The [offline recorder](Logs/Film.log) matched the [music](StudioKit/Film/Music/Film.json) and [controls](StudioKit/Film/Panel/Film.json) examples at five supported rates. The checks include exact image and audio hashes, partial final frames and quota failures.')
    }
    $results.Add('')
}
if ($Switchyard) {
    Invoke-CosmicVerification 'Extracted Switchyard and rebuilt scripts' 'Switchyard' {
        & "$PSScriptRoot\PackageSwitchyard.ps1" -StarterZip "$out\Starter\Cosmic-Managed-Windows-x64.zip" -OutputDirectory "$out\Switchyard"
        Register-CosmicArchive 'Switchyard\Switchyard-Windows-x64.zip'
        foreach ($file in 'World.txt','Express.creplay','Player.creplay','Keys.creplay','Source.png','Packed.png',
                          'Keyboard.png','Board.png','Cached.png','Midway.png','Complete.png','Neutral.png','Restored.png','Replay.png') {
            $local = (Get-FileHash -LiteralPath "$out\Gameplay\Checks\$file").Hash
            $copy = (Get-FileHash -LiteralPath "$out\Switchyard\Checks\$file").Hash
            if ($local -ne $copy) { throw "Packaged dispatch differs from development in $file" }
            Write-Host "$local  $file"
        }
        # A revision begins with a random per-host identifier. It must
        # change across hosts. Compare the entire remaining ledger.
        $ids = @(foreach ($folder in 'Gameplay','Switchyard') {
            $reportData = Get-Content -LiteralPath "$out\$folder\Checks\Result.json" -Raw | ConvertFrom-Json
            if ($reportData.state.revision -cnotmatch '^([a-f0-9]{32})\.([a-f0-9]+\.[a-f0-9]+\.[a-f0-9]+)$') {
                throw "Invalid $folder session revision"
            }
            $reportData.state.revision = $Matches[2]
            [pscustomobject]@{ Session = $Matches[1]; Result = ($reportData | ConvertTo-Json -Depth 10 -Compress) }
        })
        if ($ids.Count -ne 2 -or $ids[0].Session -eq $ids[1].Session -or $ids[0].Result -cne $ids[1].Result) {
            throw 'Unexpected dispatch sessions or delivery ledgers.'
        }
        Write-Host 'Independent session IDs and identical delivery ledgers verified.'
    }
    $results.Add('The [packaged game](Switchyard/Checks/Complete.png) matched the development captures, recordings and delivery ledger.')
    $results.Add('')
}
if ($ReferenceDirectory) {
    Invoke-CosmicVerification 'Sample comparison' 'Comparison' {
        & "$PSScriptRoot\CompareCore.ps1" -Build $graphics -ReferenceDirectory $reference -OutputDirectory "$out\Comparison"
    }
    $results.Add('The [reference captures](Comparison/captures.csv) matched. See the [timing comparison](Comparison/summary.csv).')
    $results.Add('')
}
Invoke-CosmicVerification 'Full native test suite' 'Tests' {
    $xml = Join-Path $out 'Results.xml'
    ctest --test-dir $graphics -C Release --parallel 1 --no-tests=error --output-on-failure --output-junit $xml
    if ($LASTEXITCODE) { throw 'CTest failed' }
    $suite = ([xml](Get-Content -LiteralPath $xml -Raw -Encoding utf8)).testsuite
    $cases = @($suite.testcase)
    if ($cases.Count -ne [int]$suite.tests -or [int]$suite.failures -or [int]$suite.skipped -or [int]$suite.disabled) {
        throw 'Incomplete CTest run'
    }
    foreach ($name in 'core.clock','core.actions','audio.clip','audio.mixer','audio.transport','audio.output','ui.canvas','ui.text','ui.graphics','application.controls','scene.transforms','scene.fields','scene.timeline','scene.level','scene.population','scene.motion','scene.scripts','scene.visibility.raster','scene.visibility.software','scene.visibility.automatic','animation.rig','content.character','content.character-view','content.character-gpu','content.import','content.derived','content.codecs','content.reload','content.streaming','content.stream-gpu','simulation.lightwell','renderer.lightwell') {
        if ($cases.name -notcontains $name) { throw "Missing test $name" }
    }
    if ($ReferenceDirectory -and $cases.name -notcontains 'renderer.visibility.1') { throw 'Missing Sponza tests' }
    if ($cases.name -notcontains 'player.film') { throw 'Missing player recorder tests' }
    $gpu = @($suite.SelectNodes("testcase/properties/property[@name='cmake_labels']") |
        Where-Object { $_.value -match '\bgpu\b' }).Count
    if (!$gpu) { throw 'Missing GPU tests' }
    $results.Add("All [$($cases.Count) native tests](Results.xml) passed, including $gpu GPU cases.")
    $results.Add('')
}
Invoke-CosmicVerification 'Final binary and archive checksums' 'Hashes' {
    $original = @(Import-Csv -LiteralPath "$out\Binaries.csv")
    $current = @(Get-CosmicBinaries)
    if (Compare-Object $original $current -Property Path,Hash) { throw 'Binaries changed during verification' }
    $hashes = foreach ($archive in $archives.Keys) {
        $hash = (Get-FileHash -LiteralPath (Join-Path $out $archive) -Algorithm SHA256).Hash
        if ($hash -ne $archives[$archive]) { throw "Archive changed during verification. Check $archive" }
        $relative = $archive.Replace('\','/')
        "$hash  $relative"
        $results.Add("- [$([IO.Path]::GetFileName($archive))]($relative)")
    }
    $hashes | Set-Content -LiteralPath "$out\SHA256SUMS.txt" -Encoding ascii
    $results.Add('')
    $results.Add('[Archive checksums](SHA256SUMS.txt) · [Tested binaries](Binaries.csv)')
}
if ($Checkpoints) {
    if ($inputId -cne (Get-VerificationInputs)) { throw 'Verification inputs changed during this run.' }
    Save-VerificationProgress 'Complete'
}
Write-CosmicReport 'Local checks passed'
Write-Host "Verification complete. See $report"
