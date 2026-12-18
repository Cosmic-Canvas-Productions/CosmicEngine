# Physics authoring, gameplay and export checks

The [physics guide](ScenePhysics.md), [Balance project](Balance.md) and [Windows export guide](Export.md) describe how to use these features. The measurements below come from local Windows x64 builds. Logs and captures link into the corresponding development and verification folders. The checks use real scene data, script assemblies and solver instances. The Studio checks use offscreen windows and Vulkan where a viewport is required.

## Scene integrity

The scene writer stores a component on a rigid root. The optional [solver](PhysicsEvidence.md) owns motion during play. The native document, command history and C# tools can edit and validate the component with the solver unloaded.

| Check | What the tests exercise |
| --- | --- |
| [Scene round trip](../Tests/SceneBodies.cpp) | Boxes, spheres and capsules, all three motion types, script fields and a paged copy of 4,099 objects. Earlier version 1 and 2 files remain readable. Stale revisions, duplicate targets, illegal poses and invalid field combinations leave the previous scene intact. The test fills all 65,536 body slots and exercises undo at the limit. |
| [Grouping](../Tests/SceneGroups.cpp) | Rotated pivots, reflected and sheared visual children, 1,024 members, 64,000 levels and a branch whose descendants would drift too far. The operation rejects cycles, nested selections and bad transforms before changing any link. Undo and redo retain object IDs and restore world poses. |
| [Failure injection](../Tests/ScriptAllocations.cpp) | Fail allocations during a grouping command, including graph growth. Check recovery and replay of the command history. Bound checks also count heap use during repeated reads. |
| [C interface](../Tests/ScriptBridge.c) | C layout and version checks, body edits, ownership of initial body data, export prerequisites and failure reports with the affected object's persistent ID. |
| [Solver](../build/core140/Native1/Native.xml) | Ten native tests with [Debug coverage](../build/core140/Native2/Native.xml). The solver and the editor share [validation rules](../Engine/Core/BodyRules.hpp). |

All 20 engine tests in the CPU configuration passed in [Release](../build/core146/logs/testReleasecpu7.log), [Debug](../build/core146/logs/testDebugcpu1.log) and [AddressSanitizer](../build/core146/logs/testReleaseasan1.log). These runs exercise the native scene and runtime independently of the GPU. The solver has its own build and test configuration.

## Scripts, command line and agents

In [three plays without scripts](../build/core146/logs/physAuthored1.log), a dynamic sphere traversed a sensor, landed on tick 116 and reached the same final pose digest each time, `2953db2fa3a32641`. The [managed checks](../Tests/Managed/Checks/BodyChecks.cs) also start a game with both script-created and saved bodies. Duplicate registrations and two sources of motion for one body fail play. Stopping restores the clean edit scene. A rotated physics root moved its visual child and undo restored the branch.

The [agent](../Tests/Managed/Checks/BodyClient.cs) ran three command-line probes and 65 MCP calls without a script assembly. Separately, [17 MCP calls](../Tests/Managed/Checks/BoundsChecks.cs) measured a model, replaced the catalog, handled missing bounds, fitted a box, created the physics root, simulated it and restored the scene. The [small two-body example](../build/core147/DropScene2/Result.txt) in the guide uses a different floor and starting height. It reports Y = 1.6846 m on tick 30 and Y = 0.249 m at rest on tick 360.

## Callback allocations

An earlier run occasionally measured 12,336 managed bytes while dispatching callbacks in the first play. The charge occurred after tick 1 and by tick 599. The controller sampled the current thread. It did not attribute the bytes to a particular runtime method. The test is deliberately sensitive to the first play.

Repetition used fresh processes and rotated the order of alternatives. For each comparison, the checks, solver and native runtime DLLs are identical. The CSVs include their SHA-256 digests. Variant 3 is the baseline. Variant 4 prepares script types before starting play. Variants 7 and 8 request aggressive optimization for the managed [dispatcher entry point](../Engine/Scripting/Scripting.cs). The last two implement the same change.

| Runs reporting allocation | Baseline | Dispatcher change | Prepare script types |
| --- | ---: | ---: | ---: |
| [First series](../build/core140/Control1/Results.csv) | 3 / 20 | 0 / 20 | 0 / 20 |
| [Repeat](../build/core140/Control2/Results.csv) | 11 / 32 | 0 / 32 | — |
| [Final source](../build/core140/Control3/Results.csv) | 11 / 32 | 0 / 32 | — |
| Total | 25 / 84 | 0 / 84 | 0 / 20 |

The dispatcher change avoids walking and preparing every script type. The result is consistent with a runtime compilation effect. These data cannot prove the precise cause or rule out a rare recurrence. The separate [gameplay checks](../build/core142/logs/physScripts2.log) also measured 67,200 callbacks with zero managed allocation on the dispatch thread. Startup, native solver storage, background threads and inspector output are outside that measurement.

## The Studio inspector

The [inspector test](https://github.com/Cosmic-Canvas-Productions/CosmicEngine/blob/618496d8ef7be5a54ca1d06ffc0bc0d770ba2c1d/Tests/Managed/StudioChecks/BodyEditorTests.cs) sends real commands through a Studio shell. It checks all three collider overlays, 2,000 clipped line pairs, unrelated and conflicting edits, component removal during a draft, stale fit proposals, selection after grouping and save followed by another load. The [run log](../build/core147/logs/all1.log) includes expected errors, including a rejected negative radius, missing scripts and compiler failures. The tests check the state after each refusal.

| View | What to look for |
| --- | --- |
| [Capsule](../build/core147/Build1/BodyPanel/Capsule.png) | A preview can change collider type before applying the edit. |
| [Committed](../build/core147/Build1/BodyPanel/Committed.png) | A saved solid collider is outlined in mint. |
| [Pivot](../build/core147/Build1/BodyPanel/Pivot.png) | A scaled mesh can keep its own transform under a rigid parent. |
| [Fitted box](../build/core147/Build1/BodyPanel/Fit.png) | A measured box uses the selected axes. |
| [Playing](../build/core147/Build1/BodyPanel/Playing.png) | Live speed and motion are visible during an unscripted play. |

The workshop test starts with a separate copy of the Relay visuals, clears script bindings and adds a floor and a dynamic body. The original [Relay](Relay.md) level still registers its solver objects through C#.

## A complete game made from the template

Balance uses 267 scene objects, six saved bodies, seven script instances and a course controller shared within one play. The controls request tilt or braking. The ball moves through forces and contacts. [The C# controller](../Tests/Managed/StudioChecks/BalanceTests.cs) and [the MCP client](../Tests/Managed/StudioChecks/BalanceAgent.cs) observe the game at 12-tick intervals. Neither writes the ball pose.

| Check | Result |
| --- | --- |
| [Run summary](../build/core147/Build1/Balance/Run.json) | Three points, first observed at ticks 468, 972 and 1,404. The component stopped its clock on tick 1,397. The recorded game continued to tick 1,524. |
| [MCP in Studio](../build/core147/logs/all1.log) | 269 calls. The final 267 transforms matched the C# controller. The game reported the same score and time. The five captured states include [the moving beam](../build/core147/Build1/Balance/Tilt.png) and [the completed course](../build/core147/Build1/Balance/Solved.png). |
| [Extracted Studio kit](../build/core147/Kit1/Balance/Run.json) | The same controller reached the same final state. The [view audit](../build/core147/Sequence1.csv) covers 28 development and kit views across projects and games. |
| [Exported player](../build/core147/Kit1/Balance/Standalone.log) | A [recording](../build/core147/Kit1/Balance/Run.creplay) drove 381 rendered frames and 1,524 fixed ticks. Zero dropped ticks or events. The [1080p result](../build/core147/Kit1/Balance/Standalone.png) agreed with the original [player image](../build/core144/Art5/Solve.png). Final pose digest `0b9f00c0a56f24ff`. |

An early version changed the beam's velocity abruptly enough to launch the ball. The [component](../Templates/Beam.cs.in) now limits angular speed to 32°/s and acceleration to 110°/s². In three stress plays of 10,427 ticks each, the ball center stayed between 0.4268 and 0.4357 m above the local beam origin. Lateral displacement was zero in the measured runs. No callback allocation was recorded on the calling thread. The tests used tilt limits of 4°, 11° and 15°. They also moved a scoring station, exercised restart and rejected ten invalid course edits, including duplicate references, incompatible collision masks, missing markers and overlapping stations.

These checks cover the supplied materials, dimensions, solver settings and input sequences. They cannot establish stability for arbitrary edits. The recorded transform digest is a regression check on this platform. The files retain the input history so a later simulation can be compared at the same tick.

## Publishing a game

The [export guide](Export.md) covers the editor, command line and opt-in MCP tools. The tests compare the exported scene and its dependencies with the state chosen at export. A manifest is a consistency check. It cannot establish the trustworthiness of a game or its author.

- **Live scene.** An [export from a modified document](../Tests/Managed/StudioChecks/ExportTests.cs) includes a rename absent from the source file. The source scene, compiled game identity and undo history survive. The test game needs a separate managed dependency. Only that DLL and the game assembly end up in the Scripts directory. This fixture has 24 files. The simpler [Balance package](../build/core147/Kit1/Balance/Build.json) has 23.
- **Failed publication.** A new folder collision, missing dependency, invalid script schema, compile error, stale scene and changed source all prevent publication. Cancellation is exercised at scene copy, player copy, script build, verification and the final move. The [dialog test](../build/core147/logs/auditui4.log) also cancels a running compiler, exports successfully on a later attempt and undoes the original edit. See [the progress view](../build/core147/Panel4/Compiling.png) and [the result](../build/core147/Panel4/Published.png).
- **Relocation and damage.** After moving the output folder the game still verifies. Flipping one bit in the script dependency, game assembly, scene or display transform causes verification to fail. The same applies to a duplicate manifest key, a path outside the game or an unknown launch field. Restoring the original bytes makes verification pass again.
- **Agent permissions.** A [15-call test](../build/core147/logs/auditagent4.log) checks the absence of export tools by default, a deliberate compiler error, a live scene change and two builds with matching manifest hashes. The client receives a short error and no private compiler line. Full compiler output stays in the local editor. Trusted game code still runs with the local user's privileges.
- **Imported content.** Two [exports of an edited glTF project](../build/core145/logs/exports3.log) produced identical manifests in different folders. The cooked pack matched the installed pack. The independent game matched the original 18 transforms and image on tick 120. [The starter kit check](../Tools/PackageManaged.ps1) repeats this comparison after extraction and relocation.

The player still needs the runtime and dependencies described in [Export](Export.md). The kit is for local use. A second computer, a clean installation, signing, crash recovery and distribution rights need separate acceptance.

## Fitting boxes in large hierarchies

This comparison separates the implementation in the 147 package from later candidates. It measures the C# authoring API on the CPU. Picking, rendering, drawing handles, JSON transport and writing a file are outside the measured commands.

* **145** visits the whole branch on every query. It provides the reference output.
* **146** supplies the code in 147. It caches the last four exact requests and recently used mesh bounds and projects two axes together. Changes of frame or geometry still require a scan.
* **148** builds a spatial index on demand from the second distinct query on a branch with at least 8,192 meshes. It handles a small move by refitting the affected blocks. A rename leaves the index valid. A replacement scene, changed assets, large edit or incompatible history invalidates it.
* **149** partitions the larger scans and index construction into disjoint ranges. This test permits four workers. Each range produces its own result, then the owner combines them in fixed order. The extra blocks make some warm queries slower. On this machine the lower cost of the first fit and first change of orientation justified that trade.

The [driver](../build/core149/BodyStudy/Program.cs) generates a root with one mesh per child, 128 mesh IDs and 256 columns. The plain grid uses half-metre extents. The other cases add rotation, signed nonuniform scales and shear. The scattered case also permutes the spatial order of the children. Only [the native library](../build/core149/BodyBinaries.csv) changes between runs. Four balanced passes give each variant each position once. Each case starts a separate process.

All times below are milliseconds for **262,112 scattered objects**. The first four timing columns give medians. The sample count is per variant. The first three commands follow a move and undo of the root outside timing. The third also follows an untimed world query. The last two include both the move of one child beyond the previous bounds and its undo.

| Command | Samples | 145 | 146 | 148 | 149 | 149 p99 | 149 worst |
| --- | ---: | ---: | ---: | ---: | ---: | ---: | ---: |
| Read the whole branch after changing the root | 48 | 17.112 | 9.056 | 8.665 | 4.502 | 6.299 | 6.299 |
| Fit a box after changing the root | 48 | 35.395 | 28.487 | 8.998 | 4.765 | 7.270 | 7.270 |
| Change axes for the first time | 48 | 16.577 | 14.495 | 23.587 | 6.926 | 8.241 | 8.241 |
| Rotate and recenter repeatedly | 512 | 35.821 | 27.830 | 0.073 | 0.260 | 0.332 | 0.417 |
| Move one child, read the branch and undo | 192 | 17.279 | 6.425 | 0.083 | 0.100 | 0.181 | 0.201 |
| Move one child, refit and undo | 192 | 35.688 | 27.182 | 0.180 | 0.453 | 0.830 | 1.082 |

The following table covers all layouts in 149. The five middle columns are medians, in milliseconds. Turn measures a changing orientation without recentering. Group puts 1,024 selected children under a new physics root and undoes the change.

| Layout | Objects | First fit | Change axes | Turn | Move, refit, undo | Group, undo | Worst change of axes |
| --- | ---: | ---: | ---: | ---: | ---: | ---: | ---: |
| Grid | 65,536 | 0.969 | 1.261 | 0.019 | 0.068 | 0.119 | 1.790 |
| Grid | 262,112 | 4.809 | 6.934 | 0.043 | 0.212 | 0.119 | 8.444 |
| Angled and sheared | 65,536 | 1.072 | 1.422 | 0.022 | 0.056 | 0.119 | 2.382 |
| Angled and sheared | 262,112 | 4.907 | 6.788 | 0.050 | 0.141 | 0.120 | 8.604 |
| Scattered | 65,536 | 1.005 | 1.470 | 0.205 | 0.271 | 0.119 | 2.118 |
| Scattered | 262,112 | 4.765 | 6.926 | 0.264 | 0.453 | 0.120 | 8.241 |

Two of the 33,120 measured branch commands in 149 took more than 8.33 ms. Both were the first change of orientation in a large hierarchy. None took over 16.67 ms. The caller allocated zero managed bytes during these commands. Editor layout and a fresh process startup have separate costs.

The index groups up to 128 meshes in a block. It first revisits blocks that supplied an extreme. It can skip other blocks only when a conservative bound is inside the result so far. A change of origin reuses the last exact projection only when rounding the uncertainty interval outward gives a unique answer on every axis. Otherwise it projects again. This avoids accumulating rounded differences. Arbitrary shears, overlapping geometry or a large edit can still force a scan. The index is not used in play.

The [reference comparisons](../build/core149/BodyPoses.csv) cover 128 moving origins, 128 turning frames, their fitted boxes, a displaced child and the restored world. All four builds agreed. The [native tests](../build/core149/Work/Tests/SceneBounds.cpp) also compare indexed and direct results, cover empty partitions, stale handles and missing metadata and repeat with one, two, four and eight workers. A Debug test exposed an allocation while creating an empty container with a failing allocator. Allocation of the optional index now happens inside the guarded path so the ordinary scan remains available.

## Editing bodies and advancing play

Two more passes per version in the order 149, 146, 146, 149 used 65,536 independent objects for editing. In 149 a single attach and undo took a median 0.5 microseconds. A group of 1,024 took 176.1 microseconds including undo. Both reported zero caller allocations over 1,024 samples each.

Writing all 65,536 authored bodies to a reused memory stream took **40.51 ms** at the median. Preparing and releasing that scene took **65.52 ms**. The respective caller allocations averaged 32 and 112 bytes per operation. These timings exclude disk access and committing the replacement. Large documents still need background work.

For the next table each play warms up for 240 ticks and measures 1,440 individual ticks. Results pool two runs of 149 per case. Each tick includes the project advance and a status query. The last column times a separate bulk read into an existing pose array. The resting spheres touch a floor and go to sleep. The falling spheres have no colliding neighbours. This test leaves out scripts, rendering and sustained contact piles.

| Scene | Median ms | p95 ms | p99 ms | Worst ms | Over 8.33 ms of 2,880 | Pose copy median µs |
| --- | ---: | ---: | ---: | ---: | ---: | ---: |
| 1,024 resting, one floor | 0.038 | 0.045 | 0.063 | 0.183 | 0 | 1.3 |
| 1,024 falling | 0.311 | 0.398 | 0.491 | 0.720 | 0 | 1.1 |
| 4,096 falling | 1.384 | 1.741 | 2.051 | 3.225 | 0 | 4.5 |
| 8,192 falling | 3.278 | 4.495 | 5.553 | 9.111 | 1 | 12.2 |

One of the 11,520 ticks in 149 exceeded the 120 Hz budget. No tick or pose copy allocated managed memory on the calling thread. Both variants restored the initial scene on stop, agreed on all final world digests and reported no scratch or buffer fallback. Native memory and other threads require separate accounting.

The [analysis script](../build/core149/StudySummary.py) checked all **167,936 samples in 116 processes**, [per-run summaries](../build/core149/BodyTrials.csv) and [pooled results](../build/core149/BodyTimes.csv). Percentiles take the nearest rank from the sorted raw samples. The script rechecks the timing runs from their logs, summaries and raw rows. The large generated scene files can be regenerated by the driver.

## Script and edit measurements

[MeasureFields.ps1](../Tools/MeasureFields.ps1) ran five versions of an 8,192-script scene with 65,536 transforms. Each moving parent has six children and a stationary anchor outside its subtree. The test checks the end of each group and the anchor. Only the transform update uses worker threads. The C# script callbacks run sequentially. There is no physics, rendering or network activity in these measurements.

Four separate processes alternated traversal order. After 48 warmup ticks each combination ran 1,200 timed ticks per process. The table shows milliseconds for each [pool of 4,800 ticks](../build/core147/Fields1/simulation.csv).

| Component values | 1 worker median | 1 worker p99 | 1 worker maximum | 4 workers median | 4 workers p99 | 4 workers maximum |
| --- | ---: | ---: | ---: | ---: | ---: | ---: |
| Script defaults | 1.15 | 1.82 | 2.38 | 0.78 | 1.15 | 1.62 |
| Overridden values | 1.14 | 1.74 | 2.38 | 0.78 | 1.12 | 1.61 |
| One shared target | 1.15 | 1.76 | 2.43 | 0.78 | 1.23 | 3.44 |
| Individual targets | 1.22 | 1.94 | 3.16 | 0.87 | 1.55 | 4.04 |
| Links between scripts | 1.15 | 1.73 | 2.66 | 0.79 | 1.31 | 2.01 |

All 48,000 timed ticks met 8.33 ms. The longest took 4.04 ms. During the timed ticks the test recorded zero managed bytes allocated on the calling thread or in a callback and no garbage collections. Opening a scene and starting play are separate costs. Across the ten combinations the median start took 8.48 to 23.72 ms and allocated 524,312 to 542,752 managed bytes.

The [authoring trial](../build/core147/Fields1/authoring.csv) alternated the gain on 1,024 scripts in reverse order. A group is one undoable command. Submitting them separately creates 1,024 commands. In 64 trials the separate calls took a median 3.974 ms. For 8,192 groups the median was 0.350 ms, p99 was 0.620 ms and the slowest took 4.61 ms. Median undo and redo took 0.012 and 0.011 ms. Every one of 256 extra groups with an invalid last entry failed without applying earlier entries.

After warming the command buffers, submission, undo and redo used zero managed bytes on the measured thread. The [private memory readings](../build/core147/Fields1/memory.csv) every 32 groups peaked at 100.24 MiB. They can miss brief peaks. [These tests](../build/core147/logs/fieldMeter1.log) cover local project calls. The MCP client, protocol, server and native memory use have separate costs.

## Native gameplay loop

The [Switchyard probe](../build/core147/Probe04.csv) ran four warmup rounds and 512 measured rounds inside the native game module. The 469,504 measured updates took 1.0 µs at the median, 1.8 µs at the 99th percentile and 83.2 µs at the maximum. No call to the Flecs allocation hooks or C++ allocation operators was recorded during these updates. This isolates the four-cart gameplay loop. The [longer integrated study](SwitchyardEvidence.md#from-c-through-the-scene-graph) includes managed dispatch and scene transforms.

## Native games at 1080p

In the [first comparison](../build/core147/Measured1/Games/summary.csv) and [second comparison](../build/core147/Measured2/Games/summary.csv), 32 processes ran 730 frames each, alternating between milestones 139 and 147. The two versions used identical native executables. See the [binary identities](../build/core147/NativeIdentities.csv). The [first](../build/core147/Measured1/Games/captures.csv) and [second](../build/core147/Measured2/Games/captures.csv) capture sets matched.

Activity counters covered every launch. The [first](../build/core147/Measured1/Coverage.csv) and [second](../build/core147/Measured2/Coverage.csv) series recorded 474 samples with no simultaneous Cosmic games detected. Other processes can still compete for time between readings. Each launch contributes eight startup frames. The remaining frames include six camera changes in Lightwell or four in Sponza. The table gives [pooled steady times](../build/core147/NativeTimings.csv) in milliseconds, excluding both startup and cuts. All p99 values use nearest rank.

| Game | Frames | Median | p99 | Maximum | Late frames | Late intervals | Late GPU |
| --- | ---: | ---: | ---: | ---: | ---: | ---: | ---: |
| Lightwell 139 | 5,728 | 6.75 | 8.21 | 12.01 | 0 | 1 | 0 |
| Lightwell 147 | 5,728 | 6.74 | 8.16 | 9.54 | 0 | 0 | 0 |
| Sponza 139 | 5,744 | 11.16 | 13.55 | 15.92 | 0 | 0 | 0 |
| Sponza 147 | 5,744 | 11.17 | 13.58 | 14.93 | 0 | 0 | 0 |

In 147, 17 of 128 startup frames exceeded 16.67 ms. The longest took 44.40 ms for Lightwell and 84.84 ms for Sponza. All 48 Lightwell cuts met the budget. All 32 Sponza cuts exceeded it, with 32 late GPU readings, a median frame time of 21.67 ms and a maximum of 23.82 ms. See [individual runs](../build/core147/NativeRuns.csv) and [late steady samples](../build/core147/NativeLate.csv). The [earlier intermittent delays](ComponentEvidence.md#native-sample-timing) still need investigation.

## Managed games at 1080p

[MeasureOrbit](../Tools/MeasureOrbit.ps1) ran each configuration three times with hardware tracing, no validation, four ticks per frame and a pipeline cache reused within the group. Switchyard ran 1,080 frames per process. Orbit and Meridian ran 1,200. The first eight frames count as startup. Times in milliseconds measure offscreen work and exclude display latency. Each run checked the player against a headless replay. The [Orbit and Meridian](../build/core147/meters/ActivityFrames02/Summary.csv) and [Switchyard](../build/core147/meters/ActivityYard01/Summary.csv) activity logs had 354 samples, including 314 with active rendering. No simultaneous Cosmic game was detected.

| Game | Steady frames | Median | p99 | Maximum | Late steady | Late startup | Maximum including startup |
| --- | ---: | ---: | ---: | ---: | ---: | ---: | ---: |
| [Orbit](../build/core147/meters/OrbitFrames02/summary.csv) | 3,576 | 7.07 | 8.40 | 11.81 | 0 | 3 | 18.45 |
| [Meridian from source](../build/core147/meters/MeridianFrames02/summary.csv) | 3,576 | 11.56 | 12.97 | 16.68 | 1 | 3 | 29.73 |
| [Meridian from a pack](../build/core147/meters/PackedFrames02/summary.csv) | 3,576 | 11.50 | 12.81 | 14.55 | 0 | 3 | 28.86 |
| [Switchyard from source](../build/core147/meters/YardYard01/summary.csv) | 3,216 | 8.58 | 10.10 | 12.02 | 0 | 0 | 14.87 |
| [Switchyard from a pack](../build/core147/meters/CargoYard01/summary.csv) | 3,216 | 8.52 | 10.12 | 11.33 | 0 | 0 | 16.41 |

Across [Orbit and Meridian](../build/core147/meters/Frames02-summary.csv) and [Switchyard](../build/core147/meters/Yard01-summary.csv), one of 17,160 steady frames and its submission interval exceeded 16.67 ms. All steady GPU readings met that budget. Including startup, ten frames exceeded it. [Orbit and Meridian overruns](../build/core147/meters/Frames02-late.csv)

All six Switchyard runs advanced 4,320 fixed ticks, reporting zero dropped ticks, dropped events, retries or managed callback bytes. All ended at world digest `94125ecafc8b73e9`. The p99 scene time was 0.09 ms with source art and 0.09 ms with a pack. This combines several tasks in the player. The game loop in isolation has different costs.

## Relay at 1080p

The [offscreen player](../build/core147/meters/Relay01/settings.json) ran 16 laps at 1920 × 1080 with hardware ray queries, four fixed ticks per rendered frame and validation off. Each lap replayed 828 ticks and checked the final 126 matrices against the headless simulation. All 13,248 ticks completed without a dropped tick, dropped input event, retry or measured allocation in the managed callbacks. Every replay ended at the expected world digest `e1c28f9184922bb9`.

The [frame data](../build/core147/meters/Relay01-summary.csv) separates the first eight frames of each launch from the remaining 199. The table shows steady times in milliseconds. The last column counts readings above 16.67 ms during startup. The different rows can be late on the same frame.

| Metric | Steady samples | Median | p95 | p99 | Maximum | Late steady | Late startup |
| --- | ---: | ---: | ---: | ---: | ---: | ---: | ---: |
| Frame | 3,184 | 4.94 | 6.10 | 6.33 | 7.33 | 0 | 1 |
| Scene | 3,184 | 0.07 | 0.10 | 0.14 | 0.25 | 0 | 0 |
| Submission interval | 3,184 | 4.94 | 6.11 | 6.33 | 7.34 | 0 | 1 |
| GPU | 3,184 | 4.92 | 6.05 | 6.27 | 7.52 | 0 | 0 |

The longest frame including startup took 18.60 ms. [Individual overruns](../build/core147/meters/Relay01-late.csv) include frame numbers and phases. A [separate activity trace](../build/core147/meters/ActivityRelay01/Summary.csv) recorded 61 samples with 28 during rendering and no simultaneous game detected. Other processes reached 11.43% 3D usage. Sampling can miss short overlaps. These results exclude desktop presentation and the time to initialize graphics.

### Individual steady samples

Across the six [managed player configurations](../build/core147/meters/PlayerLate-audit.csv), [one of 20,344 steady samples](../build/core147/meters/PlayerLate.csv) exceeded 16.67 ms. In Meridian run 3, frame 699 took 16.68 ms, the submission interval 16.68 ms and the GPU work 12.09 ms. CPU wait time accounted for 13.53 ms on that frame. The frame, interval and GPU counters include overlapping work. These readings alone cannot establish the cause.

| Player | Run | Frame | Frame ms | Interval ms | Scene ms | GPU ms |
| --- | ---: | ---: | ---: | ---: | ---: | ---: |
| Meridian | 3 | 699 | 16.68 | 16.68 | 0.02 | 12.09 |
