# Reusable bodies and large simulations

[Marble Rack](BodyPools.md) is a small example of the same operations measured here. C# scripts can suspend or resume a body during play without replacing a handle. A suspended body keeps its place in the saved hierarchy. It has no contacts and cannot be hit by physics queries. Its geometry remains visible.

## Membership and rollback

[Scene validation](../Engine/Physics/Validation.hpp) requires a suspended body to start without linear or angular velocity. [Studio](StudioSuspension.png) clears those velocities when applying the setting. The [play inspector](StudioParked.png) distinguishes a parked body from one resting in the solver. [Editor tests](https://github.com/Cosmic-Canvas-Productions/CosmicEngine/blob/618496d8ef7be5a54ca1d06ffc0bc0d770ba2c1d/Tests/Managed/StudioChecks/BodyEditorTests.cs) cover changes on each motion type, independent edits, conflicting changes, selection and undo.

The [solver](../Engine/Physics/Physics.cpp) validates a batch and its proposed membership before modifying the live world. A transition has to be the first command for its slot. A resumed dynamic body can receive an impulse immediately. A kinematic target must wait until the following tick. Rejected inputs drop the staged changes, so a native caller can retry with the previous stamp. During gameplay an unhandled failure aborts that play session and preserves the authored world.

The solver removes departing bodies as a group, installs the new poses and adds the entering bodies in a batch. It wakes nearby sleepers when a support disappears or a new shape enters their bounds. It also checks for lost contacts when the other body was asleep. Repeated remove and add cycles can fragment the broad phase. The solver reserves extra headroom and periodically rebuilds its search structure between batches.

- [Native checks](../Engine/Physics/Tests.cpp) include invalid sequences, retry, a sleeping support, 160 sensor cycles, contact order, a C API client and one- and four-worker runs. The [probe](../Engine/Physics/Probe.cpp) measures native allocations including Jolt's allocation hooks. [Three recorded passes](../build/core203/Probe6/LastTest.log) include 4,096 bodies changing membership together, a moving reserve of 32 and a dormant reserve.
- [Managed checks](../build/core203/logs/playBodies3.log) exercised 3,612 ticks, stale handles, rollback and an MCP client. The [later reader test](../build/core206/logs/playBodies4.log) used nine layouts and 432 ticks to check that script reads of moving roots, children and independent targets stayed current. The [comparison tool](../Tools/TestPhysicsRows.ps1) checks every tick of [eight native and managed workloads](../build/core206/Comparison3/Results.csv).
- The [sample](../Samples/Games/MarbleRack/Rack.cs) switched between two marbles for 200 turns. An [independent agent](../build/core206/logs/testRack4.log) changed the launch height, kept both object references, undid the edit and recovered from an invalid start. A [recording and replay](../build/core206/RackTest1/Views.csv) reproduced the final image and world `0318901864dc4825` at tick 236.

## Moving only changed poses

1. The [native API](../Engine/Physics/Physics.h) still offers a complete pose array. The alternative step updates a caller-owned array that was initialized when opening this world. Slots are returned in increasing order. The caller must provide enough storage for a completely active world. The native tests compare both paths byte for byte with shuffled IDs, bitset boundaries and wake and sleep transitions. They also reject a stale tick and overlapping outputs. See [Release](../build/core204/Native3/Native.xml), [Debug](../build/core204/Native4/Native.xml) and [AddressSanitizer](../build/core204/logs/testReleasedynamicsAsan1.log).
2. An activation callback marks bodies that may have moved. The solver collects those flags after worker completion. A body can publish its last movement as it goes to sleep. Explicit membership changes mark their slots as well. The [managed world](../Engine/Scripting/PhysicsWorld.cs) refreshes changed poses. A script that also owns a body still has its writes checked against the solver's last pose.
3. [Script dispatch](../Engine/Interop/ScriptWorld.cpp) offers a change mask when at least 64 writable body rows have no script and they account for at least a quarter of all writable rows. The C# side opts in explicitly. Script owners remain in the update set. Read-only targets remain fresh. Other edits to the graph invalidate reuse, and failed calls cannot silently reuse uncommitted output. [Native tests](../Tests/ScriptAllocations.cpp) exercise invalid masks and retry. All 29 tests passed twice in [Release](../build/core206/logs/testReleasecpu2.log) and [AddressSanitizer](../build/core206/logs/testReleaseasan2.log).

A fast tick is possible when a script owns the reserve and most bodies do no work. Giving each body a script still requires calling each script. Buffer capacity, the number of scene objects and solver memory are separate costs.

## The first log entry

A fresh process sometimes allocated 12,336 managed bytes while entering a physics callback. [Earlier preparation](PrefabEvidence.md#physics-startup) reduced the frequency. Changing the code layout exposed it again. The same pose digest was produced in both cases. Restarting until one launch passed would have hidden the problem.

The [instrumented development build](../build/core204/Probe1/Allocation.cpp) collected allocation sizes and managed return addresses for these test processes. In five affected runs the allocation was an integer array. The [return address](../build/core204/Trace1/Run1.log) in the first contact handler followed the call to the managed journal writer. This identifies the call site in the tested runtime. It does not establish which internal runtime component allocated that array. The profiler was confined to the launched tests.

The [dispatcher](../Engine/Scripting/Scripting.cs) now prepares the journal entry method during startup when dynamic code is compiled. The tests still execute the actual first log, contact callbacks, simulation and replay. No sample is excluded for an allocation on the first tick. The [independent audit](../build/core205/CheckPhysics.py) checked recorded output and module hashes. See the [audit log](../build/core205/logs/auditManaged2.log).

| Runtime | Fresh processes | With allocation tracing | Scope |
| --- | ---: | ---: | --- |
| 205 | 170 | 42 | Journal preparation |
| Early 206 | 112 | 16 | Journal preparation and sparse scene rows |

Each process ran four complete 16,800-tick plays, with additional tests of concurrent worlds. None of those measured callbacks allocated. This evidence concerns the test components on the local .NET runtime. Other scripts, methods and runtimes need their own checks. Creating the world and binding handlers still allocates.

## Sparse and dense updates

The [study](../build/core206/PhysicsStudy.py) ran 198 new Release processes. Eleven layouts each have six implementations and three repetitions. Every repetition randomizes launch order from a fixed seed. The table pools 1,260 timed ticks per implementation and layout after 180 warmup ticks per launch. The 120 Hz budget is 8.33 ms. The native probe times the solver step. The [C# driver](../Tests/Managed/Checks/PhysicsScale.cs) advances the project one tick at a time, including callbacks, physics and transform changes. The two drivers are different workloads. Neither renders a frame.

The C# test uses a second play to hash every pose and contact without putting that loop in the timed interval. It checks the final world against the timed play and restores the authored scene. The study also compares the active count, contact count and cumulative pose and contact digest for every step with the native driver. All 118,800 trace steps matched the corresponding reference for their layout. The one-worker and four-worker variants produced the same sequence. None of these runs recorded a managed allocation in the measured callbacks or timing loop, a collection in the timed interval, or a call to the monitored C++ and Jolt heap allocators within a native step.

[Input hashes](../build/core206/Racks1/Inputs.csv) · [Individual runs](../build/core206/Racks1/Timings.csv) · [Pooled results](../build/core206/Racks1/Summary.csv) · [Output hashes](../build/core206/Racks1/Outputs.csv)

The first six time columns are medians in milliseconds. **Native** and **C#** are build 203. **Full** is the revised solver in build 204 with complete output. **Delta** is the same solver returning changed slots. **Poses** is the C# path with that output. **Rows** also skips unchanged scene rows in build 206. The last three columns apply to Rows. The counts exclude the floor. All layouts use one worker except those marked ×4 and the mixed group, which uses two.

| Bodies | Native | Full | Delta | C# | Poses | Rows | p99 | Maximum | Late |
| --- | ---: | ---: | ---: | ---: | ---: | ---: | ---: | ---: | ---: |
| 512 rolling | 0.3200 | 0.3195 | 0.3246 | 0.3611 | 0.3613 | 0.3621 | 0.6152 | 1.3118 | 0 |
| 512 rolling ×4 | 0.2170 | 0.2121 | 0.2112 | 0.2764 | 0.2731 | 0.2586 | 0.3739 | 0.5484 | 0 |
| 2,048 at rest | 0.0078 | 0.0029 | 0.0010 | 0.1378 | 0.1099 | 0.1130 | 0.1656 | 0.2120 | 0 |
| 256 stacked ×4 | 0.1413 | 0.1438 | 0.1439 | 0.1658 | 0.1678 | 0.1658 | 0.2607 | 0.5557 | 0 |
| 512 mixed ×2 | 0.1652 | 0.1677 | 0.1692 | 0.2576 | 0.2625 | 0.2563 | 0.4061 | 0.5434 | 0 |
| 4,096 together | 1.3497 | 1.2880 | 1.4100 | 1.8155 | 1.7451 | 1.9016 | 3.1635 | 3.4537 | 0 |
| 16,384 parked | 0.1033 | 0.0506 | 0.0014 | 1.0854 | 0.5733 | 0.0023 | 0.0048 | 0.0110 | 0 |
| 32 of 1,033 ×4 | 0.0445 | 0.0450 | 0.0413 | 0.1134 | 0.0970 | 0.0641 | 0.1227 | 0.3826 | 0 |
| 32 of 16,384 | 0.1198 | 0.0727 | 0.0228 | 1.0229 | 0.6079 | 0.0314 | 0.0587 | 0.1112 | 0 |
| 32 of 65,535 | 1.0662 | 0.2507 | 0.0351 | 4.8419 | 2.8992 | 0.0336 | 0.0588 | 0.0980 | 0 |
| 32 of 65,535 ×4 | 1.1366 | 0.2996 | 0.0601 | 5.3041 | 2.8392 | 0.0626 | 0.1024 | 0.5472 | 0 |

For the 65,535-slot reserve with one worker, the median fell from 4.8419 to 0.0336 ms. Across the three runs the final medians were between 0.0331 and 0.0346 ms. Full publication would write 39,321,600 poses per 600 steps including the floor. Delta publication wrote 38,368. With four workers the final median was 0.0626 ms. The smaller single-thread workload did better here. Rolling 512 active bodies benefited from parallel solving.

All 13,860 timed C# ticks in the final column met budget. The earlier C# version went over on 11 ticks in the two largest reserves. Build 204 still had one late tick there. Whole-group transitions present a different tradeoff. At 4,096 bodies, Rows took 1.90 ms at the median compared with 1.82 ms in the original path. The range of the three Rows medians was 1.67 to 2.11 ms. Sparse tracking is extra work when almost everything changes.

### Cost before the first tick

In the largest one-worker scenes, opening the C# project took 174 to 192 ms, then starting play took **7.06 to 7.56 seconds**. The separate native probe opened the solver in about 40 ms. The exercise uses deliberate 64-bit object IDs of the form `i × 0x100000001`. This is a challenging input for ID lookups. The [run table](../build/core206/Racks1/Timings.csv) keeps those startup costs separate. The highest recorded solver scratch peak in the reserve was roughly 128 MiB.

### More active bodies and visual children

The [additional study](../build/core206/LoadStudy.py) increases the population, keeps three repetitions, warms 180 ticks and times 240 ticks per launch. Across 108 launches all 45,360 compared steps agreed on the digests, active counts and events. Each C# scene checks its final transforms and restores the authored world. The one-worker and four-worker rolling and whole-group cases agreed at every step. The table uses the same columns and units as above.

[Inputs](../build/core206/Large1/Inputs.csv) · [Trial results](../build/core206/Large1/Timings.csv) · [Summary](../build/core206/Large1/Summary.csv) · [Outputs](../build/core206/Large1/Outputs.csv)

| Bodies | Native | Full | Delta | C# | Poses | Rows | p99 | Maximum | Late |
| --- | ---: | ---: | ---: | ---: | ---: | ---: | ---: | ---: | ---: |
| 8,192 rolling | 6.5992 | 6.2664 | 6.3124 | 7.2488 | 7.4876 | 7.0889 | 12.1700 | 28.6777 | 150 |
| 8,192 rolling ×4 | 3.2428 | 3.4419 | 3.2677 | 3.8691 | 3.9934 | 3.9284 | 5.4884 | 9.1859 | 2 |
| 16,384 together | 6.9347 | 7.1458 | 7.2242 | 8.8778 | 8.9771 | 8.8202 | 22.0062 | 30.6768 | 382 |
| 16,384 together ×4 | 5.6935 | 6.0907 | 6.0587 | 7.9356 | 7.4396 | 7.3545 | 12.5493 | 18.4192 | 199 |
| 16,384 at rest ×4 | 0.1069 | 0.0522 | 0.0015 | 1.2117 | 0.9292 | 1.0370 | 1.9781 | 2.4283 | 0 |
| 4,095 × 63 children ×4 | 0.0724 | 0.0615 | 0.0552 | 0.4273 | 0.3659 | 0.1780 | 0.3184 | 0.4326 | 0 |

On build 206, 733 of 4,320 measured C# ticks exceeded 8.33 ms. The case with 4,095 body roots and 63 visual children apiece has 262,082 scene objects including the controller and floor. Only 32 of those roots are in rotation. The larger rolling case attaches a script and a visual child to each of 8,192 moving bodies. The group transition case adds and removes 16,384 bodies together on alternating ticks. These test different costs from simply storing a world of the same size.

The [4,096-body split](../build/core206/Racks1/Transitions.csv) and [16,384-body split](../build/core206/Large1/Transitions.csv) separate odd ticks that resume and impulse the entire group from even ticks that suspend it. Both studies warm for an even number of ticks. Each phase has 630 or 360 timed samples per path, respectively.

| C# with changed rows | Resume median | Suspend median | Late resumes | Late suspensions |
| --- | ---: | ---: | ---: | ---: |
| 4,096 with one worker | 2.37 ms | 1.03 ms | 0 | 0 |
| 16,384 with one worker | 10.22 ms | 4.80 ms | 360 | 22 |
| 16,384 with four workers | 8.45 ms | 4.58 ms | 198 | 1 |

The whole-group test has substantial spikes. Adding every body and simulating it in the same step missed more often than removing the group. With four workers, the median native step alone took 7.21 ms on an insertion tick and 3.31 ms on a removal tick. These intervals include solver work and pose collection. They do not identify the cost of a single Jolt function.

## Windows game publication

The first full Windows check stopped at the [final directory move](../build/core206/FirstWindows/Logs/Studio.log). The operating system denied access to the private export folder. The same test passed on its own and in the second run. The [second Windows check](../build/core206/SecondWindows/Logs/StudioKit.log) stopped later during an export over MCP. The tool correctly withheld the compiler log, but that transcript did not identify which phase failed. It cannot establish that the two failures had the same cause.

The [five source changes](../build/core206/ExportFix.csv) add a bounded retry for Windows access and sharing failures, local check diagnostics and regression coverage. [CommitBuild](../Tools/Authoring/Projects/GameExport.cs) waits at most six times, from 16 to 512 ms for a total of 1,008 ms of scheduled delays. Time spent hashing files and waiting for the OS is additional. The delay and file checks stay outside the scene lock. Each retry checks the original build manifest, the bytes it listed, the project inputs, the revision and the destination. A successful export still publishes by renaming a sibling directory. The operation must never replace a user folder.

The [regression test](../Tests/Managed/StudioChecks/ExportTests.cs) holds a file open inside that directory, including a case where the reader allows delete sharing. It checks eventual success after the handle closes, a permanent lock, cancellation, an intervening edit, changed sources and modifications to both the manifest and a script DLL. The [isolated run](../build/core251/logs/auditExport1.log) passed. In check mode an MCP error now reports the failed phase and numeric result on standard error. The [agent run](../build/core252/logs/auditExportAgent1.log) confirmed that a deliberate compiler failure did not expose a private source line. Two valid builds had the same manifest.

## Reproduction and limits

The tests run on the Windows x64 development machine, a Ryzen 7 5700X. The scripts use an existing local build of Jolt 5.7.0. They run processes consecutively and record executable hashes before and after the measurements. The [first run log](../build/core206/logs/studyRacks1.log) and [larger run log](../build/core206/logs/studyLarge1.log) show launch order. Windows scheduling and CPU frequency can still vary. Compare distributions and keep outliers in the results.

These changes keep a fixed set of allocated bodies and a stable scene hierarchy. They do not implement object spawning or destruction. The tests cover these exact settings, shapes, scripts, worker counts and initial conditions. Agreement on one PC does not imply deterministic physics on another CPU, cross-platform save compatibility, or a full rendered frame within budget.

## Script and edit measurements

[MeasureFields.ps1](../Tools/MeasureFields.ps1) ran five versions of an 8,192-script scene with 65,536 transforms. Each moving parent has six children and a stationary anchor outside its subtree. The test checks the end of each group and the anchor. Only the transform update uses worker threads. The C# script callbacks run sequentially. There is no physics, rendering or network activity in these measurements.

Four separate processes alternated traversal order. After 48 warmup ticks each combination ran 1,200 timed ticks per process. The table shows milliseconds for each [pool of 4,800 ticks](../build/core206/Fields1/simulation.csv).

| Component values | 1 worker median | 1 worker p99 | 1 worker maximum | 4 workers median | 4 workers p99 | 4 workers maximum |
| --- | ---: | ---: | ---: | ---: | ---: | ---: |
| Script defaults | 1.31 | 2.39 | 4.25 | 1.03 | 1.53 | 2.14 |
| Overridden values | 1.26 | 2.02 | 2.95 | 0.96 | 1.47 | 16.03 |
| One shared target | 1.30 | 2.24 | 3.84 | 1.04 | 1.54 | 2.59 |
| Individual targets | 1.45 | 2.44 | 6.86 | 1.12 | 1.64 | 2.82 |
| Links between scripts | 1.26 | 1.98 | 2.75 | 1.01 | 1.60 | 2.62 |

1 of 48,000 ticks exceeded 8.33 ms. The longest took 16.03 ms. During the timed ticks the test recorded zero managed bytes allocated on the calling thread or in a callback and no garbage collections. Opening a scene and starting play are separate costs. Across the ten combinations the median start took 5.66 to 23.95 ms and allocated 524,312 to 542,752 managed bytes.

The [authoring trial](../build/core206/Fields1/authoring.csv) alternated the gain on 1,024 scripts in reverse order. A group is one undoable command. Submitting them separately creates 1,024 commands. In 64 trials the separate calls took a median 4.093 ms. For 8,192 groups the median was 0.361 ms, p99 was 0.671 ms and the slowest took 4.08 ms. Median undo and redo took 0.013 and 0.012 ms. Every one of 256 extra groups with an invalid last entry failed without applying earlier entries.

After warming the command buffers, submission, undo and redo used zero managed bytes on the measured thread. The [private memory readings](../build/core206/Fields1/memory.csv) every 32 groups peaked at 100.90 MiB. They can miss brief peaks. [These tests](../build/core206/logs/fieldMeter1.log) cover local project calls. The MCP client, protocol, server and native memory use have separate costs.

## Native gameplay loop

The [Switchyard probe](../build/core206/Probe04.csv) ran four warmup rounds and 512 measured rounds inside the native game module. The 469,504 measured updates took 1.1 µs at the median, 2.2 µs at the 99th percentile and 135.9 µs at the maximum. No call to the Flecs allocation hooks or C++ allocation operators was recorded during these updates. This isolates the four-cart gameplay loop. The [longer integrated study](SwitchyardEvidence.md#from-c-through-the-scene-graph) includes managed dispatch and scene transforms.

## Native games at 1080p

In the [first comparison](../build/core206/Measured1/Games/summary.csv) and [second comparison](../build/core206/Measured2/Games/summary.csv), 32 processes ran 730 frames each, alternating between milestones 202 and 206. The two versions used identical native executables. See the [binary identities](../build/core206/NativeIdentities.csv). The [first](../build/core206/Measured1/Games/captures.csv) and [second](../build/core206/Measured2/Games/captures.csv) capture sets matched.

Activity counters covered every launch. The [first](../build/core206/Measured1/Coverage.csv) and [second](../build/core206/Measured2/Coverage.csv) series recorded 477 samples with no simultaneous Cosmic games detected. Other processes can still compete for time between readings. Each launch contributes eight startup frames. The remaining frames include six camera changes in Lightwell or four in Sponza. The table gives [pooled steady times](../build/core206/NativeTimings.csv) in milliseconds, excluding both startup and cuts. All p99 values use nearest rank.

| Game | Frames | Median | p99 | Maximum | Late frames | Late intervals | Late GPU |
| --- | ---: | ---: | ---: | ---: | ---: | ---: | ---: |
| Lightwell 202 | 5,728 | 6.77 | 8.11 | 11.00 | 0 | 0 | 0 |
| Lightwell 206 | 5,728 | 6.73 | 8.12 | 16.20 | 0 | 0 | 0 |
| Sponza 202 | 5,744 | 11.08 | 13.29 | 21.15 | 1 | 1 | 0 |
| Sponza 206 | 5,744 | 11.10 | 13.39 | 31.11 | 3 | 3 | 0 |

All three slow steady frames in the new Sponza run occurred together. [Frames 89 to 91](../build/core206/Measured1/Late.csv) used 31.11, 17.65 and 20.84 ms while GPU times stayed under 10.5 ms. The [repeat](../build/core206/Measured2/Phases.csv) reached at most 14.39 ms in steady play. The logs do not identify a single cause.

In 206, 16 of 128 startup frames exceeded 16.67 ms. The longest took 47.84 ms for Lightwell and 104.19 ms for Sponza. Lightwell exceeded budget on 0 of 48 cuts. Sponza exceeded it on 32 of 32, with 32 late GPU readings, a median frame time of 21.37 ms and a maximum of 23.40 ms. See [individual runs](../build/core206/NativeRuns.csv) and [late steady samples](../build/core206/NativeLate.csv). The [earlier intermittent delays](ComponentEvidence.md#native-sample-timing) still need investigation.

## Managed games at 1080p

[MeasureOrbit](../Tools/MeasureOrbit.ps1) ran each configuration three times with hardware tracing, no validation, four ticks per frame and a pipeline cache reused within the group. Switchyard ran 1,080 frames per process. Orbit and Meridian ran 1,200. The first eight frames count as startup. Times in milliseconds measure offscreen work and exclude display latency. Each run checked the player against a headless replay. The [Orbit and Meridian](../build/core206/meters/ActivityFrames02/Summary.csv) and [Switchyard](../build/core206/meters/ActivityYard01/Summary.csv) activity logs had 354 samples, including 309 with active rendering. No simultaneous Cosmic game was detected.

| Game | Steady frames | Median | p99 | Maximum | Late steady | Late startup | Maximum including startup |
| --- | ---: | ---: | ---: | ---: | ---: | ---: | ---: |
| [Orbit](../build/core206/meters/OrbitFrames02/summary.csv) | 3,576 | 7.19 | 8.23 | 9.86 | 0 | 3 | 17.01 |
| [Meridian from source](../build/core206/meters/MeridianFrames02/summary.csv) | 3,576 | 11.36 | 12.75 | 17.64 | 1 | 3 | 28.82 |
| [Meridian from a pack](../build/core206/meters/PackedFrames02/summary.csv) | 3,576 | 11.32 | 12.57 | 16.50 | 0 | 3 | 28.75 |
| [Switchyard from source](../build/core206/meters/YardYard01/summary.csv) | 3,216 | 8.46 | 9.89 | 12.11 | 0 | 0 | 15.10 |
| [Switchyard from a pack](../build/core206/meters/CargoYard01/summary.csv) | 3,216 | 8.54 | 10.02 | 14.78 | 0 | 2 | 17.74 |

Across [Orbit and Meridian](../build/core206/meters/Frames02-summary.csv) and [Switchyard](../build/core206/meters/Yard01-summary.csv), 1 of 17,160 steady frames, 1 steady submission intervals and 0 steady GPU measurements exceeded 16.67 ms. 12 frames exceeded the budget including startup. [Orbit and Meridian overruns](../build/core206/meters/Frames02-late.csv) · [Switchyard overruns](../build/core206/meters/Yard01-late.csv)

All six Switchyard runs advanced 4,320 fixed ticks, reporting zero dropped ticks, dropped events, retries or managed callback bytes. All ended at world digest `94125ecafc8b73e9`. The p99 scene time was 0.09 ms with source art and 0.09 ms with a pack. This combines several tasks in the player. The game loop in isolation has different costs.

## Relay at 1080p

The [offscreen player](../build/core206/meters/Relay01/settings.json) ran 16 laps at 1920 × 1080 with hardware ray queries, four fixed ticks per rendered frame and validation off. Each lap replayed 828 ticks and checked the final 126 matrices against the headless simulation. All 13,248 ticks completed without a dropped tick, dropped input event, retry or measured allocation in the managed callbacks. Every replay ended at the expected world digest `e1c28f9184922bb9`.

The [frame data](../build/core206/meters/Relay01-summary.csv) separates the first eight frames of each launch from the remaining 199. The table shows steady times in milliseconds. The last column counts readings above 16.67 ms during startup. The different rows can be late on the same frame.

| Metric | Steady samples | Median | p95 | p99 | Maximum | Late steady | Late startup |
| --- | ---: | ---: | ---: | ---: | ---: | ---: | ---: |
| Frame | 3,184 | 5.16 | 6.08 | 6.37 | 7.79 | 0 | 0 |
| Scene | 3,184 | 0.08 | 0.14 | 0.17 | 0.94 | 0 | 0 |
| Submission interval | 3,184 | 5.16 | 6.08 | 6.38 | 7.79 | 0 | 0 |
| GPU | 3,184 | 5.15 | 6.01 | 6.27 | 6.87 | 0 | 0 |

The longest frame including startup took 14.54 ms. A [separate activity trace](../build/core206/meters/ActivityRelay01/Summary.csv) recorded 66 samples with 31 during rendering and no simultaneous game detected. Other processes reached 6.04% 3D usage. Sampling can miss short overlaps. These results exclude desktop presentation and the time to initialize graphics.

### Individual steady samples

Across the six [managed player configurations](../build/core206/meters/PlayerLate-audit.csv), [one of 20,344 steady samples](../build/core206/meters/PlayerLate.csv) exceeded 16.67 ms. In Meridian run 3, frame 645 took 17.64 ms, the submission interval 17.64 ms and the GPU work 11.52 ms. The frame, interval and GPU counters include overlapping work. These readings alone cannot establish the cause.

| Player | Run | Frame | Frame ms | Interval ms | Scene ms | GPU ms |
| --- | ---: | ---: | ---: | ---: | ---: | ---: |
| Meridian | 3 | 645 | 17.64 | 17.64 | 0.02 | 11.52 |
