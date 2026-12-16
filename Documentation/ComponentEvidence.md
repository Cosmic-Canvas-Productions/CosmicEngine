# Milestone 126 · Script component evidence

These checks exercise the Windows x64 Release build, the headless C API, .NET 10 behaviour dispatch, a local MCP client and independently extracted games. [Script components](ScriptComponents.md) explains how to use them. [Overall progress](OverallProgress.md) covers the broader engine. All measurements here are local to one Ryzen 7 5700X and RTX 5070 Ti.

## What authors can do

- An author can declare a stable field number on a C# behaviour, inspect its schema and change its settings on each scene object. The scene stores overrides only. The engine initializes the behaviour, applies its overrides, calls `OnStart` and drives `FixedUpdate`. Playing uses a separate world.
- The [inspector](../Tools/CommandLine/Inspector.cs) and [MCP tools](../Tools/CommandLine/ScriptFieldTools.cs) issue the same project operations. Each opens its own session. One does not see another process's unsaved edits. Authoring a new file requires a fresh destination. Loading a script assembly requires trust in its code.
- The field types are boolean, signed integer, float, three-component vector, scene object reference and UTF-8 text. The object link is a stable ID on disk. A live link can read a target's world pose at the beginning of a callback phase. It cannot grant write access to another object's pose or survive a new play session.
- The [scene contract](Scenes.md#script-overrides) allows 64 values per attachment and 256 total per object. A change to up to 1,024 attachments can be one undo action. The script assembly declares numeric ranges. A changed schema can invalidate old data. The inspector can clear a stale override by numeric ID. There is no automatic conversion of changed schemas.

## Verification

The [Windows x64 run](../build/Windows-126/Verification.md) passed all eight stages. The [full suite](../build/Windows-126/Logs/Tests.log) took 49 minutes and 44 seconds and passed 114 native tests including 89 GPU cases. The native SDK, Lightwell and C# starter have [separate checksums](../build/Cosmic-126/SHA256SUMS.txt). These builds are for local testing.

The [native field cases](../Tests/ScriptFields.cpp) cover strict JSON, value types, cross-object links, copied subtrees, deleted targets, history, undo, redo, failed commands and grouped creation. A document without overrides continues to use version 1. The [example version 2 scene](../build/core126/SceneSample2/Turntable.scene.json) produced [the expected rotation](../build/core126/SceneSample2/Result.json) of 45 degrees in reverse after 120 ticks. A [freshly extracted kit](../build/core126/Manual2/Archive.csv) compiled the [guide example](ScriptComponents.md#write-a-component) in an independent project. The inspector saved [a target, offset and speed](../build/core126/Guide-d1de1e1eb79e4aa69474671af2f07854/Follow.scene.json). The resulting [follower moved 2.5 units](../build/core126/logs/guide126-2.log) in the same interval.

The [C17 test](../Tests/ScriptBridge.c) checks the native boundary and read-only targets. Match version 18 on both sides. The [fault tests](../Tests/ScriptAllocations.cpp) recovered from [255 injected C++ allocation failures](../build/core126/logs/allocations.log) in structural and field edits. Two tests used 8,193 transforms with 1,024 script rows. One also included 1,025 read-only targets. No C++ allocations occurred during 240 ticks and 60 retries in either case. [Debug](../build/core126/logs/testDebug2.log) passed 14 headless tests. [AddressSanitizer](../build/core126/logs/asan3.log) passed five repetitions each of ten scene and content tests. These development runs used the staged source before integration.

The [managed suite](../build/Windows-126/Logs/Managed.log) exercised exact range endpoints, UTF-8 limits, invalid assemblies, 65,536 ticks with object links and play isolation. The [transport test](../Tests/Managed/Checks/FieldChecks.cs) sent two requests with one revision for 1,024 linked attachments. One succeeded, the stale request failed and every pose was checked after undo and redo. Both requests took 34.48 ms together including transport. The local command timings below measure a different path.

The [extracted starter](../build/Windows-126/Logs/Starter.log) verified 63 files and rebuilt the scripts against the packaged API. Its inspector and a separate agent created the same live objects and settings in a [new game](../build/Windows-126/Starter/Created.png) using `Speed=0.75`. A separate [verification log](../build/Windows-126/Starter/Created.log) records the replay. The [client](../Tests/Managed/Checks/McpChecks.cs) verifies advertised tools by exact name, including absence of capabilities that the operator left disabled.

| Server configuration | Tools checked |
| --- | ---: |
| Scene, no assembly or provider | 21 |
| Orbit catalog, no assembly | 23 |
| Orbit catalog, no assembly, previews and copies | 25 |
| Orbit catalog, trusted scripts, previews and copies | 27 |
| Meridian library, no assembly | 27 |
| Meridian library, trusted scripts, previews and copies | 31 |

The equal totals for Orbit with all options and Meridian without gameplay code illustrate why the checks inspect names. The two field-editing commands require registered scripts. Reading stored overrides is available without an assembly. Saving and preview remain operator options.

The [longer starter test](../build/core126/logs/importSoak1.log) ran one external server for 15,108 MCP calls and 409,600 ticks. It accepted 1,024 reloads with 512 texture changes, rejected 1,024 competing requests and refused 256 damaged inputs. The authored pose survived every cycle. The [per-cycle samples](../build/core126/ImportSession-e6f421270c274486af8870e170119de5/Server.csv) cover 15,107 calls before the final check. Median private memory by quarter was 96.1, 91.4, 93.6 and 94.8 MiB. The slowest competing pair took 77.35 ms. This was a headless reliability run, separate from the display tests.

## Images and asset transitions

| Project | Original play | Edited play | Reset or exit |
| --- | --- | --- | --- |
| Orbit | [Forward at tick 60](../build/Windows-126/Starter/Checks/Preview-Play.png) | [Reverse](../build/Windows-126/Starter/Checks/Preview-Reverse.png) | [Undo restores forward](../build/Windows-126/Starter/Checks/Preview-RateUndo.png) |
| Meridian | [Solved at tick 400](../build/Windows-126/Starter/Meridian-3865764fd6ed4fdb907c7efb932fb90e/Solved.png) | [Height 0.98 and reversed](../build/Windows-126/Starter/Meridian-3865764fd6ed4fdb907c7efb932fb90e/Raised.png) | [Stop returns to the authored scene](../build/Windows-126/Starter/Meridian-3865764fd6ed4fdb907c7efb932fb90e/Stopped.png) |

[Orbit checks](../Tests/Managed/Checks/PreviewChecks.cs) and [Meridian checks](../Tests/Managed/Checks/MeridianChecks.cs) compare the actual images with expected equalities and differences. The latter also reads the jewel's pose. Changing only a field can reuse the authored preview. Play changes the transforms and produces a new image.

A [live texture change](../build/Windows-126/Starter/Meridian-3865764fd6ed4fdb907c7efb932fb90e/Edited.log) reached the packaged player on frame 8. It took 43.14 ms of preparation and 0.79 ms to queue 4 MiB of uploads. It reused 13 meshes and 12 materials, decoded two images and baked no lighting charts. The [two-pack replay](../build/Windows-126/Starter/Meridian-3865764fd6ed4fdb907c7efb932fb90e/ReplayEdit.log) matched the result and repeated the same transition [with broken source art](../build/Windows-126/Starter/Meridian-3865764fd6ed4fdb907c7efb932fb90e/ReplayDetached.log). [Frame 1](../build/Windows-126/Starter/Meridian-3865764fd6ed4fdb907c7efb932fb90e/FirstEdit.log) and [frame 100](../build/Windows-126/Starter/Meridian-3865764fd6ed4fdb907c7efb932fb90e/LastEdit.log) exercise the boundaries of a 100-frame run. A [rejected input](../build/Windows-126/Starter/Meridian-3865764fd6ed4fdb907c7efb932fb90e/RejectedSource.log) published no image or timing CSV. These are individual runs with validation. Upload submission time excludes GPU completion.

The [pack to source switch](../build/Windows-126/Starter/Meridian-3865764fd6ed4fdb907c7efb932fb90e/EditedSource.log) took 439 ms on the worker. Source import discards conversion results from a pack even if the embedded source hashes match. A test changed a cooked pixel, recomputed the pack checksum and retained the original source metadata. [Five import runs](../build/core126/logs/cpuImport1.log) verified that the recipe restored the original pixel and that the next source open reused it. With two [editable recipes](../build/Windows-126/Starter/Meridian-3865764fd6ed4fdb907c7efb932fb90e/FirstEdit.log), preparation took 35.57 ms. A switch of a whole model still has a blocking GPU installation cost.

The [raster and ray-query tests](../build/core126/logs/dualGraphics1.log) ran 16 cycles each with synchronization validation. A change of source becomes permanent only after acceptance, even for an identical visual payload. A stale, superseded or malformed replacement leaves the prior source and binding intact. [Controlled two-pack runs](../build/core126/PackPhase1/Replay.csv) also reproduced the original [milestone 125 images](ContentEvidence.md) on frames 4, 7, 7 and 4. The [extracted 126 player](../build/core126/PackPhase2/Replay.csv) then matched all 12 reference captures on frames 1, 4, 7, 8, 13 and 100 in both orders. The [starter guide](../Tools/ManagedKit/README.md#replay-an-art-change) reproduced the [frame 7 result](../build/core126/logs/packGuide126-2.log) from two newly cooked packs. All reached the same world fingerprint, `3270c5628df2935d`. A matching game state alone is insufficient to reproduce a temporal image.

We compared [35 images](../build/core126/managedImages.csv) from the current development build and the extracted kit. All 16 Orbit images and 15 of 19 Meridian images matched directly. The remaining four show the same texture edit and its replays. The live revision landed on frame 7 in the development build and frame 8 in the kit. The two sets of replays intentionally used their own recorded frame. When [grouped by frame](../build/core126/editTimings.csv), every repeated capture has the same SHA-256 and the same game result at tick 400. All 23 images available from the milestone 125 development build also matched their counterparts from the new development build.

## Native sample timing

The [Lightwell and Sponza executables](../build/core126/NativeIdentities.csv) and [eight native assets](../build/core126/assetMatch.csv) match the reference by SHA-256. For these two samples the comparison measures repeatability on this PC. Differences in the distributions cannot be attributed to changed simulation code. The comparison also [checks each image](../build/core126/Measured1/Games/captures.csv).

The [first independent series](../build/core126/Measured1/Games/summary.csv) ran four times per path at 1,920 × 1,080 with 730 frames per launch. [Activity samples](../build/core126/Measured1/Coverage.csv) identified each player and no concurrent Cosmic instances. A sample every half second cannot exclude all other activity. Each trial counts the first eight frames as startup and separates cuts. Each Lightwell trial has 716 steady frames. Each Sponza trial has 718.

All 14 [steady overruns](../build/core126/Measured1/Late.csv) in this series occurred within [one Sponza run](../build/core126/Measured1/Games/Sandbox-after-3.csv). The longest frame took 31.50 ms with a 38.65 ms interval. Within that frame the CPU spent 17.12 ms on surface work and 11.31 ms presenting. Scene preparation took 0.010 ms. The GPU reported 9.76 ms. The GPU work can overlap the CPU. These timings do not establish the reason for the delay.

The [second series](../build/core126/Measured2/Games/summary.csv) repeated the same order and frame count. [GPU activity](../build/core126/Measured2/Coverage.csv) covered all 16 runs. Every steady frame and interval met 16.67 ms this time. The three [comparison images](../build/core126/Measured2/Games/captures.csv) matched again. The combined table uses [all runs](../build/core126/NativeRuns.csv), including the slow one. The p99 uses the nearest rank among the pooled [steady frames](../build/core126/NativeTimings.csv). Times are milliseconds.

| Sample and launch path | Frames | Median | p99 | Maximum | Over 16.67 ms |
| --- | ---: | ---: | ---: | ---: | ---: |
| Lightwell from 125 | 5,728 | 6.77 | 8.34 | 11.49 | 0 |
| Lightwell from 126 | 5,728 | 6.77 | 8.38 | 10.14 | 0 |
| Sponza from 125 | 5,744 | 11.05 | 13.24 | 14.59 | 0 |
| Sponza from 126 | 5,744 | 11.12 | 13.80 | 31.50 | 14 |

On the current launch paths 8 of 64 startup frames per game exceeded the budget. The maximum startup cost was 54.35 ms for Lightwell and 97.15 ms for Sponza. All 48 Lightwell cuts met the budget. All 32 Sponza cuts exceeded it, with a median of 21.11 ms and maximum of 27.75 ms. The same pattern occurred on the reference paths. The 14 [late steady frames and intervals](../build/core126/NativeLate.csv) are a separate issue. The current evidence cannot establish their cause.

## Offscreen games at 1080p

[MeasureOrbit](../Tools/MeasureOrbit.ps1) ran three fresh processes per configuration, each with a 1,200-frame offscreen run, four simulation ticks per frame, hardware tracing, no validation and a pipeline cache reused within that configuration. Each run checked the final matrix fingerprint in an independent headless project. The first eight frames count as startup. The [GPU activity log](../build/core126/meters/ActivityFrames02/Summary.csv) recorded 210 active samples and no overlapping Cosmic players in 235 samples. Other applications can still use the machine.

| Game | Steady median | p99 | Worst steady | Late steady | Late startup | Worst including startup |
| --- | ---: | ---: | ---: | ---: | ---: | ---: |
| [Orbit](../build/core126/meters/OrbitFrames02/summary.csv) | 7.14 ms | 8.27 ms | 9.94 ms | 0 | 1 | 18.45 ms |
| [Meridian from source](../build/core126/meters/MeridianFrames02/summary.csv) | 11.48 ms | 12.84 ms | 14.11 ms | 0 | 3 | 32.81 ms |
| [Meridian from a pack](../build/core126/meters/PackedFrames02/summary.csv) | 11.46 ms | 12.84 ms | 16.75 ms | 1 | 3 | 28.80 ms |

The [combined measurements](../build/core126/meters/Frames02-summary.csv) include frame intervals and GPU times. [Frame 550 of the third packed run](../build/core126/meters/PackedFrames02/Meridian-3.csv) was the only [late steady frame](../build/core126/meters/Frames02-late.csv) out of 10,728. Its CPU frame time was 16.75 ms, submission interval 16.75 ms, scene work 0.024 ms and GPU time 11.40 ms. These measurements overlap and exclude presentation to a display. They do not establish the cause of the delay.

Median CPU preparation took [480 ms for source](../build/core126/meters/MeridianFrames02/startup.csv) and [84 ms for the pack](../build/core126/meters/PackedFrames02/startup.csv). Initialization adds to those costs. Each run completed 4,800 ticks with zero dropped events, dropped ticks, render retries or measured managed callback bytes. All three configurations matched their [milestone 125](ContentEvidence.md#offscreen-gameplay-at-1080p) world fingerprints. The [Meridian source](../build/core126/meters/MeridianFrames02/Meridian-1.log) and [packed assets](../build/core126/meters/PackedFrames02/Meridian-1.log) both ended at `5d1c441b93a8aaa5`. [Orbit](../build/core126/meters/OrbitFrames02/Orbit-1.log) ended at `0086204459666ba8`.

## Script and edit measurements

[MeasureFields.ps1](../Tools/MeasureFields.ps1) runs a fresh process for each repetition and reverses the traversal order on alternating runs. Each scene has 8,192 moving parents, six children per parent and one stationary anchor per group. These are 8,192 scripts and 65,536 transforms. The five configurations must produce the same poses. Every child at the end of a group and every anchor is checked after the trial. Each worker setting measures transform propagation. Behaviour callbacks remain ordered on the thread advancing the simulation.

The [verified build](../build/core126/Fields3/simulation.csv) ran four repetitions, 48 warmup ticks and 1,200 timed ticks per layout and worker count. This gives 4,800 measured ticks in each cell. Times are milliseconds. These measurements exclude rendering, physics and IPC.

| Component values | 1 worker median | 1 worker p99 | 4 workers median | 4 workers p99 | 4 workers maximum |
| --- | ---: | ---: | ---: | ---: | ---: |
| Script defaults | 2.32 | 4.22 | 1.75 | 2.66 | 3.89 |
| Overridden values | 2.37 | 4.33 | 1.67 | 2.71 | 9.41 |
| One shared target | 2.23 | 4.23 | 1.64 | 2.47 | 7.17 |
| Individual targets | 2.62 | 4.78 | 1.80 | 2.63 | 4.22 |
| Links between scripted peers | 2.41 | 4.45 | 1.75 | 2.94 | 3.50 |

All 24,000 one-worker ticks met the 8.33 ms simulation budget. One of the 24,000 four-worker ticks exceeded it. No timed tick reported a managed allocation on the calling thread, a managed allocation inside a callback or a garbage collection. [An earlier development series](../build/core126/Fields2/simulation.csv) recorded one single-worker peer tick at 8.57 ms. A fast p99 does not guarantee every tick finishes on time.

[Group editing](../build/core126/Fields3/authoring.csv) alternated the gain on 1,024 scripts scattered in reverse order across the same scene. One group is one undo action. The 64 equivalent runs of separate calls create 1,024 actions each. Medians were 0.381 ms for a group and 4.492 ms for separate calls. The p99 group time was 0.733 ms with a 7.43 ms maximum. Undo and redo medians were 0.012 and 0.011 ms. These are [local project operations](../build/core126/logs/fieldMeter3.log). The transport test earlier in this report also includes the cost of the MCP client, protocol and server.

Across 8,192 groups the test verified 8,388,608 updates. It also rejected 256 additional groups with an invalid final entry. After warming the reusable command buffers, the managed calling thread allocated zero bytes during successful submission, undo and redo. Native storage for the authored changes and history is separate. [Process samples](../build/core126/Fields3/memory.csv) taken every 32 groups peaked at 97.27 MiB private memory. This sampled maximum can miss shorter peaks.

### First use and binding

- Binding 8,192 behaviours with individual targets originally took [1,310,768 managed bytes](../build/core126/logs/scale1.log) in one four-worker test. Caching typed setters and applying them at startup [reduced this to 538,816](../build/core126/logs/scale2.log). The cost includes the behaviour instances. Schema inspection does not construct them. Platforms without dynamically compiled code use reflection at binding time.
- A [small caller](../build/core126/Probe/Program.cs) observed a 24-byte allocation in the first tick of some large callback loops. Compiling just the loop with `AggressiveOptimization` eliminated allocations inside the callbacks across [66 fresh processes](../build/core126/logs/probe3.log). The test tried scenes with and without links and with different script counts. Production uses the default process settings.
- The [headless call probe](../build/core126/Entry/Program.cs) recorded 48 bytes on the first call to `Project.Advance`, including in an empty scene with no managed callbacks. [Preparing the native import](../build/core126/logs/entry2.log) before the measurement moved that cost outside the call. Preparing only the public managed method did not. This is a one-time cost of first use. Production code does not reflect on compiler-generated names to hide it. Subsequent calls measured zero bytes.
