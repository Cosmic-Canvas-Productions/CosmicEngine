# Verified reuse of converted assets

[Using the project cache](ContentCache.md) describes the Studio workflow, command line and C# API. This report covers CPU import and project recovery on the Windows x64 development machine. The tests use a Ryzen 7 5700X and an RTX 5070 Ti. The importer runs without a graphics device.

## What a hit establishes

A trusted imported game can retain a single entry in `Library/Content.cosmiccache`. Source files, import settings and the saved project remain authoritative. Conversion is optional on an exact match. Reading and hashing the source bytes remains mandatory.

1. The [slot owner](../Engine/Content/Cache.cpp) checks the private path and marker. The [decoder](../Engine/Content/Pack.cpp) verifies the checksum, format and build identity. It checks counts, lengths, links and resource budgets before a library can be used. Deployment packs and private cache images have separate entry points and headers.
2. [CMake](../cmake/Content.cmake) derives the build identity from the content and codec source lists, selected supporting files, platform, compiler, flags and build configuration. The signing inputs are explicit. Changes to other code that can influence conversion must also update the input list. The digest detects incompatibility and accidental damage. It cannot establish who wrote the file.
3. [Source verification](../Engine/Content/Library.cpp) reads the recipe again, checks conversion settings, catalog entries and model links, then registers dependencies in the original order. Workers process the longest inputs first. Each job writes one digest. A successful verification allows the loader to reuse the geometry, material channels, charts, bounds and warnings. The loader carries forward the accepted dependency order.
4. A change reopens the source library with the previous conversion as a candidate for individual matches. If this fails, the loader drops the previous library and tries the sources alone. Completed verification reads count towards source I/O, so a changed file can contribute twice. A write failure leaves the successful import usable in memory.
5. The [writer](../Engine/Platform/PublishFile.cpp) finishes and closes a staging file before publication. A normal edit can replace the prior generated entry. Explicit priming at project creation only writes into an empty slot. A live model import can leave a previous entry on disk until the next open.

## Recovery and compatibility

The [native fixture](../Tests/DerivedData.cpp) compares source digests, conversion metadata and the exact bytes of deployment packs produced after cache use and fresh conversion.

| Change or failure | Checked result |
| --- | --- |
| New cache, project priming, repeated open | The first load publishes a complete entry. A later hit reuses the expected conversion and leaves the entry alone. Plain source loads keep caching disabled. |
| Equal-length edits with restored modification times | A texture edit decodes one image. A position edit rebuilds one chart. Each result agrees with fresh conversion. The old in-memory library remains usable. |
| Recipe changes | Resizing textures decodes three images without chart work. Changing chart density rebuilds one chart without decoding images. Changing the Unicode model name refreshes placement metadata. |
| Shared streams | Aliased meshes and material inputs keep sharing storage on a hit. |
| Incompatible build or wrong model link with a recomputed checksum | Reject the cached selection and reconstruct it from the current source data. |
| Damaged or missing data | A damaged owned entry can be regenerated. A failed import or cancellation leaves the previous good file intact in the exercised cases. A public pack occupying the private path stays untouched. |
| Directory, unrelated file or extra hard link in the reserved slot | Continue from source and leave the occupied path alone. |
| Eight concurrent opens of the same input | Each returned the source digest. A subsequent open found one complete reusable file. |

The [29 Release checks](../build/core202/logs/testReleasecpu1.log) and [29 AddressSanitizer checks](../build/core202/logs/testReleaseasan1.log) passed twice. The restricted environment could not exercise hard links on every run. Separate [Windows Release](../build/core202/cpu-report/LastTest.log) and [sanitizer](../build/core202/asan-report/LastTest.log) runs each confirmed hard-link isolation three times. Symbolic link cases run when the machine permits their creation. The checks cover cooperating local tools and ordinary corruption. Keep the directory private and trusted.

The [C bridge test](../Tests/ContentBridge.cpp) checks that the cache state and source counters reach the host. A [three-session Studio test](../build/core201/logs/auditagentModels1.log) exercised project creation, import, placement, reopening and export with an independent agent. The released game contains its own deployment pack. In the [separate console exercise](../build/core202/logs/guideCache1.log), both .NET processes read 8,716,494 cache bytes and wrote zero. [All 52 views](../build/core202/Sequence1.csv) matched between the development build and the extracted kit.

## Opening in a new process

The [study](../build/core202/Study.py) starts a separate Release importer with four workers for each operation. Each fixture has a freshly cooked pack and separate private cache directories for two builds. Build 201 reloads the sources and looks for individual conversion matches. Build 202 verifies all file digests first and can skip glTF decoding on a complete hit. The source and pack columns use build 202. The source path does all conversion again. The pack path uses prepared deployment data and needs no source files.

The [inputs](../build/core202/Measured1a/Inputs.csv) record executable, recipe and study hashes. Runs alternate order, with iteration zero excluded for each mode. Each row covers five measured full conversions and twenty measured opens each for the two caches and the pack. With initialization and warmups this makes 288 launches. Every launch checks the library digest, counts, stream sharing and byte budgets against the original cook. A hit must reuse every mesh and material, decode no images, bake no charts and preserve the cache timestamp. The study also verifies the cache and pack file hashes at the end.

Times are medians in milliseconds **inside the importer**. Startup of the executable, project scripts, editor UI and graphics work are outside that interval. Windows can retain pages across launches. This is a new process each time with an uncontrolled OS file cache. See the [complete timings](../build/core202/Measured1a/Timings.csv) and [summary with process time and tails](../build/core202/Measured1a/Measurements.csv).

| Library | Source | 201 hit | 202 hit | Pack | 202 hit p95 | 202 hit maximum |
| --- | ---: | ---: | ---: | ---: | ---: | ---: |
| Meridian | 433.31 | 101.57 | 91.98 | 72.07 | 109.82 | 147.12 |
| 32 shared models | 282.20 | 239.67 | 72.12 | 20.18 | 74.44 | 76.40 |
| 32 independent copies | 832.46 | 791.71 | 363.50 | 20.50 | 377.68 | 400.49 |
| Sponza glTF | 10,549.60 | 1,079.69 | 896.75 | 245.53 | 1,040.38 | 1,057.50 |

The 32-model runs cover the same 416 mesh records and 512 material slots. The shared case uses one set of files. The independent case stores equivalent files at separate paths. Each path still needs verification, even if its contents ultimately match another file. The median full hit fell by 70% with shared files and 54% with independent files. On Meridian, a much smaller scene, the improvement over the earlier cache was 9%. Individual trials overlap, and the slowest new hit was longer than the slowest old hit.

The Sponza exercise uses the [glTF import recipe](../build/core125/Palace/Game.library.json). All twenty new hits finished between 875 and 1,058 ms. A median hit took 17% less time than the previous cache and 91% less than converting from source. Loading the deployment pack remained faster at 246 ms. This is separate from the existing runnable Sponza demo, camera paths and lighting tests.

### Input traffic and memory

Values below are MiB. Source, hash-only and cache columns describe build 202 hits. Hash-only is part of the source traffic. Cache bytes are additional. Each peak is the highest reported process working set in its group, including runtime and library memory.

| Library | Source read | Hash-only | Cache read | Source peak | 201 hit peak | 202 hit peak | Pack peak |
| --- | ---: | ---: | ---: | ---: | ---: | ---: | ---: |
| Meridian | 8.30 | 7.02 | 55.23 | 85.61 | 68.30 | 61.74 | 59.29 |
| 32 shared models | 11.10 | 7.02 | 12.52 | 32.20 | 29.48 | 19.52 | 16.57 |
| 32 independent copies | 265.59 | 224.77 | 12.53 | 83.04 | 85.32 | 21.71 | 16.61 |
| Sponza glTF | 2,071.25 | 2,070.56 | 199.83 | 1,038.59 | 346.17 | 208.87 | 204.56 |

Reading more than 2 GiB of sources for a single Sponza hit is still a material startup cost. The working set stayed below 209 MiB during the measured verified opens. Large source files can be hashed in chunks without keeping the full model and decoded textures resident. This experiment measures the combined effect of validation, reads, conversion and memory use. It does not isolate storage speed or establish a target for slower disks.

### What these runs leave open

All four cases use local files, a stable project and the same machine. The integrity and fallback tests above exercise damaged and changed entries separately. They do not measure contention between active artists, a network share, a cold disk or a hostile writer. The cache currently retains one version. A large miss can require reading some source data again after a failed verification. For a finished game the independently validated pack remains the leanest path here.

## Script and edit measurements

[MeasureFields.ps1](../Tools/MeasureFields.ps1) ran five versions of an 8,192-script scene with 65,536 transforms. Each moving parent has six children and a stationary anchor outside its subtree. The test checks the end of each group and the anchor. Only the transform update uses worker threads. The C# script callbacks run sequentially. There is no physics, rendering or network activity in these measurements.

Four separate processes alternated traversal order. After 48 warmup ticks each combination ran 1,200 timed ticks per process. The table shows milliseconds for each [pool of 4,800 ticks](../build/core202/Fields1/simulation.csv).

| Component values | 1 worker median | 1 worker p99 | 1 worker maximum | 4 workers median | 4 workers p99 | 4 workers maximum |
| --- | ---: | ---: | ---: | ---: | ---: | ---: |
| Script defaults | 1.37 | 2.45 | 6.02 | 0.93 | 1.47 | 3.79 |
| Overridden values | 1.24 | 2.08 | 3.30 | 0.93 | 1.41 | 2.76 |
| One shared target | 1.31 | 2.17 | 3.68 | 1.00 | 1.67 | 3.05 |
| Individual targets | 1.27 | 2.17 | 5.45 | 1.01 | 1.52 | 2.38 |
| Links between scripts | 1.34 | 2.22 | 3.67 | 1.01 | 1.64 | 3.23 |

All 48,000 timed ticks met 8.33 ms. The longest took 6.02 ms. During the timed ticks the test recorded zero managed bytes allocated on the calling thread or in a callback and no garbage collections. Opening a scene and starting play are separate costs. Across the ten combinations the median start took 4.56 to 19.86 ms and allocated 524,312 to 542,752 managed bytes.

The [authoring trial](../build/core202/Fields1/authoring.csv) alternated the gain on 1,024 scripts in reverse order. A group is one undoable command. Submitting them separately creates 1,024 commands. In 64 trials the separate calls took a median 5.340 ms. For 8,192 groups the median was 0.397 ms, p99 was 0.718 ms and the slowest took 6.59 ms. Median undo and redo took 0.014 and 0.014 ms. Every one of 256 extra groups with an invalid last entry failed without applying earlier entries.

After warming the command buffers, submission, undo and redo used zero managed bytes on the measured thread. The [private memory readings](../build/core202/Fields1/memory.csv) every 32 groups peaked at 100.48 MiB. They can miss brief peaks. [These tests](../build/core202/logs/fieldMeter1.log) cover local project calls. The MCP client, protocol, server and native memory use have separate costs.

## Native gameplay loop

The [Switchyard probe](../build/core202/Probe04.csv) ran four warmup rounds and 512 measured rounds inside the native game module. The 469,504 measured updates took 1.5 µs at the median, 2.5 µs at the 99th percentile and 290.9 µs at the maximum. No call to the Flecs allocation hooks or C++ allocation operators was recorded during these updates. This isolates the four-cart gameplay loop. The [longer integrated study](SwitchyardEvidence.md#from-c-through-the-scene-graph) includes managed dispatch and scene transforms.

## Native games at 1080p

In the [first comparison](../build/core202/Measured1/Games/summary.csv) and [second comparison](../build/core202/Measured2/Games/summary.csv), 32 processes ran 730 frames each, alternating between milestones 199 and 202. The two versions used identical native executables. See the [binary identities](../build/core202/NativeIdentities.csv). The [first](../build/core202/Measured1/Games/captures.csv) and [second](../build/core202/Measured2/Games/captures.csv) capture sets matched.

Activity counters covered every launch. The [first](../build/core202/Measured1/Coverage.csv) and [second](../build/core202/Measured2/Coverage.csv) series recorded 472 samples with no simultaneous Cosmic games detected. Other processes can still compete for time between readings. Each launch contributes eight startup frames. The remaining frames include six camera changes in Lightwell or four in Sponza. The table gives [pooled steady times](../build/core202/NativeTimings.csv) in milliseconds, excluding both startup and cuts. All p99 values use nearest rank.

| Game | Frames | Median | p99 | Maximum | Late frames | Late intervals | Late GPU |
| --- | ---: | ---: | ---: | ---: | ---: | ---: | ---: |
| Lightwell 199 | 5,728 | 6.66 | 7.93 | 9.30 | 0 | 0 | 0 |
| Lightwell 202 | 5,728 | 6.66 | 7.77 | 9.20 | 0 | 0 | 0 |
| Sponza 199 | 5,744 | 11.02 | 13.30 | 15.34 | 0 | 0 | 0 |
| Sponza 202 | 5,744 | 11.08 | 13.30 | 14.61 | 0 | 0 | 0 |

In 202, 16 of 128 startup frames exceeded 16.67 ms. The longest took 49.79 ms for Lightwell and 100.20 ms for Sponza. Lightwell exceeded budget on 0 of 48 cuts. Sponza exceeded it on 32 of 32, with 32 late GPU readings, a median frame time of 21.33 ms and a maximum of 22.58 ms. See [individual runs](../build/core202/NativeRuns.csv). The [earlier intermittent delays](ComponentEvidence.md#native-sample-timing) still need investigation.

## Managed games at 1080p

[MeasureOrbit](../Tools/MeasureOrbit.ps1) ran each configuration three times with hardware tracing, no validation, four ticks per frame and a pipeline cache reused within the group. Switchyard ran 1,080 frames per process. Orbit and Meridian ran 1,200. The first eight frames count as startup. Times in milliseconds measure offscreen work and exclude display latency. Each run checked the player against a headless replay. The [Orbit and Meridian](../build/core202/meters/ActivityFrames02/Summary.csv) and [Switchyard](../build/core202/meters/ActivityYard01/Summary.csv) activity logs had 355 samples, including 310 with active rendering. No simultaneous Cosmic game was detected.

| Game | Steady frames | Median | p99 | Maximum | Late steady | Late startup | Maximum including startup |
| --- | ---: | ---: | ---: | ---: | ---: | ---: | ---: |
| [Orbit](../build/core202/meters/OrbitFrames02/summary.csv) | 3,576 | 7.11 | 8.39 | 43.23 | 13 | 0 | 43.23 |
| [Meridian from source](../build/core202/meters/MeridianFrames02/summary.csv) | 3,576 | 11.21 | 12.86 | 20.48 | 1 | 3 | 30.45 |
| [Meridian from a pack](../build/core202/meters/PackedFrames02/summary.csv) | 3,576 | 10.98 | 12.33 | 14.20 | 0 | 3 | 28.88 |
| [Switchyard from source](../build/core202/meters/YardYard01/summary.csv) | 3,216 | 8.46 | 10.22 | 24.09 | 3 | 1 | 24.37 |
| [Switchyard from a pack](../build/core202/meters/CargoYard01/summary.csv) | 3,216 | 8.50 | 10.20 | 16.66 | 0 | 1 | 18.85 |

Across [Orbit and Meridian](../build/core202/meters/Frames02-summary.csv) and [Switchyard](../build/core202/meters/Yard01-summary.csv), 17 of 17,160 steady frames, 18 steady submission intervals and 14 steady GPU measurements exceeded 16.67 ms. 25 frames exceeded the budget including startup. [Orbit and Meridian overruns](../build/core202/meters/Frames02-late.csv) · [Switchyard overruns](../build/core202/meters/Yard01-late.csv)

All six Switchyard runs advanced 4,320 fixed ticks, reporting zero dropped ticks, dropped events, retries or managed callback bytes. All ended at world digest `94125ecafc8b73e9`. The p99 scene time was 0.15 ms with source art and 0.13 ms with a pack. This combines several tasks in the player. The game loop in isolation has different costs.

## Relay at 1080p

The [offscreen player](../build/core202/meters/Relay01/settings.json) ran 16 laps at 1920 × 1080 with hardware ray queries, four fixed ticks per rendered frame and validation off. Each lap replayed 828 ticks and checked the final 126 matrices against the headless simulation. All 13,248 ticks completed without a dropped tick, dropped input event, retry or measured allocation in the managed callbacks. Every replay ended at the expected world digest `e1c28f9184922bb9`.

The [frame data](../build/core202/meters/Relay01-summary.csv) separates the first eight frames of each launch from the remaining 199. The table shows steady times in milliseconds. The last column counts readings above 16.67 ms during startup. The different rows can be late on the same frame.

| Metric | Steady samples | Median | p95 | p99 | Maximum | Late steady | Late startup |
| --- | ---: | ---: | ---: | ---: | ---: | ---: | ---: |
| Frame | 3,184 | 5.22 | 5.81 | 6.02 | 6.50 | 0 | 0 |
| Scene | 3,184 | 0.08 | 0.13 | 0.17 | 0.55 | 0 | 0 |
| Submission interval | 3,184 | 5.22 | 5.82 | 6.02 | 6.51 | 0 | 0 |
| GPU | 3,184 | 5.18 | 5.83 | 6.01 | 6.50 | 0 | 0 |

The longest frame including startup took 15.04 ms. A [separate activity trace](../build/core202/meters/ActivityRelay01/Summary.csv) recorded 67 samples with 31 during rendering and no simultaneous game detected. Other processes reached 23.50% 3D usage. Sampling can miss short overlaps. These results exclude desktop presentation and the time to initialize graphics.

### Individual steady samples

Across the six [managed player configurations](../build/core202/meters/PlayerLate-audit.csv), [23 of 20,344 steady samples](../build/core202/meters/PlayerLate.csv) exceeded 16.67 ms on at least one measurement. The largest reading was in Orbit run 2, frame 973. The frame took 38.35 ms, the submission interval 38.35 ms and the GPU work 43.28 ms. The frame, interval and GPU counters include overlapping work. These readings alone cannot establish the cause.

| Player | Run | Frame | Frame ms | Interval ms | Scene ms | GPU ms |
| --- | ---: | ---: | ---: | ---: | ---: | ---: |
| Meridian | 2 | 844 | 12.05 | 12.05 | 0.01 | 20.53 |
| Meridian | 2 | 846 | 20.48 | 20.48 | 0.02 | 12.45 |
| Orbit | 2 | 493 | 7.59 | 7.59 | 0.01 | 25.14 |
| Orbit | 2 | 494 | 6.97 | 6.98 | 0.02 | 31.82 |
| Orbit | 2 | 495 | 25.97 | 25.98 | 0.01 | 31.65 |
| Orbit | 2 | 496 | 31.77 | 31.77 | 0.03 | 33.27 |
| Orbit | 2 | 497 | 31.64 | 31.65 | 0.02 | 33.29 |
| Orbit | 2 | 498 | 33.26 | 33.26 | 0.02 | 32.37 |
| Orbit | 2 | 499 | 33.31 | 33.31 | 0.02 | 30.34 |
| Orbit | 2 | 500 | 32.30 | 32.31 | 0.03 | 7.06 |
| Orbit | 2 | 501 | 30.33 | 30.33 | 0.02 | 6.84 |
| Orbit | 2 | 970 | 7.60 | 7.60 | 0.02 | 30.59 |
| Orbit | 2 | 971 | 7.73 | 7.73 | 0.03 | 38.32 |
| Orbit | 2 | 972 | 30.70 | 30.70 | 0.02 | 37.70 |
| Orbit | 2 | 973 | 38.35 | 38.35 | 0.02 | 43.28 |
| Orbit | 2 | 974 | 37.74 | 37.75 | 0.03 | 37.32 |
| Orbit | 2 | 975 | 43.23 | 43.24 | 0.02 | 24.47 |
| Orbit | 2 | 976 | 37.38 | 37.38 | 0.03 | 7.21 |
| Orbit | 2 | 977 | 24.40 | 24.40 | 0.03 | 7.41 |
| Yard | 1 | 75 | 24.09 | 24.09 | 0.08 | 8.91 |
