# Milestone 127 · Fixed simulation, input and replay

[Controls and recording guide](Actions.md) · [Overall progress](OverallProgress.md) · [Windows run](../build/Windows-127/Verification.md)

This page covers one Windows x64 development machine. Replay checks compare the complete input stream and the world matrices in document order. The digest covers transforms only. It cannot certify hidden script state, future inputs, asset identity or pixels on a different driver.

## Controls and recordings

The [action map](../Engine/Core/Actions.hpp) reduces physical controls to 64 logical buttons. Several controls can hold one button without releasing it prematurely. A complete press and release between fixed ticks still reaches gameplay as a pulse. Rendering retries, paused frames and dropped wall time should never consume extra gameplay input.

- The [native action tests](../Tests/Actions.cpp) compare 1,048,576 randomized changes with a separate full reduction. They also exercise the maximum map and count allocations. [Window and controller checks](../Tests/Controls.cpp) use keyboard, mouse and virtual gamepad events, including disconnects and failover. Three application tests ran [50 times each](../build/core127/logs/window1.log). A [seven-test repeat](../build/core127/logs/input2.log) covered the clock and playback path as well.
- The [C# action checks](../Tests/Managed/Checks/ActionChecks.cs) delivered 100,153 ticks to two listeners with zero managed callback allocations. The [bridge tests](../Tests/ScriptBridge.c) exercise the C interface. [Release](../build/core127/logs/headless6.log) and [Debug](../build/core127/logs/testDebug4.log) passed 17 CPU tests, followed by [three AddressSanitizer runs](../build/core127/logs/asan4.log) of the same suite.
- A [recording](../Engine/Scripting/InputReplay.cs) contains a version, rate, count, expected world digest, action dictionary, 24 bytes per tick and a SHA-256 footer. The player reserves at most 1.5 MiB for tick data while recording. A [reader test](../Tests/Managed/Checks/ReplayChecks.cs) changes metadata, names, axes, button masks and checksums, including malformed data with a recomputed checksum. A valid file whose final world differs leaves the headless world available for diagnosis. The [player check](../Tests/Managed/Checks/ImportedPlayer.cs) also verifies the player withholds a mismatched capture.

### Meridian recordings

An independent binary reader [checked 15 files](../build/core127/TraceCheck4.csv) across three staged test runs, the integrated player and the freshly extracted starter. It recomputed the checksum, compared every pair of axes and button masks with the intended input, and checked recording and replay logs for all 22 transforms, validation messages and callback allocations. Each row below had the same file hash in all five runs.

| Recording | Ticks | What happened | Final world |
| --- | ---: | --- | --- |
| [KeyboardSpace](../build/Windows-127/Starter/Meridian-5ed5ef6fc7934bf2a208386b7de4b227/KeyboardSpace.creplay) | 53 | D and W for 13 ticks, then a short Space tap reset the game on tick 14 | `35a2ee637a8d2ba6` |
| [KeyboardHeld](../build/Windows-127/Starter/Meridian-5ed5ef6fc7934bf2a208386b7de4b227/KeyboardHeld.creplay) | 53 | Reset remained down alongside movement for 13 ticks and fired once | `c7dcd0e36717af18` |
| [ResetTap](../build/Windows-127/Starter/Meridian-5ed5ef6fc7934bf2a208386b7de4b227/ResetTap.creplay) | 804 | Solve, reset and solve again | `3270c5628df2935d` |

The [extracted client](../build/Windows-127/Logs/Starter.log) observed the jewel raised at tick 400, back down at 401 and raised again at 804. [Tap](../build/Windows-127/Starter/Meridian-5ed5ef6fc7934bf2a208386b7de4b227/ResetTap.png), [hold](../build/Windows-127/Starter/Meridian-5ed5ef6fc7934bf2a208386b7de4b227/ResetHeld.png) and [recorded playback](../build/Windows-127/Starter/Meridian-5ed5ef6fc7934bf2a208386b7de4b227/ResetTapReplay.png) produced identical final images. A different physical binding did not change replay.

### MCP and the headless host

The [integrated checks](../build/Windows-127/Logs/Managed.log) played the same data through the command line and over stdio. The 2,461-tick fixture reached world `05d12d2d3d27b5a5` in 63 manual steps or four recorded ranges. A second recording with changing analog input reached `e529bbab42a36425` in 56 ranges covering all 65,536 ticks. Two simultaneous commands attempted the same first tick. Exactly one succeeded. Branching away from the trace produced a visible mismatch. Advancing the last 65,475 samples in a single native call incurred zero managed caller and callback allocations in the allocation test.

The [starter tests](../Tests/Managed/Checks/McpChecks.cs) compare tool names in six configurations. They cover untrusted and trusted Orbit and Meridian sessions, a new C# project and a Meridian session with a supplied recording. The server offered 34 tools in the last case, including `play_inputs` and `play_replay`. No client could supply a new file path through either tool. Scripts execute with the permissions of their host. Use trusted assemblies and recordings from a matching game revision.

## Transform cost at 120 Hz

The [earlier gameplay study](GameplayEvidence.md) showed that publishing poses could cost more than moving the actors. The [transform graph](../Engine/Scene/TransformGraph.cpp) now validates edited local matrices while building unpublished poses in the worker partitions. A failed partition prevents the entire commit. On x64 the implementation checks the exponent bits of all sixteen elements and composes four lanes at a time with SSE2. The scalar implementation remains available. Both paths check affine form and reject nonfinite entries before publishing a pose. Zero scale and a finite change of units remain legal even if the volume scale exceeds the range of a float.

[CompareTransforms.ps1](../Tools/CompareTransforms.ps1) ran [the same benchmark](../Tools/MeasureTransforms.cpp) in 112 fresh processes. Four runs of each pair alternated order on one Windows x64 machine. Each process used 48 warmup and 360 timed ticks. The timings include producing transform edits and applying them. The program checks every affected slot, local matrix and world matrix against an independent model at the end of warmup and after the timed interval. The short `--check` mode also does this after every update. The measured region excludes rendering, scripts, physics and importing. The entire 120 Hz budget is 8.33 ms.

**Nine of 20,160 updates exceeded the budget after the change, down from 335 of 20,160.** The four-worker runs went from one miss to zero in 10,080 updates. The C++ allocation counter stayed at zero. All 14 medians improved. In the single-worker sparse case p99 rose from 0.278 to 0.304 ms. The longest single-worker full-pair update rose from 8.70 to 10.20 ms. Occasional slow ticks remain even on this machine.

| Layout | Edited / affected | One worker, median before → after | Four workers, median before → after | Four workers, new p99 |
| --- | ---: | ---: | ---: | ---: |
| Independent roots | 65,536 / 65,536 | 2.382 → 1.752 ms | 2.162 → 1.299 ms | 2.067 ms |
| Parent and child | 65,536 / 131,072 | 4.623 → 3.188 ms | 3.438 → 2.214 ms | 4.040 ms |
| Three of every four parents | 49,152 / 98,304 | 5.496 → 4.146 ms | 3.502 → 2.479 ms | 4.398 ms |
| One of every 64 parents | 1,024 / 2,048 | 0.143 → 0.125 ms | 0.155 → 0.126 ms | 0.272 ms |
| Eight-object chains | 8,192 / 65,536 | 2.087 → 1.080 ms | 1.192 → 0.621 ms | 0.906 ms |
| Shuffled chains | 8,192 / 65,536 | 5.720 → 2.191 ms | 2.058 → 1.222 ms | 3.101 ms |
| One chain | 1 / 8 | 0.5 → 0.3 µs | 0.5 → 0.3 µs | 0.7 µs |

The smallest times approach timer resolution. [Pooled statistics](../build/core127/Motion6/Summary.csv) use the median of the middle two samples and nearest-rank percentiles. [Run order and checksums](../build/core127/Motion6/Runs.csv) locate each raw `Ticks.csv`. A separate [verification script](../build/core127/Readback.py) checked all 40,320 samples, all digests, the per-tick change counts and the [benchmark identities](../build/core127/Motion6/Binaries.csv). It compared the [original](../build/core127/PoseBase/TransformGraph.cpp) with the verified 126 source and the [candidate](../build/core127/PoseCompose/TransformGraph.cpp) with the integrated graph.

The [matrix tests](../Tests/TransformGraph.cpp) exercise all matrix positions with nonfinite values, invalid homogeneous rows, determinant overflow, actual coordinate overflow, singular transforms, mirrors and shear. They verify rollback and the next valid edit. In the composition check the 16 result words must match GLM for 4,096 pairs. The [scalar fallback](../build/core127/logs/testScalar1.log) passed the transform and motion tests three times.

## Editing and play isolation

[SceneTimeline.cpp](../Tests/SceneTimeline.cpp) maintains a separate scene and history model. It compares creation batches, parent changes, links, duplication, outgoing and incoming reference repair, selection, branching history, the 128-entry limit, save and reopen, play isolation and the next permanent ID. The [Release run](../build/core127/History1.csv) and [AddressSanitizer run](../build/core127/History2.csv) returned byte-identical totals for each of 16 seeds with 65,536 decisions per seed.

| Operation or outcome | Count |
| --- | ---: |
| Decisions | 1,048,576 |
| Successful edits, including 64,091 copies | 727,156 |
| Rejected edit groups | 52,594 |
| Undo / redo | 170,170 / 39,413 |
| Branches that discarded the redo path | 106,320 |
| Play sessions | 42,409 |
| New persistent IDs | 426,669 |

The final pass also undoes and redoes the remaining history at each seed. Counts overlap. A single edit can create several objects and start a new branch. These tests cover the exercised operations and seeds on one platform.

## Windows build and image checks

The [eight-stage run](../build/Windows-127/Verification.md) includes native and managed builds, both extracted kits, a new external project, reference captures, the complete sequential native suite and final checksums. [CTest](../build/Windows-127/Results.xml) passed 118 tests in 2,754.58 seconds, including 89 GPU cases. The [tested binaries](../build/Windows-127/Binaries.csv) and [three archive hashes](../build/core127/archives.csv) were checked again before the local packages were copied.

- The [native SDK tests](../build/Windows-127/Native/Playback.log) passed eight checks. The C++ control example in the extracted README and its [standalone consumer](../Tests/Controls.cpp) passed [five times each](../build/core127/logs/sdkGuide3.log). The [C# example](Actions.md#define-the-controls) built against the extracted SDK, moved three units under Sprint and [reset to the original pose](../build/core127/logs/inputGuide3.log). The [65-file C# starter](../build/Windows-127/Logs/Starter.log) compiled the bundled games and a third project and exercised six MCP configurations. The [standalone recording exercise](../build/core127/logs/practice2.log) used a copied archive, a fresh directory, an 804-tick recording and a real MCP client.
- [Lightwell, the Sponza tour and the camera cut](../build/Windows-127/Comparison/captures.csv) matched the 126 references byte for byte. All [eight native assets](../build/core127/assetMatch.csv) were unchanged.
- [Orbit and Meridian](../build/core127/managedImages.csv) produced 43 development and extracted pairs. All 38 pairs with the same schedule matched. All 34 development images with the same name and schedule as 126 also matched. Eight new images cover recording and input. One image shared a name with the previous build but the edit landed on a different frame.
- A live change applied on frame 7 in development and 8 in the kit. The same difference affected three related captures. A separate asynchronous replacement took effect on frame 12 versus 13. The [22 final world matrices](../build/core127/editTimings.csv) always had the same fingerprint. A change one frame earlier can alter temporal rendering history even after a later frame draws the same geometry.
- The [extracted player](../build/core127/logs/packPhase127-3.log) then replaced the same cooked pack on frames 1, 4, 7, 8, 12, 13 and 100, in ascending and descending order. [All 14 images](../build/core127/PackPhase3/Replay.csv) reproduced their corresponding original pixels and final transforms. This run used Vulkan synchronization validation. It measures repeatability on one driver with the same settings, separate from the time taken by the asynchronous import.

The [live texture change](../build/Windows-127/Starter/Meridian-5ed5ef6fc7934bf2a208386b7de4b227/Edited.log) decoded two images, reused all 13 meshes and 12 of 16 materials, and queued four layers totaling 4 MiB. In that run preparation took 39.72 ms, followed by 0.78 ms on the installation path. The second interval excludes GPU completion. [An invalid replacement](../build/Windows-127/Starter/Meridian-5ed5ef6fc7934bf2a208386b7de4b227/RejectedSource.log) published no result.

### Continuous server check

A [single server](../build/core127/logs/importSoak1.log) ran 1,024 Meridian sessions on a private copy. It handled 15,108 tool calls and 409,600 fixed ticks. For each of 1,024 competing reload pairs, only one command could install its result. The host accepted 512 texture changes, rejected 256 corrupted files, restored the authored poses after each session and finished with all seven original source files intact.

[Per-cycle readings](../build/core127/ImportSession-31e02191029b4a3cb5e9a2bf49bfbf2c/Server.csv) include time for both reload requests and the client. The median for a pair was 33.16 ms, p99 was 45.28 ms and the slowest took 59.77 ms. The median server private memory in the four quarters was 97.0, 93.2, 94.6 and 95.4 MiB. The server used at most 248 handles at these sampling points. The CSV samples each cycle before the final scene read. This explains the extra call in the log. This was a concurrent reliability run during development, separate from the isolated timing comparisons.

## Gameplay with the scene graph

The [earlier study](GameplayEvidence.md#with-the-scene-hierarchy) used 65,536 actors, 64 families and 131,072 transforms. Repeating the same [144 launches](../build/core127/Gameplay/SeriesF2/Runs.csv) with the updated graph covered four scenarios, three storage approaches, one and four workers, and six repetitions. Each process used 48 warmup and 360 timed ticks. Each scenario produced the same [saved scene hash](../build/core127/Gameplay/SeriesF2/Checkpoints.csv) as [before](../build/core126/Gameplay/SeriesF2/Checkpoints.csv) and resumed successfully. No scripts, rendering or physics ran in these trials.

The [comparison of all 24 cases](../build/core127/GameplayComparison.csv) shows 267 ticks over 8.33 ms out of 51,840 here. There were 591 in the previous campaign. The one-worker count changed from 564 to 240 and the four-worker count remained at 27. All 24 medians declined by 3.08% to 24.49%. Four p99 readings rose. These separate campaigns include changes in system load. The [alternating transform comparison](#transform-cost-at-120-hz) is the closer measure of the graph change alone.

The table shows four-worker Flecs with indexed defaults. Each row has 2,160 timed ticks. Times are milliseconds. The transform and whole-tick medians are taken independently.

| Scenario | Median changed roots | Prior median | Current median | Transform median | Whole tick p99 | Maximum | Over budget |
| --- | ---: | ---: | ---: | ---: | ---: | ---: | ---: |
| Dense | 51,092 | 3.965 | 3.044 | 2.635 | 5.571 | 8.876 | 2 |
| Sparse | 686 | 0.113 | 0.088 | 0.059 | 0.187 | 0.496 | 0 |
| Variants | 23,988 | 2.616 | 2.130 | 1.568 | 4.155 | 8.084 | 0 |
| Churn | 38,664 | 3.929 | 3.350 | 2.582 | 6.066 | 20.777 | 1 |

The [full results](../build/core127/Gameplay/SeriesF2/Summary.csv) include 15,144 Flecs allocation calls and zero C++ allocation calls within the measured ticks. The slowest tick across all cases was 20.777 ms in churn with indexed Flecs defaults on four workers. The graph also serves games without Flecs. These results alone cannot settle the gameplay storage decision.

The [late tick log](../build/core127/GameplayLate.csv) records 93 dense, 0 sparse, 16 variant and 158 churn overruns. In 68 of these 267 ticks, the transform stage alone exceeded the entire 8.33 ms budget. This stage includes validating actor identities, assembling edits, applying the graph and updating the accepted packets. It took 9.812 ms in [the slowest tick](../build/core127/Gameplay/SeriesF2/churn-indexed4-5/Ticks.csv). The preceding publication stage took 9.737 ms in the same tick. The two stages together account for 94% of the 20.777 ms total. A slow phase can include time waiting for work or scheduling.

## Script and edit measurements

[MeasureFields.ps1](../Tools/MeasureFields.ps1) ran five versions of an 8,192-script scene with 65,536 transforms. Each moving parent has six children and a stationary anchor outside its subtree. The test checks the end of each group and the anchor. Only the transform update uses worker threads. The C# script callbacks run sequentially. There is no physics, rendering or network activity in these measurements.

Four separate processes alternated traversal order. After 48 warmup ticks each combination ran 1,200 timed ticks per process. The table shows milliseconds for each [pool of 4,800 ticks](../build/core127/Fields1/simulation.csv).

| Component values | 1 worker median | 1 worker p99 | 1 worker maximum | 4 workers median | 4 workers p99 | 4 workers maximum |
| --- | ---: | ---: | ---: | ---: | ---: | ---: |
| Script defaults | 1.30 | 2.88 | 4.28 | 0.94 | 1.57 | 3.75 |
| Overridden values | 1.32 | 2.33 | 4.94 | 0.95 | 1.52 | 2.16 |
| One shared target | 1.41 | 2.51 | 4.27 | 1.03 | 1.78 | 2.86 |
| Individual targets | 1.46 | 2.56 | 4.56 | 1.09 | 1.92 | 3.49 |
| Links between scripts | 1.32 | 2.29 | 7.20 | 1.06 | 2.22 | 2.99 |

All 48,000 timed ticks met 8.33 ms. The longest took 7.20 ms. During the timed ticks the test recorded zero managed bytes allocated on the calling thread or in a callback and no garbage collections. Opening a scene and starting play are separate costs. Across the ten combinations the median start took 7.09 to 21.52 ms and allocated 524,312 to 542,800 managed bytes.

The [authoring trial](../build/core127/Fields1/authoring.csv) alternated the gain on 1,024 scripts in reverse order. A group is one undoable command. Submitting them separately creates 1,024 commands. In 64 trials the separate calls took a median 3.447 ms. For 8,192 groups the median was 0.372 ms, p99 was 0.737 ms and the slowest took 6.85 ms. Median undo and redo took 0.012 and 0.012 ms. The 8,192 groups applied 8,388,608 changes. All 256 extra groups with an invalid last entry failed without applying earlier entries.

After warming the command buffers, submission, undo and redo used zero managed bytes on the measured thread. The [private memory readings](../build/core127/Fields1/memory.csv) every 32 groups peaked at 97.49 MiB. They can miss brief peaks. [These tests](../build/core127/logs/fieldMeter1.log) cover local project calls. The MCP client, protocol, server and native memory use have separate costs.

## Native games at 1080p

[Two](../build/core127/Measured1/Games/summary.csv) [comparisons](../build/core127/Measured2/Games/summary.csv) alternated the archived and current builds. There were 32 launches in all, eight per game and build. Each launch ran 730 frames at 1,920 × 1,080. The first eight frames count as startup. The remaining frames include six cuts for Lightwell or four cuts for Sponza. Each [executable](../build/core127/NativeIdentities.csv) changed since 126. The [first](../build/core127/Measured1/Games/captures.csv) and [second](../build/core127/Measured2/Games/captures.csv) sets of reference images matched.

[First series](../build/core127/Measured1/Coverage.csv) and [second series](../build/core127/Measured2/Coverage.csv) telemetry identified the rendering process in every launch. The 619 activity samples showed no overlapping Cosmic players. Other applications can use the GPU between samples and during a run. The table shows milliseconds for steady frames [pooled over all runs](../build/core127/NativeTimings.csv). p99 uses the nearest rank.

| Sample | Steady frames | Median | p99 | Maximum | Over 16.67 ms |
| --- | ---: | ---: | ---: | ---: | ---: |
| Lightwell 126 | 5,728 | 6.85 | 8.40 | 11.34 | 0 |
| Lightwell 127 | 5,728 | 6.84 | 8.39 | 9.95 | 0 |
| Sponza 126 | 5,744 | 11.29 | 13.79 | 17.00 | 1 |
| Sponza 127 | 5,744 | 11.30 | 13.73 | 14.79 | 0 |

All 11,472 steady [frames and intervals](../build/core127/NativeRuns.csv) in 127 met 16.67 ms. The [one late reference frame](../build/core127/NativeLate.csv) in Sponza included 15.93 ms in presentation. The earlier [126 tests](ComponentEvidence.md#native-sample-timing) had a cluster of longer delays. These results establish repeatability for the tested runs only. They cannot establish that the earlier issue has been fixed.

In 127, 8 of 64 Lightwell startup frames and 9 of 64 Sponza startup frames exceeded budget. The maximums were 48.89 and 93.00 ms respectively. All 48 Lightwell cuts met the target. All 32 Sponza cuts exceeded it. The median Sponza cut took 22.07 ms and the slowest took 24.14 ms. Reported GPU work also exceeded the budget on each of those cuts.

## Managed games at 1080p

[MeasureOrbit](../Tools/MeasureOrbit.ps1) ran nine fresh players with hardware tracing, no validation, four ticks per frame and a pipeline cache reused within each group. Each process submitted 1,200 offscreen frames. A headless replay compared the final matrices at tick 4,800. Both Meridian inputs reached the same digest. The [GPU activity log](../build/core127/meters/ActivityFrames02/Summary.csv) recorded 237 samples, 210 of them during rendering, with no overlapping Cosmic players. The first eight frames count as startup.

| Game | Steady frames | Median | p99 | Worst steady | Late steady | Late startup | Worst including startup |
| --- | ---: | ---: | ---: | ---: | ---: | ---: | ---: |
| [Orbit](../build/core127/meters/OrbitFrames02/summary.csv) | 3,576 | 7.29 ms | 8.60 ms | 11.55 ms | 0 | 2 | 18.05 ms |
| [Meridian from source](../build/core127/meters/MeridianFrames02/summary.csv) | 3,576 | 11.57 ms | 13.03 ms | 16.16 ms | 0 | 3 | 28.55 ms |
| [Meridian from a pack](../build/core127/meters/PackedFrames02/summary.csv) | 3,576 | 11.59 ms | 13.09 ms | 15.53 ms | 0 | 3 | 30.63 ms |

The [combined readings](../build/core127/meters/Frames02-summary.csv) were checked against every timing row. Steady frame times, submission intervals and GPU times all met 16.67 ms. On [startup](../build/core127/meters/Frames02-late.csv), the third submission exceeded 16.67 ms in eight processes. GPU timestamps exceeded the budget on the first frame of all six Meridian processes. These are separate measurements of work that can overlap. They exclude presentation to a display.

All 43,200 gameplay ticks ran without dropped ticks, dropped events, retries or managed allocations inside fixed callbacks. See [Orbit](../build/core127/meters/OrbitFrames02/Orbit-1.log), [Meridian](../build/core127/meters/MeridianFrames02/Meridian-1.log) and [the cooked run](../build/core127/meters/PackedFrames02/Meridian-1.log) for sample logs.

The median content preparation time was 445.83 ms [from source](../build/core127/meters/MeridianFrames02/startup.csv) and 99.90 ms [from a pack](../build/core127/meters/PackedFrames02/startup.csv). Those times cover the loading step before rendering. The cooked pack reduces startup work. The two steady medians differ by 0.023 ms.
