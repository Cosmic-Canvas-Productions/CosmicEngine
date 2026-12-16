# Switchyard checks and measurements

Switchyard tests a single engine-owned game loop with C# controls, a native Flecs simulation and a published 3D scene. The [game guide](Switchyard.md) covers play and rebuilding the sample. This page separates simulation costs, rendering and tool overhead. All results are local to Windows x64 on a Ryzen 7 5700X and an RTX 5070 Ti.

## What the tests can establish

The [native simulation](../Samples/Switchyard/Switchyard.cpp) creates and retires ECS entities for individual shipments. Cosmic retains scene identity and owns the fixed clock. Every tick the native module supplies an immutable 256-byte frame to the [C# components](../Samples/Games/Switchyard/Components.cs). The game maps active actors to a small pool of reusable presentation objects. Flecs handles stay inside the game DLL.

The [tests](../Samples/Switchyard/Tests.cpp) use a separate timetable to predict the state. Every cart must enter its branch exactly once at twice the dispatch period and arrive at four periods. At a shared boundary a departure, a branch choice and a new arrival can fall on one tick. A round ends after 15 periods. Every actor has an ID above the range where a JSON number can represent every integer exactly. The scene and agent APIs keep persistent IDs as decimal strings.

| Test | Result | Evidence |
| --- | --- | --- |
| Native simulation | Sequential and concurrent worlds matched the schedule across order changes, resets, invalid input and checkpoint restores. A separate C17 client restored a running game. | [Native tests](../build/Windows-128/Gameplay/Native.xml) · [C client](../Samples/Switchyard/Client.c) |
| Repeatability | The four native checks passed three times each in Release and under AddressSanitizer. | [Release](../build/core128/logs/rebuild1.log) · [AddressSanitizer](../build/core128/logs/rebuild2.log) |
| C# integration | All 12,435 ticks of six schedules, 30 consecutive rounds totaling 64,800 ticks, 65,536 held ticks, parallel projects and invalid boards passed. | [Gameplay run](../build/Windows-128/Logs/Gameplay.log) · [Checks](../Tests/Managed/Checks/SwitchyardChecks.cs) |
| Art | Regeneration reproduced the seven files. The model has 28 meshes, 138 primitives, 20 materials and three textures. There are 80,170 triangles in the meshes and 135,396 after instancing. | [Generator](../Tools/SwitchyardSource/Yard.cs) · [Geometry audit](../build/core128/CheckArt.py) · [Results](../build/core128/logs/art6.log) |
| Agent | A client solved the standard and express rounds using live component observations. A centered switch earned 4/12. Only deliveries 3, 6, 9 and 11 were correct. | [Client](../Tests/Managed/Checks/SwitchyardAgent.cs) · [Completed board](../build/Windows-128/Switchyard/Checks/Complete.png) · [Neutral route](../build/Windows-128/Switchyard/Checks/Neutral.png) |
| Packaged game | All 56 files survived extraction. The rebuilt scripts reproduced the solution and seven replay positions. A physical-key event injected through SDL dispatched the first cart at tick 14. | [Package log](../build/Windows-128/Logs/Switchyard.log) · [Ledger](../build/Windows-128/Switchyard/Checks/Result.json) · [Keyboard log](../build/Windows-128/Switchyard/Checks/Keyboard.log) |

## What a successful round means

The independent C# timetable and the player’s scripted input produced the same recording. Source and cooked libraries produced identical final images at 960 × 540 and the same digest of all 129 world matrices, `94125ecafc8b73e9`. The neutral round ended at `d3766cde52f2f219`. A transform digest alone cannot prove the delivery history or future gameplay. The tests also compare live phase, route, score, countdown, active carts and the bit mask of correct deliveries.

MCP preview checks include a cache hit on the unchanged board, a new render after eviction and a cache hit after replay. The response always carries the requesting session’s current revision. Ending play restores all authored poses. Agent commands stay inside their own server session.

## Using the packages

The [ready-to-play archive](../build/Cosmic-128/Switchyard-Windows-x64.zip) and the [C# starter](../build/Cosmic-128/Cosmic-Managed-Windows-x64.zip) went through the ten [Windows checks](../build/Windows-128/Verification.md). The [comparison](../build/core128/Windows.csv) matched 14 files, including three recordings, ten images and the world digest. The ledger also matched across the [development](../build/Windows-128/Gameplay/Checks/Result.json) and [extracted](../build/Windows-128/Switchyard/Checks/Result.json) games after excluding session-specific data.

The [game guide](Switchyard.md) was tested against the archive in a path containing spaces, an ampersand and a Greek letter. At tick 287 the branch was one tick away. The next branch became due 144 ticks later. The first point appeared at tick 576. The [last observation](../build/core128/logs/User2.log) confirmed the full score and exact world matrices at tick 2,160. The [Travel example](ScriptComponents.md#read-live-component-state) also built from the extracted starter and [reported](../build/core128/logs/travel2.log) a distance of 2.25 metres at tick 60 and 9 metres at tick 240.

## One agent session

One [stdio server](../build/core128/logs/server5.log) handled 104,113 requests, 2,892 rounds and 7,808,400 ticks. Two passes covered every combination of period 60 through 300 and pattern 0 through 5. The client played every schedule correctly once and introduced a single wrong direction on its second trial. The [independent audit](../build/core128/CheckServer.py) verified every [delivery mask, score and tick count](../build/core128/Server5.csv). All 12 possible miss positions were exercised.

Each round included competing writes and a read that raced the accepted step. Exactly one write succeeded in each race. The reader got 1,534 early answers and 1,358 revision errors. Play stopped with the original authored state each time.

The first, second, third and last quarters had median private memory readings of 93.00, 93.83, 93.64 and 97.71 MiB. The highest sampled value was 98.29 MiB. Handle count went from 253 to 264 and reached 273. Total time per round had a median of 33.80 ms and p99 of 141.90 ms. This includes many protocol requests and the full round of simulation. Other verification work ran concurrently. These numbers describe the session and cannot establish isolated latency or a bound on memory.

## Native simulation

The [simulation test](../build/core128/Work/build/pilot/Testing/Temporary/LastTest.log) compared 1,229,170 ticks with a separate timetable. Six concurrent sessions agreed with another 396,918 ticks. The [sanitized build](../build/core128/Work/build/asan/Testing/Temporary/LastTest.log) ran the same checks.

Before storage preparation, [the first rounds](../build/core128/Work/build/pilot/Probe01.csv) recorded 23 Flecs allocator calls. During startup the module now creates all supported cart locations, runs the pipeline and empties the yard before accepting input. The [repeat](../build/core128/Work/build/pilot/Probe02.csv) recorded no Flecs allocator calls or C++ allocations through operator new. The [test probe](../Samples/Switchyard/Probe.cpp) installs allocation counters only in its own executable.

A [longer measurement](../build/core128/Probe04.csv) ran four warmup rounds and 512 measured rounds. The [audit](../build/core128/CheckModule.py) checked each tick, stage and allocation counter. No monitored allocations occurred, even during warmup. The time below covers the native module call, excluding C# work, the rest of the scene and rendering. At this scale, clock resolution and measurement overhead affect individual readings.

| Stage | Measured ticks | Median in µs | p99 in µs | Maximum in µs |
| --- | ---: | ---: | ---: | ---: |
| Idle | 8,192 | 0.1 | 0.3 | 0.5 |
| Moving carts | 453,120 | 1.1 | 2.3 | 203.7 |
| Dispatch, branch or delivery | 7,680 | 2.0 | 5.1 | 28.3 |
| Reset | 512 | 0.8 | 2.1 | 20.1 |
| All steps | 469,504 | 1.1 | 2.5 | 203.7 |

## From C# through the scene graph

The [extracted C# game](../build/core128/logs/soak3.log) used the express recording in a headless project. The [audit](../build/core128/CheckRounds.py) covers 1,024 measured rounds and eight warmup rounds. Each round plays 2,160 ticks and ends with all 12 deliveries correct. The solved digest was `94125ecafc8b73e9` and the restored edit digest was `9d426c4d9b80c73e`. No ticks exceeded the 120 Hz budget.

| Operation | Measured calls | Median in µs | p99 in µs | Maximum in µs |
| --- | ---: | ---: | ---: | ---: |
| Begin play | 1,024 | 1,680.95 | 3,201.5 | 3,726.2 |
| First tick | 1,024 | 6.0 | 16.8 | 44.3 |
| Every 144th tick | 15,360 | 4.3 | 10.7 | 31.5 |
| All ticks | 2,211,840 | 3.0 | 6.2 | 1,123.0 |
| End play | 1,024 | 464.55 | 1,320.5 | 1,671.6 |

The [full trace](../build/core128/Rounds3.json) includes the first initialization, which took 58.60 ms and allocated 25,968 managed bytes. The median for later starts was 2,784 bytes. The tick loop showed zero managed bytes on the calling thread and in callbacks, even in warmup, and no collections. Private memory sampled every 32 rounds peaked at 88.55 MiB and finished at 87.54 MiB. Managed memory increased by 6,672 bytes between the first and last samples. These readings do not bound peak memory between samples.

This includes the C# components, the native game call and updates to the 129 scene objects. The native-only test changes the period to 60 ticks and also times idle and reset. The two distributions cannot be subtracted to estimate interop cost.

## Script and edit measurements

[MeasureFields.ps1](../Tools/MeasureFields.ps1) ran five versions of an 8,192-script scene with 65,536 transforms. Each moving parent has six children and a stationary anchor outside its subtree. The test checks the end of each group and the anchor. Only the transform update uses worker threads. The C# script callbacks run sequentially. There is no physics, rendering or network activity in these measurements.

Four separate processes alternated traversal order. After 48 warmup ticks each combination ran 1,200 timed ticks per process. The table shows milliseconds for each [pool of 4,800 ticks](../build/core128/Fields1/simulation.csv).

| Component values | 1 worker median | 1 worker p99 | 1 worker maximum | 4 workers median | 4 workers p99 | 4 workers maximum |
| --- | ---: | ---: | ---: | ---: | ---: | ---: |
| Script defaults | 1.55 | 2.59 | 4.70 | 1.18 | 1.81 | 13.02 |
| Overridden values | 1.53 | 2.48 | 4.09 | 1.13 | 1.81 | 3.36 |
| One shared target | 1.59 | 2.40 | 10.93 | 1.13 | 1.68 | 3.68 |
| Individual targets | 1.70 | 2.41 | 4.01 | 1.25 | 1.78 | 5.52 |
| Links between scripts | 1.67 | 2.30 | 13.67 | 1.20 | 2.35 | 3.27 |

Four of 48,000 ticks exceeded 8.33 ms. Three misses used one worker and one used four workers. The longest took 13.67 ms. The [previous run](SimulationEvidence.md#script-and-edit-measurements) had no misses. The change in tail latency warrants a repeat with process scheduling data. During the timed ticks the test recorded zero managed bytes allocated on the calling thread or in a callback and no garbage collections. Opening a scene and starting play are separate costs. Across the ten combinations the median start took 10.55 to 29.35 ms and allocated 524,312 to 542,752 managed bytes.

The [authoring trial](../build/core128/Fields1/authoring.csv) alternated the gain on 1,024 scripts in reverse order. A group is one undoable command. Submitting them separately creates 1,024 commands. In 64 trials the separate calls took a median 4.277 ms. For 8,192 groups the median was 0.391 ms, p99 was 0.863 ms and the slowest took 8.07 ms. Median undo and redo took 0.012 and 0.011 ms. Every one of 256 extra groups with an invalid last entry failed without applying earlier entries.

After warming the command buffers, submission, undo and redo used zero managed bytes on the measured thread. The [private memory readings](../build/core128/Fields1/memory.csv) every 32 groups peaked at 97.24 MiB. They can miss brief peaks. [These tests](../build/core128/logs/fieldMeter1.log) cover local project calls. The MCP client, protocol, server and native memory use have separate costs.

## Native games at 1080p

In the [first comparison](../build/core128/Measured1/Games/summary.csv) and [second comparison](../build/core128/Measured2/Games/summary.csv), 32 processes ran 730 frames each, alternating between milestones 127 and 128. The two versions used identical native executables. See the [binary identities](../build/core128/NativeIdentities.csv). The [first](../build/core128/Measured1/Games/captures.csv) and [second](../build/core128/Measured2/Games/captures.csv) capture sets matched.

Activity counters covered every launch. The [first](../build/core128/Measured1/Coverage.csv) and [second](../build/core128/Measured2/Coverage.csv) series recorded 477 samples inside timed launches. The [first](../build/core128/Measured1/Summary.csv) and [second](../build/core128/Measured2/Summary.csv) activity logs had 619 samples in total. Neither detected simultaneous Cosmic games. Other processes can still compete for time between readings. Each launch contributes eight startup frames. The remaining frames include six camera changes in Lightwell or four in Sponza. The table gives [pooled steady times](../build/core128/NativeTimings.csv) in milliseconds, excluding both startup and cuts. All p99 values use nearest rank.

| Game | Frames | Median | p99 | Maximum | Late frames | Late intervals | Late GPU |
| --- | ---: | ---: | ---: | ---: | ---: | ---: | ---: |
| Lightwell 127 | 5,728 | 6.70 | 7.98 | 14.63 | 0 | 0 | 0 |
| Lightwell 128 | 5,728 | 6.69 | 8.02 | 9.51 | 0 | 0 | 0 |
| Sponza 127 | 5,744 | 11.07 | 13.31 | 14.65 | 0 | 0 | 0 |
| Sponza 128 | 5,744 | 11.04 | 13.43 | 14.64 | 0 | 0 | 0 |

In 128, 17 of 128 startup frames exceeded 16.67 ms. The longest took 49.60 ms for Lightwell and 88.27 ms for Sponza. All 48 Lightwell cuts met the budget. All 32 Sponza cuts exceeded it, with 32 late GPU readings, a median frame time of 21.28 ms and a maximum of 22.57 ms. See [individual runs](../build/core128/NativeRuns.csv). The [earlier intermittent delays](ComponentEvidence.md#native-sample-timing) still need investigation.

## Managed games at 1080p

[MeasureOrbit](../Tools/MeasureOrbit.ps1) ran each configuration three times with hardware tracing, no validation, four ticks per frame and a pipeline cache reused within the group. Switchyard ran 1,080 frames per process. Orbit and Meridian ran 1,200. The first eight frames count as startup. Times in milliseconds measure offscreen work and exclude display latency. Each run checked the player against a headless replay. The [Orbit and Meridian](../build/core128/meters/ActivityFrames02/Summary.csv) and [Switchyard](../build/core128/meters/ActivityYard01/Summary.csv) activity logs had 351 samples, including 304 with active rendering. No simultaneous Cosmic game was detected.

| Game | Steady frames | Median | p99 | Maximum | Late steady | Late startup | Maximum including startup |
| --- | ---: | ---: | ---: | ---: | ---: | ---: | ---: |
| [Orbit](../build/core128/meters/OrbitFrames02/summary.csv) | 3,576 | 6.98 | 7.85 | 11.06 | 0 | 0 | 16.37 |
| [Meridian from source](../build/core128/meters/MeridianFrames02/summary.csv) | 3,576 | 10.99 | 12.54 | 32.72 | 1 | 3 | 32.72 |
| [Meridian from a pack](../build/core128/meters/PackedFrames02/summary.csv) | 3,576 | 10.98 | 12.57 | 13.98 | 0 | 4 | 28.97 |
| [Switchyard from source](../build/core128/meters/YardYard01/summary.csv) | 3,216 | 8.22 | 9.64 | 11.97 | 0 | 0 | 15.95 |
| [Switchyard from a pack](../build/core128/meters/CargoYard01/summary.csv) | 3,216 | 8.25 | 9.65 | 10.96 | 0 | 1 | 17.31 |

Across [Orbit and Meridian](../build/core128/meters/Frames02-summary.csv) and [Switchyard](../build/core128/meters/Yard01-summary.csv), one of 17,160 steady frames and its corresponding submission interval exceeded 16.67 ms. All steady GPU readings met the budget. Eight more frames exceeded budget during startup. [Orbit and Meridian overruns](../build/core128/meters/Frames02-late.csv) · [Switchyard overruns](../build/core128/meters/Yard01-late.csv)

[Meridian frame 463](../build/core128/meters/MeridianFrames02/Meridian-3.csv) in the third source run took 32.72 ms. The player recorded 0.035 ms for scene work, 26.96 ms waiting on the CPU and 10.63 ms of GPU work. These measurements overlap. The next frame took 3.28 ms with only 0.013 ms in the wait. The [player log](../build/core128/meters/MeridianFrames02/Meridian-3.log) recorded no dropped ticks or events and no retries. This narrows the point of delay but leaves the cause open.

All six Switchyard runs advanced 4,320 fixed ticks, reporting zero dropped ticks, dropped events, retries or managed callback bytes. All ended at world digest `94125ecafc8b73e9`. The p99 scene time was 0.10 ms with source art and 0.11 ms with a pack. This combines several tasks in the player. The game loop in isolation has different costs.

## Scope of the result

This is a small delivered game with at most four moving carts. The Flecs world runs on the game thread, and the checkpoint is specific to the timetable. The [larger gameplay benchmarks](GameplayEvidence.md) cover different workloads and still show slow updates during structural changes. A reusable gameplay ECS needs separate tests for persistent identities, save migrations, high actor counts, script lifetimes, memory pressure and physical interaction. The SDK and other games still build without Flecs.
