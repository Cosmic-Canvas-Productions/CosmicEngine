# Starting play and advancing a scene

The measurements isolate three different costs on the development PC. A transform-only test applies a fixed set of poses. A second test compares the native rigid-body solver with a C# game that owns the equivalent bodies. A third starts and stops play without simulating a tick. None of the three runs a renderer. The tests use Windows x64 Release builds on a Ryzen 7 5700X. The [study script](../build/core156/StudySummary.py) checks raw timings, worker settings, binary identities and final poses before summarizing a series.

## Applying independent poses

A scene in which every object is a root has no parent transforms to propagate. [TransformGraph](../Engine/Scene/TransformGraph.cpp) can validate a whole local-pose batch and publish the same poses directly into the world matrices. It checks matching handles, finite values and duplicates before touching any pose. Reparenting switches back to the general propagation path. The [native tests](../Tests/TransformGraph.cpp) include unordered input, an invalid final edit, duplicate handles, sparse changes and the transition between layouts.

[Two series](../build/core156/Results4/TransformRuns.csv) ran the same [driver](../Tools/MeasureTransforms.cpp) against the reference library and the optimized build in opposite orders. Each process used 120 warmup ticks and 720 timed ticks. The reported total includes preparing the pose changes and applying them. The identical sequences ran with worker limits of one and four. All 64 processes checked that the timed transform work made no allocations and that the final pose hashes matched. The comparison covers 46,080 updates.

The [full results](../build/core156/Results4/TransformTimes.csv) separate preparation and application. The table shows total time for each tick, comparing the original build (153) with the independent-root path (155). Late counts ticks above 8.33 ms on the newer build. The root path executes on the calling thread even when four workers are available.

| Hierarchy | Worker limit | Edited | Affected | Prior median ms | Median ms | p99 ms | Max ms | Late |
| --- | ---: | ---: | ---: | ---: | ---: | ---: | ---: | ---: |
| 8,192 roots | 1 | 8,192 | 8,192 | 0.223 | 0.146 | 0.192 | 0.278 | 0 |
| 8,192 roots | 4 | 8,192 | 8,192 | 0.206 | 0.168 | 0.276 | 0.646 | 0 |
| 65,536 roots | 1 | 65,536 | 65,536 | 1.592 | 1.211 | 2.001 | 2.635 | 0 |
| 65,536 roots | 4 | 65,536 | 65,536 | 1.366 | 1.189 | 2.236 | 3.106 | 0 |
| Shuffled roots | 1 | 65,536 | 65,536 | 2.251 | 1.922 | 3.771 | 5.079 | 0 |
| Shuffled roots | 4 | 65,536 | 65,536 | 1.750 | 1.838 | 3.640 | 5.245 | 0 |
| Sparse roots | 1 | 1,024 | 1,024 | 0.048 | 0.020 | 0.031 | 0.093 | 0 |
| Sparse roots | 4 | 1,024 | 1,024 | 0.045 | 0.020 | 0.039 | 0.079 | 0 |
| Pairs | 1 | 65,536 | 131,072 | 2.536 | 2.560 | 4.172 | 5.571 | 0 |
| Pairs | 4 | 65,536 | 131,072 | 1.886 | 1.928 | 2.897 | 4.013 | 0 |
| Sparse pairs | 1 | 1,024 | 2,048 | 0.113 | 0.114 | 0.179 | 0.353 | 0 |
| Sparse pairs | 4 | 1,024 | 2,048 | 0.110 | 0.113 | 0.219 | 0.389 | 0 |
| Chains | 1 | 8,192 | 65,536 | 0.986 | 0.949 | 1.385 | 1.911 | 0 |
| Chains | 4 | 8,192 | 65,536 | 0.476 | 0.485 | 0.743 | 1.137 | 0 |
| Shuffled chains | 1 | 8,192 | 65,536 | 1.887 | 2.257 | 5.921 | 9.221 | 2 |
| Shuffled chains | 4 | 8,192 | 65,536 | 0.846 | 0.981 | 2.577 | 4.653 | 0 |

For 8,192 independent poses, one worker took 0.146 ms at the median, down from 0.223 ms. Moving 1,024 independent poses within 65,536 took 0.020 ms, down from 0.048 ms. With 65,536 shuffled root poses and four workers available, the median rose from 1.750 ms to 1.838 ms. The latter case touches distant memory and saw no speedup in this run.

Six ticks exceeded 8.33 ms across both builds, all in shuffled chains with one worker. Four occurred on the original build and two on the new build. Neither four-worker run exceeded the budget on this workload. The transform cost leaves less time for scripts and the solver on the same thread.

## Physics and the script host

The [physics study](../build/core155/MotionStudy/Program.cs) ran the same starting bodies and solver options in a direct native API client and a managed [Project](../Engine/Scripting/Project.cs). Each integrated step advances a tick, updates the game’s transforms and reads the solver statistics. A single component configures the solver during startup. This isolates integration overhead for an authored body set, without thousands of callbacks performing extra game logic.

| Motion | Dynamic bodies | Expected activity |
| --- | ---: | --- |
| Free flight | 8,192 | All bodies move, without a floor. |
| Sliding | 4,096 | Spheres move on a floor with sleeping disabled. |
| Resting | 4,096 | The spheres are asleep after warmup. |
| Stacks | 1,024 | Boxes are stacked four high with sleeping disabled. |

All 96 processes ran 180 warmup ticks and 720 measured ticks. The runs used one or four physics workers. For each configuration, the integrated game ran once with a single transform worker limit and once with a limit of four. The [binary comparison](../build/core155/Identity.csv) holds the managed assembly and physics engine constant. The change was in the native scene module. Forward and reverse runs provide 1,440 timings for each case.

Every integrated run matched the direct client’s final body poses, including the velocities. Scene translations also matched the bodies. The [eight comparisons](../build/core156/Results4/MotionProof.csv) gave the same pose hash for both solver worker counts in each scene. The result is specific to these initial conditions and this build. It cannot prove cross-platform determinism.

The [timings](../build/core156/Results4/MotionTimes.csv) give milliseconds per tick. Direct uses the solver API alone. One and four refer to the integrated host’s transform worker limit. Prior four uses the older scene library. The first four timing columns give medians. The integrated measurements include synchronization and transfer of body state across the managed boundary.

| Motion | Solver limit | Direct ms | One ms | Prior four ms | Four ms | Four p99 ms | Four max ms |
| --- | ---: | ---: | ---: | ---: | ---: | ---: | ---: |
| Free flight | 1 | 2.815 | 3.384 | 3.337 | 3.306 | 5.547 | 7.969 |
| Free flight | 4 | 1.789 | 2.212 | 2.230 | 2.269 | 2.944 | 3.568 |
| Sliding | 1 | 3.121 | 3.315 | 3.429 | 3.324 | 4.706 | 5.798 |
| Sliding | 4 | 1.509 | 1.670 | 1.659 | 1.692 | 2.241 | 2.584 |
| Resting | 1 | 0.016 | 0.171 | 0.215 | 0.173 | 0.267 | 0.386 |
| Resting | 4 | 0.019 | 0.177 | 0.213 | 0.204 | 0.353 | 0.502 |
| Stacks | 1 | 1.048 | 1.082 | 1.092 | 1.093 | 1.663 | 2.246 |
| Stacks | 4 | 0.434 | 0.496 | 0.496 | 0.490 | 0.750 | 1.010 |

In the newer build, all 23,040 integrated ticks met 8.33 ms. The slowest took 7.969 ms in free flight with one solver worker. The direct solver client recorded one 16.315 ms tick with stacked boxes and one worker. The earlier integrated build recorded three late ticks in free flight. Together those are four misses in 69,120 samples. The [process records](../build/core156/Results4/MotionRuns.csv) reported zero managed bytes on the measured thread and in callbacks, and zero fallback allocations for the tracked scratch and query buffers. These counters do not cover the whole process.

The transform improvement alone has a smaller effect on a complete physics step. Four solver workers reduced the medians on the active workloads here, while the single-worker median was lower in the resting case. These synthetic tests cannot establish the best thread count for a rendered game.

## Starting and stopping play

The earlier implementation compiled a new graph from the authored document on each Play. The [new path](../Engine/Scene/TransformGraph.cpp) uses the already validated edit graph to construct a separate play generation. It restores stable child order and retains the capacity needed for later edits. While play owns the temporary propagation storage, the edit graph stays intact. A failed start must release that storage and leave the old world usable.

A further change tracks which objects carry scripts or bodies in [the session](../Engine/Scene/Session.cpp). Two bits per object use at most 64 KiB for 262,144 objects. The [binding pass](../Engine/Interop/ScriptWorld.cpp) walks only those slots in stable object ID order. Undo, redo, changes of membership and scene replacement update the index. The [allocation test](../Tests/ScriptAllocations.cpp) interrupts play creation at nine allocation points and then tries again. See also [session tests](../Tests/SceneSession.cpp) for edit growth after play and the separation between generations.

The [driver](../build/core156/Comparison/Measure.cpp) uses a native dispatch callback and one worker. It verifies script and reference order without constructing managed script instances. Each of the 60 processes ran four warmups and 30 timed starts and stops. A full pose hash, document state, edit revision and generation checks surround each pair. The hash is outside the timings. Each case ran in two orders, for a total of 1,800 measured cycles. The reported open time includes binding and starting the world. The memory figures count bytes requested through the instrumented C++ allocation operators during startup. They exclude the already open edit scene, allocator bookkeeping and peak working set.

Roots and the reverse-ordered deep chain have no scripts. The other scenes use branches of eight objects with a scripted root referencing the last member and overriding one number. In the sparse case there is one script per 1,024 objects. The shuffled case changes document order while keeping object identities and relationships.

The [timings](../build/core156/Results4/PlayTimes.csv) compare a rebuild from the document (155), the graph fork (156) and the fork with the actor index (157). The first three timing columns show median start times. The final four columns describe the indexed build. Late counts starts longer than one 60 Hz frame out of 60. Stop is the median time to end play.

| Layout | Objects | Scripts | Rebuild ms | Fork ms | Indexed ms | Indexed p95 | Indexed max | Late | Stop ms |
| --- | ---: | ---: | ---: | ---: | ---: | ---: | ---: | ---: | ---: |
| Roots | 65,536 | 0 | 5.04 | 1.96 | 1.43 | 1.69 | 1.89 | 0 | 0.34 |
| Deep chain | 65,536 | 0 | 8.31 | 2.51 | 1.87 | 2.52 | 3.85 | 0 | 0.35 |
| Sparse scripts | 65,536 | 64 | 6.32 | 2.25 | 1.69 | 1.97 | 2.31 | 0 | 0.36 |
| Linked | 65,536 | 8,192 | 8.11 | 4.62 | 3.26 | 3.96 | 4.03 | 0 | 0.68 |
| Shuffled | 65,536 | 8,192 | 28.01 | 7.08 | 5.48 | 6.06 | 6.45 | 0 | 0.81 |
| Roots | 262,112 | 0 | 21.42 | 8.58 | 6.31 | 6.84 | 7.27 | 0 | 1.39 |
| Deep chain | 262,112 | 0 | 35.54 | 10.88 | 8.11 | 10.73 | 10.85 | 0 | 1.49 |
| Sparse scripts | 262,112 | 256 | 24.64 | 9.75 | 7.63 | 9.82 | 10.45 | 0 | 1.50 |
| Linked | 262,112 | 32,764 | 38.45 | 19.51 | 16.90 | 20.36 | 22.66 | 44 | 2.94 |
| Shuffled | 262,112 | 32,764 | 146.47 | 37.30 | 29.09 | 32.72 | 36.74 | 60 | 4.59 |

There were 360 starts over 16.67 ms with full compilation, 120 with the fork and 104 with the actor index. The shuffled scene with 262,112 objects still took 29.09 ms at the median. Preparing such a scene on the frame thread risks a noticeable interruption. None of the 65,536-object cases exceeded 16.67 ms after the change.

The following [allocation records](../build/core156/Results4/PlayRuns.csv) cover the 262,112-object scenes. The final three columns use the indexed build. Binding creates the script host and gathers fields and reference targets. Entry includes creating the play graph, dispatching startup and checking transforms. Independent medians need not sum to the median total.

| Layout | Rebuild bytes | Fork bytes | Indexed bytes | Allocations | Bind ms | Enter ms |
| --- | ---: | ---: | ---: | ---: | ---: | ---: |
| Roots | 84,926,803 | 42,991,020 | 42,991,020 | 9 | 0.01 | 6.30 |
| Deep chain | 84,926,803 | 42,991,020 | 42,991,020 | 9 | 0.01 | 8.11 |
| Sparse scripts | 86,102,778 | 44,166,995 | 44,163,311 | 17 | 0.29 | 7.35 |
| Linked | 102,284,494 | 60,348,711 | 59,864,792 | 17 | 4.79 | 12.28 |
| Shuffled | 102,284,494 | 60,348,711 | 59,864,792 | 17 | 8.76 | 20.26 |

The 262,112-object shuffled case requested 59.86 MB at startup, down from 102.28 MB. The largest remaining costs include the local and world matrices in the second generation, ordered access to scattered objects and the initial script rows. C# construction, reading a save and loading a level bring additional costs. See the [checkpoint measurements](CheckpointEvidence.md) for a separate experiment that includes managed construction.
