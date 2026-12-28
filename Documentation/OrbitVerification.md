# Repeating the Windows Studio checks

[Editor guide](Studio.md) · [Verification record](Phase3Report.md) · [Build guide](Phase1CBuild.md)

Run from a trusted checkout in PowerShell 7.4 or newer. Use the Windows toolchain in [Building from Git](BuildingFromGit.md), .NET 10 SDK, the Vulkan SDK including validation and Slang, a compatible GPU, Git and a real interactive desktop. The extended coverage includes real windows, mixed scale factors, worker processes, private project files, two interrupted processes and temporary local Git repositories. Keep other GPU workloads stopped. Let the checks move and close their windows without interference.

## Viewport checks

Use the existing Release tree and a consistent cache policy. The following example assumes the offline cache is complete. The test desktop keeps the automated windows separate from the developer's desktop.

```powershell
$env:COSMIC_CHECK_DESKTOP='separate'
.\Cosmic.ps1 Test -Suite Viewport -Configuration Release -Offline
```

The suite checks a pending import, the Studio window before and after a repaint, camera framing and navigation, native rendering and recovery from GPU allocation limits. It uses Meridian for the interactive checks. It also checks selection-only updates in both views, rapid shading changes, prefetch under a tight transfer budget, mixed raw and native materials, surface-lighting bounces, stationary light histories, and glass and material attributes with raster, hardware and software ray backends. The [reflected sheet test](../Tests/Spotlights.cpp) checks the indirect result with 8 MiB and 1 MiB surface budgets. Its smaller cache must shade a leaf without a chart. Both the constrained and unconstrained cases use the same mirror, camera, textures and sky rotations. Record GPU timings and compare the actual captures separately as described in the [performance report](PerformanceOptimizationReport.md).

For a project-specific check, use a **disposable trusted project and profile**. Start in perspective with a visible model suitable for framing. The test changes the live scene and workspace, places an installed model and can create a camera. Supply the zero-based model index, the project root, the profile directory and a fresh output directory.

```powershell
$check='.\out\Managed\bin\Cosmic.OrbitChecks\release\Cosmic.OrbitChecks.exe'
& $check --viewport-model $index --project $project --trust-project --profile $profileRoot --validation --check $evidence
```

Use `--viewport-model-game` when the saved workspace opens with Game as its only visible viewport. That run verifies startup before switching tabs. To repeat conversion through **Reimport original** before placement, substitute `--viewport-reimport-game`. This writes new assets in the disposable project.

For the exported native-detail check, run `& $check --native-detail-raster $output` with a fresh disposable output directory and the matching Release Player installed by StudioKit. The fixture magnifies a 16 × 16 texel region of an 8192 × 8192 RGBA16 source. Each neighboring column changes color or opacity. The two mask values both round to the same byte. Inspect `Player.png` and `Bars.json` for the resolved color and masked rows. The interlaced variant uses `--native-detail-interlaced`.

Inspect `Frames.jsonl` for opening, queue, publication, worker and dispatch times. Worker time includes publication. A reused image has no new frame duration. Dispatcher sampling starts after startup. Enable the viewport statistics overlay in the disposable profile to include GPU pass timings. `Pan.json` measures intervals between presentations during a continuous middle-button drag. The numbered moves in `Frames.jsonl` are separate edits that wait for each image to settle.

`Pan.json` and the `pace` section of `Play.json` also report queue, publication, dispatch and bitmap lock, copy and unlock times. With statistics enabled they include renderer preparation, waits, display copy and individual GPU passes. Each field counts its own samples. GPU fields exclude unavailable and pending timestamps. Frame intervals start at the second presentation. Compare these distributions separately because CPU and GPU work can overlap.

On a new camera with matching statistics settings, compare `AddedCamera`, `DepthReturn` and `GameReturn`. The rapid switch borrows the Lit display for Game and withdraws its initial edit. A surviving transfer adds one settled batch of eight GPU submissions to the original Lit counter. A fresh renderer starts a separate counter. Check the allocation and transfer counts before comparing submissions. The Game return interval includes the depth pick. The worker and publication fields separate this interaction from rendering.

Automatic expiry can defer once for an idle display borrowed by a withdrawn edit before it produced its first image. An explicit release, an ordinary idle renderer or a Play frame receives no such extension. Check that hiding one reader leaves any other visible reader active, and that repeated timer ticks still release the unused display.

The check compares the live display against a repaint and saves the renderer images separately. It requires a framed model with visible depth and contrasting lit pixels, checks that the unchanged Scene image survives GPU release, switches tabs during an in-flight draw and verifies the new Game camera. It also picks geometry in Depth and frames the selected part in Lit. The output includes `Framed.scene.json` for repeating startup with the placed model and the same library. The check leaves the project's saved scene intact.

On a disposable project with a saved active camera and Game selected, run `--viewport-play-game` in place of `--viewport-model $index`. It checks live presentation in Play, compares window pixels on Pause and Step, then verifies that Stop restores the edit camera and object count. Pausing must replace the last live frame with exactly one frozen snapshot, including when both share a tick. The check rejects an in-flight live completion with that tick, requests the paused frame across repeated refreshes and verifies both the displayed snapshot and the presentation count. The output includes `Play.json`, images of each stationary view and `StartupTrace.json`. Inspect the `pipeline` span for elapsed time. The individual `pipelineJob` spans can overlap across threads.

## Build and fixtures

Start by checking the build graph, storage and dependencies. Restore the required caches once before using offline mode. Keep earlier installations, evidence, project files and recovery. If the storage limit is already exceeded, check the available space and add `-AllowLarge` to the commands that build after confirming capacity.

```powershell
.\Cosmic.ps1 Status
.\Cosmic.ps1 Storage -Json
.\Cosmic.ps1 Plan -Affected -Offline
.\Cosmic.ps1 Build -Target Meridian -Configuration Release -Offline
.\Cosmic.ps1 Test -Suite Studio -Configuration Release -Offline
.\Cosmic.ps1 Test -Suite MCP -Configuration Release -Offline
```

The following source inputs belong under `out/Phase3/External`. Obtain these exact releases of the independent glTF examples for a new checkout. The tests compare the digests before import.

| Relative path | Origin and license | SHA-256 |
| --- | --- | --- |
| Lantern/Lantern.glb | [Khronos Lantern](https://github.com/KhronosGroup/glTF-Sample-Assets/tree/main/Models/Lantern), Microsoft, sbtron, Frank Galligan, CC0 | `A79458C4B02D695187A952F23A63B8BF278E7BC3D316A3C2A314F2D6974181F1` |
| WaterBottle/WaterBottle.glb | [Khronos Water Bottle](https://github.com/KhronosGroup/glTF-Sample-Assets/tree/main/Models/WaterBottle), Microsoft, CC0 | `B337E526FD6A162013C2984AEEC163F5FBB4F717252724DFC3F3458BD51DF94B` |

Generate the missing Blender and Mica fixtures once. The DCC check used Blender 5.2.1 LTS and its supplied glTF exporter. The script runs in a new background process with factory settings. Keep the two exports and Fidelity.json together. Skip a fixture that already exists.

```powershell
$art = Join-Path $PWD 'out\Phase3\External'
blender --background --factory-startup --disable-autoexec --python-exit-code 1 --python Tests/Dcc/BlenderRoundtrip.py -- "$art\Lantern\Lantern.glb" "$art\DCC01"
python Tools/CharacterStudy/Mica.py "$art\Mica.glb"
```

## Extended desktop verification

The Views group creates a private copy of Meridian with a two-light glTF rig and runs the normal model importer. It opens the game, inspects the spotlight, places a second copy, undoes the placement and checks the captured frame against Player. See `Lighting-import/Match.json`.

The same group exercises the Lighting tab in raster and automatic modes. It checks transient previews, cancellation, stale input, undo, redo, the unsaved-changes guard and a saved scene reopened in Game view. It cycles through all four quality presets, verifies the Scene view and scene revision stay unchanged and compares Game to Player at 1280 × 720 after eight frames. See `Lighting-raster/Match.json` and `Lighting-auto/Match.json` for RGB differences. Automatic mode follows the GPU capabilities on the test machine. It also checks independent render scales, 2560 × 1440 output with native and two-thirds input, and 3840 × 2160 output using Performance.

On a capable GPU the automatic run also checks progressive path tracing in Scene and Game. It moves the camera, extends an eight-sample still to 32 samples and cancels an active render. The test checks the restored real-time image and compares the two eight-sample Game views with Player, including the saved weather and lens settings. The linear EXRs must match byte for byte. A half-resolution real-time input must still produce a full-resolution reference and restore the original scaled image on exit. Raster mode verifies that the option is unavailable.

The Views group runs [SceneNavigationTests](../Tests/Managed/OrbitChecks/SceneNavigationTests.cs) with `--scene-navigation`. Inspect `SceneNavigation/Navigation.json`, `Look.png` and `Orbit.png`. A perspective right drag must leave the eye fixed, even after a movement key is released. An Alt+left orbit must preserve both pivot and radius. The test also covers pitch limits, frame selection, pan, zoom, fly speed, focus, cancellation and keyboard repeat. `RotationTiming.json` reports 120 routed moves per gesture after 20 warmups. Arrival ends at the accepted Scene bitmap.

The default private desktop test posts a Windows right drag and a click with slight pointer jitter to the test window. It also checks Windows mouse registration, ownership and release. A separate batch of relative deltas exercises the movement calculation, duplicate pointer events and capture loss. For a hardware check, keep turning past a display edge, release over another pane, then press W in Scene. Check for continuous rotation, a working tool shortcut and a stationary camera after release. Test a tablet or remote desktop separately if used.

[ViewTests](../Tests/Managed/OrbitChecks/ViewTests.cs) measures the number of native pixel copies in `PlayViews.json`. With two identical Game views, `shared` counts requests that joined a draw, `shown` counts accepted presentations, and `copies` counts physical bitmap writes. The first accepted view copies the pixels. Other views in that delivery can use the same bitmap, even if the first view closes. Switching one preview to portrait must leave the other at its original resolution. The same test preserves a saved still across rotation and closure, and alternates the order in which the views receive a frame.

The group also runs [ViewportPaint](../Tests/Managed/OrbitChecks/ViewportPaint.cs). Its test control reads the live Skia surface outside a one-DIP corner before requesting a repaint of the same stable frame. It fails on any pixel with a channel difference above 20 on a scale of 0–255. Inspect `ViewportPaint/Paint.json` for the pixel counts, including held look and orbit gestures, split Scene and Game, cancellation, release, Undo, Inspector and camera. During Play the test checks that visible pixels change as the simulation advances. The Designer group performs the same stable-frame comparison after seeking an animation. Ordinary bitmap saves and full-window captures alone can miss this regression.

The two desktop test hosts can create a temporary Windows desktop for each UI dispatcher. VerifyOrbit and VerifyCreators request this automatically. The child process for the edit exercise also uses it by default during Studio and full Windows verification. Set `COSMIC_CHECK_DESKTOP=interactive` to see that window. It keeps the tests away from the interactive keyboard, focus and Show Desktop shortcuts while using the configured Windows displays and GPU. The test desktop does not isolate code or files. Use trusted inputs. Pass `-InteractiveDesktop` to either script to run on the current desktop, for example to inspect monitor placement. Avoid minimizing the windows during that run. The Views group minimizes and restores one itself, checking the simulation and frame requests.

The Edit group runs an additional [Windows drag check](../Tests/Managed/OrbitChecks/ReferenceGesture.cs) on the separate desktop. It sends window messages just to its own Studio window, starts at a Project tile and uses the platform drag loop. It checks rapid incompatible drags, correct assignment, double-click, undo and, with two screens, a floating Inspector. `-InteractiveDesktop` deliberately skips that test. The routed edit checks still run.

Use a fresh destination below out for each invocation. The [driver](../Tests/Phase3/VerifyOrbit.ps1) checks that the Avalonia host and test directory contain matching assemblies, then runs one case at a time. Individual failures stop dependent steps in that group. Other groups still run. The whole invocation fails if any group failed or an input binary changed during the run.

```powershell
.\Tests\Phase3\VerifyOrbit.ps1 -Destination out\Phase3\Integrated01
.\Tests\Phase3\VerifyOrbit.ps1 -Destination out\Phase3\Repeat01 -Group Views,Hierarchy -Objects 100000
.\Tests\Phase3\VerifyOrbit.ps1 -Destination out\Phase3\Timing01 -Group Timing -Cycles 120 -Frames 10800
.\Tests\Phase3\VerifyOrbit.ps1 -Destination out\Phase3\PlayQHD -Group Timing -TimingProfile High -Cycles 120 -Frames 7200
```

Read Inputs.json, Stages.json, Logs, Summary.json and each exercise directory. A deliberate interruption of an extension constructor exits with 37 and the interrupted scene process exits with 73. Both must pass the follow-up recovery checks. The default timing runs measure 1280 × 720 raster Meridian views on the same display. Arrival is the time to an accepted bitmap. Lifetime reports managed allocation for the process, including desktop framework and test costs. Use `-Cycles 300 -Frames 108000` for about 30 minutes at 60 FPS after Play and Stop transitions. Memory and total CPU time are also sampled once a minute with their overhead included. Forced collections occur outside measured continuous rendering. The fixed simulation runs independently of display cadence.

For a measured 1440p Game view, use `-TimingProfile High` or `-TimingProfile Performance`. These options change only the Lifetime exercise. Both tabs use normal device selection. Scene stays on High while Game uses the requested preset. The Performance case tests transfer across different lighting budgets and input resolutions. Rendering statistics and Vulkan validation are on. `Lifetime/Renderer.json` reports the actual lighting path, raster dimensions, peak renderer allocation and GPU times per pass. `RendererSamples.json` contains the timed submissions in order. A shared display frame counts once toward GPU time and each arrival counts toward presentation timing. A device without GPU timestamps can still report pacing, memory and renderer reuse.

For each distinct submission, `RendererSamples.json` records `host.preparation`, `host.fence`, `host.completion` and `host.readback` in milliseconds. Use these to break down the worker time shown in [Studio](Studio.md). Host intervals also cover devices without GPU timestamps. The separate `Samples.json` records the full worker duration, UI bitmap transfer and frame interval for every accepted image. Use `submissionFrames` to locate each distinct submission and `timestampFrames` to locate each GPU timing in the zero-based list of accepted images. Shared images and missing GPU timestamps can make all three counts different.

To compare with a system trace, start at `intervalOriginUtc` in `RendererSamples.json` and add the cumulative milliseconds from `Samples.json`’s `intervals` through the selected frame. That identifies the editor arrival associated with the measurement. The UTC anchor is estimated from the host clock after measurement. It does not time the individual GPU commands. For older files without these indices, only align arrays whose counts agree.

At QHD, pair each `ticksShown` value with its `delivery` sample. `RequestTick` identifies the requested world and `ArrivalTick` the latest state at delivery. `Paints` and `Replaced` count bitmap draws and replacements before the current image. Between the first and last samples their increases should account for all but the final image. `LastPaintMs` is the delay from the latest painted bitmap update to recording that draw in Avalonia. Count it only when `Paints` advances.

The Launch group opens Home and prepares a fresh copy of the Meridian sample. Each of six editor processes uses that project and its own output folder. Pass 0 incurs a project script build and seeds a local pipeline cache. The next five can reuse the project receipt and cache. Inspect `Launch/Launch.json` for hit flags. Windows process creation time includes loading .NET and setting up the test desktop. Ready means the later of workspace initialization and the first accepted Scene bitmap. First Play is measured separately after the opening screenshot, from the command to the first Game bitmap. Check mode suppresses audio device opening and recovery writes. These timings exclude physical display scanout.

Views covers a routed AZERTY key event, Meridian controller action equivalence, Game focus and monitor transitions. The native `application.controls` test in the Studio suite opens real process-local SDL virtual devices, including hotplug. Assets includes the two-editor preview space and allocation regression. Packages compares the current lock with all cached downloads, including pending proposals and independently updated projects.

Assets runs `ModelDrop` with the paired Studio importer, the Lantern GLB and locally generated glTF, OBJ, MTL, PNG and FBX inputs. The check raises Avalonia file drag events in Project and Scene, verifies placement and undo, then exercises source links, archived dependencies, failed imports, saving and reloading. Packages runs `DecoderBrowser` with a granted and revoked STL decoder. These checks cover actual storage items and routed handlers. Native Explorer pointer gestures are outside this test.

## Windows and installed kit

Run the integrated `.\Cosmic.ps1 Verify -Full -Offline` once the focused checks are green. For an independent package use `.\Cosmic.ps1 Package -Target Studio -Configuration Release -Offline -Json`. Use the artifact path from the completed build. Retain the kit ID for every game. [VerifyCreators.ps1](../Tests/Phase3/VerifyCreators.ps1) extracts its own copy, records the archive and kit hashes, uses the installed runtime files in the desktop driver and launches the production stdio server. See [Bellwater](../Templates/Bellwater/README.md) for the controls and test inputs. Set `$olderGame` to a disposable reviewed DeskFan project created with the earlier pinned kit.

```powershell
.\Tests\Phase3\VerifyCreators.ps1 -Archive $archive -Destination out\Phase3\CreatorsCheck -UpgradeSource $olderGame
.\Tests\Phase3\VerifyCreators.ps1 -Archive $archive -Destination out\Phase3\InventoryCheck -InventoryOnly
```

The script writes Stages.json and Match.json. Both game exports should also run by double-clicking Play.exe with Studio closed. Do not copy only the executable. Retain its accompanying runtime, content, licenses and manifest.

The Studio exercise enters numeric positions through the public placement form and uses Inspector inputs, component searches, camera, physics, designer, script and build tools. It plays once using the same fixed input timeline as MCP for comparison. An independent real-time crossing uses the Game view's routed Space and movement key events and the debugger's recording controls. `Keyboard.json` records actual event ticks. A second standalone replay checks that recording against its world, HUD and audio. These are automated input tests.

## Check a single-editor installation

Point `$kit` at a trusted, freshly extracted Studio kit. From the repository root, run the following in PowerShell 7. The checks reserve new output directories and execute test project code. They verify the installation fingerprint, permissions, upgrade planning, invalid inputs, launch feedback and recovery from a failed copy upgrade. The package checks also remove the worker guard and insert a duplicate editor in disposable copies with recalculated fingerprints. Both copies must fail validation.

```powershell
$kit = Join-Path $windows 'StudioKit\Studio & games Ω'
$tools = '.\out\Managed\bin\Cosmic.Tools\release\Cosmic.Tools.dll'
python -B .\Tests\Compatibility.py --trusted-kit $kit --output .\out\Phase3\SingleCheck --development $tools
```

For the transition check add `--trusted-dual OLD_KIT` with a previous two-editor distribution that shares the script API. In a separate run and folder use `--trusted-previous OLD_KIT` for the older API. The optional `--archive DIR` reads historical metadata. `--trusted-224 DIR` executes an independently trusted installation to generate a disposable legacy game. The [delivery checks](../Tests/Phase3/Delivery/README.md) include a base-runtime launch, shared-session UI Automation, package loading, four installed performance runs and an independent player dependency audit.

The project name and assembly are `Cosmic.Studio`. `Studio/Orbit` contains its source. `Cosmic.OrbitChecks` is the Avalonia UI test executable. The Orbit sample and its native player are separate from the editor.

## Reproduce the review ZIPs

Use only a locally built and trusted archive and its own completed creator run. The review check runs project code. Keep the original ZIP and both creator projects where the run recorded them.

```powershell
.\Tests\Phase3\StageReview.ps1 -Creators out\Phase3\CreatorsCheck -Name ReviewCheck
```

[StageReview](../Tests/Phase3/StageReview.ps1) checks the installation ID and archive hash, copies only files that project health classified as shared, checks every exported payload against the build manifest, and includes the two recorded inputs. The result under `out\Staging\ReviewCheck` contains an untouched Studio installation, the editable game and the standalone player. Use the same name with `.zip` for the combined archive or `-Bellwater.zip` for the player alone.

The script extracts both archives separately to new paths with spaces and Unicode under `out\Phase3\ReviewCheck`. It launches the player with validation, compares the full image and sound captures against the original crossing, plays the crossing again in a window with muted audio, cold-opens the project in the unpacked Studio and checks the authored files again. See `Review.json`, `Player.log`, `Live.log`, `Studio.log` and `Window\Studio.png`. Use a fresh name on every attempt. Keep the GPU free of other tests.

## Sample compatibility and recording

Use the verification directory produced by the full Windows run for `$windows`. Keep Studio, its native kit and the game archives from that run together. Use a fresh destination below `out` for each check. The original Starline checks also require Python and the dependencies listed in [Starline](../Samples/Starline/README.md).

```powershell
$archive = Join-Path $windows 'StudioKit\Cosmic-Studio-Windows-x64.zip'
$kit = Join-Path $windows 'StudioKit\Studio & games Ω'
$sdk = Join-Path $windows 'Native\Extracted kit'
$switchyard = Join-Path $windows 'Switchyard\Switchyard-Windows-x64.zip'
.\Tests\Phase3\VerifyGames.ps1 -Archive $archive -Destination out\Phase3\GamesCheck -SwitchyardArchive $switchyard -TrustedHistory build
.\Samples\Starline\Verify.ps1 -Runtime $kit -NativeKit $sdk -OutputDirectory out\Phase3\StarlineCheck -Record -CompareReferenceImages
.\Tests\Phase3\VerifyStarline.ps1 -Runtime $kit -Reference out\Phase3\StarlineCheck -Destination out\Phase3\StarlineOrbitCheck
```

[VerifyGames](../Tests/Phase3/VerifyGames.ps1) runs the existing Studio clients on the installed Avalonia host. `-TrustedHistory build` is only for a trusted, preserved Phase 1B working directory with its input manifest and checks. Omit it on a fresh machine and mark historical Moonwake and Sunspire unverified. For a focused repeat, add `-Game Relay,Meridian`. See the stage logs and `Summary.json`.

`Summary.json` reports a partial run when any game is omitted. An explicitly requested run with missing historical inputs exits with an error and records `Untested`. A changed reference hash fails. Only the preserved Sunspire stage includes historical Moonwake. The ordinary Moonwake sample has its own stage.

Use [InspectFixtures](../Tests/Phase3/InspectFixtures.ps1) to inventory local inputs and read the earlier Desktop Release, games, creators and two Starline records. The command records which files were present and their digests. It executes no games. Missing records stay untested. The historical Desktop suite counted 156 cases and included all 45 reference cases within its 98 GPU cases. The other records belong to separate runs.

```powershell
.\Tests\Phase3\InspectFixtures.ps1 -TrustedHistory build -Report out\FixtureInventory.json
.\Tests\PriorGames.ps1 -TrustedHistory build -CheckOnly
```

Omit `-TrustedHistory` from the inventory command if the preserved tree is absent. Choose a new report path for each inventory. A full history check reads the project manifest, preserved test and export files, replay inputs, saves and original reference captures. Inspection does not authorize running imported code.

Sunspire uses [two recorded sets of PNG hashes](../Tests/SunspireFrames.json) from before the editor transition. The original captures come from `build/core270/Run4/Review1`. The matching Avalonia files come from `out/Phase3/GamesFinal/Legacy/OrbitReview` on the [verified Phase 3 kit](Benchmarks/Phase3.Verification.json). The encoders use different lossless compression. The test checks both sets against their own SHA-256 values, compares all 14 decoded 1280 × 720 images with zero RGB differences allowed, and requires identical files on a second launch of the current editor. Player, save and replay comparisons still use the original file hashes.

The Starline reference run rebuilds the project, makes the editable archive, drives Studio, verifies the player, and records the full replay. Allow at least 7 GiB free for the full recording beyond the other outputs. The exact reference images are machine-sensitive. Keep mismatches with the hardware and driver record. [VerifyStarline](../Tests/Phase3/VerifyStarline.ps1) opens a separate copy of the archive using the same kit, repeats the MCP routes in a fresh session, compares decoded frames with the first run and verifies the exported player. Never reuse a reference directory from another installation.
