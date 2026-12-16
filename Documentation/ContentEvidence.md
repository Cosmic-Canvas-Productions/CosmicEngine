# Milestone 125 verification

Windows x64, 13 December 2026. This is the measurement record for [imported content](Content.md) and [Meridian](../Samples/Games/Meridian). The test machine has an eight-core AMD Ryzen 7 5700X with 16 logical processors and a GeForce RTX 5070 Ti. For the whole engine see [overall progress](OverallProgress.md). The [core baseline](CoreEvidence.md) and [renderer evidence](RendererEvidence.md) cover earlier milestones.

## Independent checks

- The [milestone 125 Windows run](../build/Windows-125/Verification.md) passed 113 native tests with no skips, including 89 GPU cases. CTest took 2,889.10 seconds. [Machine-readable results](../build/Windows-125/Results.xml) and [complete output](../build/Windows-125/Logs/Tests.log) accompany the [binary identities](../build/Windows-125/Binaries.csv). The [three development packages](../build/Cosmic-125) match the verified [SHA-256 values](../build/Cosmic-125/SHA256SUMS.txt).

- The CPU build with the optional managed bridge passed all 13 tests in [Release](../build/core125/logs/testcpu23.log) and [Debug](../build/core125/logs/testDebug5.log). The C17 client checks shared record sizes and field offsets. The [AddressSanitizer run](../build/core125/logs/testas7.log) repeated the three content tests five times each. An earlier injected allocation failure in the resizer led to a cleanup fix, followed by [100 successful repetitions](../build/core125/logs/codec100.log).
- A separate [Ninja build](../build/core125/portable/ninja-build.log) used MSVC RelWithDebInfo with warnings as errors and the Vulkan SDK environment variable cleared. [All 13 tests](../build/core125/portable/ninja-checks.log) passed three times. The independent DLL and importer ran from paths containing spaces and Greek characters. The [client](../build/core125/logs/ninjaClient1.log) edited and reopened a 262,144-object scene, exercised MCP with both providers and solved Meridian twice. Its cooked pack matched Release by SHA-256. These checks cover one Windows compiler.
- The [extracted C++ kit](../build/Windows-125/Native/Playback.log) passed six consumer checks including GPU resource replacement and 16 pick cycles. [Lightwell's editor](../build/Windows-125/Native/Editing.log) restored matching images over four cycles with validation. The extracted player completed 144 frames each in [automatic](../build/Windows-125/Native/PlayerAutomatic.log) and [raster](../build/Windows-125/Native/PlayerRaster.log) modes.
- The [standalone C# check](../build/Windows-125/Logs/Starter.log) compiled both included games and tested four MCP configurations. It also imported the supplied model into a new project using the [project generator](../Tools/ManagedKit/NewGame.ps1), attached the template script, saved a scene and cooked an independent pack. The [new game](../build/Windows-125/Starter/Created.png) matched all 18 world matrices at tick 120 with [zero reported validation errors](../build/Windows-125/Starter/Created.log).

## Import and pack measurements

The [measurement script](../Tools/MeasureContent.ps1) started a new importer for each cook and another for each standalone pack check. It alternated worker order, kept file caching enabled and measured open calls inside the tool. Each worker count has three fresh reads and six same-process reloads. Times below are medians. Peak working set is the highest cumulative Windows process reading in each group. It includes a retained previous library during reload. It excludes the separate GPU player. A first read in a new process may still benefit from the operating system file cache.

| Project | Workers | Import | Source reload | Open pack | Pack reload | Source peak | Pack peak |
| --- | ---: | ---: | ---: | ---: | ---: | ---: | ---: |
| Meridian | 1 | 624 ms | 25 ms | 69 ms | 57 ms | 81 MiB | 60 MiB |
| Meridian | 4 | 425 ms | 28 ms | 77 ms | 53 ms | 86 MiB | 60 MiB |
| Meridian | 8 | 413 ms | 27 ms | 66 ms | 52 ms | 85 MiB | 60 MiB |
| Sponza glTF | 1 | 33.44 s | 2.10 s | 309 ms | 173 ms | 534 MiB | 205 MiB |
| Sponza glTF | 4 | 10.75 s | 926 ms | 246 ms | 174 ms | 1,017 MiB | 206 MiB |
| Sponza glTF | 8 | 6.44 s | 739 ms | 277 ms | 179 ms | 1,600 MiB | 206 MiB |

See [Meridian readings](../build/core125/meters/Meridian03/readings.csv), [Sponza readings](../build/core125/meters/Sponza03/readings.csv) and the [Meridian](../build/core125/logs/meterMeridian03.log) and [Sponza](../build/core125/logs/meterSponza03.log) run logs. Four workers remain the default. Eight helped the larger project at a substantial memory cost.

- **Reproducibility.** Nine cooks per project produced the same SHA-256 within each set. Meridian produced 57,917,975 bytes and Sponza 209,533,614 bytes. The results apply to the tested compiler, machine and inputs.
- **Unchanged source art.** On each Sponza reload the importer read all 2,171,859,272 source bytes. It hashed 2,031,165,435 bytes of external images through a 1 MiB buffer per active reader and reused all 115 meshes and 28 materials. No image decodes or chart bakes were needed. The previous [four-worker median](../build/core125/meters/Sponza02/summary.csv) was 1.11 seconds. The [regression test](../Tests/Content.cpp) also changes image bytes without changing the file size or timestamp.
- **Unchanged data.** The previous four-worker peak for repeated pack reads was [115 MiB for Meridian](../build/core125/meters/Meridian01/summary.csv) and [405 MiB for Sponza](../build/core125/meters/Sponza01/summary.csv). The loader now checks every byte against the accepted pack before sharing its immutable streams and dependency index. The test changes a pixel while leaving the original footer intact, then recomputes the checksum without changing the source manifest. The first file must fail and the second must expose the edited pixel.
- **Shared data.** [Eight logical models](../build/core125/Shared/Shared.library.json) intentionally point to the same geometry and images. A [baseline import](../build/core125/logs/shared1.log) decoded 40 images and baked 104 mesh chart sets. [Sharing](../build/core125/logs/shared2.log) reduced those counts to five and 13, with 9.35 MB read in place of 69.6 MB. The [pack](../build/core125/logs/cookshared1.log) stores 57,965,231 bytes including metadata for 463,282,176 bytes of logical data. Savings on unique assets will be much smaller.
- **Sponza scope.** The [test recipe](../build/core125/Palace/Game.library.json) imports the separate glTF source at texture size 512 and chart density 12 with explicit approximation. It has 115 meshes, 3,747,018 triangles and 28 materials. The importer reports omitted emission and vertex colors and a translucent decal approximation. Compare visual regressions using the original FBX scene and cooker.

### Reproduce the import checks

Use a Release build in the workspace. Each command creates new files. Change the project or measurement output names before repeating. The second project requires the optional local Sponza glTF files.

```powershell
.\Tools\MeasureContent.ps1 -OutputDirectory build\MeterMeridian
.\build\Release\CosmicImport.exe create ArtExamples\main_sponza\NewSponza_Main_glTF_003.gltf build\StudySponza --size 512 --density 12 --approximate
.\Tools\MeasureContent.ps1 -Recipe build\StudySponza\Game.library.json -OutputDirectory build\MeterSponza
```

## Authoring and play

The [source player](../build/core125/logs/meridian5.log) and [packed player](../build/core125/logs/meridian6.log) each ran 100 frames with Vulkan validation, an in-game reload and a separate headless replay. The 22 world matrices matched at tick 400. The [full-resolution image](Meridian.png) came from the source run. Its [SHA-256](../build/core125/photos.csv) matches the [packed capture](../build/core125/images/meridian6.png) byte for byte. The [imported Sponza courtyard](../build/core125/images/palace6.png) used a separate camera and lighting setup. After reloading its pack the [player](../build/core125/logs/palace6.log) matched 130 world matrices at tick 200. All three runs had zero reported validation errors and zero dropped simulation ticks.

[Meridian's MCP check](../Tests/Managed/Checks/MeridianChecks.cs) detaches and reattaches a component, races an edit against a resource reload and solves the puzzle twice with different input histories. The two solutions agree on the world fingerprint `3270c5628df2935d`. Stopping play restores the authored poses. [One measured session](../build/core125/logs/mcpmer6.log) returned these 640 × 360 images over local stdio.

| Operation | Elapsed | Evidence |
| --- | ---: | --- |
| First preview | 14.58 s | [Locked](../build/core125/mcp/meridian6/Locked.png) |
| Repeat, same revision | 25 ms | [Repeat](../build/core125/mcp/meridian6/Repeat.png) |
| Fresh view after solving | 1.02 s | [Solved](../build/core125/mcp/meridian6/Solved.png) |
| End play, restore authored view | 36 ms | [Stopped](../build/core125/mcp/meridian6/Stopped.png) |
| Fresh render after accepted reload | 1.01 s | [Reloaded](../build/core125/mcp/meridian6/Reloaded.png) |

Timing includes the request and response. The fresh post-reload image matched the original bytes. The [two-model test](../build/core125/logs/mcpcontent6.log) also changed a source texture and tested rejected imports. An accepted edit changed the rendered pixels. A failed edit preserved the previous revision. The server used 27 tools with previews enabled and save-copy disabled.

The [managed verification run](../build/Windows-125/Logs/Managed.log) used a new pipeline cache directory after earlier tests on the same driver. Its first preview took 992 ms. Repeating that request took 22 ms. A fresh render after reload took 885 ms. A pipeline cache can reduce renderer startup work. A hit in the session's PNG cache avoids launching the renderer.

Initial GPU setup remains a separate cost. An [earlier launch](../build/core125/logs/launch1.log) took 23.42 seconds from the start of native loading to first submission. The renderer accounted for 22.68 seconds. That launch occurred during other development work. Use that result as a slow case. It does not isolate cold startup.

### Continuous MCP session

The [stress client](../Tests/Managed/Checks/ImportSoak.cs) ran the extracted starter with a private copy of Meridian. It kept the same stdio server alive for 375 seconds. Each cycle created and undid a group, raced two reloads at the same revision, checked the accepted library, solved the puzzle through tick 400, returned to the original poses, redid the group and deleted it. Each successful solve produced `3270c5628df2935d`. All 8,192 cycles completed, including 4,096 texture changes, 8,192 rejected competing requests and 2,048 rejected partial writes. Total work was [120,836 MCP calls and 3,276,800 ticks](../build/core125/logs/importSoak3.log). The final state query follows the last CSV row.

| Group | Cycles | Median reload pair | p99 | Slowest | Median private memory | Median handles |
| --- | ---: | ---: | ---: | ---: | ---: | ---: |
| First quarter | 2,048 | 29.88 ms | 41.46 ms | 50.78 ms | 98.07 MiB | 246 |
| Second | 2,048 | 33.24 ms | 45.22 ms | 64.49 ms | 99.25 MiB | 249 |
| Third | 2,048 | 32.73 ms | 42.68 ms | 56.43 ms | 99.11 MiB | 246 |
| Fourth | 2,048 | 36.27 ms | 69.07 ms | 144.72 ms | 99.32 MiB | 249 |

The [summary](../build/core125/ImportSession-5add6a8e80be48dcbe136909dd2c11ef/Summary.csv) uses [all readings](../build/core125/ImportSession-5add6a8e80be48dcbe136909dd2c11ef/Server.csv). The server's process peak working set was 142.19 MiB. Maximum handle count was 255. Memory and handles did not grow in proportion to the number of sessions. This exercises the headless workflow, including file I/O and MCP transport. The full native suite and a separate build were running during parts of the test. Treat these latencies as observations under load.

## Live updates

The [player check](../Tests/Managed/Checks/ImportedPlayer.cs) used a fresh project copy, a real C# player and Vulkan validation. It edited two source textures during play. Four changed layers occupied 4 MiB. All 13 meshes and 12 of 16 materials were reused. The worker decoded two images and baked no charts. A partial write failed without publishing either a screenshot or a timing file.

| Test | Worker preparation | Application thread | What the application waited for |
| --- | ---: | ---: | --- |
| [Earlier upload](../build/core125/logs/liveCheck1.log) | 39.65 ms | 5.16 ms | Queue completion |
| [Fenced upload](../build/core125/logs/liveCheck5.log) | 39.81 ms | 1.24 ms | Validation, staging and submission |

Each row is one run at 960 × 540. The shorter application wait leaves work on the GPU. A second immediate patch may wait for the prior upload. These timings do not establish end-to-end display latency.

The [capture inventory](../build/core125/managedImages.csv) compares 23 images from the development and packaged runs. All 13 Orbit images matched both the kit and milestone 124. Nine of ten Meridian images matched the kit. The [live edit](../build/managed/Meridian-13517164a1274e349b3153be8b4c1b82/Edited.png) took effect on frame 7 in the development run and on [frame 4](../build/Windows-125/Starter/Meridian-f97663cced6445f1976fe48722eab888/Edited.png) in the extracted build. Both worlds matched at tick 400. The [mean absolute RGB difference](../build/core125/editedRgb.csv) was 1.48 levels per channel on a 0–255 scale. The maximum difference was 183. All four available [frame 7 commits](../build/core125/editTimings.csv) produced identical PNGs. Scheduling the asset transition is necessary to distinguish a timing change from a rendering regression.

A [controlled follow-up](../build/core126/Phase2/Replay.csv) used a separate development build with scheduled asset installation. It applied the same two image edits on frames 4, 7, 7 and 4 in fresh processes. All four outputs matched their corresponding original PNG and the tick-400 world fingerprint. The [frame 4](../build/core126/Phase2/Run1-Frame4.log) and [frame 7](../build/core126/Phase2/Run2-Frame7.log) logs show identical upload sizes and no validation errors. The frame of the transition explains the difference in this case. Milestone 125 ships only the asynchronous request.

The [raster check](../build/core125/logs/reload8.log) and [24-cycle ray query check](../build/core125/logs/rayreload5.log) exercised superseded requests, rejected assets, allocation denial, changes during play, individual layers of a shared texture, two camera histories, a delayed pick and model replacement. A burst of 17 uploads with no intervening render retained one staging allocation. A denied 18th change preserved the previous pixels. A drain released the allocation. A separate pending upload was left for renderer destruction. Both runs enabled Vulkan synchronization validation.

Whole-model changes still require a blocking installation. The tiny test mesh itself took hundreds of milliseconds to replace in some validated runs. This remains a level-loading operation.

## Offscreen gameplay at 1080p

The [game benchmark](../Tools/MeasureOrbit.ps1) ran each case three times at 1920 × 1080 on an RTX 5070 Ti, NVIDIA driver 616.64. Each process submitted 1,200 frames and simulated 4,800 fixed ticks. The player independently replayed the same inputs and compared every world matrix. All six Meridian runs reached the same digest, `5d1c441b93a8aaa5`, with zero measured managed fixed-callback bytes. The exposed star continues to spin, so the exact tick matters. Validation was off for timing.

| Scene | Median | p99 | Slowest steady | Missed 16.67 ms on startup | Slowest overall |
| --- | ---: | ---: | ---: | ---: | ---: |
| [Meridian source](../build/core125/meters/MeridianFrames01/summary.csv) | 10.96 ms | 12.56 ms | 16.27 ms | 5 | 218.02 ms |
| [Meridian pack](../build/core125/meters/PackedFrames01/summary.csv) | 11.01 ms | 12.54 ms | 14.37 ms | 3 | 31.13 ms |
| [Orbit](../build/core125/meters/OrbitFrames01/summary.csv) | 7.19 ms | 8.12 ms | 9.84 ms | 0 | 15.52 ms |

These are elapsed frame times through submission. The first eight frames per process are reported separately from the 3,576 steady frames per case. The steady submission intervals and GPU timings also stayed within budget on this run. Offscreen testing cannot measure monitor presentation or input-to-display latency.

The [source runs](../build/core125/meters/MeridianFrames01/startup.csv) spent a median 433 ms preparing the library and CPU model. The [packed runs](../build/core125/meters/PackedFrames01/startup.csv) spent 92 ms. Times to first submission include additional renderer work. The first source run started with an empty application pipeline cache and submitted its first frame after 12.55 seconds. Its next two launches took 861 and 833 ms. The packed runs came later and may have benefited from driver caching. The startup difference cannot be attributed entirely to packing.

These timing binaries predate the change to bounded hashing on source reload. The input files were held constant. Each run folder includes settings, binary hashes, full timings and player output.

```powershell
.\Tools\MeasureOrbit.ps1 -Meridian -Frames 1200 -OutputDirectory build\TimeSource
.\Tools\MeasureOrbit.ps1 -Meridian -Pack build\MeterMeridian\run-1-workers-4.cpack -Frames 1200 -OutputDirectory build\TimePack
.\Tools\MeasureOrbit.ps1 -Frames 1200 -OutputDirectory build\TimeOrbit
```

## Preserving the native samples

The [build comparison](../Tools/CompareCore.ps1) checked the [executables](../build/Windows-125/Comparison/executables.csv) and [runtime assets](../build/Windows-125/Comparison/assets.csv) against milestone 124. Three before and after pairs rendered with validation. Each pair matched by [SHA-256](../build/Windows-125/Comparison/captures.csv).

| Scene | Milestone 124 | Milestone 125 |
| --- | --- | --- |
| Lightwell, frame 126 | [Board](../build/Windows-125/Comparison/board-before.png) | [Board](../build/Windows-125/Comparison/board-after.png) |
| Sponza tour | [Courtyard](../build/Windows-125/Comparison/tour-before.png) | [Courtyard](../build/Windows-125/Comparison/tour-after.png) |
| Sponza camera cut | [Cut](../build/Windows-125/Comparison/cut-before.png) | [Cut](../build/Windows-125/Comparison/cut-after.png) |

The [initial timing run](../build/core125/comparison.csv) overlapped another Sponza session. A spot check showed two Cosmic processes using the GPU. The Lightwell runs missed 16.67 ms on 104 steady frames in the reference and 272 in the current build. The Sponza runs missed on 683 and 564 respectively. Load varied during the comparison, so the timings cannot isolate the effect of this milestone. The image comparisons remain valid.

A separate comparison kept one Cosmic player active at a time. Each game ran four pairs of 730 frames at 1920 × 1080 with immediate presentation. The pairs alternate which build launches first. Both Sponza builds used uniform sampling at cuts. A [first repeat](../build/core125/Measured1/Games/summary.csv) reproduced the [images](../build/core125/Measured1/Games/captures.csv), but its initial Windows counter query did not pick up players created after sampling began. The [updated recorder](../Tools/MeasureGpuActivity.ps1) reads the GPU Engine category again at each interval. It pairs readings by engine instance. A [coverage check](../Tools/TestGpuActivity.ps1) joins the readings to each [timed process](../build/core125/Measured2/Games/runs.csv).

The [independent repeat](../build/core125/Measured2/Games/summary.csv) below recorded active 3D engines in [all 16 timed runs](../build/core125/Measured2/Coverage.csv). No [sample](../build/core125/Measured2/Activity.csv) saw more than one of the tracked players. The longest gap between readings in a run was 547 ms. Samples about half a second apart can miss short overlaps. Other applications can still use the GPU. Windows 3D counter sums and [NVIDIA board readings](../build/core125/Measured2/Clocks.csv) describe different scopes.

| Game and build | Steady frames | Median | p99 | Worst | Above 16.67 ms |
| --- | --- | --- | --- | --- | --- |
| Lightwell 124 | 2,864 | 6.97 ms | 8.58 ms | 15.30 ms | 0 |
| Lightwell 125 | 2,864 | 6.97 ms | 8.65 ms | 11.36 ms | 0 |
| Sponza 124 | 2,872 | 11.34 ms | 13.73 ms | 15.11 ms | 0 |
| Sponza 125 | 2,872 | 11.39 ms | 13.81 ms | 18.40 ms | 1 |

The main outlier was [Sponza run 7, frame 172](../build/core125/Measured2/Games/Sandbox-after-7.csv). It recorded 17.55 ms in presentation and 9.55 ms of GPU work. These clocks overlap. The [Lightwell reference](../build/core125/Measured2/Games/Lightwell-before-1.csv) had one long submission interval at frame 596 even though the timed frame itself stayed inside budget. The first repeat saw one steady Sponza miss in the reference and none in the current build. These short runs do not establish a performance change.

The [phase summary](../build/core125/Measured2/Phases.csv) and [list of missed frames](../build/core125/Measured2/Late.csv) retain startup and cuts. In milestone 125, nine startup frames exceeded 16.67 ms, with a worst case of 94.02 ms. All 24 Lightwell cuts stayed within budget. Both versions missed on all 16 Sponza cuts. The [validation images](../build/core125/Measured2/Games/captures.csv) matched again.

```powershell
$folder = 'build\GpuComparison'
$runs = Join-Path $folder 'Games'
.\Tools\MeasureGpuActivity.ps1 -OutputDirectory $folder -RequireActivity -FailOnOverlap -Workload {
    .\Tools\CompareCore.ps1 -ReferenceDirectory build\snapshots\124-core\Runnable -OutputDirectory $runs -Repeat 4 -Frames 730
}
.\Tools\TestGpuActivity.ps1 -ActivityDirectory $folder -ComparisonDirectory $runs
```

Add `-Nvidia` to `MeasureGpuActivity.ps1` to collect separate driver readings on a suitable system. The counter names here use English Windows. This measurement requires permission to read GPU counters. Time comparisons apply to the particular executables and hardware in the records.
