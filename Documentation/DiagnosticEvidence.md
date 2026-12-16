# Script diagnostics · evidence from milestone 129

**14 December 2026 · Windows x64 Release**

[Read the developer guide](ScriptDiagnostics.md) to use the log. This page records what the tests exercised, including two failures that led to changes. These are local results on the [development machine](OverallProgress.md). Keep the [Windows run](../build/Windows-129/Verification.md) separate from the idle timing passes below.

## Finding a failure after play stops

The test removed a cart before starting Switchyard. Both the [command line](../build/Windows-129/Gameplay/Checks/Rejected.log) and [player](../build/Windows-129/Gameplay/Checks/RejectedPlayer.log) reported **object 1, script 5101, phase Ready, tick 0**. That is the [component](../Samples/Games/Switchyard) which checks whether the board is complete. It failed while starting the game. The command line restored the authored scene without printing a successful result. The player produced no requested capture. The [extracted kit](../build/Windows-129/Logs/Switchyard.log) also exercised valid rounds, resets and logs over three plays. Eight of the 56 messages were warnings.

The [lifecycle checks](../Tests/Managed/Checks/DiagnosticChecks.cs) force exceptions in construction, startup, the second startup pass, simulation, native transform validation and shutdown. Play can start again after rollback. An earlier [burst of 512 failing stops](../build/core129/logs/events3.log) pushed the original update error out of the ring. Cosmic now retains the first 32 cleanup details in each failing phase and counts the rest. [Repeating the burst](../build/core129/logs/events8.log) kept the primary failure. Unrelated later messages can still evict it.

The [agent tests](../build/Windows-129/Logs/Managed.log) exercise independent readers, a reader falling behind, cursors from a different project, stale requests, playback, shutdown and subsequent recovery. Agent reads return a scene revision and independent log cursor. They never advance the game. Access is opt-in. The log lives in the project process, so a client that needs a permanent record must copy it before the process exits.

## Memory and the first call

A [one-byte warning](../build/core129/logs/events7.log) initially allocated 88 bytes even after a longer message at startup. The [formatter](../Engine/Scripting/Diagnostics.cs) now looks for a zero byte first and only rewrites text when necessary. The first warning arrives on tick 360 in the regression test. The next 511 warnings exercise every remaining length through 512 bytes.

[Default runtime](../build/core129/logs/events8.log), [tiered compilation disabled](../build/core129/logs/events9.log), [ReadyToRun disabled](../build/core129/logs/events10.log) and [hardware intrinsics disabled](../build/core129/logs/events11.log) passed. The same processes also checked 65,536 logged ticks and 65,536 page reads with zero measured managed allocations on the calling thread. Dynamic string construction, decoding into strings and the MCP transport have their own costs.

The [native bridge](../Engine/Interop/Runtime.cpp) checks record sizes, destinations and cursor ranges. Each project owns a 256-entry ring once needed. The reader copies small groups into a bounded temporary array before filling the requested page. The [C17 test](../Tests/ScriptBridge.c) covers 8,646 combinations of cursor and capacity. The bridge passed repeated runs in [Release](../build/core129/logs/testReleasecpu7.log), [Debug](../build/core129/logs/testDebugcpu3.log) and [AddressSanitizer](../build/core129/logs/testReleaseasan2.log).

## Cost per simulation tick

The [logging workload](../Tests/Managed/Checks/DiagnosticScale.cs) moves 8,192 scripts and 65,536 transforms. Only the number of writers changes. Each message contains a tick, object ID and position. [Four processes](../Tools/MeasureDiagnostics.ps1) alternate the order of the four cases. Each case warms up for 24 ticks, then measures 1,200 calls that read the revision and advance one tick. The budget at 120 Hz is 8.33 ms.

The [isolated build](../build/core129/CostsClean1/writes.csv) stayed within budget when zero, one or 64 components wrote per tick. When all 8,192 wrote on every tick, five of 4,800 calls exceeded the budget. The maximum was 9.98 ms. The high-volume run writes more than the history can hold in a single tick. Use observations for continuous values.

[Integrated build](../build/core129/Costs4/writes.csv) · 4,800 ticks per row

| Writers per tick | Records | Median ms | p99 ms | Maximum ms | Over budget |
| ---: | ---: | ---: | ---: | ---: | ---: |
| 0 | 0 | 0.998 | 1.508 | 2.097 | 0 |
| 1 | 4,800 | 1.076 | 1.678 | 2.944 | 0 |
| 64 | 307,200 | 1.125 | 1.857 | 5.888 | 0 |
| 8,192 | 39,321,600 | 2.665 | 5.755 | 11.296 | 7 |

All seven overruns above came from the case where every script logged on every tick. The other cases completed 14,400 calls within budget. The write trials recorded zero managed bytes on the calling thread and zero generation-zero collections during measurement. Each process checked record counts, final transforms and restoration after stop.

## Reading a page

The old reader initialized temporary storage for a whole page even when no messages were available. The [earlier](../build/core129/CostsBase3/reads.csv) and [revised](../build/core129/CostsClean1/reads.csv) trials each made 1,572,864 calls. With capacity 32 and no pending entries, the median fell from 0.282 to 0.092 microseconds. Reading one record with capacity one went from 0.316 to 0.120 microseconds. Copying all 32 fell from 1.189 to 1.060 microseconds. These are separate builds. The formatter also changed between them.

Each sample is the mean of 512 calls. The table gives percentiles across those batch means. It cannot measure the worst delay of a single read. Each case has 262,144 calls with the same cursor to isolate copying and bridge overhead.

[Integrated reads](../build/core129/Costs4/reads.csv) · microseconds per call

| Capacity | Records copied | Median | p99 | Maximum |
| ---: | ---: | ---: | ---: | ---: |
| 0 | 0 | 0.120 | 0.201 | 0.239 |
| 1 | 1 | 0.164 | 0.207 | 0.253 |
| 16 | 16 | 0.562 | 0.997 | 1.392 |
| 32 | 0 | 0.101 | 0.153 | 0.241 |
| 32 | 1 | 0.112 | 0.214 | 0.409 |
| 32 | 32 | 1.273 | 1.953 | 2.720 |

The [independent audit](../build/core129/CheckLogs.py) checks the source traces and recomputes the summary statistics. See [binaries](../build/core129/Costs4/inputs.csv) and [one complete trace](../build/core129/Costs4/run-1.json).

## Existing workloads

## Script and edit measurements

[MeasureFields.ps1](../Tools/MeasureFields.ps1) ran five versions of an 8,192-script scene with 65,536 transforms. Each moving parent has six children and a stationary anchor outside its subtree. The test checks the end of each group and the anchor. Only the transform update uses worker threads. The C# script callbacks run sequentially. There is no physics, rendering or network activity in these measurements.

Four separate processes alternated traversal order. After 48 warmup ticks each combination ran 1,200 timed ticks per process. The table shows milliseconds for each [pool of 4,800 ticks](../build/core129/Fields1/simulation.csv).

| Component values | 1 worker median | 1 worker p99 | 1 worker maximum | 4 workers median | 4 workers p99 | 4 workers maximum |
| --- | ---: | ---: | ---: | ---: | ---: | ---: |
| Script defaults | 1.24 | 2.18 | 3.67 | 0.89 | 1.44 | 4.97 |
| Overridden values | 1.22 | 2.02 | 3.12 | 0.91 | 1.41 | 2.08 |
| One shared target | 1.23 | 2.06 | 3.26 | 0.90 | 1.51 | 2.36 |
| Individual targets | 1.32 | 2.32 | 5.38 | 0.98 | 1.66 | 2.45 |
| Links between scripts | 1.23 | 2.12 | 3.94 | 0.91 | 1.59 | 2.12 |

All 48,000 timed ticks met 8.33 ms. The longest took 5.38 ms. During the timed ticks the test recorded zero managed bytes allocated on the calling thread or in a callback and no garbage collections. Opening a scene and starting play are separate costs. Across the ten combinations the median start took 8.85 to 22.38 ms and allocated 524,312 to 542,752 managed bytes.

The [authoring trial](../build/core129/Fields1/authoring.csv) alternated the gain on 1,024 scripts in reverse order. A group is one undoable command. Submitting them separately creates 1,024 commands. In 64 trials the separate calls took a median 4.494 ms. For 8,192 groups the median was 0.357 ms, p99 was 0.682 ms and the slowest took 6.92 ms. Median undo and redo took 0.013 and 0.012 ms. Every one of 256 extra groups with an invalid last entry failed without applying earlier entries.

After warming the command buffers, submission, undo and redo used zero managed bytes on the measured thread. The [private memory readings](../build/core129/Fields1/memory.csv) every 32 groups peaked at 98.48 MiB. They can miss brief peaks. [These tests](../build/core129/logs/fieldMeter1.log) cover local project calls. The MCP client, protocol, server and native memory use have separate costs.

## Native games at 1080p

In the [first comparison](../build/core129/Measured1/Games/summary.csv) and [second comparison](../build/core129/Measured2/Games/summary.csv), 32 processes ran 730 frames each, alternating between milestones 128 and 129. Both native executables changed. See the [binary identities](../build/core129/NativeIdentities.csv). The [first](../build/core129/Measured1/Games/captures.csv) and [second](../build/core129/Measured2/Games/captures.csv) capture sets matched.

Activity counters covered every launch. The [first](../build/core129/Measured1/Coverage.csv) and [second](../build/core129/Measured2/Coverage.csv) series recorded 473 samples with no simultaneous Cosmic games detected. Other processes can still compete for time between readings. Each launch contributes eight startup frames. The remaining frames include six camera changes in Lightwell or four in Sponza. The table gives [pooled steady times](../build/core129/NativeTimings.csv) in milliseconds, excluding both startup and cuts. All p99 values use nearest rank.

| Game | Frames | Median | p99 | Maximum | Late frames | Late intervals | Late GPU |
| --- | ---: | ---: | ---: | ---: | ---: | ---: | ---: |
| Lightwell 128 | 5,728 | 6.73 | 8.16 | 12.44 | 0 | 0 | 0 |
| Lightwell 129 | 5,728 | 6.71 | 8.24 | 9.57 | 0 | 0 | 0 |
| Sponza 128 | 5,744 | 10.97 | 13.23 | 15.20 | 0 | 0 | 0 |
| Sponza 129 | 5,744 | 11.01 | 13.32 | 17.29 | 2 | 2 | 0 |

In 129, 17 of 128 startup frames exceeded 16.67 ms. The longest took 51.19 ms for Lightwell and 89.92 ms for Sponza. All 48 Lightwell cuts stayed within budget. All 32 Sponza cuts exceeded it, with 32 late GPU readings, a median frame time of 21.01 ms and a maximum of 22.30 ms. See [individual runs](../build/core129/NativeRuns.csv) and [late steady samples](../build/core129/NativeLate.csv). The [earlier intermittent delays](ComponentEvidence.md#native-sample-timing) still need investigation.

The [two late steady frames](../build/core129/NativeLate.csv) occurred during the second series in the Sponza candidate. Frame 249 of run two took 16.89 ms with 15.67 ms in presentation. Frame 688 of run seven took 17.29 ms with 16.61 ms in presentation. Neither GPU time exceeded the target. During the same two series the reference build had no steady misses. The measurements do not establish why the presentation calls took longer.

The [separate Switchyard module run](../build/core129/Probe04.csv) completed 512 rounds and 469,504 measured ticks. Its median was 1.1 microseconds, p99 was 2.1 microseconds and the longest tick took 107.6 microseconds. The [allocation check](../build/core128/CheckModule.py) found no recorded Flecs heap calls or C++ `new` allocations. This test excludes managed gameplay, rendering and presentation.

## Managed games at 1080p

[MeasureOrbit](../Tools/MeasureOrbit.ps1) ran each configuration three times with hardware tracing, no validation, four ticks per frame and a pipeline cache reused within the group. Switchyard ran 1,080 frames per process. Orbit and Meridian ran 1,200. The first eight frames count as startup. Times in milliseconds measure offscreen work and exclude display latency. Each run checked the player against a headless replay. The [Orbit and Meridian](../build/core129/meters/ActivityFrames02/Summary.csv) and [Switchyard](../build/core129/meters/ActivityYard01/Summary.csv) activity logs had 349 samples, including 304 with active rendering. No simultaneous Cosmic game was detected.

| Game | Steady frames | Median | p99 | Maximum | Late steady | Late startup | Maximum including startup |
| --- | ---: | ---: | ---: | ---: | ---: | ---: | ---: |
| [Orbit](../build/core129/meters/OrbitFrames02/summary.csv) | 3,576 | 7.00 | 8.07 | 14.69 | 0 | 1 | 17.97 |
| [Meridian from source](../build/core129/meters/MeridianFrames02/summary.csv) | 3,576 | 10.98 | 12.59 | 17.90 | 1 | 3 | 26.94 |
| [Meridian from a pack](../build/core129/meters/PackedFrames02/summary.csv) | 3,576 | 11.01 | 12.43 | 15.03 | 0 | 3 | 27.95 |
| [Switchyard from source](../build/core129/meters/YardYard01/summary.csv) | 3,216 | 8.35 | 10.14 | 13.03 | 0 | 0 | 15.79 |
| [Switchyard from a pack](../build/core129/meters/CargoYard01/summary.csv) | 3,216 | 8.38 | 10.17 | 12.03 | 0 | 0 | 16.13 |

Across [Orbit and Meridian](../build/core129/meters/Frames02-summary.csv) and [Switchyard](../build/core129/meters/Yard01-summary.csv), one of 17,160 steady frames, one steady submission interval and no steady GPU measurements exceeded 16.67 ms. Eight frames exceeded the budget including startup. [Orbit and Meridian overruns](../build/core129/meters/Frames02-late.csv)

The late frame was [frame 47 in Meridian’s second run](../build/core129/meters/MeridianFrames02/Meridian-2.csv). It took 17.90 ms on the CPU. Preparing surfaces took 9.80 ms, compared with 2.76 ms on frame 46 and 3.02 ms on frame 48. Scene execution took 0.043 ms. The GPU reading was 10.77 ms. The [player log](../build/core129/meters/MeridianFrames02/Meridian-2.log) lists no retries or dropped ticks or events. The trace locates the delay without establishing its cause.

All six Switchyard runs advanced 4,320 fixed ticks, reporting zero dropped ticks, dropped events, retries or managed callback bytes. All ended at world digest `94125ecafc8b73e9`. The p99 scene time was 0.12 ms with source art and 0.11 ms with a pack. This combines several tasks in the player. The game loop in isolation has different costs.
