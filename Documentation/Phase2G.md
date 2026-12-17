# Phase 2G · Integration and stability

**Passed locally on Windows x64 at `713bf80`.** [Overnight report](Phase2Report.md) · [Portable results and digests](Benchmarks/Phase2G.Verification.json) · [Windows checks](#windows-release-verification) · [Known limits](#preservation-and-local-scope)

Logs and generated reports under `out` are local to this checkout and excluded from Git. Use new output directories when repeating these checks. Timing numbers describe this machine.

## Continuous play and scene ownership

[FoundationSoak](../Tests/Managed/Checks/FoundationSoak.cs) ran a fixed update on 64 persistent actors with IDs above 2⁵³. Each row checked identity, tick progression and the pose from the previous world. Every four blocks of 65,536 ticks it wrote and read an actual slot and compared all saved payloads. A second project on a single worker restored the midpoint captured with four workers, checked that world, advanced to the end and compared every component and the final world. Retired scripts were checked with weak references after explicit collections between stages.

[The 64-block run](../out/Tests/P2G-Soak01/Report.json) advanced 4,194,304 ticks plus 2,097,152 restored ticks. This represents 9 hours 42 minutes 33 seconds of continuous simulated time at 120 Hz, accelerated. The final world was `fe6af2629f287325`. No measured fixed callback allocations occurred. A separate scene exercise in that process loaded, played, deleted, undid and redid 64 subtrees of 16,384 children, rejecting invalid and stale candidates. Then 2,048 populated/empty pairs checked fresh generation, no inherited history and stopped script reclamation. Peak working set was 101,990,400 bytes. The sample series shows managed collections and process memory. Disposed resources can leave reusable runtime pools.

## Sustained component comparison

[The component study](../Tools/GameplayStudy/GameComparisons.md#comparing-fixed-dispatch) now drains bounded profiler windows outside timed steps, including partial windows at checkpoints. The engine buffer size stays fixed. Two pairs per mode ran in forward and reverse order with 65,536 churning actors, 65,537 attached scripts, 131,073 objects, indexed storage and four workers. Each process included 192 warm, 3,840 measured and 1,920 restored ticks. Cross-process checks audit scene, identity, state, saved payload and per-tick profile coverage. Median is the median of process medians and p99 pools measured ticks.

| Capture | Dispatch | Median ms | p99 ms | Maximum ms | Above 120 Hz interval | Above 60 Hz interval |
| --- | --- | ---: | ---: | ---: | ---: | ---: |
| [Off](../out/Benchmarks/P2G-Long01Batch02/Comparison.json) | Scalar | 4.645 | 6.539 | 9.572 | 3 | 0 |
| Off | Batched | 4.256 | 6.498 | 11.432 | 7 | 0 |
| [Phase timings](../out/Benchmarks/P2G-Long02Batch02/Comparison.json) | Scalar | 4.554 | 6.678 | 20.304 | 17 | 1 |
| Phase timings | Batched | 3.977 | 5.864 | 10.512 | 5 | 0 |

All 30,720 measured ticks and 15,360 replay ticks passed. There were no measured managed callback or caller allocations and no collections recorded during the measured windows. The longest replay tick was 14.854 ms. Scalar tick 1,642 in the second profiled process spent 1.532 ms in prepare, 5.297 in dispatch and 13.462 in commit. The earlier [206 ms slowdown](Phase2E.md) did not recur here. Its original cause remains undetermined.

## Studio and MCP

[The shared lock check](../Tests/Managed/StudioChecks/FoundationClocks.cs) starts the Studio play clock and a manual step using the same Relay revision. Both owners meet at a barrier. One must win. Each run then checks a pause, stale requests, token retirement, stop and restart during clock ownership, replay and edit restoration. [2,048 races](../out/Tests/P2G-Clocks01/Report.json) yielded 1,521 manual and 527 Studio winners, 4,096 play sessions and pauses, 2,048 restarts and the unchanged authored digest `fa77e5824ea9b5c4`. At 128 cycles the process had 331 handles and 15 threads. At 2,048 it had 334 handles and 15 threads.

[Studio over stdio](../out/Tests/P2G-Studio01/RoundTrips/RoundTrips.json) passed 96 measured cycles plus three warm cycles in 894 calls, with read-only picks, selection, stale images, rename, undo, captures and 1280 × 720 frame identity. [The first overlap test](../out/Tests/P2G-Studio02/RoundTrips/Races.json) passed 64 cycles and exposed a measurement gap. The local MCP client could pause before the first real-time tick. The follow-up explicitly observes clock advancement and tests stale tokens across successive runs.

The [extended run](../out/Tests/P2G-Studio03/RoundTrips/Races.json) passed 128 contested cycles in 1,664 actual MCP calls. Exactly one step won per cycle, with 119 two-tick and nine three-tick winners. Each run advanced between one and 18 additional real-time ticks before pausing. Reusing the preceding run token while a new run was live always failed. The [ordinary round trip](../out/Tests/P2G-Studio04/RoundTrips/RoundTrips.json) passed again after the extension.

### Repeating the checks

Use a Release tree with the Managed and Studio test targets built. Use new paths each time. These long tests are opt-in. The Studio transport launches a controlled test host and uses the Relay sample read-only.

```powershell
$bin = "$PWD/out/Managed/bin"
$checks = "$bin/Cosmic.StudioChecks/release/Cosmic.StudioChecks.exe"
$hostDll = "$bin/Cosmic.Studio/release/Cosmic.Studio.dll"
$run = New-Item -ItemType Directory -Path "$PWD/out/Tests/Foundations-$([Guid]::NewGuid().ToString('N'))"
dotnet "$bin/Cosmic.Checks/release/Cosmic.Checks.dll" --foundation-soak "$run/Session" 64
& $checks --foundation-clocks "$PWD" "$bin" "$run/Clocks" 2048
& $checks --roundtrip "$PWD" "$bin" $hostDll "$run/RoundTrips" 96
& $checks --transport-races "$PWD" "$bin" $hostDll "$run/Contention" 128
```

Run each command only after the previous one succeeds. The progress files use one JSON object per line. A complete run also writes a final JSON report.

## Graphics stability

The [earlier pipeline fault](../build/core278/README.md) was in a driver call during a pressure run. A completed CPU timing span alone cannot identify calls still inside the driver. [The internal observer](../Engine/Renderer/Vulkan/PipelineProbe.hpp) now scopes an optional sink to a renderer construction thread. Each batch reports adapter IDs, driver version and the Vulkan pipeline cache UUID. Each startup job identifies its original index before sorting, worker thread, graphics or compute label and checksums for its actual shader stages. The test flushes a start record before creation and a completion record on success or exception. Parallel workers join before scope exit. Nested and independent thread scopes are tested. With no observer the engine skips the checksums, disk output and extra adapter query. No callback is installed on the game process by default.

Use [GraphicsStability.py](../Tests/GraphicsStability.py) with the trusted Release test executable. The built-in checks run serially. Only the diagnostic grid enables job output, which changes scheduling and has a cost. The first and last ordinary runs reuse the engine defaults and exercise fresh and warm local caches. File-cache-off runs still use the driver's in-memory cache.

```powershell
python Tests/GraphicsStability.py `
    --program out/Build/win-x64/Desktop/Release/CosmicStandardTests.exe `
    --output "out/Tests/Graphics-$([Guid]::NewGuid().ToString('N'))"
```

[The 22-process run](../out/Tests/P2G-Graphics01/Report.json) passed on the RTX 5070 Ti with synchronization validation. Eight pressure and eight spotlight launches included all combinations of one, three and six workers and local file caching on or off. All 66 recorded batches and 492 job starts had matching completions on the correct thread. Peak observed concurrency reached the requested count in all 12 diagnostic runs. Shader sets and adapter identity stayed the same within the comparison. Deep software traversal and device restart each passed twice. Headless replacement and viewport tests also passed, including byte-identical game output with two extra cameras. [Eight invalid trace variants](../out/Logs/p2gInspector01.log) were rejected.

### Memory boundary

[The initial pressure check](../out/Logs/p2gProbePlain01.log) expected a fourth startup allocation failure. That expectation included a second full copy of the default lighting maps, now shared by the renderer. The same test failed with [job logging active](../out/Logs/p2gProbe01.log). The corrected test uses an independent environment with the same pixels for all five refusal points and the wide viewport failure. A separate shared-sky exchange measures active bytes with both worlds alive. It repeats one byte below the actual boundary, checks the exact failed request and recaptures the original image.

The [regular run](../out/Logs/p2gPressurePlain02.log) and [measured run](../out/Logs/p2gPressure02.log) both observed 178,688,016 active bytes at shared publication. The old 193,231,135-byte threshold left 14,543,119 bytes of headroom. Two full views would total 203,493,344 bytes. The retry at 178,688,015 bytes failed cleanly. The matrix covered 464 deliberate refusals, 58 per launch across raster, hardware tracing with and without surface-cache lighting, and software tracing.

These results demonstrate local recovery. The earlier driver crash, spotlight incident, device loss and long waits remain historical observations with undetermined root cause. Preserve crash logs, the test executable and its map, adapter and cache identity and any unmatched starts if a fault recurs. Keep image quality and normal worker defaults unchanged.

### Process exit and interrupted data

[Sixteen repetitions each](../out/Logs/p2gInterruptions01.log) passed for archive integrity, slot operations, the save bridge, content streaming and fresh-process recovery. The [interruption fixture](../Tests/RestartSave.cmake) uses real abrupt exits after a partial write, after flushing an unpublished generation and after publication. The previous valid generation survived incomplete writes. The published generation survived the next process start. All 48 intentional exits returned the expected code. Corruption fixtures operate on disposable test data.

## Rapid camera changes and streaming

Both Sponza tours used synchronization validation, offscreen cameras, a 192 MiB texture setting and independent pipeline cache directories. The shot rate advances the recorded camera path, with a six-second shot. These are accelerated camera and memory exercises. Validation and the different camera configurations preclude a direct hardware/software speed comparison.

| Measure | [Vulkan ray queries](../out/Logs/p2gTour01.log) | [Software traversal](../out/Logs/p2gTour02.log) |
| --- | ---: | ---: |
| View and shot sampling | 640 × 360 with inset, 3 FPS | 320 × 180, 6 FPS |
| Frames / camera submissions | 12,000 / 24,000 | 1,440 / 1,440 |
| Cuts / sampling windows | 666 / 40 | 39 / 12 |
| Uploaded MiB | 15,932 | 2,060 |
| Promotions / evictions / cancellations | 485 / 479 / 1,139 | 91 / 85 / 99 |
| Active bytes, constant at every sample | 884,359,488 | 534,367,376 |
| Allocations / blocks, constant | 530 / 16 | 58 / 11 |
| Worst interval p95 / maximum frame ms | 13.473 / 150.376 | 155.490 / 169.324 |
| Failed transfers / validation errors | 0 / 0 | 0 / 0 |

The 150.376 ms hardware peak occurred in the first interval. Software tracing under validation was particularly slow. Neither result supports a universal frame deadline claim. The first exercise overlapped private fixture preparation and the second overlapped CPU work. Use the separate paired runs for regression assessment. The exact options and input hashes are adjacent to the [hardware](../out/Benchmarks/P2G-Tour01/Series.csv) and [software](../out/Benchmarks/P2G-Tour02/Series.csv) CSV files. [ReadSoak.ps1](../Tools/ReadSoak.ps1) checks continuity, camera counts, errors and memory intervals.

[Raster passes](../out/Logs/p2gTravelGPU01.log) and [ray-enabled exchange](../out/Logs/p2gTravelRay01.log) checked incomplete uploads, cancellation, retry, return pixels and restored steady allocation totals.

## Current games and paired timing

Three [instrumented game runs](../out/Benchmarks/P2G-Validation01/Verified.json) used freshly compiled scripts on the candidate. Validation and headless replay agreed for both Sunspire loading policies at tick 1,592 (398 frames and final world `520f8bc36e6a83d7`) and Moonwake at tick 1,848 (462 frames, `4c5c911ff4fa9bce`). The [trace check](../out/Logs/p2gTravelValidation01.log) covered 20,742, 20,416 and 23,636 events respectively. Compare images within each policy. Preloading changes the image digest relative to demand loading.

For timings, the candidate was `912c734`. The [Starline](../out/Logs/p2gTimingFixture02.log) and [Sunspire](../out/Logs/p2gTimingFixture03.log) comparisons instead keep game content and game assembly hashes identical between engines. The older assembly runs on the current host. The paired controls were the same Phase 1C binaries used to calibrate 2A for the tours and Starline. For Sunspire, the 2D control `be7bc83` has the matching telemetry contract. Four paired blocks per workload, six for Sunspire. First use is separate. All 17 checks were within the previously frozen allowances on the first attempt. No thresholds changed.

| Workload and portable record | Statistic, ms | Reference | Current | Additional observation |
| --- | --- | ---: | ---: | --- |
| [Lightwell](Benchmarks/Phase2G.Lightwell.json) | Steady frame p99 | 7.658 | 7.670 | Five of 1,416 steady frames exceeded 8.33 ms. Worst cut 10.177 ms. |
| [Sponza](Benchmarks/Phase2G.Sponza.json) | Steady frame p99 | 12.945 | 12.977 | All 1,420 steady frames exceeded 8.33 ms, none exceeded 16.67 ms. Worst cut 22.102 ms. |
| [Starline](Benchmarks/Phase2G.Starline.json) | Frame interval p99 | 6.670 | 6.622 | All 6,384 steady intervals under 8.33 ms. Maximum 8.203 ms. |
| [Sunspire](Benchmarks/Phase2G.Sunspire.json) | Median native activation | 92.721 | 0.302 | Peak graphics overlap fell from 465,145,728 to 447,549,312 bytes at equal static uploads. |

The table shows medians of per-process statistics. Paired differences in the JSON are calculated within a block before taking the median. Tour cuts are excluded from steady frames. Sponza's median process maximum was 21.394 ms, above a 60 Hz frame budget. Starline's median interval was 4.722 ms. The median process peak was 318,982,144 bytes. First submission measured 304.394 ms warm and 367.369 ms on the separate first use with a new application cache. These numbers do not establish cold driver startup latency. For raw per-launch data see [Lightwell](../out/Benchmarks/P2G-Lightwell01/Series.json), [Sponza](../out/Benchmarks/P2G-Sponza01/Series.json), [Starline](../out/Benchmarks/P2G-Starline01/Series.json) and [Sunspire](../out/Benchmarks/P2G-Sunspire01/Series.json).

[Sunspire's per-crossing audit](../out/Benchmarks/P2G-Sunspire01/Proof.json) confirmed complete preparation at every candidate entry, including four first-use entries and 24 warm entries. Across the 24 warm crossings, median native activation fell from 92.391 to 0.293 ms, with a candidate maximum of 1.129 ms. Including synchronous waiting, median interruption was 0.334 ms and maximum 6.156 ms. Preparation itself took a median 40.656 ms off the critical path. Whole crossing frames peaked at 14.038 ms, six over 8.33 ms and none over 16.67 ms. Across all warm frames p99 fell from 94.320 to 5.657 ms. Six frames still exceeded 16.67 ms with a 37.671 ms peak. This distinction matters when budgeting capture and presentation.

## Script compatibility

The default [assembly comparison](../Tests/ScriptApi.ps1) still checks all declarations on exported types. The optional `-AllowApiAdditions` requires the earlier exported types and public or protected declarations to remain, including method signatures, parameter names, defaults and literal constants. It allows private implementation changes. This is a reflection check. Native ABI, runtime behavior and project-copy checks are separate.

[Comparing the verified Phase 2A kit to the release checkout](../out/Logs/p2gScriptAPI01.log) retained 159 exported types and 2,764 public or protected declarations, now 165 and 2,824. Two current copies matched in strict mode with 3,824 declared members. The old and new assemblies failed strict equality as expected. Running the additions check in reverse rejected a removed declaration. [Project checks](../Tests/Compatibility.py) accept `--trusted-previous` for a previous verified kit with the same display label and a different API. They require a separate reviewed copy, preserved identity and creation history, unchanged original files and an exact pin for each project in its own kit.

## Windows release verification

[All 14 stages](../out/Tests/Windows-a8e7ec6eb33941b99800e721ecacfd9c/Verification.md) passed for `713bf80` in 4,323.295 seconds on the first attempt. The [checkpoint](../out/Tests/Windows-a8e7ec6eb33941b99800e721ecacfd9c/Checkpoint.json) reached Complete. This was an offline Windows x64 Release run on the development machine with Sponza enabled. The native suite includes some checks run earlier in the headless stage. Counts in the table overlap.

| Check | Result |
| --- | --- |
| [Native tests](../out/Tests/Windows-a8e7ec6eb33941b99800e721ecacfd9c/Results.xml) | 152 passed, including 95 GPU cases. No skipped, disabled or failed tests. The 149 earlier test names remain, joined by `core.jobs`, `core.scratch` and `scene.bindings`. |
| [Headless and managed](../out/Tests/Windows-a8e7ec6eb33941b99800e721ecacfd9c/Logs/Managed.log) | 45 headless cases plus scripts, component save upgrades, reload, checkpoints, inputs, editing and MCP checks. Relay agreed on one, two, four and eight workers. |
| [Physics](../out/Tests/Windows-a8e7ec6eb33941b99800e721ecacfd9c/Physics/Native.xml) | 16 native checks. [Eight workloads and six query traces](../out/Tests/Windows-a8e7ec6eb33941b99800e721ecacfd9c/Logs/PhysicsRows.log) matched between C++ and C#. |
| [Studio](../out/Tests/Windows-a8e7ec6eb33941b99800e721ecacfd9c/StudioComparison/Summary.json) | Development and extracted versions matched 134 captures, 41 data files and 300 live steps. |
| [Native SDK and Lightwell](../out/Tests/Windows-a8e7ec6eb33941b99800e721ecacfd9c/Logs/Native.log) | 21 SDK cases including an independent `sdk.bindings` consumer, plus two Lightwell runs of 7,200 physics steps. |
| [Managed starter](../out/Tests/Windows-a8e7ec6eb33941b99800e721ecacfd9c/Logs/Starter.log) and [Studio kit](../out/Tests/Windows-a8e7ec6eb33941b99800e721ecacfd9c/Logs/StudioKit.log) | 106 and 131 files verified, respectively. Generated projects, launchers, repaired builds, recovery, exports and real MCP sessions passed in private paths. |
| [Recording](../out/Tests/Windows-a8e7ec6eb33941b99800e721ecacfd9c/Logs/Film.log) | 24, 30, 40, 60 and 120 fps, two games, stereo, UI and partial last frames. All 21 invalid requests left no published output. |
| [Switchyard](../out/Tests/Windows-a8e7ec6eb33941b99800e721ecacfd9c/Logs/Switchyard.log) | Four native tests, rebuilt scripts, 77 package files, independent sessions and matching shipment ledgers. |
| [Binaries](../out/Tests/Windows-a8e7ec6eb33941b99800e721ecacfd9c/Binaries.csv) and [archives](../out/Tests/Windows-a8e7ec6eb33941b99800e721ecacfd9c/SHA256SUMS.txt) | An independent read confirmed all 103 unique binary paths, five archives, the three XML reports and the outer log digest. |

To reproduce from a clean checkout with cached inputs, check `.\Cosmic.ps1 Storage -Json` first, then use `.\Cosmic.ps1 Verify -Full -Offline -Sponza -Configuration Release -AllowLarge -Json`. This run added 7,460,519,649 bytes. Reserve space for the projected peak and any follow-up exports separately. A verified kit here is an extracted test copy. It has not been installed or registered in Hub.

The [independent Switchyard trace](../out/Benchmarks/P2G-Yard01/Verified.json) reached `94125ecafc8b73e9` at tick 2,160 with 12 deliveries and 129 objects. All 540 frames were present and all 19,441 GPU pass timings agreed with the CSV to the nanosecond. The capture matched both reference images.

## Historical game replays

[PriorGames](../Tests/PriorGames.ps1) used the original trusted Players and private projects rebuilt against the extracted kit. The [local log](../out/Logs/p2gFinalLegacy01.log) covers input checks, Studio review, playback and saves.

| Pair | Ticks | Matrices | World | Final images |
| --- | ---: | ---: | --- | --- |
| Moonwake | 1,848 | 60 | `4c5c911ff4fa9bce` | [Historical](../out/Tests/P2G-LegacyFinal01/Moonwake-Historic.png) and [current](../out/Tests/P2G-LegacyFinal01/Moonwake-New.png) matched |
| Sunspire | 1,592 | 63 | `86eb81680d9bf89f` | [Historical](../out/Tests/P2G-LegacyFinal01/Sunspire-Historic.png) and [current](../out/Tests/P2G-LegacyFinal01/Sunspire-New.png) matched |

The historical game and the indexed travel benchmark use different world fixtures. Compare within each pair. The two Sunspire routes exercised 52 save points and 1,378 comparisons each, covering 85,346 and 84,510 complete pose pairs. Three standalone save records after four launches matched uninterrupted play. The win occurred at tick 1,496 and the final check at 1,592. All five matching save captures remain in [SaveRuns](../out/Tests/P2G-LegacyFinal01/SaveRuns).

## Starline in the private kit

[Starline verification](../Samples/Starline/Verify.ps1) used the extracted Studio and native SDK, fresh outputs, recording and reference image comparison. No installation was requested. The [archive check](../out/Tests/P2G-StarlineFinal01/Logs/Assemblies.log) matched 24 payload files and 86,694,182 bytes. The [editor test](../out/Tests/P2G-StarlineFinal01/Logs/Editing.log) covered transform, undo, redo, stale requests, save, reopen, play, stop and a changed export.

- Each of the headless and Studio clients exercised four routes with 40 observations and 22,543 ticks. All restored the edit scene. Headless used 764 calls and Studio used 892.
- Across the wider [course audit](../out/Tests/P2G-StarlineFinal01/Course.json), Starline completed 58,895 updates, 668 disk restores, 8,449 comparisons, 2,661,435 pose pairs and 93,136 contact frames. Both direct and resumed images matched the corresponding reference. Direct input, replay, automatic play and restart from checkpoints reached world `855d044b8be0ca72`, UI `4973812069183f4c` and audio `0721557e73ea6d14` at tick 6,420.
- The independent release sample at 1080p with ray queries recorded a 4.754 ms median, 6.719 ms p99 and 7.844 ms maximum steady interval. The corresponding raster p99 was 2.120 ms. Each of five first-use, 720p and 1080p runs contributed 1,596 steady intervals. None exceeded 8.33 ms. The formal regression decision uses the paired measurements above.
- The [station recording](../out/Tests/P2G-StarlineFinal01/StationFilm.json) preserved all 24 unique 1280 × 720 images at 30 fps, 38,400 stereo frames and the input digest.

[All 23 stages](../out/Tests/P2G-StarlineFinal01/Stages.csv) passed. The [full recording](../out/Tests/P2G-StarlineFinal01/Film.json) reproduced all 3,210 distinct images at 1920 × 1080 and 60 fps. Image data occupied 4,876,332,942 bytes. The recording preserved 2,568,000 stereo frames. The input, mix, world, UI and complete recording manifest matched the clean Phase 1C reference in a second audit of both films.

A [separate replay with validation](../out/Benchmarks/P2G-Trace01/Verified.json) at 1280 × 720 used a fresh application pipeline cache. It reproduced 315 world matrices, image, audio and UI after 6,420 ticks, with no simulation drops, callback allocations or Vulkan validation errors. The trace contained 69,130 events. All 44,941 pass durations matched the existing renderer CSV exactly in nanoseconds.

## Project and Player compatibility

The [packaged API check](../out/Logs/p2gFinalScriptAPI01.log) repeated the earlier assembly comparison. The script API digest changed from `C5888582…05564` to `839EA7F7…082C0`. [All nine pairings](../out/Logs/p2gFinalLayouts01.log) of Windows x64 120, 144 and 152 byte Player settings gave the expected result. The three equal layouts got past the layout check before rejecting a deliberately invalid destination. The six mismatched pairs failed at the layout check. All three native versions reported script ABI 50.

The [previous-pin case](../out/Tests/P2G-Compatibility01/PinReview.json) generated an isolated desk-fan project with the verified Phase 2A kit. Both kits display `0.1.0-dev.1`. The earlier content ID starts `34E036DE` and the current one starts `9FB34270`. Edit, play, export, record and MCP access all required migration on the new kit. The original still matched the earlier kit after copying. The reviewed copy matched the new kit exactly. Only `API/Cosmic.dll` and `Game.cosmicversion` differed among the nine project files. Both copies retained the same GUID and original creation pin. No kit was installed and the Hub registry was untouched.

The [protocol suite](../out/Logs/p2gFinalCompatibility01.log) verified archived kits 171, 224, 284 and Phase 1B, all five new project pins and imported glTF and GLB dependencies. The release and development planners agreed on the same legacy inputs. They rejected missing files, future formats, duplicate keys and unsupported level files. The reviewed 224 upgrade played for 80 ticks, matching [94 world matrices with no validation errors](../out/Tests/P2G-Compatibility01/Player.log). A deliberately broken build left its source and diagnostics intact. Explicit patch selection, validation history, startup correlation, first frame, repair, declined trust, collisions, tampered installations and unexpected payloads passed.

The [Starline upgrade](../out/Logs/p2gFinalUpgrade01.log) compared every input against the archived editable project. All 61 files in the original fixture remained unchanged. Only the API differed in the separate copy and the new pin was added. It retained project ID `fcaa6573-d445-4a5f-8d02-441d3355e19f`. Studio reported ready. The Player matched all 315 transforms, UI and stereo output at tick 6,420. [All eight follow-up stages](../out/Logs/p2gPostWindows01.log) completed in 738.90 seconds.

## Repeating the package checks

Use verified local inputs only. The game and upgrade checks execute trusted code in private output folders. Set `$windows` to the completed verifier output folder and `$previousWindows` to the verified Phase 2A folder. The legacy 171 and 224 copies on this machine are retained under `out/Tests/Compatibility`. Check each result before continuing. Use a fresh destination every time. The recording is the largest follow-up here.

```powershell
$kit = Join-Path $windows 'StudioKit/Studio & games Ω'
$prior = Join-Path $previousWindows 'StudioKit/Studio & games Ω'
$native = Join-Path $windows 'Native/Extracted kit'
$fresh = New-Item -ItemType Directory -Path "$PWD/out/Tests/Certification-$([Guid]::NewGuid().ToString('N'))"
.\Tests\ScriptApi.ps1 -TrustedBaseline "$prior/bin/Cosmic.Player/release/Cosmic.dll" -TrustedCandidate "$kit/bin/Cosmic.Player/release/Cosmic.dll" -AllowApiAdditions
python -B Tests/Compatibility.py --trusted-kit "$kit" --trusted-previous "$prior" --development "$PWD/out/Managed/bin/Cosmic.Tools/release/Cosmic.Tools.dll" --trusted-224 "$PWD/out/Tests/Compatibility/Legacy-224" --archive "$PWD/out/Tests/Compatibility/Legacy-171" --archive "$PWD/build/Windows-284/StudioKit/Studio & games Ω" --archive "$PWD/build/Phase1B/Windows/StudioKit/Studio & games Ω" --output "$fresh/Compatibility"
python -B Tests/StarlineUpgrade.py --trusted-baseline "$PWD/build/Phase1B/Starline" --trusted-kit "$kit" --output "$fresh/Upgrade"
.\Tests\PriorGames.ps1 -TrustedHistory "$PWD/build" -TrustedKit "$kit" -OutputDirectory "$fresh/Historical"
.\Samples\Starline\Verify.ps1 -Runtime "$kit" -NativeKit "$native" -OutputDirectory "$fresh/Starline" -Record -CompareReferenceImages
```

## Preservation and local scope

The [historical inventory](../out/Logs/p2gFinalPreservation01.log) matched 165,193 protected records and 2,242 hashes. Coverage includes snapshots, recovery data, project descriptors, artwork and exports. The [staged release check](../out/Logs/p2gFinalBaseline01.log) matched the 11 Phase 1C checksums including seven archives, 24 playable Starline files, 62 editable project files and 131 Studio files. It also checked the original reference Player, scripts, assets and replay, and the Lightwell and Sponza executables and inputs. There were no tracked changes to sample games or historical content. No original project was upgraded in place.

Output increased from 56,202,130,893 bytes to [76,462,538,931 bytes](../out/Reports/Phase2G-Storage.json) at the final audit, a gain of 20.260 GB. Free space was 617.26 GiB. Staging and Clean had the same byte totals as at the start. The 75 GB review allowed the single complete recording and small validation copies. Usage stayed below the 85 GB restriction point and the 100 GB ceiling. There were no skipped links or deletions of prior evidence.

The [portable result](Benchmarks/Phase2G.Verification.json) records the source revision, completed stages, digests, replay, compatibility and storage evidence. Paired timings used `912c734`. Only documentation and verification scripts changed between that checkpoint and the full Windows revision `713bf80`. The final reporting changes leave the tested engine, SDK, tools and samples unchanged.

These are local results on one Windows x64 machine. The tests do not establish release readiness on other hardware. Keep the Sponza cut costs, software traversal frame times, historical GPU failures and the unexplained earlier component slowdown visible. No package was promoted or pushed. Phase 2 ends here.
