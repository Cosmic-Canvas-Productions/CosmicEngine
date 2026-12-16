# Physics and Relay · evidence from milestone 131

**14 December 2026 · Windows x64 Release**

The [physics module](Physics.md) runs only for projects that register bodies. The engine advances it once per fixed tick. [Relay](Relay.md) exercises the path from input through C# and Jolt to visible poses and live game state. These checks cover one Windows machine, a Ryzen 7 5700X and an RTX 5070 Ti.

## Try the game and repeat a lap

[The playable project](../Samples/Games/Relay) uses 126 scene objects, 27 C# instances, a dynamic sphere, the course and two moving gates. A [closed-loop driver](../Tests/Managed/Checks/RelayChecks.cs) reads the target, position and velocity every 12 ticks. It sends ordinary movement inputs through the same game API. It never writes poses or scores. Entering the six target sensors in order completes the course.

| Pad | 1 | 2 | 3 | 4 | 5 | 6 |
| --- | ---: | ---: | ---: | ---: | ---: | ---: |
| [First activation tick](../build/Windows-131/Relay/Lap.json) | 101 | 212 | 318 | 455 | 561 | 699 |

The marble hit a gate twice. The six-pad lap took 699 ticks or 5.825 s at 120 Hz. The recorded sequence includes the final steering interval and another 120 ticks for braking. At tick 828, the [player](../build/Windows-131/Relay/Recorded.log) and independent headless run agreed on all 126 world matrices. The world digest was `e1c28f9184922bb9`. The client replayed it with one, two, four and eight solver workers. It also checked that requesting a new lap clears the score, elapsed ticks and gate count.

A second [client](../Tests/Managed/Checks/RelayAgent.cs) used an MCP connection to drive the same course. It exercised deletion of a required pad, a failed play, reading the error, undo and replay. The [extracted C# starter](../build/Windows-131/Logs/Starter.log) rebuilt the game. [The comparison](../build/core131/WindowsRelay.csv) checks the fresh recordings and images against the development build.

## Native correctness

- The [C17 consumer](../Engine/Physics/Client.c) stepped a world for 481 ticks, checked contact orientation, applied an impulse and queried a closest hit. Separate [mechanics tests](../Engine/Physics/Tests.cpp) verified 720 analytic free-fall steps, forces, torque, inertia and the kinematic hold path.
- Reversing the input order and varying the worker count between one, two and four preserved the same state and contact histories for 512 spheres and for stacks of 512 boxes. Six simultaneously created worlds agreed. One call won each of 64 races to step the same world. These checks cover particular scenes on this machine. A different CPU, compiler or solver version may produce different results.
- The [native suite](../build/Windows-131/Physics/Native.xml) also checks input validation, atomic command batches, sensors, sleeping contacts, ray batches, continuous collision, stale world and tick stamps, scratch fallback accounting and overflow. A solver failure prevents use of the damaged world. No partial pose or contact page is published.
- The ten tests also passed in [Debug](../build/core131/Native10/Native.xml), [standalone Release](../build/core131/Native11/Native.xml) and [AddressSanitizer](../build/core131/logs/testReleasememory15.log). The [module build](../Engine/Physics/CMakeLists.txt) requests deterministic math and disables optional CPU instructions above the Windows x64 baseline. The [Jolt 5.7.0 release](https://github.com/jrouwe/JoltPhysics/releases/tag/v5.7.0) is pinned by archive hash.

## Defects the tests caught

**Sinking at rest.** A [drop test](../build/core131/logs/testReleasedynamics14.log) put 72 small spheres, boxes and capsules on the floor. The original contact tolerance allowed 20 mm of penetration. Reducing the tolerance to 1 mm brought the largest resting penetration in [the repeated test](../build/core131/Native11/Native.xml) to 1.008 mm or less. All 72 bodies slept. The result covers the tested sizes and substeps.

**Extra landings on wake.** A [C# jump test](../build/core131/logs/callbacks4.log) counted 56 landings for 28 jumps. A sleeping pair could disappear from solver callbacks even while still touching. The [contact tracker](../Engine/Physics/Collision.hpp) now checks whether these pairs still overlap before ending the contact. The [repeat](../build/core131/logs/callbacks16.log) counted 28 landings, 28 sensor entries and 28 exits over 16,800 ticks with each tested setting. All 23 injected failures restored edit state. A bad native command identified both the issuing component and the target. Six projects completed 48 plays and 11,520 additional ticks with the same final pose digest.

**Allocations during simulation.** In an [early probe](../build/core131/logs/testReleasedynamics4.log), 256 rolling bodies caused zero C++ `new` calls but 839 Jolt allocations totaling 2,145,284 bytes in 420 steps. Temporary arrays for spatial updates and lazy job storage needed separate accounting. A later [4,096-box trace](../build/core131/Timing2/stack-4096-1-1.csv) exposed a further 32,832-byte allocation at tick 162. The [per-world buffers](../Engine/Physics/StepBuffers.hpp) now reserve reusable blocks and spatial index pages, and the host prepares job storage at startup. The [repeat trace](../build/core131/Probe12.csv) kept the same active counts, contacts and digests for 660 steps. The [probe report](../build/core131/logs/probe12.log) recorded zero C++ and Jolt heap calls during those steps.

**Scratch capacity.** An [earlier run](../build/core131/logs/probe10.log) exhausted temporary solver memory. The [sized workload](../build/core131/logs/probe11.log) finished 220 steps with 4,096 rolling bodies on four workers without spilling. The default scratch size for small worlds remains 4 MiB. Size large worlds explicitly. The module reports any upstream allocations and fallbacks so a high-water test can detect them.

**Sphere and box contacts.** Profiling rolling spheres showed repeated work in the general convex collision path. The [specialized test](../Engine/Physics/SphereBox.hpp) computes closest points against the core of a rounded box. It handles interior points, reversed shape order, filtering and optional support faces. [6,144 rotated cases](../build/core131/logs/narrow1.log) checked 4,608 contact manifolds as well as separation. This changes contact arithmetic. Rebuild reference recordings before comparing different algorithms.

## A 120 Hz tick under load

A simulation tick has 8.33 ms. The [native probe](../Engine/Physics/Probe.cpp) times commands, stepping and pose and contact queries. The [C# project](../Tests/Managed/Checks/PhysicsScale.cs) uses a controller, one component on each body and 15 extra child transforms per dynamic body. The project includes native physics. Subtracting these measurements would not isolate script execution. Neither path draws a frame.

Three workloads cover moving spheres that reverse impulse direction every 120 ticks, boxes stacked four high with sleep disabled and spheres allowed to sleep. Each uses a static floor. The largest project drives 4,096 dynamic bodies and 65,538 transforms. Solver workers vary from one to eight. The project permits four scene workers.

Each of the [72 native runs](../build/core131/Timing8/Runs.csv) and [72 project runs](../build/core131/TimedManaged8/Runs.csv) includes 180 warm-up steps and 480 timed steps. The run order reverses on the second pass. A separate managed pass compares every pose and contact digest, active count and transition count, including warm-up. The [independent audit](../build/core131/CheckPhysics.py) matched all 47,520 step records in [nine cases](../build/core131/Digests8.csv) across worker counts and repeats. It found no counted C++ or Jolt heap calls in the native step, no scratch spill and no managed allocations on the measured thread during the timed project steps.

The [raw summary](../build/core131/Timings8.csv) pools 960 timed ticks per row for each host. Times are milliseconds. The p99 uses nearest rank. Late counts use the exact 120 Hz budget. Each workload measures step time after setup. Initializing a world and creating C# behaviours allocate memory.

| Workload | Bodies | Workers | Native median | Native p99 | Native late | Project median | Project p99 | Project max | Project late |
| --- | ---: | ---: | ---: | ---: | ---: | ---: | ---: | ---: | ---: |
| Rolling spheres | 256 | 1 | 0.148 | 0.253 | 0 | 0.229 | 0.374 | 0.424 | 0 |
| Rolling spheres | 256 | 2 | 0.154 | 0.262 | 0 | 0.231 | 0.375 | 0.589 | 0 |
| Rolling spheres | 256 | 4 | 0.139 | 0.247 | 0 | 0.210 | 0.357 | 0.461 | 0 |
| Rolling spheres | 256 | 8 | 0.133 | 0.269 | 0 | 0.200 | 0.317 | 0.660 | 0 |
| Rolling spheres | 1,024 | 1 | 0.647 | 1.141 | 0 | 0.914 | 1.444 | 2.181 | 0 |
| Rolling spheres | 1,024 | 2 | 0.568 | 0.852 | 0 | 0.797 | 1.153 | 1.499 | 0 |
| Rolling spheres | 1,024 | 4 | 0.426 | 0.558 | 0 | 0.620 | 0.886 | 1.270 | 0 |
| Rolling spheres | 1,024 | 8 | 0.325 | 0.465 | 0 | 0.527 | 0.773 | 1.092 | 0 |
| Rolling spheres | 4,096 | 1 | 3.130 | 6.204 | 1 | 3.992 | 8.699 | 20.751 | 10 |
| Rolling spheres | 4,096 | 2 | 2.241 | 2.884 | 0 | 3.063 | 4.830 | 8.682 | 1 |
| Rolling spheres | 4,096 | 4 | 1.570 | 2.019 | 0 | 2.368 | 3.241 | 4.842 | 0 |
| Rolling spheres | 4,096 | 8 | 1.098 | 1.629 | 0 | 1.885 | 3.385 | 3.711 | 0 |
| Stacked boxes | 256 | 1 | 0.248 | 0.349 | 0 | 0.312 | 0.467 | 0.856 | 0 |
| Stacked boxes | 256 | 2 | 0.231 | 0.359 | 0 | 0.259 | 0.401 | 0.631 | 0 |
| Stacked boxes | 256 | 4 | 0.170 | 0.290 | 0 | 0.186 | 0.293 | 0.387 | 0 |
| Stacked boxes | 256 | 8 | 0.138 | 0.237 | 0 | 0.157 | 0.243 | 0.514 | 0 |
| Stacked boxes | 1,024 | 1 | 1.146 | 1.747 | 0 | 1.253 | 1.766 | 1.929 | 0 |
| Stacked boxes | 1,024 | 2 | 0.858 | 1.113 | 0 | 0.928 | 1.184 | 1.338 | 0 |
| Stacked boxes | 1,024 | 4 | 0.538 | 0.727 | 0 | 0.611 | 0.822 | 1.006 | 0 |
| Stacked boxes | 1,024 | 8 | 0.363 | 0.499 | 0 | 0.449 | 0.832 | 1.013 | 0 |
| Stacked boxes | 4,096 | 1 | 5.259 | 9.587 | 19 | 6.200 | 9.826 | 17.590 | 56 |
| Stacked boxes | 4,096 | 2 | 3.358 | 4.478 | 0 | 3.849 | 5.599 | 7.405 | 0 |
| Stacked boxes | 4,096 | 4 | 2.049 | 2.685 | 0 | 2.326 | 3.531 | 6.030 | 0 |
| Stacked boxes | 4,096 | 8 | 1.308 | 1.793 | 1 | 1.750 | 3.164 | 4.588 | 0 |
| Sleeping spheres | 256 | 1 | 0.002 | 0.003 | 0 | 0.015 | 0.026 | 0.029 | 0 |
| Sleeping spheres | 256 | 2 | 0.002 | 0.003 | 0 | 0.023 | 0.033 | 0.053 | 0 |
| Sleeping spheres | 256 | 4 | 0.002 | 0.003 | 0 | 0.023 | 0.061 | 0.110 | 0 |
| Sleeping spheres | 256 | 8 | 0.002 | 0.005 | 0 | 0.017 | 0.038 | 0.057 | 0 |
| Sleeping spheres | 1,024 | 1 | 0.004 | 0.009 | 0 | 0.059 | 0.111 | 0.141 | 0 |
| Sleeping spheres | 1,024 | 2 | 0.004 | 0.010 | 0 | 0.072 | 0.122 | 0.190 | 0 |
| Sleeping spheres | 1,024 | 4 | 0.004 | 0.019 | 0 | 0.067 | 0.128 | 0.165 | 0 |
| Sleeping spheres | 1,024 | 8 | 0.004 | 0.008 | 0 | 0.091 | 0.134 | 0.173 | 0 |
| Sleeping spheres | 4,096 | 1 | 0.019 | 0.036 | 0 | 0.256 | 0.561 | 0.872 | 0 |
| Sleeping spheres | 4,096 | 2 | 0.017 | 0.046 | 0 | 0.267 | 0.450 | 0.549 | 0 |
| Sleeping spheres | 4,096 | 4 | 0.017 | 0.046 | 0 | 0.274 | 0.463 | 0.550 | 0 |
| Sleeping spheres | 4,096 | 8 | 0.016 | 0.030 | 0 | 0.249 | 0.422 | 0.643 | 0 |

Across 34,560 timed ticks per host, 21 native and 67 project ticks exceeded the budget. The maximums were 11.765 ms and 20.751 ms. The [late tick list](../build/core131/Late8.csv) includes the step number, active count, contact count and digest.

For this workload on this processor, four workers are a practical starting point for thousands of active bodies. Of 11,520 timed project ticks at 4,096 bodies, 66 overruns were on one worker and one was on two. The four-worker project runs met budget on all 2,880 ticks at this size. Their largest p99 was 3.53 ms and the slowest step took 6.03 ms. Eight workers reduced the medians but one native stack step still took 9.34 ms. At 256 and 1,024 bodies neither host exceeded the budget. A game with different contacts or a different share of sleeping bodies needs its own measurements.

## Rolling contact cost

The [earlier timing sweep](../build/core131/TimingBaseline1/summary.csv) used the general convex collision path. These rows compare native rolling sphere medians at equal counts and thread settings. The two builds also differ in buffer preparation and contact tolerance. Ratios describe the full change. Contact arithmetic and therefore the pose digests differ between builds.

| Bodies | Workers | Earlier ms | Current ms | Ratio |
| ---: | ---: | ---: | ---: | ---: |
| 256 | 1 | 1.006 | 0.148 | 6.80× |
| 256 | 4 | 0.461 | 0.139 | 3.31× |
| 1,024 | 1 | 4.124 | 0.647 | 6.37× |
| 1,024 | 4 | 1.719 | 0.426 | 4.04× |

## Reproduce the load tests

After building the managed and native physics projects in Release, close unrelated benchmarks. Use fresh output directories for both runs.

```powershell
.\Tools\MeasurePhysics.ps1 -OutputDirectory build\Probe -Bodies 256,1024,4096 -Workers 1,2,4,8 -Ticks 480 -Repeat 2
.\Tools\MeasureManagedPhysics.ps1 -NativeDirectory build\Probe -OutputDirectory build\ProjectProbe -Children 15
.\Tools\MeasureOrbit.ps1 -Relay -Repeat 16 -Size 1920x1080
```

## Relay at 1080p

The [offscreen player](../build/core131/meters/Relay01/settings.json) ran 16 laps at 1920 × 1080 with hardware ray queries, four fixed ticks per rendered frame and validation off. Each lap replayed 828 ticks and checked the final 126 matrices against the headless simulation. All 13,248 ticks completed without a dropped tick, dropped input event, retry or measured allocation in the managed callbacks. Every replay ended at the expected world digest `e1c28f9184922bb9`.

The [frame data](../build/core131/meters/Relay01-summary.csv) separates the first eight frames of each launch from the remaining 199. The table shows steady times in milliseconds. The last column counts readings above 16.67 ms during startup. The different rows can be late on the same frame.

| Metric | Steady samples | Median | p95 | p99 | Maximum | Late steady | Late startup |
| --- | ---: | ---: | ---: | ---: | ---: | ---: | ---: |
| Frame | 3,184 | 5.08 | 5.88 | 6.24 | 10.12 | 0 | 3 |
| Scene | 3,184 | 0.08 | 0.13 | 0.18 | 0.39 | 0 | 0 |
| Submission interval | 3,184 | 5.08 | 5.88 | 6.25 | 10.12 | 0 | 1 |
| GPU | 3,184 | 5.11 | 5.81 | 6.11 | 7.29 | 0 | 0 |

The longest frame including startup took 20.24 ms. [Individual overruns](../build/core131/meters/Relay01-late.csv) include frame numbers and phases. A [separate activity trace](../build/core131/meters/ActivityRelay01/Summary.csv) recorded 64 samples with 30 during rendering and no simultaneous game detected. Other processes reached 10.69% 3D usage. Sampling can miss short overlaps. These results exclude desktop presentation and the time to initialize graphics.

## Script and edit measurements

[MeasureFields.ps1](../Tools/MeasureFields.ps1) ran five versions of an 8,192-script scene with 65,536 transforms. Each moving parent has six children and a stationary anchor outside its subtree. The test checks the end of each group and the anchor. Only the transform update uses worker threads. The C# script callbacks run sequentially. There is no physics, rendering or network activity in these measurements.

Four separate processes alternated traversal order. After 48 warmup ticks each combination ran 1,200 timed ticks per process. The table shows milliseconds for each [pool of 4,800 ticks](../build/core131/Fields1/simulation.csv).

| Component values | 1 worker median | 1 worker p99 | 1 worker maximum | 4 workers median | 4 workers p99 | 4 workers maximum |
| --- | ---: | ---: | ---: | ---: | ---: | ---: |
| Script defaults | 1.22 | 2.12 | 3.60 | 0.90 | 1.59 | 4.59 |
| Overridden values | 1.21 | 2.06 | 3.82 | 0.91 | 1.44 | 3.24 |
| One shared target | 1.23 | 2.15 | 6.62 | 0.95 | 1.50 | 1.86 |
| Individual targets | 1.32 | 2.23 | 3.12 | 1.02 | 1.77 | 2.70 |
| Links between scripts | 1.25 | 2.07 | 7.30 | 0.94 | 1.60 | 2.36 |

All 48,000 timed ticks met 8.33 ms. The longest took 7.30 ms. During the timed ticks the test recorded zero managed bytes allocated on the calling thread or in a callback and no garbage collections. Opening a scene and starting play are separate costs. Across the ten combinations the median start took 9.40 to 22.42 ms and allocated 524,312 to 542,752 managed bytes.

The [authoring trial](../build/core131/Fields1/authoring.csv) alternated the gain on 1,024 scripts in reverse order. A group is one undoable command. Submitting them separately creates 1,024 commands. In 64 trials the separate calls took a median 3.114 ms. For 8,192 groups the median was 0.356 ms, p99 was 0.659 ms and the slowest took 6.59 ms. Median undo and redo took 0.012 and 0.011 ms. Every one of 256 extra groups with an invalid last entry failed without applying earlier entries.

After warming the command buffers, submission, undo and redo used zero managed bytes on the measured thread. The [private memory readings](../build/core131/Fields1/memory.csv) every 32 groups peaked at 97.58 MiB. They can miss brief peaks. [These tests](../build/core131/logs/fieldMeter1.log) cover local project calls. The MCP client, protocol, server and native memory use have separate costs.

## Native games at 1080p

In the [first comparison](../build/core131/Measured1/Games/summary.csv) and [second comparison](../build/core131/Measured2/Games/summary.csv), 32 processes ran 730 frames each, alternating between milestones 130 and 131. Both native executables changed. See the [binary identities](../build/core131/NativeIdentities.csv). The [first](../build/core131/Measured1/Games/captures.csv) and [second](../build/core131/Measured2/Games/captures.csv) capture sets matched.

Activity counters covered every launch. The [first](../build/core131/Measured1/Coverage.csv) and [second](../build/core131/Measured2/Coverage.csv) series recorded 476 samples with no simultaneous Cosmic games detected. Other processes can still compete for time between readings. Each launch contributes eight startup frames. The remaining frames include six camera changes in Lightwell or four in Sponza. The table gives [pooled steady times](../build/core131/NativeTimings.csv) in milliseconds, excluding both startup and cuts. All p99 values use nearest rank.

| Game | Frames | Median | p99 | Maximum | Late frames | Late intervals | Late GPU |
| --- | ---: | ---: | ---: | ---: | ---: | ---: | ---: |
| Lightwell 130 | 5,728 | 6.73 | 8.17 | 12.72 | 0 | 0 | 0 |
| Lightwell 131 | 5,728 | 6.75 | 8.30 | 12.70 | 0 | 0 | 0 |
| Sponza 130 | 5,744 | 11.01 | 13.26 | 19.26 | 1 | 1 | 0 |
| Sponza 131 | 5,744 | 11.05 | 13.41 | 16.06 | 0 | 0 | 0 |

In 131, 17 of 128 startup frames exceeded 16.67 ms. The longest took 53.87 ms for Lightwell and 112.57 ms for Sponza. All 48 Lightwell cuts met that budget. All 32 Sponza cuts exceeded it, with 32 late GPU readings, a median frame time of 21.28 ms and a maximum of 24.38 ms. See [individual runs](../build/core131/NativeRuns.csv) and [late steady samples](../build/core131/NativeLate.csv). The [earlier intermittent delays](ComponentEvidence.md#native-sample-timing) still need investigation.

## Managed games at 1080p

[MeasureOrbit](../Tools/MeasureOrbit.ps1) ran each configuration three times with hardware tracing, no validation, four ticks per frame and a pipeline cache reused within the group. Switchyard ran 1,080 frames per process. Orbit and Meridian ran 1,200. The first eight frames count as startup. Times in milliseconds measure offscreen work and exclude display latency. Each run checked the player against a headless replay. The [Orbit and Meridian](../build/core131/meters/ActivityFrames02/Summary.csv) and [Switchyard](../build/core131/meters/ActivityYard01/Summary.csv) activity logs had 349 samples, including 307 with active rendering. No simultaneous Cosmic game was detected.

| Game | Steady frames | Median | p99 | Maximum | Late steady | Late startup | Maximum including startup |
| --- | ---: | ---: | ---: | ---: | ---: | ---: | ---: |
| [Orbit](../build/core131/meters/OrbitFrames02/summary.csv) | 3,576 | 7.01 | 8.28 | 9.88 | 0 | 2 | 17.70 |
| [Meridian from source](../build/core131/meters/MeridianFrames02/summary.csv) | 3,576 | 11.14 | 13.06 | 19.27 | 1 | 3 | 28.81 |
| [Meridian from a pack](../build/core131/meters/PackedFrames02/summary.csv) | 3,576 | 11.01 | 12.44 | 18.00 | 1 | 3 | 26.80 |
| [Switchyard from source](../build/core131/meters/YardYard01/summary.csv) | 3,216 | 8.30 | 9.80 | 13.87 | 0 | 0 | 16.09 |
| [Switchyard from a pack](../build/core131/meters/CargoYard01/summary.csv) | 3,216 | 8.32 | 10.11 | 20.34 | 2 | 0 | 20.34 |

Across [Orbit and Meridian](../build/core131/meters/Frames02-summary.csv) and [Switchyard](../build/core131/meters/Yard01-summary.csv), 4 of 17,160 steady frames, 4 steady submission intervals and 0 steady GPU measurements exceeded 16.67 ms. 12 frames exceeded the budget including startup. [Orbit and Meridian overruns](../build/core131/meters/Frames02-late.csv) · [Switchyard overruns](../build/core131/meters/Yard01-late.csv)

All six Switchyard runs advanced 4,320 fixed ticks, reporting zero dropped ticks, dropped events, retries or managed callback bytes. All ended at world digest `94125ecafc8b73e9`. The p99 scene time was 0.10 ms with source art and 0.12 ms with a pack. This combines several tasks in the player. The game loop in isolation has different costs.

## Repeat of the offscreen players

After reviewing individual frames above 16.67 ms, I repeated the same five 1080p configurations on the same PC. The order of the groups was the same. Each had three runs. The [first group](../build/core131/meters/Yard02-summary.csv) ran Switchyard. The [second group](../build/core131/meters/Frames03-summary.csv) covered Meridian and Orbit. The final poses and frame counts matched the first series. This table retains both sets of results.

| Game | Frames per series | First late | Repeat late | First p99 ms | Repeat p99 ms | First max ms | Repeat max ms |
| --- | ---: | ---: | ---: | ---: | ---: | ---: | ---: |
| Orbit | 3,576 | 0 | 0 | 8.28 | 8.24 | 9.88 | 12.37 |
| Meridian from source | 3,576 | 1 | 0 | 13.06 | 12.51 | 19.27 | 15.16 |
| Meridian from a pack | 3,576 | 1 | 2 | 12.44 | 12.80 | 18.00 | 17.57 |
| Switchyard from source | 3,216 | 0 | 0 | 9.80 | 9.78 | 13.87 | 11.28 |
| Switchyard from a pack | 3,216 | 2 | 0 | 10.11 | 9.55 | 20.34 | 14.01 |

The repeat recorded 2 late steady submission intervals, 0 late steady GPU readings and 6 late startup frames. [Switchyard activity](../build/core131/meters/ActivityYard02/Summary.csv) and [Orbit and Meridian activity](../build/core131/meters/ActivityFrames03/Summary.csv) covered 349 samples without detecting simultaneous games. [The audit](../build/core131/meters/PlayerLate-audit.csv) lists every configuration. Inspect [the individual delayed frames](../build/core131/meters/PlayerLate.csv) before attributing a delay to rendering, waits or simulation.

Across all six late frames the player recorded at most 0.09 ms for the scene update. In the first series, the two late Meridian frames spent 15.63 and 14.92 ms in `CpuWait`. On the two late Switchyard frames, `CpuSurfaces` took 7.99 and 10.38 ms. On the repeat, both overruns came from packed Meridian. The waits took 11.70 and 9.36 ms, and the surface work took 4.60 and 7.55 ms. These are elapsed times. The traces do not distinguish scheduling delays from the cost of the work itself.
