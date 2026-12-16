# Project prefabs and physics startup

Use [the placement guide](Prefabs.md) to create and reuse an assembly. This report separates the native edit, the cost of reading a project file, the Studio interaction and the game’s first fixed tick. Results are local to the Windows x64 development PC with a Ryzen 7 5700X and an RTX 5070 Ti.

## Placement contract

One placement commits an entire batch or leaves the scene unchanged. Each root gets its own ID range. Internal object references point into that range. External links use the target IDs chosen for that particular copy. The engine validates the project, catalog, script schema, transform graph, history budget and target lifetimes. Undo returns to the previous document state. It preserves the ID high-water mark to keep stale IDs invalid.

- The [native fixture](../Tests/ScenePrefabs.cpp) checked [96,964 links](../build/core172/logs/branches1.log) in 64 shuffled forests. It exercised an explicit 32,768-deep chain, a scene at the 262,144-object limit and allocation failures at 371 points. A small capture in a scene of 65,539 objects made 23 C++ allocation requests totaling 825 bytes in the original build.
- The [C# fixture](../Tests/Managed/Checks/PrefabChecks.cs) captured, encoded, decoded, placed and played an assembly with typed fields. It checked independent targets, a save and reload, a rejected cross-project copy and concurrent encoders. With [16,384 scripted copies](../build/core173/logs/prefabChecks1.log), the 32,770-object world restored to the uninterrupted pose digest `c039025ed397f5a5` at tick 12. The measured callbacks allocated zero managed bytes.
- The project layer [rejected 46 invalid operations](../build/core185/logs/library1.log). [Tests](../Tests/Managed/StudioChecks/PrefabProjectTests.cs) cover mismatched IDs, names and digests, competing readers, backups and stale edits. A same-length replacement with the same modification time must invalidate the decoded entry. Five file sizes exercise 64 KiB and 128 KiB read boundaries.
- The [Studio panel](StudioPrefabs.png) bound external targets, placed 132 objects in one step and [ran the three fans](StudioCopies.png). A [large search](../build/core176/logs/auditPanel3.log) created 13 visible rows for 32,768 matches. A concurrent scene edit invalidated the picker. Refresh retained placement settings for an unchanged asset. A competing write prevented replacement.
- Two [MCP launches](../build/core175/logs/auditlibrary1.log) exercised separate grants. A session with write access captured the asset. A second session could place the asset without replacing it. The [test driver](../Tests/Managed/StudioChecks/PrefabAgent.cs) waits for every intermediate scene to reach the viewport. An earlier [comparison](../build/core185/logs/all1.log) could run after different numbers of presented frames, which changed the temporal history. The [repeated package check](../build/core185/Sequence1.csv) compared 41 development and kit views including six prefab images.

## Native editing cost

[CosmicMeasurePrefabs](../Tools/MeasurePrefabs.cpp) exercises six operations independently. Each pass captures the original branch, serializes and reads it, places a batch under an existing parent, undoes it and redoes it. Validation walks the result, checks local-to-world composition and follows every script reference before and after redo. It derives the object mapping from unique fixture names independently of the link fields. An untimed undo resets the fixture for the next pass.

The [comparison](../build/core177/CheckPlacements.py) checks executable freshness, driver identity, workloads, stable file sizes, retained history, allocation counts and [scene keys](../build/core177/Placements1/Keys.csv). [Builds and raw inputs](../build/core177/Placements1/Sources.csv) identify each executable and both runs. The order of builds and workloads reverses on the second run. Each run starts with a cold insertion, then an untimed allocation pass and 29 timed passes. The tables use the final 25 per run, 50 in total. The first insertion can grow storage. These steady samples exclude that growth. P95 uses the nearest rank.

The eight fixtures start with different scene sizes. The hierarchy fixture is a four-way tree with 16,384 objects. The separate chain test above covers extreme depth. A link case has the indicated number of internal references, one external reference and an integer setting per member. The mixed batch ends exactly at the scene limit. Placement time includes script validation, reference remapping, the graph update and undo recording. It excludes file I/O, rendering and C# execution.

| Batch | Existing | Added | 177 median ms | 185 median ms | 185 P95 ms | 185 max ms | Over 16.67 ms |
| --- | ---: | ---: | ---: | ---: | ---: | ---: | ---: |
| Leaf | 196,608 | 1 | 0.0010 | 0.0007 | 0.0014 | 0.0039 | 0 / 50 |
| Two assemblies | 196,608 | 132 | 0.0272 | 0.0146 | 0.0231 | 0.0274 | 0 / 50 |
| 256 assemblies | 65,536 | 16,896 | 5.75 | 3.03 | 3.89 | 4.56 | 0 / 50 |
| 64 materials | 80,000 | 8,192 | 4.71 | 1.44 | 1.76 | 1.88 | 0 / 50 |
| One link | 160,000 | 16,384 | 11.02 | 5.68 | 7.23 | 7.91 | 0 / 50 |
| Eight links | 196,608 | 16,384 | 21.81 | 10.35 | 13.94 | 14.46 | 0 / 50 |
| One large tree | 98,304 | 16,384 | 18.82 | 11.31 | 13.85 | 15.78 | 0 / 50 |
| Mixed, full scene | 245,760 | 16,384 | 19.39 | 7.68 | 9.85 | 10.52 | 0 / 50 |

The allocation table includes median undo and redo time in milliseconds.

| Batch | 177 allocations | 185 allocations | 177 bytes | 185 bytes | 185 history bytes | Undo ms | Redo ms |
| --- | ---: | ---: | ---: | ---: | ---: | ---: | ---: |
| Leaf | 5 | 2 | 584 | 328 | 272 | 0.0001 | 0.0003 |
| Two assemblies | 267 | 2 | 81,429 | 43,374 | 38,016 | 0.0018 | 0.0072 |
| 256 assemblies | 33,795 | 2 | 10,408,053 | 5,541,966 | 4,866,048 | 0.290 | 1.27 |
| 64 materials | 16,387 | 2 | 13,041,781 | 2,687,054 | 6,356,992 | 0.141 | 0.624 |
| One link | 65,541 | 32,771 | 13,107,372 | 8,781,918 | 7,602,176 | 0.335 | 1.64 |
| Eight links | 65,541 | 32,771 | 19,529,900 | 15,204,446 | 14,024,704 | 0.433 | 2.68 |
| One large tree | 65,541 | 32,771 | 15,859,884 | 11,534,430 | 10,354,688 | 0.490 | 2.25 |
| Mixed, full scene | 98,309 | 32,771 | 17,957,036 | 11,534,430 | 11,403,264 | 0.418 | 2.09 |

The 8,192-object material batch went from 16,387 C++ allocations to 2. Filling the scene with 16,384 mixed objects used 11.00 MiB of allocation requests, down from 17.13 MiB. Typed links still require per-instance storage when their destinations change.

A single 16,384-object tree had a 7,389,140-byte JSON representation. Its median capture took 8.98 ms, encoding 16.99 ms and decoding 27.86 ms. Import and serialization belong outside the fixed simulation callback. A budget violation here means the edit alone would consume a complete frame if run on the rendering thread.

The [complete measurements](../build/core177/Placements1/Timings.csv) include capture, encode, decode, placement, undo, redo, warm allocation volume and retained history. Allocation counts include C++ `new` and over-aligned requests. They omit C allocations inside the parser. Requested bytes exclude allocator metadata and do not measure peak resident memory.

### What changed

- **178** checks the contiguous ID range directly and retains the general lookup for sparse edits. A [regression test](../Tests/SceneSession.cpp) covers IDs near the maximum value and parents in a sparse range.
- **179** validates and upgrades one schema-compatible prototype per batch. Copy-specific remapping still runs for every instance. Migration counts represent every upgraded field in the new scene.
- **180** shares immutable fields for copies whose typed references stay unchanged. Changed references reuse the validated field order and avoid sorting again.
- **181** builds new rows directly in reserved tail storage when inserting at the end. Rollback removes uncommitted rows. Other insertions keep their separate staging.
- **184** includes native storage accounting and [shared asset ID lists](../Engine/Scene/AssetIds.hpp) for materials and scripts. Copies share contiguous storage. Mutation detaches the list. [Allocation tests](../Tests/ScriptAllocations.cpp) exercise 1,024 copies, self-assignment and recovery from failed writes. Native callers that require a mutable `std::vector` must copy from the read-only range.
- **185** uses the same scene implementation as 184. It measures the final native build again, alongside changes to project file handling and script startup. Variation between these two rows provides context for small timing differences.

The following entries are median placement times. Each column holds the workload constant.

| Build | 64 materials ms | One link ms | Eight links ms | Mixed, full scene ms |
| --- | ---: | ---: | ---: | ---: |
| 177 | 4.71 | 11.02 | 21.81 | 19.39 |
| 178 | 4.25 | 9.96 | 15.38 | 15.38 |
| 179 | 4.10 | 8.59 | 13.49 | 14.33 |
| 180 | 4.17 | 8.68 | 12.30 | 13.51 |
| 181 | 3.95 | 7.18 | 10.79 | 11.49 |
| 184 | 1.39 | 5.80 | 9.91 | 8.11 |
| 185 | 1.44 | 5.68 | 10.35 | 7.68 |

## Reading from a project

The [Studio library](../Tools/CommandLine/Authoring/PrefabLibrary.cs) can keep [one decoded asset](../Tools/CommandLine/Authoring/PrefabCache.cs) idle within a 24 MiB logical budget. Every use opens the file and checks the full SHA-256 digest while holding a read handle. A matching size or timestamp alone never authorizes reuse. Small reads borrow a cleared-on-return byte buffer. Larger matching candidates use incremental hashing with a 64 KiB buffer. Each borrower takes ownership until return. Closing the library drops the idle asset and prevents later returns from retaining memory.

The charge includes native storage, nested payloads and managed metadata. It estimates the decoded asset, excluding allocator overhead, the OS file cache, transient buffers and independent concurrent requests. [The managed wrapper](../Engine/Scripting/Prefabs.cs) reports native memory pressure to the GC for larger assets. This budget does not cap total project memory.

[The project driver](../Tests/Managed/StudioChecks/PrefabStudy.cs) creates one simple parent with named children for each size. Each request pair inspects a saved file and then places a single instance through the asynchronous project API. A separate undo restores the previous document. The test checks the actual saved child order independently of creation order. It visits all children in the first warm-up of each run, then samples different children. It verifies the original file digest at the end.

For each size the order is decode, reuse, reuse, decode. Each run has an initial inspection, four warm-up pairs and 25 measured pairs. Both modes use the same file and process. The [audit](../build/core185/CheckLibrary.py) verifies the expected sequence, charges, digests, worlds and reuse decisions against the [raw records](../build/core185/Costs2/Operations.csv) and [program hashes](../build/core185/ChecksLibrary1/Sources.csv). Each reported cell includes 50 requests. Managed allocation measurements use the whole process because the async operation can resume on another worker. Other managed work can contribute to these counts.

| Objects | File bytes | Charge bytes | Hits | Inspect ms | With reuse ms | Place ms | With reuse ms |
| --- | ---: | ---: | ---: | ---: | ---: | ---: | ---: |
| 1 | 450 | 856 | 100 / 100 | 1.37 | 1.38 | 1.37 | 1.37 |
| 66 | 18,438 | 17,496 | 100 / 100 | 1.38 | 1.37 | 1.39 | 1.38 |
| 8,192 | 727,018 | 2,097,752 | 100 / 100 | 6.88 | 1.93 | 8.36 | 3.21 |
| 32,768 | 2,959,819 | 8,389,208 | 100 / 100 | 23.50 | 3.50 | 29.78 | 9.49 |
| 98,304 | 8,923,595 | 25,166,424 | 0 / 100 | 68.01 | 68.04 | 89.83 | 89.28 |

The second table gives median managed bytes per request and tail latency with reuse enabled.

| Objects | Inspect bytes | With reuse | Place bytes | With reuse | P95 inspect ms with reuse | P95 place ms with reuse |
| --- | ---: | ---: | ---: | ---: | ---: | ---: |
| 1 | 8,936 | 8,616 | 9,448 | 9,128 | 1.82 | 1.84 |
| 66 | 8,992 | 8,672 | 9,504 | 9,184 | 2.26 | 2.10 |
| 8,192 | 736,088 | 8,856 | 739,104 | 9,552 | 2.61 | 4.35 |
| 32,768 | 2,969,272 | 8,792 | 2,969,824 | 9,344 | 4.10 | 11.51 |
| 98,304 | 8,943,368 | 8,934,744 | 8,943,756 | 8,934,672 | 72.01 | 99.22 |

The 98,304-object file exceeds the decoded cache budget by 600 bytes. Both modes decode it each time. At 32,768 objects, checking a reusable file still reads and hashes 2,959,819 bytes, but a typical inspection allocates 8,792 managed bytes instead of 2,969,272. The [full results](../build/core185/ChecksLibrary1/Timings.csv) include maxima, collection counts and requests above 16.67 ms.

## Repeat the checks

Use the Release build of [the timing executable](../Tools/MeasurePrefabs.cpp) with `--forward 29` or `--reverse 29`. The default CTest suite runs a smaller correctness case. After building Studio, run `Cosmic.StudioChecks.exe --prefab-costs FOLDER 25` with a fresh output directory to repeat the managed workload. The comparison scripts use this checkout’s staged builds. SDK users can run the [public API exercise](Prefabs.md#use-from-c) with the extracted kit.

## Physics startup

The [unchanged acceptance check](../Tests/Managed/Checks/PhysicsChecks.cs) measures script-thread allocations around each complete fixed callback phase. It includes the first collision, ray queries and messages. The test stops play, checks the authored world and repeats with one, two, four and one worker. It also tests invalid operations and six parallel projects. The cost of binding scripts and creating a world belongs to startup.

A [fresh CLR](../build/core185/Cold1/Samples.csv) reported 12,336 bytes on tick one in 3 of 12 runs. Each run produced the expected poses. A separate local allocation profiler recorded a 12,336-byte `System.Int32[]` during dispatch in each of the 10 failures in [20 instrumented runs](../build/core185/ColdTrace/Samples.csv). We also saw the same allocation size during type checks outside the loop. The size matches the [CoreCLR cast cache layout](https://github.com/dotnet/runtime/blob/v10.0.14/src/coreclr/vm/castcache.h) and [array allocation](https://github.com/dotnet/runtime/blob/v10.0.14/src/coreclr/vm/castcache.cpp) on x64. These stacks identify the dispatch boundary and array type. They do not prove which internal runtime call allocated every array. Instrumentation affects timing, so the two failure rates are separate observations.

Preparing just one script immediately before its first update was insufficient. A diagnostic build [still allocated](../build/core185/CompareRun2/Samples.csv) on the first landing at tick 67 in six of 24 such trials. [The dispatcher](../Engine/Scripting/Scripting.cs) now prepares the interface targets when scanning script types. [The physics host](../Engine/Scripting/PhysicsWorld.cs) prepares advance, notification and pose validation when the process first uses the physics world. No extra update or hidden simulation advances the scene. The allocation counter and assertions are intact.

| Companion native library | Standard processes | Instrumented processes | Allocation failures |
| --- | ---: | ---: | ---: |
| Same binary as the failing runs | [64](../build/core185/TrueNative/Samples.csv) | [16](../build/core185/SameRecorded/Samples.csv) | 0 |
| Independent build of the same native sources | [64](../build/core185/ColdFinal/Samples.csv) | [16](../build/core185/RecordedFinal/Samples.csv) | 0 |

[An independent check](../build/core185/CheckPhysics.py) joined each exit status with the complete log and [verified 640 dynamics runs](../build/core185/logs/auditPhysics1.log). All reached world `6be5e6555447ffe7` at 16,800 ticks. The concurrent checks matched `f812dc80d7048154`. Together they cover 12,595,200 simulated ticks. [Module records](../build/core185/TrueNative/Modules.csv) identify the exact tested builds. These were local Windows runs. Other runtime versions, game code or plug-ins can still allocate. The standard physics build now checks four independent launches. `-PhysicsLaunches` selects 1 to 256.

## Other GPU activity during the managed games

The counters reported work from other processes during part of the initial Orbit and Meridian series. In the busiest rendering sample, other processes accounted for 24.2% on the measured 3D counter. I repeated the full nine-launch series. Both sets are retained, including all 96 initial steady frames over 16.67 ms. The main table uses the repeat. This checks sensitivity to conditions on a desktop. It cannot attribute a delay to a particular process.

| Series | Rendering samples with at least 10% other 3D activity | Peak other 3D | Source Meridian p99, ms | Packed Meridian p99, ms | Orbit p99, ms | Late frames of 10,728 |
| --- | ---: | ---: | ---: | ---: | ---: | ---: |
| [Initial](../build/core185/meters/Frames02-summary.csv) | [132 / 240](../build/core185/meters/ActivityFrames02/Activity.csv) | 24.2% | 14.48 | 18.42 | 14.05 | 96 |
| [Repeat](../build/core185/meters/Frames03-summary.csv) | [0 / 204](../build/core185/meters/ActivityFrames03/Activity.csv) | 4.5% | 12.28 | 12.54 | 7.82 | 1 |

## Script and edit measurements

[MeasureFields.ps1](../Tools/MeasureFields.ps1) ran five versions of an 8,192-script scene with 65,536 transforms. Each moving parent has six children and a stationary anchor outside its subtree. The test checks the end of each group and the anchor. Only the transform update uses worker threads. The C# script callbacks run sequentially. There is no physics, rendering or network activity in these measurements.

Four separate processes alternated traversal order. After 48 warmup ticks each combination ran 1,200 timed ticks per process. The table shows milliseconds for each [pool of 4,800 ticks](../build/core185/Fields1/simulation.csv).

| Component values | 1 worker median | 1 worker p99 | 1 worker maximum | 4 workers median | 4 workers p99 | 4 workers maximum |
| --- | ---: | ---: | ---: | ---: | ---: | ---: |
| Script defaults | 1.27 | 2.06 | 2.59 | 0.91 | 1.32 | 1.93 |
| Overridden values | 1.32 | 1.99 | 5.71 | 0.96 | 1.47 | 1.94 |
| One shared target | 1.31 | 2.19 | 3.95 | 0.94 | 1.42 | 2.46 |
| Individual targets | 1.36 | 2.17 | 2.90 | 1.01 | 1.50 | 2.33 |
| Links between scripts | 1.30 | 2.04 | 3.84 | 0.96 | 1.66 | 2.37 |

All 48,000 timed ticks met 8.33 ms. The longest took 5.71 ms. During the timed ticks the test recorded zero managed bytes allocated on the calling thread or in a callback and no garbage collections. Opening a scene and starting play are separate costs. Across the ten combinations the median start took 4.59 to 19.04 ms and allocated 524,312 to 542,752 managed bytes.

The [authoring trial](../build/core185/Fields1/authoring.csv) alternated the gain on 1,024 scripts in reverse order. A group is one undoable command. Submitting them separately creates 1,024 commands. In 64 trials the separate calls took a median 5.052 ms. For 8,192 groups the median was 0.370 ms, p99 was 0.686 ms and the slowest took 6.82 ms. Median undo and redo took 0.014 and 0.013 ms. Every one of 256 extra groups with an invalid last entry failed without applying earlier entries.

After warming the command buffers, submission, undo and redo used zero managed bytes on the measured thread. The [private memory readings](../build/core185/Fields1/memory.csv) every 32 groups peaked at 100.39 MiB. They can miss brief peaks. [These tests](../build/core185/logs/fieldMeter1.log) cover local project calls. The MCP client, protocol, server and native memory use have separate costs.

## Native gameplay loop

The [Switchyard probe](../build/core185/Probe04.csv) ran four warmup rounds and 512 measured rounds inside the native game module. The 469,504 measured updates took 1.2 µs at the median, 2.5 µs at the 99th percentile and 125.3 µs at the maximum. No call to the Flecs allocation hooks or C++ allocation operators was recorded during these updates. This isolates the four-cart gameplay loop. The [longer integrated study](SwitchyardEvidence.md#from-c-through-the-scene-graph) includes managed dispatch and scene transforms.

## Native games at 1080p

In the [first comparison](../build/core185/Measured1/Games/summary.csv) and [second comparison](../build/core185/Measured2/Games/summary.csv), 32 processes ran 730 frames each, alternating between milestones 171 and 185. The two versions used identical native executables. See the [binary identities](../build/core185/NativeIdentities.csv). The [first](../build/core185/Measured1/Games/captures.csv) and [second](../build/core185/Measured2/Games/captures.csv) capture sets matched.

Activity counters covered every launch. The [first](../build/core185/Measured1/Coverage.csv) and [second](../build/core185/Measured2/Coverage.csv) series recorded 494 samples with no simultaneous Cosmic games detected. Other processes can still compete for time between readings. Each launch contributes eight startup frames. The remaining frames include six camera changes in Lightwell or four in Sponza. The table gives [pooled steady times](../build/core185/NativeTimings.csv) in milliseconds, excluding both startup and cuts. All p99 values use nearest rank.

| Game | Frames | Median | p99 | Maximum | Late frames | Late intervals | Late GPU |
| --- | ---: | ---: | ---: | ---: | ---: | ---: | ---: |
| Lightwell 171 | 5,728 | 6.95 | 10.96 | 14.32 | 0 | 0 | 0 |
| Lightwell 185 | 5,728 | 7.06 | 11.08 | 31.25 | 2 | 2 | 0 |
| Sponza 171 | 5,744 | 11.17 | 13.45 | 14.94 | 0 | 0 | 0 |
| Sponza 185 | 5,744 | 11.16 | 13.56 | 70.98 | 4 | 4 | 4 |

In 185, 18 of 128 startup frames exceeded 16.67 ms. The longest took 57.08 ms for Lightwell and 103.40 ms for Sponza. Lightwell exceeded budget on 0 of 48 cuts. Sponza exceeded it on 32 of 32, with 32 late GPU readings, a median frame time of 21.59 ms and a maximum of 24.09 ms. See [individual runs](../build/core185/NativeRuns.csv) and [late steady samples](../build/core185/NativeLate.csv). The [earlier intermittent delays](ComponentEvidence.md#native-sample-timing) still need investigation.

## Managed games at 1080p

[MeasureOrbit](../Tools/MeasureOrbit.ps1) ran each configuration three times with hardware tracing, no validation, four ticks per frame and a pipeline cache reused within the group. Switchyard ran 1,080 frames per process. Orbit and Meridian ran 1,200. The first eight frames count as startup. Times in milliseconds measure offscreen work and exclude display latency. Each run checked the player against a headless replay. The [Orbit and Meridian](../build/core185/meters/ActivityFrames03/Summary.csv) and [Switchyard](../build/core185/meters/ActivityYard01/Summary.csv) activity logs had 352 samples, including 310 with active rendering. No simultaneous Cosmic game was detected.

| Game | Steady frames | Median | p99 | Maximum | Late steady | Late startup | Maximum including startup |
| --- | ---: | ---: | ---: | ---: | ---: | ---: | ---: |
| [Orbit](../build/core185/meters/OrbitFrames03/summary.csv) | 3,576 | 7.02 | 7.82 | 10.28 | 0 | 0 | 16.52 |
| [Meridian from source](../build/core185/meters/MeridianFrames03/summary.csv) | 3,576 | 11.00 | 12.28 | 21.53 | 1 | 4 | 29.20 |
| [Meridian from a pack](../build/core185/meters/PackedFrames03/summary.csv) | 3,576 | 11.09 | 12.54 | 15.60 | 0 | 4 | 28.55 |
| [Switchyard from source](../build/core185/meters/YardYard01/summary.csv) | 3,216 | 8.41 | 9.95 | 11.46 | 0 | 0 | 16.55 |
| [Switchyard from a pack](../build/core185/meters/CargoYard01/summary.csv) | 3,216 | 8.42 | 9.99 | 18.06 | 1 | 0 | 18.06 |

Across [Orbit and Meridian](../build/core185/meters/Frames03-summary.csv) and [Switchyard](../build/core185/meters/Yard01-summary.csv), 2 of 17,160 steady frames, 2 steady submission intervals and 0 steady GPU measurements exceeded 16.67 ms. 10 frames exceeded the budget including startup. [Orbit and Meridian overruns](../build/core185/meters/Frames03-late.csv) · [Switchyard overruns](../build/core185/meters/Yard01-late.csv)

All six Switchyard runs advanced 4,320 fixed ticks, reporting zero dropped ticks, dropped events, retries or managed callback bytes. All ended at world digest `94125ecafc8b73e9`. The p99 scene time was 0.09 ms with source art and 0.11 ms with a pack. This combines several tasks in the player. The game loop in isolation has different costs.

## Relay at 1080p

The [offscreen player](../build/core185/meters/Relay01/settings.json) ran 16 laps at 1920 × 1080 with hardware ray queries, four fixed ticks per rendered frame and validation off. Each lap replayed 828 ticks and checked the final 126 matrices against the headless simulation. All 13,248 ticks completed without a dropped tick, dropped input event, retry or measured allocation in the managed callbacks. Every replay ended at the expected world digest `e1c28f9184922bb9`.

The [frame data](../build/core185/meters/Relay01-summary.csv) separates the first eight frames of each launch from the remaining 199. The table shows steady times in milliseconds. The last column counts readings above 16.67 ms during startup. The different rows can be late on the same frame.

| Metric | Steady samples | Median | p95 | p99 | Maximum | Late steady | Late startup |
| --- | ---: | ---: | ---: | ---: | ---: | ---: | ---: |
| Frame | 3,184 | 5.10 | 5.83 | 6.23 | 8.38 | 0 | 1 |
| Scene | 3,184 | 0.08 | 0.13 | 0.16 | 0.31 | 0 | 0 |
| Submission interval | 3,184 | 5.11 | 5.84 | 6.24 | 8.39 | 0 | 0 |
| GPU | 3,184 | 5.12 | 5.82 | 6.16 | 6.44 | 0 | 0 |

The longest frame including startup took 26.66 ms. [Individual overruns](../build/core185/meters/Relay01-late.csv) include frame numbers and phases. A [separate activity trace](../build/core185/meters/ActivityRelay01/Summary.csv) recorded 64 samples with 29 during rendering and no simultaneous game detected. Other processes reached 4.37% 3D usage. Sampling can miss short overlaps. These results exclude desktop presentation and the time to initialize graphics.

### Individual steady samples

Across the six [managed player configurations](../build/core185/meters/PlayerLate-audit.csv), [2 of 20,344 steady samples](../build/core185/meters/PlayerLate.csv) exceeded 16.67 ms on at least one measurement. The largest reading was in Meridian run 2, frame 680. The frame took 21.53 ms, the submission interval 21.54 ms and the GPU work 10.85 ms. The frame, interval and GPU counters include overlapping work. These readings alone cannot establish the cause.

| Player | Run | Frame | Frame ms | Interval ms | Scene ms | GPU ms |
| --- | ---: | ---: | ---: | ---: | ---: | ---: |
| Meridian | 2 | 680 | 21.53 | 21.54 | 0.01 | 10.85 |
| Cargo | 2 | 154 | 18.06 | 18.06 | 0.06 | 8.10 |
