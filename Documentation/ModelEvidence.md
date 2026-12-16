# Model import, placement and export

Use [the model guide](Models.md) to create a game from a glTF or GLB file. These checks cover source ownership, project publication, detached instances and the exported game. They ran on the Windows x64 development machine with a Ryzen 7 5700X and an RTX 5070 Ti.

## What becomes part of the project

The project copies the selected input files, records persistent mesh and material IDs and stores each reusable assembly in the editable library recipe. The imported game can still open without the original art folder. The first model in a new project is available immediately. Version-one source recipes stay readable. Adding a reusable model writes version two. A runtime pack needs neither the editable model table nor a copy of the source tree.

A review has its own staging directory. Each selected file is copied from the exact bytes that the importer read. An accepted model keeps its original local transforms and active scene selection. A group at the origin lets a script move an entire copy. Unused glTF scene roots do not become extra objects in the game.

| Check | Result |
| --- | --- |
| [New project](../build/core198/logs/auditsource1.log) | Imported 13 meshes from GLB and a two-mesh selection from glTF. Verified separate project IDs, original model identity, alternate mesh selection, script attachment and 120 ticks with the source folder offline. Eight failed project creations left their destinations intact. |
| [Selection and persistence](../Tests/Content.cpp) | Selected a nondefault glTF scene, checked exact object and asset IDs, reopened it and used it again. A material edit or moved unrelated buffer cannot change a reviewed placement. Replacing the hierarchy file invalidates its selection. |
| [Deep hierarchy](../Tests/ScenePrefabs.cpp) | Converted a reversed chain of 32,768 nodes using an iterative traversal. Copies keep parent order and remap internal links. Rejected invalid dense IDs, unsupported content and missing parent links. |
| [Catalog change](../Tests/ScriptAllocations.cpp) | Committing an addition that preserved all existing bindings made zero counted C++ allocations with 65,536 retained objects. The check covers the in-memory commit after preparation. Importing, saving and installing GPU resources cost more. |
| [Script bridge](../Tests/ContentBridge.cpp) | Checked the staged recipe, selection, stale revisions, changed files, failed publication, retry and lifetime of the placement after closing its request. |
| [Managed project review](../build/core195/logs/models4.log) | Placed two seven-object GLB assemblies in one edit, moved one from a script, stopped and checked undo and redo. Added glTF, reopened the game and reproduced the world. The fixture rejected 24 invalid or conflicting requests. [The earlier run](../build/core195/logs/models3.log) followed the same path. |

The [native Release suite](../build/core198/logs/testReleasecpu1.log) passed twice. An earlier build of the review path also passed [Debug](../build/core194/logs/testDebugcpu2.log) and [two AddressSanitizer runs](../build/core194/logs/testReleaseasan1.log). The sanitizer results cover the native fixtures in that build. They do not measure WPF, drivers or arbitrary game code.

## Publication and recovery

1. The loader stages a separate revision. A worker validates every dependency and builds the new catalog, model and resource streams. Previous IDs retain their kinds and material slot counts.
2. While the user reviews the selection, Studio keeps its private staged copy. The MCP review holds a bounded proposal and discards the temporary copy. Committing through that connection requires restaging with the same model ID and obtaining the exact reviewed digest.
3. Before publication the [project service](../Tools/CommandLine/Authoring/ProjectModels.cs) checks the source recipe under a cooperating writer lock. It verifies all previous and new dependencies, including a same-size modification with the original timestamp. Unreviewed extra files are refused. A changed scene revision invalidates the command.
4. The command moves the reviewed directory and replaces the recipe with a backup. Only then does the session activate the catalog. A failed operation before replacement leaves the old recipe valid. An interruption can leave an unreferenced source folder. The file operations cannot provide one atomic filesystem transaction for the whole tree.
5. Placing copies changes the scene independently. Undoing placement removes all new objects and restores the previous document content. It retains the ID high-water mark. Saving that value prevents an old ID from being issued again. A separate scene save is needed to persist placements.

The [project dialog](../build/core187/logs/auditpanel2.log) checked rejected settings, retry and cancel before opening the new game and applying a script. The [library dialog](../build/core198/logs/auditmodelPanel1.log) reviewed a 12-object assembly with 11 mesh instances and seven distinct meshes. It placed two copies alongside the case, bezel and camera. At tick 90 only the scripted parent had moved. The test exercised a stale edit, conflicting files and shutdown with a pending review.

## Human and agent access

The [MCP fixture](../Tests/Managed/StudioChecks/ModelAgent.cs) opens three Studio processes with different capabilities. Each can inspect and place accepted models. The importer can also inspect `Incoming`, review and publish a new source. Only the exporter can package a game. No session gets script authoring, prefab writes, checkpoint access or arbitrary save destinations from its model permission.

The [development session](../build/core199/logs/auditagentModels1.log) tested a source replacement with identical size and timestamp, mismatched and consumed review receipts, changed revisions, independent placement, undo, playback and reopening. The import lived in the library across processes. The scene itself stayed unchanged on disk. Each client rebuilt the same edit, attached the game’s existing movement component and ran it for 92 fixed ticks.

The [export check](../Tests/Managed/StudioChecks/ModelExport.cs) moved the game out of the project and ran it with recorded input, then replayed the recording. The [player](../build/core199/ModelAgent1/Player.log), [replay](../build/core199/ModelAgent1/Playback.log) and Studio reached the same world digest `3402e60df1ebdf94`. The two [standalone](../build/core199/ModelAgent1/Player.png) [frames](../build/core199/ModelAgent1/Playback.png) matched at 1920 × 1080 with zero reported validation errors. The test checks the player pixels against its own replay. The Studio viewport uses separate display and camera settings.

## Cost of adding another source

[The fixture builder](../build/core188/PrepareModels.py) generated five source libraries from the same Meridian art. Each original source contributes 13 meshes and 16 material slots. The glTF files either point to shared dependencies or have their own physical copies. Repeated payloads still map to 13 distinct geometry streams and 16 pixel streams in the combined library. [The input list](../build/core188/Baseline/Input.csv) records the file digests.

[The driver](../build/core188/Study.py) uses the Release importer with four workers, 128-pixel textures and a density of 12. Each check stages one solar dial from an external glTF against the same accepted revision. Each addition produces one object, one mesh, six materials and five copied files. The timer includes copying the new inputs, reading and hashing prior dependencies, rebuilding the recipe and preparing the hierarchy. It excludes the first library open, removal of temporary files, a later acceptance check, publication and GPU installation.

Build 188 revisited the earlier glTF documents. Build 189 retained the accepted objects, verified every dependency and scheduled larger files first. Each direction used 15 trials and discarded the first three. Build and case order reverse on the second pass. The [checks](../build/core188/Matched1/Sources.csv) verify 300 staging operations. [Each result](../build/core188/Matched1/Measurements.csv) summarizes 24 timed operations. Both builds read the same number of bytes and produced the same BLAKE3 digest per case. The new source reused previously decoded payloads. These trials required no new image decodes or chart baking.

| Existing sources | Files after | Bytes read | 188 median ms | 189 median ms | 189 P95 ms | 189 max ms | 189 process peak MiB |
| --- | ---: | ---: | ---: | ---: | ---: | ---: | ---: |
| One source | 13 | 16,782,603 | 58.47 | 52.00 | 56.61 | 58.45 | 26.9 |
| 8 sharing files | 20 | 17,445,480 | 98.74 | 54.19 | 57.01 | 59.50 | 29.2 |
| 8 separate | 62 | 77,702,462 | 224.73 | 118.79 | 124.00 | 152.44 | 81.1 |
| 32 sharing files | 44 | 19,719,958 | 240.57 | 80.26 | 83.84 | 87.24 | 31.9 |
| 32 separate | 230 | 286,572,322 | 796.57 | 369.74 | 390.11 | 402.47 | 82.9 |

The median for 32 separate sources fell from 796.57 to 369.74 ms. When the same inputs shared files it took 80.26 ms. Each peak covers the whole process including the initial open and both revisions. A single import can take many frames. Studio prepares these files on a worker and asks for confirmation before installing them. Storage speed, parallel activity and new textures can materially change the result. These are warm local measurements on one machine.

## Script and edit measurements

[MeasureFields.ps1](../Tools/MeasureFields.ps1) ran five versions of an 8,192-script scene with 65,536 transforms. Each moving parent has six children and a stationary anchor outside its subtree. The test checks the end of each group and the anchor. Only the transform update uses worker threads. The C# script callbacks run sequentially. There is no physics, rendering or network activity in these measurements.

The [first attempt](../build/core199/Fields1/ticks-3.log) stopped on the third process, in the four-worker test of links between scripts. Its final assertion combines the tick count, callback bytes and thread bytes. That binary did not report which value differed. This table uses a fresh four-process run of the [same binaries](../build/core199/Fields2/inputs.csv). Only this complete run supports the allocation totals below.

For diagnosis, a [separate executable](../build/core199/FieldProbe/Program.cs) sampled the calling thread after each advance and retained the first 32 anomalies. Five [plain processes](../build/core199/TraceTick1/Run1.log) and five [with an allocation probe](../build/core199/TraceTick2/Run1.log) completed 120,000 timed ticks using the [same runtime files](../build/core199/FieldInputs.csv). All 100 layout and worker results reported the expected count and zero measured callback and thread bytes. The [process-wide probe](../build/core204/Probe1/Allocation.cpp) saw one 12,336-byte integer array in each instrumented process. None appeared in the per-tick counters. The cause of the original failure remains unknown. These diagnostics ran alongside other work and are excluded from the timing comparison.

Four separate processes alternated traversal order. After 48 warmup ticks each combination ran 1,200 timed ticks per process. The table shows milliseconds for each [pool of 4,800 ticks](../build/core199/Fields2/simulation.csv).

| Component values | 1 worker median | 1 worker p99 | 1 worker maximum | 4 workers median | 4 workers p99 | 4 workers maximum |
| --- | ---: | ---: | ---: | ---: | ---: | ---: |
| Script defaults | 1.22 | 2.02 | 2.87 | 0.90 | 1.44 | 1.99 |
| Overridden values | 1.23 | 2.06 | 4.50 | 0.95 | 1.43 | 2.21 |
| One shared target | 1.22 | 2.07 | 4.03 | 1.02 | 1.53 | 3.19 |
| Individual targets | 1.40 | 2.41 | 4.93 | 1.05 | 1.86 | 12.02 |
| Links between scripts | 1.37 | 2.15 | 3.09 | 0.97 | 1.65 | 2.84 |

1 of 48,000 ticks exceeded 8.33 ms. The longest took 12.02 ms. During the timed ticks the test recorded zero managed bytes allocated on the calling thread or in a callback and no garbage collections. Opening a scene and starting play are separate costs. Across the ten combinations the median start took 4.97 to 19.17 ms and allocated 524,312 to 542,752 managed bytes.

The [authoring trial](../build/core199/Fields2/authoring.csv) alternated the gain on 1,024 scripts in reverse order. A group is one undoable command. Submitting them separately creates 1,024 commands. In 64 trials the separate calls took a median 5.347 ms. For 8,192 groups the median was 0.381 ms, p99 was 0.739 ms and the slowest took 6.30 ms. Median undo and redo took 0.013 and 0.013 ms. Every one of 256 extra groups with an invalid last entry failed without applying earlier entries.

After warming the command buffers, submission, undo and redo used zero managed bytes on the measured thread. The [private memory readings](../build/core199/Fields2/memory.csv) every 32 groups peaked at 100.48 MiB. They can miss brief peaks. [These tests](../build/core199/logs/fieldMeter2.log) cover local project calls. The MCP client, protocol, server and native memory use have separate costs.

## Native gameplay loop

The [Switchyard probe](../build/core199/Probe04.csv) ran four warmup rounds and 512 measured rounds inside the native game module. The 469,504 measured updates took 1.1 µs at the median, 2.1 µs at the 99th percentile and 361.5 µs at the maximum. No call to the Flecs allocation hooks or C++ allocation operators was recorded during these updates. This isolates the four-cart gameplay loop. The [longer integrated study](SwitchyardEvidence.md#from-c-through-the-scene-graph) includes managed dispatch and scene transforms.

## Native games at 1080p

In the [first comparison](../build/core199/Measured1/Games/summary.csv) and [second comparison](../build/core199/Measured2/Games/summary.csv), 32 processes ran 730 frames each, alternating between milestones 185 and 199. The two versions used identical native executables. See the [binary identities](../build/core199/NativeIdentities.csv). The [first](../build/core199/Measured1/Games/captures.csv) and [second](../build/core199/Measured2/Games/captures.csv) capture sets matched.

Activity counters covered every launch. The [first](../build/core199/Measured1/Coverage.csv) and [second](../build/core199/Measured2/Coverage.csv) series recorded 476 samples with no simultaneous Cosmic games detected. Other processes can still compete for time between readings. Each launch contributes eight startup frames. The remaining frames include six camera changes in Lightwell or four in Sponza. The table gives [pooled steady times](../build/core199/NativeTimings.csv) in milliseconds, excluding both startup and cuts. All p99 values use nearest rank.

| Game | Frames | Median | p99 | Maximum | Late frames | Late intervals | Late GPU |
| --- | ---: | ---: | ---: | ---: | ---: | ---: | ---: |
| Lightwell 185 | 5,728 | 6.67 | 7.78 | 10.39 | 0 | 0 | 0 |
| Lightwell 199 | 5,728 | 6.66 | 7.72 | 9.74 | 0 | 0 | 0 |
| Sponza 185 | 5,744 | 11.04 | 13.19 | 14.45 | 0 | 0 | 0 |
| Sponza 199 | 5,744 | 11.00 | 13.12 | 14.93 | 0 | 0 | 0 |

In 199, 16 of 128 startup frames exceeded 16.67 ms. The longest took 54.26 ms for Lightwell and 94.99 ms for Sponza. Lightwell exceeded budget on 0 of 48 cuts. Sponza exceeded it on 32 of 32, with 32 late GPU readings, a median frame time of 21.11 ms and a maximum of 22.87 ms. See [individual runs](../build/core199/NativeRuns.csv). The [earlier intermittent delays](ComponentEvidence.md#native-sample-timing) still need investigation.

## Managed games at 1080p

[MeasureOrbit](../Tools/MeasureOrbit.ps1) ran each configuration three times with hardware tracing, no validation, four ticks per frame and a pipeline cache reused within the group. Switchyard ran 1,080 frames per process. Orbit and Meridian ran 1,200. The first eight frames count as startup. Times in milliseconds measure offscreen work and exclude display latency. Each run checked the player against a headless replay. The [Orbit and Meridian](../build/core199/meters/ActivityFrames02/Summary.csv) and [Switchyard](../build/core199/meters/ActivityYard01/Summary.csv) activity logs had 346 samples, including 305 with active rendering. No simultaneous Cosmic game was detected.

| Game | Steady frames | Median | p99 | Maximum | Late steady | Late startup | Maximum including startup |
| --- | ---: | ---: | ---: | ---: | ---: | ---: | ---: |
| [Orbit](../build/core199/meters/OrbitFrames02/summary.csv) | 3,576 | 6.96 | 7.72 | 9.18 | 0 | 2 | 17.97 |
| [Meridian from source](../build/core199/meters/MeridianFrames02/summary.csv) | 3,576 | 11.05 | 12.35 | 19.40 | 1 | 4 | 27.76 |
| [Meridian from a pack](../build/core199/meters/PackedFrames02/summary.csv) | 3,576 | 10.93 | 12.12 | 15.21 | 0 | 4 | 26.93 |
| [Switchyard from source](../build/core199/meters/YardYard01/summary.csv) | 3,216 | 8.28 | 9.57 | 25.03 | 2 | 0 | 25.03 |
| [Switchyard from a pack](../build/core199/meters/CargoYard01/summary.csv) | 3,216 | 8.26 | 9.54 | 10.85 | 0 | 0 | 14.38 |

Across [Orbit and Meridian](../build/core199/meters/Frames02-summary.csv) and [Switchyard](../build/core199/meters/Yard01-summary.csv), 3 of 17,160 steady frames, 3 steady submission intervals and 0 steady GPU measurements exceeded 16.67 ms. 13 frames exceeded the budget including startup. [Orbit and Meridian overruns](../build/core199/meters/Frames02-late.csv) · [Switchyard overruns](../build/core199/meters/Yard01-late.csv)

All six Switchyard runs advanced 4,320 fixed ticks, reporting zero dropped ticks, dropped events, retries or managed callback bytes. All ended at world digest `94125ecafc8b73e9`. The p99 scene time was 0.09 ms with source art and 0.08 ms with a pack. This combines several tasks in the player. The game loop in isolation has different costs.

## Relay at 1080p

The [offscreen player](../build/core199/meters/Relay01/settings.json) ran 16 laps at 1920 × 1080 with hardware ray queries, four fixed ticks per rendered frame and validation off. Each lap replayed 828 ticks and checked the final 126 matrices against the headless simulation. All 13,248 ticks completed without a dropped tick, dropped input event, retry or measured allocation in the managed callbacks. Every replay ended at the expected world digest `e1c28f9184922bb9`.

The [frame data](../build/core199/meters/Relay01-summary.csv) separates the first eight frames of each launch from the remaining 199. The table shows steady times in milliseconds. The last column counts readings above 16.67 ms during startup. The different rows can be late on the same frame.

| Metric | Steady samples | Median | p95 | p99 | Maximum | Late steady | Late startup |
| --- | ---: | ---: | ---: | ---: | ---: | ---: | ---: |
| Frame | 3,184 | 5.01 | 5.55 | 5.84 | 9.41 | 0 | 0 |
| Scene | 3,184 | 0.07 | 0.12 | 0.17 | 0.28 | 0 | 0 |
| Submission interval | 3,184 | 5.01 | 5.55 | 5.84 | 9.41 | 0 | 0 |
| GPU | 3,184 | 4.93 | 5.51 | 5.77 | 6.19 | 0 | 0 |

The longest frame including startup took 15.69 ms. A [separate activity trace](../build/core199/meters/ActivityRelay01/Summary.csv) recorded 64 samples with 28 during rendering and no simultaneous game detected. Other processes reached 8.69% 3D usage. Sampling can miss short overlaps. These results exclude desktop presentation and the time to initialize graphics.

### Individual steady samples

Across the six [managed player configurations](../build/core199/meters/PlayerLate-audit.csv), [3 of 20,344 steady samples](../build/core199/meters/PlayerLate.csv) exceeded 16.67 ms on at least one measurement. The largest reading was in Switchyard run 3, frame 715. The frame took 25.03 ms, the submission interval 25.04 ms and the GPU work 8.58 ms. The frame, interval and GPU counters include overlapping work. These readings alone cannot establish the cause.

| Player | Run | Frame | Frame ms | Interval ms | Scene ms | GPU ms |
| --- | ---: | ---: | ---: | ---: | ---: | ---: |
| Meridian | 2 | 771 | 19.40 | 19.41 | 0.02 | 11.06 |
| Yard | 3 | 715 | 25.03 | 25.04 | 0.09 | 8.58 |
| Yard | 3 | 718 | 19.70 | 19.71 | 0.08 | 8.32 |
