# Engine core verification · milestone 124

This is the historical baseline. The [overall report](OverallProgress.md) tracks the current implementation, with the new import, reload and gameplay measurements in [milestone 125 verification](ContentEvidence.md).

Windows x64, 13 December 2026. These results belong to the [engine core](EngineCore.md), [scene implementation](Scenes.md) and [C# preview](Managed.md). The pre-core reference is [123-decals](../build/snapshots/123-decals). The linked logs and ZIP files are local build outputs. The [renderer evidence](RendererEvidence.md) covers separate investigations.

## Current Windows build

The latest [source snapshot](../build/snapshots/124-core) includes the game executables and [a copy of the test evidence](../build/snapshots/124-core/TestRun/Index.md). The [local Windows packages](#local-windows-packages) are intended for development. The results here cover one Windows machine. [Release risks](Stability.md) remain open.

| Question | Result |
| --- | --- |
| Can a creator attach C# components and play the scene? | [Orbit and MCP](#abi-9-gameplay) share the scene model. Undo and redo reproduced the expected Vulkan images byte for byte. |
| Did the samples survive the move? | [All 110 tests](#regression-checks) passed. The board, tour and camera-cut images matched the pre-core executables for the same settings. |
| Does the core leave room for gameplay? | [CPU overhead](#core-overhead) stayed below one microsecond per frame in the median batches with a hidden window and one key event. The [allocation probe](../Tests/ScriptAllocations.cpp) counted no steady C++ allocations in its simulation workload. |
| Did all three games meet 60 Hz? | [Two 1080p series](#sustained-1080p-runs) met the target on all 73,248 steady frames and corresponding submission intervals in the current players. Fifteen startup frames and 117 Sponza cuts exceeded 16.67 ms. The [long validation run](#in-game-verification) exposed and verified a fix for a stall in the sample timing collector. |
| Can the script workload sustain 120 Hz? | In [one simulated hour](#one-continuous-simulated-hour) with 8,192 scripts, four workers exceeded 8.33 ms once in 432,000 ticks. With one worker, 15 ticks exceeded it. The [shorter trials](#recorded-tick-times) exercise other hierarchies. |
| How are competing edits handled? | The [MCP session](#long-running-mcp-session) rejected all 98,304 conflicting edits. [Creating 1,024 objects together](#grouped-authoring) cost 12.70 ms in a scene of 65,536. Keep structural changes outside the tick. |
| What did the memory checks show? | [Sponza](#sponza-endurance) maintained 589 GPU allocations after warm-up over 108,000 frames. A [262,144-object scene](#large-scene-files) used about 253 MiB of process working set through save. These are different workloads. |

For a new build, start with the [reproduction commands](#reproduce) and [performance checks](#checking-a-performance-target). Historical measurements below are labelled separately. Pooled frame percentiles and the worst run's percentile answer different questions.

## Reading the numbers

The test PC used Windows build 26300, a Ryzen 7 5700X and an RTX 5070 Ti with NVIDIA 616.64. Timed runs used MSVC Release builds and .NET 10 SDK 10.0.403 for managed code. Run one benchmark at a time. Close unrelated GPU workloads. Compare the same camera, output size, lighting, visibility path, driver and presentation mode. Run validation separately from performance tests.

- `FrameMs` spans CPU scene preparation through the render call, including driver and queue waits inside that call. `SceneMs` is the part before the render call. `IntervalMs` is the spacing between completed submissions. `GpuMs` comes from GPU timestamps. CPU and GPU work can overlap. Adding their times would double-count waiting.
- Percentiles use nearest ranks. Steady samples exclude startup and camera cuts as classified in each timeline. Keep startup and cuts in the evidence because visible stalls still matter. A 60 Hz frame has 16.67 ms, while a 120 Hz fixed tick has 8.33 ms. The two budgets cover different workloads.
- Measurements describe this machine and workload. They cannot promise the same frame rate on other hardware or in scenes with different content. In particular, offscreen rates give no display latency guarantee.

## Regression checks

The [current Release suite](../build/core124/meter110.log) passed **110 of 110 tests** in 2,155.98 seconds. It included 88 GPU cases. The [JUnit results](../build/core124/meter110.xml) contain no failures, skips or disabled tests. The [detailed output](../build/core124/meter110Details.log) includes the Unicode catalog fixture, the real-time retry test, the timing recorder allocation test, raw tick report checks, Lightwell and Sponza. Spotlight and software tracing tests passed. Their earlier [intermittent failures](Stability.md) remain open.

The [previous shared-loop build](../build/core124/groups109.log) passed all 109 tests before the timing recorder change. Its [JUnit report](../build/core124/groups109.xml) and [detailed output](../build/core124/groups109Details.log) record the same 88 GPU cases.

The [initial run](../build/core124/release.log) passed 100 tests after moving both native samples to the shared loop. The [second run](../build/core124/full106.log) passed 106 including 88 GPU cases. Later builds added the catalog, native allocation check, UTF-8 path coverage and a CPU performance report fixture. The [first 109-test run](../build/core124/verified109.log) passed with zero skips, including all 88 GPU cases. Its [detailed output](../build/core124/verified109Details.log) and [JUnit results](../build/core124/verified109.xml) precede the final scene writer changes. The [next full run](../build/core124/current109.log) also passed all 109 in 2,272 seconds, with [no skipped cases](../build/core124/current109.xml). That [build](../build/core124/current109Details.log) included the revised writer and preceded grouped creation and the application clock correction.

| Check | Evidence |
| --- | --- |
| Isolated builds | [Core](../build/core124/portable/core-checks.log) and [scenes with the scripting bridge](../build/core124/portable/recorder-checks.log) passed three repetitions with the Vulkan SDK environment cleared. Both builds used Greek directory names and `CMAKE_COMPILE_WARNING_AS_ERROR=ON`. |
| CPU-only Debug | [Ten tests](../build/core124/authoring/meterDebugTests.log), including allocation failure during hierarchy construction and structural edits, deep hierarchies, concurrent saves and undo limits |
| MSVC AddressSanitizer | [Ten core, scene and bridge cases](../build/core124/sceneTest/cpuAsanMeterTest.log) and [four application, recorder and publication cases](../build/core124/sceneTest/engineAsanMeterTest.log), five repetitions each, optimized with debug information |
| Core, scenes and application | [16 focused tests](../build/core124/meterFocus.log) with [detailed output](../build/core124/meterFocusDetail.log), including 20,000 concurrent diagnostic writes, 4,096 randomized transform batches, a chain of 65,536 nodes and 128 isolated play sessions and 128 deletions and restorations of scattered subtrees |
| Real scene and GPU picks | The CPU test used two instances of an imported Sponza column with two material slots. The Vulkan fixture exercised 16 play cycles, accepted 16 fresh picks and rejected 16 delayed hits. Reported GPU allocation stayed at 102,157,872 bytes. |
| Preserved assets | All [eight SHA-256 hashes](../build/core124/assetMatch.csv) match the reference, including the original board, display transform, environment and cooked Sponza files. |
| Time and retries | [Clock](../Tests/Core.cpp), [frame sequencing](../Tests/FrameScheduler.cpp) and [application](../Tests/Application.cpp) check tick conservation, stalls, pause, input loss, exceptions and repeated render attempts |
| Scripting DLL | A [C17 consumer](../Tests/ScriptBridge.c) checks record sizes, pointer offsets, callbacks, stale tokens, 65,536 ticks, isolated play and history. Configure the scene build with `-DCOSMIC_MANAGED=ON` to run [this test](../build/core124/authoring/pathBridgeTests.log) without a managed runtime. |
| Resource paths | [SDL probe](../build/core124/path/result.log) reproduced a missing display transform in a folder with spaces and Ω. With [UTF-8 conversion](../Engine/Core/Paths.hpp), [Lightwell](../build/core124/meter-utf8-lightwell.log) and [Sponza](../build/core124/meter-utf8-sponza.log) rendered identical reference captures from a Greek-named folder. Both reported zero validation errors. |
| Static analysis | [Clang-Tidy 22.1.3](../build/core124/analysisChecked/summary.csv) examined 15 translation units with selected analyzer, bugprone and performance checks. That pass left [one diagnostic](../build/core124/analysisChecked/Publication.log) in the existing renderer's iris calculation. Valid blade counts from 3 to 16 convert exactly to float. |

The [workspace consumers](../build/core124/authoring/pathMainColumn.log), [extracted SDK clients](../build/core124/authoring/meterKitStandalone.log) and [C bridge test](../build/core124/authoring/pathBridgeStandalone.log) now take Windows paths containing Ω and Greek directory names on the command line. Before the fix a narrow command line lost characters even when the file APIs supported Unicode. The C and C++ console tests now read wide arguments. The SDL consumer receives UTF-8 and converts to a filesystem path. A [CTest fixture](../cmake/Scene.cmake) uses a Unicode directory even with an ASCII checkout.

An [independent Ninja build](../build/core124/portable/ninja-build.log) used MSVC with `RelWithDebInfo`, embedded debug information and warnings treated as errors. It used the cached GLM source and hash-checked yyjson files, with `VULKAN_SDK` cleared. It passed [three repetitions of all ten CPU tests](../build/core124/portable/ninja-checks.log). Separate copies of the check client and MCP server used [that DLL](../build/core124/portable/ninja-binaries.csv) in a Greek directory. The [managed checks](../build/core124/portable/ninja-managed.log) included 100 play restarts and 23 tools over stdio with previews disabled. A [262,144-object round trip](../build/core124/portable/ninja-docs.log) produced the identical SHA-256 digest as the [Release build](../build/core124/authoring/finalDocuments/trials.csv). Both build generators used the same compiler on Windows.

The allocation-failure tests uncovered an MSVC Debug termination during creation of an iterator proxy in an allocator-only constructor. Creating empty vectors with the throwing size constructor lets the failure unwind. The same test exercises successively larger memory budgets and checks for retained bytes. The 65,536-node graph tracked 15,991,304 bytes in Release including staging and traversal storage. This excludes the document, runtime components and renderer.

The [structural edit test](../Tests/ScriptAllocations.cpp) forces successive C++ allocations to fail on the owner thread during deletion, restoration, grouped creation, undo and redo. After each exception the test checks the encoded document, world handle, revision, selection, retained history bytes and undo and redo availability. It retries the same command against the original revision. The test also checks that a surviving row keeps its material and script storage through removal and insertion.

- [Release](../build/core124/authoring/faultReleaseTests.log) recovered from 163 injected failures. Its separate simulation probe counted zero C++ allocations on all threads over 240 ticks and 60 render retries. [Five additional runs](../build/core124/sceneTest/cpuAsanFaultTest.log) passed with AddressSanitizer.
- [Debug](../build/core124/authoring/faultDebugTests.log) passed all nine CPU cases. It injected 124 failures in the structural test, skipping allocations below 64 bytes to avoid throwing from checked iterator proxy constructors marked `noexcept`.
- [Structural edits](../build/core124/authoring/membership.csv), [the allocation probe](../build/core124/authoring/recovery.csv) and [the clock change](../build/core124/authoring/walltime.csv) passed the selected static checks apart from enum width suggestions for `Kind`, `AssetKind` and `WindowMode`. The latter is a configuration field. It is never stored per entity or frame.

A [second static pass](../build/core124/roundtrip/analysis.csv) included all Clang-Tidy performance checks for the updated reader, writer, catalog and scene file tests. After making optional [negative fixtures](../Tests/SceneDocument.cpp) explicit, the remaining [suggestions](../build/core124/roundtrip/analysis-SceneDocument.log) concerned two enum widths. In both records the next field is an aligned 64-bit ID. A smaller enum would leave the same stride on x64. The adjusted fixture passed in [Debug](../build/core124/roundtrip/fixtureDebugTests.log) and [five sanitizer repetitions](../build/core124/sceneTest/cpuAsanFixtureTest.log).

### Real time across render attempts

The [earlier application loop](../build/core124/sceneTest/clockBaselineTest.log) sampled the clock before every render attempt. A retry or exposure slice could lose elapsed time without increasing the dropped tick count. Scripted playback supplies an exact number of ticks and could not expose this defect.

[The corrected loop](../Engine/Application/Application.cpp) samples once when a new logical frame begins. The [test](../Tests/Application.cpp) bounds elapsed time using timestamps taken inside render callbacks. It repeats a render and an exposure slice, verifies that the next frame includes the full interval and repeats the sequence with an explicit time reset. A separate fixed clock verifies tick counts and catch-up drops. It passed [100 consecutive lifecycle runs](../build/core124/sceneTest/clockFixedTest.log) and [five repetitions with windowing and scene publication](../build/core124/sceneTest/engineAsanClockTest.log) under AddressSanitizer.

## Reproduce

Use the [build instructions](../README.md#build-on-windows) and a fresh output directory for each run. The GPU suite includes window and offscreen cases. The optional [managed checks](../Tools/BuildManaged.ps1), SDK consumers and benchmarks run separately.

```powershell
cmake --build build --config Release --parallel 1
ctest --test-dir build -C Release --parallel 1 --output-on-failure
.\build\Release\CosmicMeasureCore.exe --window
.\Tools\CompareCore.ps1 -ReferenceDirectory 'build\snapshots\123-decals\Runnable' -Repeat 4
.\Tools\BuildManaged.ps1 -Player
.\Tools\MeasureScripts.ps1 -RecordTicks -Repeat 10
.\Tools\MeasureScripts.ps1 -RecordTicks -Repeat 10 -Topology
.\Tools\MeasureScriptSoak.ps1 -Ticks 432000 -FourFirst
.\Tools\MeasureOrbit.ps1 -Repeat 3
.\Tools\MeasureOrbit.ps1 -Size 1280x720 -Repeat 1 -Frames 16384 -Validation
```

## Checking a performance target

Use a new folder for each set of measurements. This example keeps the raw timelines, captures, settings, binary hashes and summary together. It requires the native and managed Release builds and the reference programs described above.

```powershell
$folder = (New-Item -ItemType Directory -Path ("build\measure-" + (Get-Date -Format 'yyyyMMdd-HHmmss'))).FullName
$reports = @{
    Native   = "$folder\native"
    Orbit    = "$folder\orbit"
    Layouts  = "$folder\layouts"
    Topology = "$folder\topology"
}
.\Tools\CompareCore.ps1 -ReferenceDirectory 'build\snapshots\123-decals\Runnable' -OutputDirectory $reports.Native -Frames 4096 -Repeat 3
.\Tools\MeasureOrbit.ps1 -OutputDirectory $reports.Orbit -Frames 4096 -Repeat 3
.\Tools\MeasureScripts.ps1 -OutputDirectory $reports.Layouts -RecordTicks -Repeat 10
.\Tools\MeasureScripts.ps1 -OutputDirectory $reports.Topology -Topology -RecordTicks -Repeat 10
.\Tools\CheckCoreBudgets.ps1 @reports | Export-Csv "$folder\summary.csv" -NoTypeInformation
.\Tools\CheckCoreBudgets.ps1 @reports -Policy P99
```

[CheckCoreBudgets](../Tools/CheckCoreBudgets.ps1) reads saved results and outputs PowerShell objects. It never launches a game. Give the benchmark scripts separate new output directories using `-OutputDirectory`. Use at least three runs per benchmark, with the same machine and driver. Run Orbit at 1920 × 1080 with validation off and the default tracing path. The native games use immediate presentation. Use the same C# game, engine library and native bridge for the layout, topology and player runs. To inspect the saved measurements from the latest run on this PC, use the paths below.

```powershell
$reports = @{
    Native   = 'build\core124\uniformNative'
    Orbit    = 'build\core124\uniformGroups'
    Layouts  = 'build\core124\recorded\layouts'
    Topology = 'build\core124\recorded\tree'
}
.\Tools\CheckCoreBudgets.ps1 @reports -FrameHz 60 -TickHz 120 -Workers 4 |
    Format-Table Workload,Metric,Phase,RunP99Ms,PeakMs,SamplesOver,RunsOver
.\Tools\CheckCoreBudgets.ps1 @reports -Policy P99
.\Tools\ReadScriptTicks.ps1 $reports.Layouts -OnlyLate
.\Tools\ReadScriptTicks.ps1 $reports.Topology -OnlyLate
```

The tool checks the driver and viewport, frame counts, phase order, timing values, worker count, script cases and shared assembly hashes. The [fixture](../Tests/CoreBudgets.ps1) verifies the checks with late submissions in both 365- and 366-frame runs, deliberately mismatched binaries, missing data and invalid times. CTest runs the fixture on the CPU. Real machine timings are opt-in.

Use [ReadScriptTicks](../Tools/ReadScriptTicks.ps1) with a folder produced by `MeasureScripts -RecordTicks`. Each measured process writes the durations of ticks 25 to 264 for every trial after measurement. The reader checks the file hash, layout, script count, worker count, sample count, collection counts and four statistics recomputed from the individual durations. Use `-OnlyLate` to see the run and simulation tick of each miss. Each garbage collection count covers the entire 240-tick trial. The measurement loop takes the same timestamps with or without recording. A test [with two late ticks](../Tests/CoreBudgets.ps1) still passes the p99 policy. It must fail the stricter policy and the reader must reject modified data.

- `Report` returns all rows. `RunsOver` counts runs with at least one sample over the target. `SamplesOver` counts individual late frames, intervals and recorded ticks. In reports without individual tick recordings, a failing script workload has an unknown count and the field stays blank. `RunP95Ms` and `RunP99Ms` show the highest per-run percentile across the trials. `PeakMs` retains the largest individual measurement.
- `P99` fails if any steady run's 99th percentile misses its target. `Steady` checks every steady sample. `All` also includes startup frames, warm-up and camera cuts. Incomplete evidence fails all policies.
- A frame and its submission interval are tested separately. The first frame has no preceding interval. No loading or pre-frame process startup time is included in these rows. The scripted 65,537-transform cases measure a single fixed tick without rendering. The different budgets are independent.

On the earlier ABI 8 build, the [four-worker](../build/core124/budgetFinal.csv) and [one-worker](../build/core124/budgetSingleFinal.csv) reports reuse the same 3,907 steady frames from Lightwell, Sponza and Orbit. The slowest steady submission interval was 13.993 ms. Each worker setting covers 14,400 scripted ticks, including both layout and topology trials. Their worst tick was 5.991 ms for one worker and 2.691 ms for four. The [policy run](../build/core124/acceptanceFinal.log) passed `Steady` at 60 Hz with 120 Hz scripted ticks. `All` detected startup misses in all three games and camera cut misses in Sponza.

## Scripted worlds

### One continuous simulated hour

[MeasureScriptSoak](../Tools/MeasureScriptSoak.ps1) runs [a shuffled scene](../Tests/Managed/Checks/ScriptSoak.cs) with 8,192 moving parents, seven children per parent and one fixed camera. Each worker setting gets its own process. First, the program records 512 startup ticks, stops play, then starts again with 24 warm-up ticks. From tick 25 onward it times every revision read and single-tick advance without file access or pauses between batches. Input cycles through left, neutral and right every 97 ticks. The measurement includes all C# updates and native pose propagation. It excludes drawing, loading and the later pose comparisons. These runs used the normal .NET settings.

| Maximum workers | Ticks | Median ms | p99 ms | p99.9 ms | Peak ms | Over 8.33 ms | Longest streak |
| ---: | ---: | ---: | ---: | ---: | ---: | ---: | ---: |
| [4](../build/core124/continuous/verifiedHour/ticks-4.json) | 432,000 | 1.733 | 2.288 | 2.886 | 10.853 | 1 | 1 |
| [1](../build/core124/continuous/verifiedHour/ticks-1.json) | 432,000 | 3.092 | 4.037 | 4.952 | 18.606 | 15 | 2 |

The [two runs](../build/core124/continuous/verifiedHour/summary.csv) took 764.74 and 1,372.66 seconds of wall time for one hour each of 120 Hz game time. Neither measured session reported a managed collection or any managed bytes on the calling thread or in the timed callbacks. The callback count is part of the thread count. Each startup trace recorded 72 bytes on the calling thread including 24 in callbacks. Startup peaks were 5.810 and 7.664 ms. These counters do not cover the native heap, other threads or the GPU. See the [separate native allocation test](../Tests/ScriptAllocations.cpp).

The [independent check](../build/core124/continuous/verifiedHour/independent.log) reproduced the quantiles, [late ticks](../build/core124/continuous/verifiedHour/late.csv), streak lengths and hashes from the raw records. The slowest four-worker tick was 212,185. The slowest one-worker tick was 65,862. Neither run would pass `-RequireEveryTick`. The raw durations cannot identify what caused a delay.

The test checks the parent, component, local transform and world transform on every moving group and its children. The expected angle uses the sum of input directions and tick number. It also checks the fixed camera. Both runs produced identical SHA-256 digests of all 131,074 matrices at the end of play and restored the original pose digest on stop.

#### Allocation investigation

The [first continuous run](../build/core124/continuous/hour/ticks-4.json) reached the same final pose but [failed the allocation check](../build/core124/continuous/hour/run-4.log). It recorded 6,320 bytes on the calling thread and three ticks over 8.33 ms. A [diagnostic replay](../build/core124/continuous/tracked/run.log) located 6,192 bytes at tick 131 during the advance and 128 bytes at iteration 10,000 outside the engine calls. The smaller event also occurred in [a four-object fixture](../build/core124/continuous/tiny/run.log). The larger one was intermittent and occurred during the first few hundred ticks. The original run charged none of those bytes to the inner script callbacks. A separate [one-worker probe](../build/core124/continuous/tracked3/run.log) charged 6,192 there. These counters identify a time window. The precise source of the allocation remains undetermined.

Separating the timing method from setup and JSON output removed the 128-byte observation on the [small fixture](../build/core124/continuous/loopSmall/run.log) and in [both](../build/core124/continuous/loopSplit/run.log) [large probes](../build/core124/continuous/loopSingle/run.log). The new harness preserves startup separately and still rejects any managed bytes in the measured loop. Only the checks assembly changed between [the original build](../build/core124/continuous/beforeSoak.csv) and [the final measurement](../build/core124/continuous/verifiedHour/binaries.csv). Both the [511-tick run](../build/core124/continuous/condition/independent.log) and the [10,730-tick run](../build/core124/continuous/shortened/independent.log) passed with reversed worker order. [Invalid lengths and existing output directories](../build/core124/continuous/testBounds.log) were rejected without changing recorded data.

### Recorded tick times

The [updated measurement program](../build/core124/recorded/build.log) used the same [game and runtime binaries](../build/core124/recorded/after.csv) as the [previous recorder](../build/core124/recorded/before.csv). Only the checks assembly changed. The new program passed the [lifetime and MCP tests](../build/core124/recorded/managed.log). The [3,360-tick smoke test](../build/core124/recorded/smoke/trials.csv) is excluded from the following figures.

The [file orders](../build/core124/recorded/layouts/stats.csv) and [parent arrangements](../build/core124/recorded/tree/stats.csv) below cover 65,537 transforms and up to 8,192 scripts per world. Ten processes per study each ran every case with both worker settings. Each trial recorded 240 fixed ticks after 24 warm-up ticks. No trial reported a managed collection or allocated bytes in the measured managed callbacks or on the calling thread. This is a fixed simulation measurement. It excludes rendering and loading.

| Maximum workers | Ticks | Worst run p99 | Peak tick | Ticks over 8.33 ms |
| ---: | ---: | ---: | ---: | ---: |
| [1](../build/core124/recorded/groups-1.csv) | 28,800 | 4.934 ms | 10.129 ms | 1 |
| [4](../build/core124/recorded/groups-4.csv) | 28,800 | 2.389 ms | 2.659 ms | 0 |

An [independent count](../build/core124/recorded/independent.log) over all 57,600 original samples found the [same late tick](../build/core124/recorded/late.csv). In [run 4](../build/core124/recorded/layouts/ticks-4.json), tick 235 with 4,095 active scripts took 10.1286 ms on one worker. The two surrounding ticks were 2.6640 and 3.2672 ms. The run's p99 was 4.0649 ms. Collection counters cover the whole trial and cannot diagnose an OS scheduling interruption. The older paired experiments below used a different recorder and remain separate.

[The scale test](../Tests/Managed/Checks/Scale.cs) loads an authored JSON world and starts play. It measures each call to read the current revision and advance one fixed tick. This includes P/Invoke, ordered C# components, collection of changed local transforms, validation and native world propagation. It excludes JSON generation, loading, play setup, rendering and the final correctness pass. The test verifies the final leaf in every group and a stationary camera where present.

Each trial uses 24 warm-up ticks followed by 240 measured ticks. The workload has 8,192 groups of eight transforms each. A script rotates a group parent. Worker counts include the calling thread. Script dispatch stays on the caller. Timings are milliseconds, using the median of five per-run statistics and retaining the largest individual tick. For comparisons, the two builds run in alternating order.

### Stationary camera

An early parallel path handled the case where every root moved. Adding just one static camera made propagation serial. [Five paired trials](../build/core124/sceneTest/paired-summary.csv) isolated the change that keeps independent trees parallel while tracking which poses actually changed. These are development builds preserved for that comparison. See the [individual trials](../build/core124/sceneTest/paired.csv).

| Workload, four workers | Before p95 | After p95 | After p99 | After worst |
| --- | ---: | ---: | ---: | ---: |
| 8,192 scripts, no camera | 1.384 | 1.362 | 1.509 | 1.855 |
| 8,192 scripts and camera | 2.913 | 1.469 | 1.570 | 2.158 |
| 4,096 scripts and camera | 2.099 | 0.903 | 0.986 | 1.174 |

The all-moving control case changed little. With the camera, the four-worker p95 fell by roughly half. A one-worker trial without a camera reached 13.93 ms for a single tick. The measurements do not identify the cause of that outlier.

The [native allocation test](../Tests/ScriptAllocations.cpp) installs allocation counters only in its test executable and verifies them with intentional worker allocations. It counts from the first fixed tick after startup. It mixes dense, sparse and unchanged updates for 1,024 script rows and 8,193 shuffled transforms, with 240 ticks and 60 render retries. The stand-in callback exercises the C interface without a CLR. This covers C++ scalar, array and aligned `new`. It does not count C allocations, driver internals, managed memory or setup.

### File order and parallelism

The first change to handle out-of-order trees reduced four-worker p95 in the [shuffled case](../build/core124/sceneTest/orderedStudy/summary.csv) from 8.415 to 2.073 ms. It also exposed a regression. The one-worker reversed layout went from 3.293 to 3.869 ms. Child links are stored newest first, so that traversal visited sibling slots backwards.

The [revised planner](../Engine/Scene/TransformGraph.cpp) pushes sibling links onto a preallocated stack at plan construction. On initial load this restores ascending slot order among siblings. A [controlled comparison](../build/core124/sceneTest/matchedStudy/trials.csv) held the managed assemblies and input fixed, verified different [native code hashes](../build/core124/sceneTest/planStraight/code.txt) and alternated the two builds for five rounds. Single-worker reversed-layout p95 improved in all five pairs. The [median p95](../build/core124/sceneTest/matchedStudy/summary.csv) fell from 4.088 to 3.147 ms with one worker and from 2.074 to 1.857 ms with four workers. Grouped inputs take a different path and also varied between runs. Small differences are inconclusive.

A separate rebuild had reused an object file because the original source timestamp was older. The [binary hashes](../build/core124/sceneTest/siblingStudy/binaries.csv) caught the identical comparison. Those results are excluded. [MeasureScripts](../Tools/MeasureScripts.ps1) now [rejects that case](../build/core124/sceneTest/rejectedStudy/rejected.log) before collecting samples and checks the binaries again after measurement.

### ABI 9 player and development references

The [layout comparison](../build/core124/sceneTest/orderedGroups/summary.csv) uses the [same assemblies](../build/core124/sceneTest/orderedGroups/binaries.csv) for the [packaged player](../build/core124/groupPlayer.csv) as the headless script tests. Its reference predates the new traversal and scheduling paths. All rows include a stationary camera. Each 8,192-script scene also contains 57,344 moving children. Load time, initialization, GPU work and model extraction are outside these numbers.

| Storage order | Scripts | Workers | Reference p95 | Current p95 | Current p99 | Current worst |
| --- | ---: | ---: | ---: | ---: | ---: | ---: |
| Grouped | 8,192 | 4 | 1.511 | 1.450 | 1.591 | 1.847 |
| One child before its parent | 8,192 | 4 | 3.479 | 1.437 | 1.596 | 1.856 |
| Roots first, then children | 8,192 | 4 | 2.634 | 1.427 | 1.520 | 1.686 |
| Reversed | 8,192 | 4 | 3.174 | 1.445 | 1.606 | 3.741 |
| Shuffled | 8,192 | 4 | 6.207 | 1.841 | 2.059 | 2.622 |
| Alternate groups | 4,096 | 4 | 0.791 | 0.803 | 0.916 | 1.945 |
| One fewer moving group | 4,095 | 4 | 2.001 | 0.818 | 0.903 | 1.183 |
| Reversed | 8,192 | 1 | 3.261 | 2.813 | 3.066 | 6.356 |
| Roots first, then children | 8,192 | 1 | 2.651 | 2.807 | 4.024 | 12.438 |
| Grouped | 8,192 | 1 | 2.962 | 2.912 | 3.607 | 4.686 |

The 4,095-script case used to miss the dense update path by a single edit. The planner also considers affected descendants now. The reversed one-worker case recovered its earlier loss. One-worker roots-first p95 rose by 0.156 ms. [Runs 1 and 2](../build/core124/sceneTest/orderedGroups/trials.csv) in that case reached 12.438 and 9.677 ms. The group reached 1.686 ms at worst with four workers. These trials record peaks and percentiles only, so the exact count and cause of late ticks in those two runs are unknown.

A [second comparison](../build/core124/sceneTest/topologyGroups/summary.csv) uses a later reference with independent tree ranges but no depth-based splitting. In `Shared`, all groups are children of a single stationary camera. `SharedLate` stores that camera last. `SinglePivot` has a separate camera and a single script moving the root of all groups. The [four-worker trials](../build/core124/sceneTest/topologyGroups/trials.csv) include every synchronization point.

| Topology | Reference p95 | Current p95 | Current p99 | Current worst |
| --- | ---: | ---: | ---: | ---: |
| Independent groups | 1.453 | 1.423 | 1.597 | 1.996 |
| Shared parent first | 2.860 | 1.520 | 1.697 | 2.873 |
| Shared parent last | 2.955 | 1.507 | 1.581 | 1.889 |
| Single moving pivot | 2.089 | 0.724 | 0.873 | 1.124 |
| Shuffled | 2.297 | 1.870 | 2.181 | 3.805 |

Both series required zero managed allocation in fixed callbacks and on the calling thread during measurement. They check the final leaf of each hierarchy and the stationary camera. [TransformGraph tests](../Tests/TransformGraph.cpp) separately verify all world matrices and affected sets for deep chains and sibling groups across four storage orders, including mixed sparse and parallel updates.

## Gameplay and MCP

### ABI 9 gameplay

The [actual player files](../build/core124/meterPlayer.csv) in the extracted starter matched the measured build. The [package checks](../build/core124/meterStarter.log) reproduced all 13 player and preview images. Both [launcher runs](../build/core124/launchMeter/root-2.log) matched the 138 independently replayed world matrices at tick 60 and reused all 29 pipelines.

The [rebuild](../build/core124/managedMeter.log) passed the bridge checks and built the managed tools, tests and graphical player with zero compiler warnings. A small fixture ran 500,000 fixed ticks averaging 477.9 ns per tick with zero managed callback allocations. [All nine earlier captures](../build/core124/managedCapturesFinal.csv) matched this build. The automatic, repeated, raster, authored and remapped runs agreed on the world digest at tick 60. The windowed input case reached a different pose at tick 53.

The [preview client](../Tests/Managed/Checks/PreviewChecks.cs) issued real MCP commands against the Observatory. Look to the left of the dial in these offscreen Vulkan captures. The [group](../Tools/ManagedKit/AddMoon.json) adds a jade moon, a ring and a shared parent with an attached C# script. [Undo](../build/managed/checks-20261213-111745/Preview-GroupUndo.png) reproduced the original image, and [redo](../build/managed/checks-20261213-111745/Preview-GroupRedo.png) reproduced the edited image. Both comparisons use all PNG bytes. The [13 capture hashes](../build/core124/managedCapturesMeter.csv) include these checks.

| [Original](../build/managed/checks-20261213-111745/Preview-Edit.png) | [Grouped edit](../build/managed/checks-20261213-111745/Preview-Group.png) | [After 60 fixed ticks](../build/managed/checks-20261213-111745/Preview-GroupPlay.png) |
| --- | --- | --- |
| ![Original dial](../build/managed/checks-20261213-111745/Preview-Edit.png) | ![Moon and orbit ring added at left](../build/managed/checks-20261213-111745/Preview-Group.png) | ![Moon and orbit ring lifted by the attached script](../build/managed/checks-20261213-111745/Preview-GroupPlay.png) |

### Earlier build

[The managed run](../build/core124/managedFinal.log) built the native scene bridge and .NET projects, launched an MCP client and server over stdio, then rendered the Observatory scene with Vulkan validation. The [DLL hashes](../build/core124/currentPlayer.csv) identify the package used for the earlier performance runs. The new group creation command uses a later bridge. All nine rendered images matched the [prior builds](../build/core124/managedCapturesChecked.csv) byte for byte. The small CPU fixture ran 4,096 warm-up ticks followed by ten batches of 50,000 ticks. It reported 493.7 ns per tick on average and zero allocated bytes in the measured managed fixed callbacks. This is a tiny batched workload. The large-world cases above measure each tick separately.

[Lifetime checks](../Tests/Managed/Checks/Lifetime.cs) exercise explicit disposal, abandoned projects, circular references and re-entry from user code. The remaining checks include 100 play restarts, exceptions in all three script phases, stale revisions, simultaneous edits, a failed catalog reload and a 1,440-tick test of movement and telescope travel.

| Case | Expected and observed result |
| --- | --- |
| [Automatic](../build/managed/checks-20261213-063607/Automatic.png), [repeat](../build/managed/checks-20261213-063607/Repeat.png) and [raster](../build/managed/checks-20261213-063607/Raster.png) | All 138 world matrices matched an independent headless replay at tick 60. The two automatic captures were byte-identical. Raster retained the world digest. |
| [Hidden window](../build/managed/checks-20261213-063607/Window.log) | SDL movement, pause, single stepping and resume ended at tick 53 with no dropped input or ticks. Replay reproduced the different pose. |
| [Material edit](../build/managed/checks-20261213-063607/Authored.png) | The client queried references, changed the central globe from lapis to porcelain, saved a new scene and reopened it. Its image changed while the world digest stayed the same. |
| [Provider remap](../build/managed/checks-20261213-063607/Remapped.png) | Reversing the catalog arrays and moving a mesh and material to IDs above the signed 64-bit range preserved the original image, including an object whose ID shared the old material number. |
| [Missing provider](../build/managed/checks-20261213-063607/Missing.log) | An unknown resource caused an error before a capture or CSV was published. |
| [Edit](../build/managed/checks-20261213-063607/Preview-Edit.png), [play](../build/managed/checks-20261213-063607/Preview-Play.png) and [restored](../build/managed/checks-20261213-063607/Preview-Restored.png) | The server rejected a stale request and retained its loaded catalog after a malformed replacement. Tick 60 moved the moons. Ending play restored the exact edit PNG. No temporary preview directory remained. |

[Image hashes](../build/core124/managedCapturesFinal.csv) accompany the [player checks](../Tools/CheckManagedPlayer.ps1). That build exposed 19 base tools, 21 with the catalog, and 23 with preview and saving enabled. The [group creation command](Managed.md#creating-objects-together) brings the current totals to 20, 22 and 24. Its state belongs to its own project. All gameplay assemblies are trusted local code. A client cannot supply an executable or a script path through these tools.

### Long-running MCP session

The [current stress client](../Tests/Managed/Checks/McpStress.cs) alternated single objects and three-object groups against the extracted ABI 9 starter. In [one continuous process](../build/core124/agentGroups/extended.log) it completed **98,304 cycles, 49,152 hierarchies, 1,279,489 calls and 5,898,240 fixed ticks**. Each pair of competing writes returned one success and one stale response. The run rejected 98,304 stale edits and reloaded the catalog 1,536 times. Play restored the edit pose. Deleting, undoing and redoing each removal returned the object count to 138. The original source file hash stayed unchanged. The server closed without a forced stop.

Across [1,536 checkpoints](../build/core124/agentGroups/extended.csv) the server's private commit rose from 26.74 MiB to a peak of 37.75 MiB and finished at 34.66 MiB. Over the [last 32,768 cycles](../build/core124/agentGroups/process.csv) it stayed between 34.656 and 34.703 MiB. Working set ended at 69.34 MiB with 247 handles. All three counters were unchanged across the final 256 samples. The test exercised correctness and lifetime, with no preview process and no GPU workload in the server. Separate native builds ran on this PC during the test, so elapsed time is unsuitable for a throughput comparison.

#### Earlier workloads

The [original stress client](../build/core124/authoring/orig/Managed/Checks/McpStress.cs) launched the packaged server over stdio with the rebuilt starter assembly and no saving or preview tools. Two position changes competed for each newly created object using the same revision. The client required exactly one successful mutation and one stale response. It attached `Orbit.Float`, simulated 60 ticks, checked the winning position and vertical motion, stopped play and verified the original pose. It then deleted, undid and redid the object removal. IDs had to keep increasing. Every 64 cycles the client reloaded the catalog and sampled the server process.

An [8,192-cycle run](../build/core124/agent/stress.log) passed. The [first rebuilt starter](../build/core124/agentFinal/extended.log) completed 65,536 cycles, 852,993 calls, 65,536 rejected stale changes, 1,024 catalog reloads and 3,932,160 fixed ticks in one server. It finished with the original 138 objects, closed cleanly and preserved the SHA-256 hash of the scene on disk. [Reproduction steps](Managed.md#exercise-a-packaged-server) use the ordinary check executable.

The [previous server](../build/core124/agent/extended.log) also passed the full 65,536 cycles. Its [check executable](../build/core124/agent/measured) is retained with the original benchmark inputs. The following table covers all 1,024 checkpoints for the rebuilt starter.

| [Server samples](../build/core124/agentFinal/extended.csv) | First | Minimum | Maximum | Last |
| --- | ---: | ---: | ---: | ---: |
| Private commit, MiB | 26.58 | 26.58 | 34.55 | 34.28 |
| Working set, MiB | 56.07 | 56.07 | 68.48 | 68.21 |
| Handles | 246 | 246 | 252 | 246 |

At [checkpoints after cycle 8,192](../build/core124/agentFinal/process.csv), private commit ranged from 27.53 to 34.55 MiB. It rose near cycles 55,872 and 57,536 and stayed near 34 MiB through shutdown. The [earlier run](../build/core124/agent/process.csv) stayed between 27.69 and 28.34 MiB over the equivalent period. These point-in-time OS readings include all server allocations and exclude the client and GPU. A change in private commit alone cannot identify retained gameplay objects. This test checks correctness and lifetime. It is unsuitable as an isolated latency benchmark.

A fresh [98,304-cycle session](../build/core124/agentEndurance/extended.log) repeated the workload in the same packaged server for 1,279,489 calls, 98,304 rejected stale edits, 1,536 reloads and 5,898,240 fixed ticks. It finished with 138 objects and the original source hash. The jump did not recur. Over the [last 32,768 cycles](../build/core124/agentEndurance/process.csv), private commit stayed between 27.86 and 28.24 MiB and the handle count between 247 and 250. [Raw readings](../build/core124/agentEndurance/extended.csv) include a total of 1,536 checkpoints. The separate [lifetime tests](../Tests/Managed/Checks/Lifetime.cs) cover managed project collection and callback disposal directly.

## Local Windows packages

| Artifact | Independent checks |
| --- | --- |
| [Native SDK](../build/Cosmic-124/Cosmic-Windows-x64-Release.zip) | [Four tests](../build/Windows-124/Meter/Native/Playback.log) in the [package run](../build/core124/meterNativeKit.log) built from the extracted headers and libraries. 40,000 concurrent requests yielded 5,000 accepted steps, exactly 5,000 ticks, 15,000 stale replies, 43 retries and zero additional application PMR allocations. Separate [compiled guide examples](../build/core124/examples/meter.log) exercised a host, scene save and reload, a transform edit and catalog binding. |
| [Lightwell](../build/Cosmic-124/Lightwell-Windows-x64.zip) | An external CMake build ran [editing checks](../build/Windows-124/Meter/Native/Editing.log) and [validated play](../build/Windows-124/Meter/Native/Validation.log). The extracted player completed four cycles and 144 presentations in each of [automatic](../build/Windows-124/Meter/Native/PlayerAutomatic.log) and [raster](../build/Windows-124/Meter/Native/PlayerRaster.log) modes. |
| [C# starter](../build/Cosmic-124/Cosmic-Managed-Windows-x64.zip) | [Package verification](../build/core124/meterStarter.log) checked file hashes after extraction and compiled the game in a path containing spaces and Ω. The client launched both generated configurations. [First](../build/Windows-124/Meter/Starter/Launcher-1.log) and [second](../build/Windows-124/Meter/Starter/Launcher-2.log) executions of `Play.cmd --check` replayed all 138 poses. [The external assembly](../build/Windows-124/Meter/Starter/External.log) rendered the same frame as the bundled scripts. A [separate Spinner component](../build/core124/examples/SpinnerMeter.log) from the guide also ran through the extracted graphical player and reproduced the original image. |

The [C++ and C# authoring examples](../build/core124/authoring/examples/meterGuide.log) ran against the extracted SDK and starter. Both added IDs 333 and 334, undid the group and restored it in one redo. An earlier stand-alone console harness received `O` in place of `Ω` through [narrow Windows arguments](../build/core124/authoring/examples/narrow.log) and could not open the file. The native harness now reads the wide path. The starter checked all 42 packaged files and rebuilt the editable game. Its two generated MCP configurations exposed 22 tools with no trusted assembly and 24 tools with three scripts, previews and copies. The [two recompiled consumers](../build/core124/authoring/meterKitTests.log) used the same packaged libraries. All [four consumer tests](../build/core124/authoring/meterCompleted.log) passed with these updated clients, including the headless Vulkan picking case.

[SHA-256 hashes](../build/Cosmic-124/SHA256SUMS.txt) identify the three archives. A [file manifest](../build/core124/authoring/meterContents.csv) compares each ZIP entry to the extracted copy used by the tests. All 603 SDK files, 10 Lightwell files and 42 C# starter files matched. For 79 entries it also checks the source tree or the original build, including Cosmic headers and static libraries, managed DLLs, example scripts and the board. The [final package hashes](../build/core124/authoring/meterPromoted.csv) match the archives in the manifest. These are local development builds. A clean second machine, additional drivers, redistribution review and the [existing renderer stability questions](Stability.md) remain open. No MCP client settings or system services were changed.

The [comparison with the preceding packages](../build/core124/authoring/kitDelta.csv) found exactly five changed files. These were the SDK example’s benchmark source, header and Lightwell entry point, plus the Lightwell executable and Orbit graphics host. The game assembly, scripting bridge, MCP server and all static libraries matched byte for byte.

## Sponza endurance

The [shared host before the timing recorder change](../build/core124/groupsSoak.log) repeated the 108,000-frame validation run below in 2,042.13 seconds. It made 216,000 submissions with 599 camera cuts. The [120 samples](../build/core124/groupsSoak.csv) matched the first run at every checkpoint for frame and submission counts, cuts, GPU allocations and blocks, active and reserved bytes, resident pairs, uploaded bytes, promotions, evictions, cancellations, failures and validation errors. The player reported zero retries and no dropped events. Streaming uploaded 45.54 GiB with no failures. Vulkan validation reported zero errors.

The [latest summary](../build/core124/groupsSoakSummary.log) shows 589 GPU allocations and 36 blocks after warm-up, with 1,449.14 MiB active. Private process memory finished 3.54 MiB lower than the second checkpoint. Mean GPU time was 18.887 ms per two-camera frame. The highest interval p95 was 20.807 ms and the slowest frame including startup took 77.53 ms. The two runs exercise an hour of scripted motion each. They do not measure an hour of real-time input.

### Original validation run

The [first validation run](../build/core124/sponzaSoak.log) covered one hour of scripted motion in 2,040 seconds of measured time. The executable contained the shared host and UTF-8 path correction, preceding the wall-clock fix. Sponza used its scripted timeline, with zero retries and no fixed simulation callback. It loaded from a path with spaces and Greek characters.

| Setting | Coverage |
| --- | --- |
| Scene | High quality at 1280 × 720, offscreen, two cameras, atmosphere, fog, fabric, gardens and animated wind |
| Streaming | 96 MiB of BC7 detail, 2 MiB upload budget, adaptive cut sampling |
| Duration | 108,000 frames at 30 scripted fps, 216,000 submissions, 599 cuts |
| [Streaming counters](../build/core124/sponzaSoak.csv) | 48,901,053,152 uploaded bytes, 6,670 promotions, 6,660 evictions, 804 cancellations, zero failures |
| [Memory](../build/core124/soakSummary.log) | After the first 900 frames, all 119 checkpoints recorded 589 GPU allocations, 36 blocks, 1,449.14 MiB active and 1,648.03 MiB reserved. Private process memory fell by 3.73 MiB. |
| Timing | Mean GPU time was 18.869 ms per two-camera frame. The highest interval p95 was 20.753 ms. The longest frame including startup took 184.105 ms. |

The run finished with zero Vulkan validation errors and no dropped events. The [soak reader](../Tools/ReadSoak.ps1) validates frame and camera counts, errors, memory counters and timestamp order. Its sampling interval cannot rule out shorter memory spikes. Validation, dual cameras and streaming make this a different workload from the 1080p performance tests.

```powershell
.\build\Release\CosmicSandbox.exe --validation --diagnostics --size 1280x720 --quality high --offscreen --tour --fps 30 --meter auto --fog .003 --sky atmosphere --fabric both --garden both --breeze 3.8 2.3 --inset --texture-mib 96 --texture-format bc7 --cut-sampling adaptive --upload-kib 2048 --soak-csv build\soak.csv --soak-interval 900 --frames 108000
.\Tools\ReadSoak.ps1 build\soak.csv -ExpectedFrames 108000 -Cameras 2 -SkipIntervals 1
```

## Core overhead

[MeasureCore](../Tools/MeasureCore.cpp) checks tick and event counts. Each of [five processes](../build/core124/perfMeter.log) discarded four warm-up batches and measured 201 batches per workload. The table shows the median of each run statistic in **nanoseconds per logical frame**. The tail figures describe batch averages. Individual event latency can be higher.

| Workload | Frames per batch | Median | p95 | p99 |
| --- | ---: | ---: | ---: | ---: |
| Scheduler, alternating 12 and 13 ms intervals | 8,192 | 19.2 | 20.9 | 24.9 |
| Offscreen host, four ticks | 4,096 | 49.4 | 59.6 | 67.6 |
| Hidden SDL window, injected key and four ticks | 128 | 251.6 | 266.4 | 385.9 |

Tracked application storage stayed at 153,600 bytes offscreen and 161,792 bytes with a window. The application memory resource recorded zero additional allocations after warm-up. These workloads include no renderer or game simulation work beyond the test callbacks. They exclude SDL's private allocations, process memory, game state and the graphics driver.

## Lightwell and Sponza

Before the clock correction, [CompareCore](../Tools/CompareCore.ps1) ran four rounds at 1920 × 1080 with immediate presentation. Each game ran 365 frames per process, alternating which build went first. Sponza used the high-quality tour at 30 scripted frames per second, automatic metering and 0.003 fog. The tool recorded [executable hashes](../build/core124/compareVerified/executables.csv), verified [the actual runtime asset hashes](../build/core124/compareVerified/assets.csv) and compared driver, presentation mode and frame phases. An [intentional board mismatch](../build/core124/compareMismatch/rejected.log) was rejected before launch.

[Timings in milliseconds](../build/core124/compareVerified/summary.csv) pool the four runs. Lightwell contributes 1,416 steady frames per build and Sponza contributes 1,420. Validation and image comparisons ran separately.

| Game | Build | Median | p95 | p99 | Steady max | Cut max | Max including startup |
| --- | --- | ---: | ---: | ---: | ---: | ---: | ---: |
| Lightwell | 123 | 6.713 | 7.792 | 8.264 | 41.407 | 10.618 | 92.462 |
| Lightwell | 124 | 6.736 | 7.830 | 8.447 | 9.743 | 10.191 | 45.682 |
| Sponza | 123 | 11.677 | 12.742 | 13.394 | 14.064 | 22.089 | 165.588 |
| Sponza | 124 | 11.623 | 12.652 | 13.184 | 13.838 | 21.900 | 88.052 |

Steady p95 moved by +0.038 ms for Lightwell and −0.091 ms for Sponza. These differences are small and have varied in sign between runs. The new build's scene preparation p95 was 0.0091 ms for Lightwell and 0.0046 ms for Sponza. The corresponding submission interval p95 values were 7.838 and 12.669 ms. No steady frame in these new runs exceeded 16.67 ms. Startup and some Sponza cuts exceeded that time. The maximums alone cannot establish that a startup stall was fixed.

The [reference and new PNG hashes](../build/core124/compareVerified/captures.csv) matched exactly with two cameras, Vulkan validation and 480 × 270 output. [Lightwell](../build/core124/compareVerified/board-after.png) ran 126 frames. [Sponza](../build/core124/compareVerified/tour-after.png) ran 12 starting at frame 87. The [cut test](../build/core124/compareVerified/cut-after.png) ran 13 starting at frame 174, crossing the boundary at 180. [Hash checks after the traversal update](../build/core124/endExecutables.csv) confirmed that both game executables are byte-identical to the versions measured here.

## Timing recorder

At 65,536 frames with two cameras, [both Lightwell executables](../build/core124/longBoard/summary.csv) stalled on frame 61,450. Scene preparation took less than 0.003 ms. The [timing collector](../Engine/Diagnostics/Benchmark.cpp) recorded GPU passes as the frame fences completed. Each pass grew its history vector independently. On long runs, many of those vectors exhausted their capacity together. Reading results can therefore affect the duration of a later render call.

A [CPU-only replay](../build/core124/recorder/Replay.cpp) fed the same 71 pass names and 4,587,521 observed samples to [the previous collector](../build/core124/recorder/original/Benchmark.cpp) and the revised one. It counted ordinary, array and aligned C++ allocations during the primary and inset timing callbacks. This excludes the frame vector, loading the tape, the renderer and writing the final CSV. The [six runs](../build/core124/recorder/summary.csv) alternated the source timelines within each set of three. Each included 65,527 callback pairs between the first eight frames and the final capture.

| Per replay | Previous | Revised |
| --- | ---: | ---: |
| Allocation calls across all callbacks | 3,999,856 | 206 |
| Bytes requested across all callbacks | 442,102,356 | 74,459,952 |
| Intermediate callback pairs with an allocation | 65,527 | 0 |
| Median intermediate callback pair | 5.5 µs | 3.0 µs |
| Slowest intermediate pair across all runs | 18.042 ms | 0.292 ms |
| Pair 61,448 | 17.711–18.042 ms | 2.9–3.1 µs |

The original collector allocated 104,709,880 bytes in that one pair. The revised version reserves frame storage at construction, reserves the remaining history at a pass's first appearance and reuses a string buffer for lookups. Each label is copied into owned storage. On this tape the first pair requested 74,459,848 bytes. The last requested 104 for a capture-only pass. Cumulative requests differ from peak process memory. Interactive play and `--soak-csv` do not reserve this benchmark history. New passes may still allocate and the capture still has a cost.

[The permanent CPU test](../Tests/BenchmarkRecorder.cpp) checks that the [allocation probe](../Tests/AllocationProbe.hpp) sees the initial registrations. It then verifies zero allocations for 8,190 more pairs while changing pass names, omitting passes and varying the completion order. [Five repetitions in Debug](../build/core124/recorder/debugTests.log) and [five with AddressSanitizer](../build/core124/sceneTest/engineAsanMeterTest.log) passed.

### In-game verification

The [maximum-length validation runs](../build/core124/fixedBoard/summary.csv) used Lightwell at 480 × 270 with two cameras, a populated pipeline cache and a final capture. The first pair used the original 123 executable and the shared-loop player before the timing fix. The second pair reused 123 and switched to the corrected 124. All four presented 65,536 frames including 546 cuts with no Vulkan validation errors. The final [application log](../build/core124/fixedBoard/Current.log) records 262,144 fixed ticks, zero retries and no dropped ticks or events.

| Run | Interval at frame 61,449 | Frame 61,450 | Steady frames over 16.67 ms |
| --- | ---: | ---: | ---: |
| 123 original | 11.073 ms | 26.311 ms | 2 |
| 124 before fix | 10.382 ms | 25.412 ms | 2 |
| 123 original repeated | 10.271 ms | 26.390 ms | 2 |
| 124 corrected | 2.980 ms | 3.095 ms | 1 |

The [neighbouring frames](../build/core124/fixedBoard/focus.csv) show the history growth on the application thread followed by the callback stall when GPU results arrived. The [independent check](../build/core124/auditPasses.py) reconciled the GPU totals and the timing column for every pass on every frame. All four timelines had [matching pass presence and identical final PNGs](../build/core124/fixedBoard/validation.log). The corrected 124 run's steady p99 was 4.071 ms, against 3.979 ms on the repeated 123 run. This correction removes a specific stall during measurement. It does not imply faster rendering.

One [early frame](../build/core124/fixedBoard/late.csv) in each validation run still took 23–26 ms. The two-camera timeline includes CPU stage details for the primary camera. The total also includes the inset, so primary stage times alone cannot explain the whole frame. To separate camera count and validation, [twelve further runs](../build/core124/earlyBoard/runs.csv) used the corrected player for 6,144 frames each. Each of four configurations ran three times. All six images for each camera configuration matched, and every run completed all 24,576 ticks.

| Cameras | Vulkan validation | Steady frames | Slowest steady frame | Frames over 16.67 ms |
| ---: | --- | ---: | ---: | ---: |
| 1 | On | 18,252 | 20.919 ms | 3 |
| 1 | Off | 18,252 | 2.963 ms | 0 |
| 2 | On | 18,252 | 23.793 ms | 3 |
| 2 | Off | 18,252 | 2.673 ms | 0 |

In the [controlled trials](../build/core124/earlyBoard/summary.csv), only validation-enabled runs showed an overrun. Each occurred 2.71–3.52 seconds after the first submission. In all three single-camera cases the largest CPU stage was submission, taking 14.91–18.90 ms. Two of the three inset cases showed a stall in primary recording or submission. The third had time outside the primary stage breakdown. We have no call stack identifying the exact cause. These observations apply to this machine, validation setup and scene. The full regression suite retains its normal validation settings.

## Sustained 1080p runs

### Final players and the extracted starter

The [short paired run](../build/core124/compareMeter/summary.csv) and [Orbit](../build/core124/orbitShortMeter/summary.csv) covered 3,907 steady frames on 124. All finished within the 60 Hz target. The peak including startup for Orbit was 21.297 ms at [frame 3 of run 1](../build/core124/orbitShortMeter/Orbit-1.csv). The [board, tour and camera-cut images](../build/core124/compareMeter/captures.csv) matched 123. A separate [Orbit capture](../build/core124/ObservatoryMeter.log) matched the documentation image.

The [native comparison](../build/core124/meterNative/summary.csv) and [extracted C# starter](../build/core124/meterOrbit/summary.csv) then ran three times each for 4,096 frames per process. Native pairs alternated launch order, used immediate presentation and retained uniform sampling at Sponza cuts. Orbit ran offscreen. Each Orbit run finished 16,384 fixed ticks. The [binary and policy checks](../build/core124/meterCheck.log) tie the results to the tested builds. These statistics pool steady frames. The [budget report](../build/core124/meter.csv) also gives the worst run's percentiles.

| Game | Build | Steady frames | Median ms | p95 ms | p99 ms | Peak ms |
| --- | --- | ---: | ---: | ---: | ---: | ---: |
| Lightwell | 123 | 12,162 | 5.738 | 7.012 | 7.413 | 8.848 |
| Lightwell | 124 | 12,162 | 5.746 | 6.982 | 7.346 | 9.461 |
| Sponza | 123 | 12,198 | 10.913 | 11.965 | 12.961 | 14.239 |
| Sponza | 124 | 12,198 | 10.909 | 11.946 | 12.955 | 14.048 |
| Orbit | 124 | 12,264 | 6.892 | 7.807 | 7.973 | 10.137 |

A [second native series](../build/core124/varyNative/summary.csv) selected the existing adaptive option at Sponza cuts. [Orbit ran again](../build/core124/varyOrbit/summary.csv) with identical settings. [All 73,248 steady frames](../build/core124/authoring/measured.csv) and their corresponding submission intervals across the two series on 124 met 16.67 ms. The worst steady interval was 14.054 ms. In the first series, scene preparation p95 took 0.0039 ms for Lightwell, 0.0024 ms for Sponza and 0.0177 ms for Orbit with four scripted updates. This says little about a fully populated game world. The [heavy script tests](#scripted-worlds) exercise the CPU separately.

**The full frame budget still fails.** On 124 the [first series](../build/core124/meterMisses.csv) had eight startup frames above 16.67 ms and the [second](../build/core124/varyMisses.csv) had seven. The largest startup frames were 41.92 ms for Lightwell, 78.29 ms for Sponza and 22.41 ms for Orbit. Each series had 102 Lightwell cuts within budget. The [repeat policy check](../build/core124/varyCheck.log) confirmed the startup and Sponza cut failures. The previous Orbit steady overruns below did not recur in these two series.

| Sponza cuts | 123 late | 124 late | 124 median frame | 124 peak frame | 124 median GPU |
| --- | ---: | ---: | ---: | ---: | ---: |
| [Uniform](../build/core124/meter.csv) | 66 of 66 | 66 of 66 | 20.571 ms | 22.579 ms | 19.307 ms |
| [Adaptive](../build/core124/vary.csv) | 50 of 66 | 51 of 66 | 17.617 ms | 18.689 ms | 16.340 ms |

At the same sampling setting the [uniform](../build/core124/meterNative/captures.csv) and [adaptive](../build/core124/varyNative/captures.csv) reference checks matched their corresponding 123 captures byte for byte. Switching the sampling setting changes the Sponza images. The default remains unchanged. Scene preparation never exceeded 0.004 ms on a Sponza cut in either series.

### Shared clock before the recorder fix

The [short paired run](../build/core124/compareGroups/summary.csv) covered four alternating 365-frame passes per build. [The board, tour and cut](../build/core124/compareGroups/captures.csv) matched the original images exactly. Across the [three games](../build/core124/budgetGroups.csv), one of 3,907 steady frames missed the 16.67 ms target. [Orbit run 2, frame 266](../build/core124/orbitGroups/Orbit-2.csv) took 19.05 ms, including 10.07 ms of CPU wait. Its scene preparation took 0.033 ms.

For longer runs, each player produced 4,096 frames per process, three processes per game and build. The [native comparison](../build/core124/uniformNative/summary.csv) used immediate presentation and uniform sampling at Sponza camera cuts. [Orbit](../build/core124/uniformGroups/summary.csv) used the extracted starter offscreen. Each native pair ran in alternating order. The [executable checks](../build/core124/uniformCheck.log) and [validation captures](../build/core124/uniformNative/captures.csv) tie this run to the same inputs as the shorter one. The table pools steady frames for each game.

| Game | Build | Steady frames | Median ms | p95 ms | p99 ms | Peak ms | Frames above 16.67 ms |
| --- | --- | ---: | ---: | ---: | ---: | ---: | ---: |
| Lightwell | 123 | 12,162 | 5.747 | 7.026 | 7.399 | 8.982 | 0 |
| Lightwell | 124 | 12,162 | 5.747 | 6.993 | 7.360 | 8.646 | 0 |
| Sponza | 123 | 12,198 | 10.911 | 11.947 | 12.929 | 13.789 | 0 |
| Sponza | 124 | 12,198 | 10.932 | 11.964 | 12.963 | 14.047 | 0 |
| Orbit | 124 | 12,264 | 6.895 | 7.818 | 8.018 | 20.023 | 1 |

Lightwell's steady p99 changed by −0.039 ms and Sponza's by +0.035 ms. These results provide no evidence of a large steady cost from the new loop on this PC. Scene preparation p95 took 0.0041 ms for Lightwell, 0.0023 ms for Sponza and 0.0188 ms for Orbit, including its four script ticks. Only the player workloads include rendering.

**Steady p99 passed. One frame and its interval missed the 60 Hz target.** The [misses](../build/core124/uniformMisses.csv) include [Orbit run 1, frame 971](../build/core124/uniformGroups/Orbit-1.csv). Its 20.023 ms frame contained 18.041 ms of CPU wait inside the render call, 0.134 ms of scene preparation and 7.649 ms of overlapping GPU work. Its interval was 20.034 ms. The timestamps do not identify the cause of the wait.

[The report](../build/core124/uniform.csv) includes nine startup misses in the current players, with peaks of 48.31 ms for Lightwell, 77.35 ms for Sponza and 22.92 ms for Orbit. All 102 Lightwell cuts met the target. All 66 uniformly sampled Sponza cuts missed on both builds, peaking at 21.93 ms on 123 and 22.27 ms on 124.

### Earlier adaptive sampling repeat

We repeated the comparison with the existing `-CutSampling adaptive` option. This affects Sponza. [The same native executables and player files](../build/core124/adaptiveCheck.log) ran on the same driver. The [board, tour and cut captures](../build/core124/adaptiveNative/captures.csv) remained byte-identical between builds at the same setting. Switching sampling modes changed both Sponza images, so the two settings are visually distinct. No default was changed.

All 36,624 steady frames and their intervals met the target on this repeat. [Lightwell's pooled p99](../build/core124/adaptiveNative/summary.csv) was 7.380 ms and Sponza's was 12.942 ms. The [Orbit repeat](../build/core124/repeatOrbit/summary.csv) reached 8.003 ms with a 10.069 ms peak. This repeat leaves the earlier Orbit misses unexplained. [Eight startup frames](../build/core124/adaptive.csv) still exceeded 16.67 ms.

| Sponza cuts on 124 | Late frames | Median frame | Peak frame | Median GPU | Median scene preparation |
| --- | ---: | ---: | ---: | ---: | ---: |
| Uniform | 66 of 66 | 20.743 ms | 22.269 ms | 19.498 ms | 0.0013 ms |
| Adaptive | 51 of 66 | 17.648 ms | 19.323 ms | 16.409 ms | 0.0013 ms |

For both builds, the [same 17 of 22 cuts](../build/core124/adaptiveMisses.csv) exceeded the frame target in each adaptive run. Only cuts 2, 7, 12, 17 and 22 stayed within it. [Pooled timings](../build/core124/authoring/pooled.csv) independently check counts and maxima against the two reports. At a cut, the change in median frame time closely follows GPU time. Application scene preparation remained below 0.020 ms in both series. These figures describe the existing sampling options and signal an outstanding performance cost, even though all steady native frames met the target.

### Earlier ABI 8 player

These measurements use the earlier ABI 8 build. The 365-frame comparison above misses rare stalls. For the [extended comparison](../build/core124/sustainedNative/summary.csv), both native samples ran 4,096 frames per process, with three alternating before/after pairs per game. [Orbit](../build/core124/sustainedOrbit/summary.csv) ran three times from the extracted C# starter. All [four native executables and nine player files](../build/core124/sustainedCheck.log) matched the short comparison. Within each profile the [three validation captures](../build/core124/sustainedNative/captures.csv) remained byte-identical across builds. Orbit matched its [independent replay](../build/core124/sustainedOrbit/Orbit-2.log) every time, with 16,384 ticks and zero drops per run.

| Game | Build | Steady frames | Median ms | p95 ms | p99 ms | Peak ms | Frames above 16.67 ms |
| --- | --- | ---: | ---: | ---: | ---: | ---: | ---: |
| Lightwell | 123 | 12,162 | 5.749 | 7.019 | 7.382 | 9.041 | 0 |
| Lightwell | 124 | 12,162 | 5.739 | 6.986 | 7.382 | 8.694 | 0 |
| Sponza | 123 | 12,198 | 10.902 | 11.951 | 12.908 | 14.832 | 0 |
| Sponza | 124 | 12,198 | 10.900 | 11.949 | 12.909 | 13.785 | 0 |
| Orbit | 124 | 12,264 | 6.901 | 7.817 | 7.994 | 20.625 | 1 |

The table pools frames. The [four-worker](../build/core124/sustained.csv) and [one-worker](../build/core124/sustainedSingle.csv) policy reports take the highest percentile per run and reuse the scripted tick trials. Both native p99 values were within 0.001 ms of their respective references. On the ABI 8 build, scene preparation p95 took 0.0039 ms in Lightwell, 0.0019 ms in Sponza and 0.0179 ms in Orbit. Orbit ran offscreen. Each native run used immediate presentation.

**The 60 Hz P99 check passed. The strict steady check failed.** Of 36,624 steady frames and their submission intervals, [one of each](../build/core124/sustainedMisses.csv) missed the deadline. On [Orbit run 2, frame 297](../build/core124/sustainedOrbit/Orbit-2.csv), scene preparation took 0.028 ms. The frame took 20.625 ms, including 19.657 ms of CPU wait inside the render call. The interval was 20.629 ms, followed by 0.438 ms on the next submission. GPU timestamps measured 6.835 ms for frame 297. These observations locate the wait but cannot establish its cause.

Startup exceeded 16.67 ms in seven of the ABI 8 build's 72 opening frames. Peak times were 39.22 ms in Lightwell, 90.62 ms in Sponza and 88.13 ms in Orbit. The first [Orbit run](../build/core124/sustainedOrbit/Orbit-1.log) also reported 31.77 seconds of [summed pipeline creation time](../Engine/Renderer/Vulkan/PipelineCache.cpp) before the measured frames. This sum can include parallel work. The next two runs hit all 29 pipelines in the application cache. All 102 Lightwell cuts met the target. All 66 Sponza cuts with uniform sampling missed on both builds, peaking at 22.60 ms on 123 and 22.39 ms on 124.

Use `-Frames 4096 -Repeat 3` with both benchmark scripts to repeat this comparison. [CompareCore](../Tools/CompareCore.ps1) accepts 365 to 16,384 frames and uses uniform sampling at Sponza camera cuts by default. `-CutSampling adaptive` exercises the existing alternative. Both the benchmark and the budget reader verify the actual setting in the game logs. Retain the native and Orbit directories separately for each series.

## Rendered C# scene

The [ABI 9 validation run](../build/core124/orbitLongGroups/Orbit-1.log) rendered 16,384 frames at 1280 × 720, advanced 65,536 ticks and reproduced all 138 matrices in independent replay. There were no dropped ticks or validation errors. The [steady frame p99](../build/core124/orbitLongGroups/summary.csv) was 4.65 ms. Two [early frames](../build/core124/orbitLongGroups/Orbit-1.csv) exceeded 16.67 ms. Frame 9 took 16.98 ms with 15.29 ms of CPU wait and frame 11 took 17.98 ms with 16.34 ms of CPU wait.

### Earlier offscreen reference

On the earlier ABI 8 build, [MeasureOrbit](../Tools/MeasureOrbit.ps1) ran three offscreen processes at 1920 × 1080 with automatic Vulkan ray queries. [Each process](../build/core124/orbitFinal/settings.json) submitted 365 frames, or 1,460 fixed ticks, and independently replayed the same simulation through the headless project. The world digest matched each time. The [tick 60 capture](../build/core124/ObservatoryFinal.png) also matched the [guide image](Orbit.png) byte for byte.

| [Metric](../build/core124/orbitFinal/summary.csv), 1,071 steady frames | Median ms | p95 ms | p99 ms | Steady max ms | Max including startup ms |
| --- | ---: | ---: | ---: | ---: | ---: |
| Scene preparation | 0.0125 | 0.0189 | 0.0311 | 0.0751 | 2.2245 |
| Frame | 6.8561 | 7.7939 | 8.2329 | 8.8438 | 21.2506 |
| Submission interval | 6.8579 | 7.7956 | 8.2346 | 8.8455 | 21.2529 |
| GPU | 6.8125 | 7.7503 | 8.2418 | 8.7863 | 12.3653 |

The scene interval includes input sampling in the game callback, four scripted ticks, publication and camera setup. It excludes JSON loading, game startup and pipeline creation. High driver cost can still delay the first frame. The first run used an empty application cache. The [second](../build/core124/orbitFinal/Orbit-2.log) reported a cache hit on all 29 pipelines.

A separate [validated 1280 × 720 run](../build/core124/orbitLongFinal/Orbit-1.log) rendered 16,384 frames, advanced 65,536 ticks and matched the 138-object replay at tick 65,536. It reported zero dropped ticks, dropped events, retries, validation errors and managed fixed callback bytes. [Three steady frames](../build/core124/orbitLongFinal/above60Hz.csv) exceeded 16.67 ms. Frames 9, 11 and 13 took 17.05–18.74 ms, of which 15.40–17.31 ms was waiting inside the render call. The [two](../build/core124/orbitLong/summary.csv) [earlier](../build/core124/orbitSoak/summary.csv) runs peaked at 15.96 and 19.84 ms. All reached digest `1e7fd8343bae5fdb`. Validation adds work, so use the 1080p runs for timing comparisons.

### Launch time

The [launch series](../build/core124/launchCheck/summary.csv) measured the entire process from invocation to exit for a 640 × 360 run of 15 frames with diagnostics, a CSV, capture and replay. Each of four groups tested the driver alone, a new empty directory and an immediate repeat using the same application cache. All 12 PNGs matched the validated tick 60 capture. Only the application cache was controlled. The driver's private cache remained intact.

| Application cache | Median process time | Range | Application hits |
| --- | ---: | ---: | ---: |
| Disabled | 991 ms | 965–11,796 ms | 0 of 29 |
| Empty | 981 ms | 971–1,004 ms | 0 of 29 |
| Populated | 781 ms | 775–790 ms | 29 of 29 |

The first process took 11.80 seconds with no application cache. In the [earlier series](../build/core124/launch/summary.csv), the first process used an empty folder and took 15.00 seconds. The driver reports summed pipeline work across threads. That total can exceed elapsed time. The results show a repeat-launch benefit on this GPU. First-use compilation and changes to the driver or pipelines can still delay startup.

[PlayOrbit.cmd](../PlayOrbit.cmd) stores reusable pipeline data in `build\managed\OrbitCache`. After the [first launch](../build/core124/launchFinal/root-1.log), the [second launch](../build/core124/launchFinal/root-2.log) reused all 29 pipelines and reproduced the same tick 60 image. The extracted starter's launchers share a disposable `Cache` directory. The executables still accept an explicit `--pipeline-cache` for isolated tests. The MCP preview uses a temporary directory and does not persist data in these caches.

## Scene storage

The [study](../Tools/SceneStudy/Main.cpp) is an external SDK consumer. It builds [Flecs 4.2.0](https://github.com/SanderMertens/flecs/releases/tag/v4.2.0) behind a [pinned archive hash](../Tools/SceneStudy/CMakeLists.txt). There is no Flecs dependency in the engine, sample players or SDK. The [storage adapters](../Tools/SceneStudy/Stores.hpp) implement a fixed-layout dense reference, two [Flecs hierarchy](https://www.flecs.dev/flecs/HierarchiesManual.html) representations and the Cosmic graph with either one or four workers.

Each backend builds 8,192 groups with one root, one pivot and eight mesh parts. This gives 81,920 transforms and 65,536 keyed instances with two alternating materials. The workloads move zero, 656, 65,536 or 1,280 parts. The last case reparents subtrees and changes the depth of a sibling. The Flecs `Parent` version explicitly visits roots and depth groups one and two. The `ChildOf` version uses a cascade query. Both traverse in a single thread. All versions call the same four-worker `RenderScene::extract` followed by `submitted` to advance transform history.

The [check mode](../build/core124/sceneTest/latestStudyTests.log) verifies every pose, previous pose and binding each frame. Full measurements check every changed count and validate the first and last states and resets. Three fresh-process rounds rotate backend order. Each workload takes 10 warm-up and 120 measured samples per round. The [summary](../build/core124/sceneTest/resultsLatest/summary.csv) pools 360 samples per cell, 7,200 total. The times below cover edit, propagation, extraction and history. [Private memory changes](../build/core124/sceneTest/resultsLatest/setup.csv) were sampled after first propagation and before renderer creation. These include runtime and allocator overhead.

| All parts moving | Median ms | p95 ms | p99 ms | Peak ms | Private MiB | Tables |
| --- | ---: | ---: | ---: | ---: | ---: | ---: |
| Fixed layout | 4.390 | 5.124 | 5.502 | 5.756 | 11.27 | — |
| Flecs `Parent` | 5.448 | 6.216 | 6.629 | 7.846 | 34.55 | 281 |
| Flecs `ChildOf` | 8.998 | 10.170 | 10.903 | 12.589 | 70.78 | 16,662 |
| Cosmic, one worker | 5.654 | 6.449 | 6.615 | 7.961 | 20.36 | — |
| Cosmic, four workers | 4.253 | 5.009 | 5.334 | 5.495 | 20.36 | — |

| Median ms | Still | Sparse | Reparent |
| --- | ---: | ---: | ---: |
| Fixed layout | 1.005 | 1.041 | 1.099 |
| Flecs `Parent` | 1.933 | 1.982 | 2.471 |
| Flecs `ChildOf` | 3.323 | 3.324 | 5.064 |
| Cosmic, one worker | 0.460 | 0.526 | 0.615 |
| Cosmic, four workers | 0.450 | 0.522 | 0.618 |

The graph avoids recalculating stationary groups. A single worker was competitive with `Parent` for dense movement and had lower total times with few changes. In the four-worker dense run, median extraction took 2.283 ms and propagation took 1.292 ms. Faster transforms alone would leave much of that frame cost in place. The [earlier series](../build/core124/sceneTest/resultsChecked/summary.csv) ran slower across all five implementations, including the fixed reference. Compare implementations within one series.

**Keep Cosmic's compiled graph for hot pose updates.** The fixed layout has less flexibility, the two Flecs versions offer different hierarchy features and only the Cosmic propagation path tested multiple workers. The study measures these specific implementations and excludes GPU rendering. Before adopting a gameplay ECS, compare arbitrary component queries, prefab overrides, structural changes, system scheduling and serialization with representative projects. The [five checks](../build/core124/sceneTest/groupCheckStudyTests.log) also passed against the final extracted SDK.

To repeat the study, extract the native SDK, then run the following from the engine directory. Leave the last output folder absent until the measurement script creates it.

```powershell
$kit = (Get-Item 'build\Windows-124\Meter\Native\Extracted kit').FullName
cmake -S Tools/SceneStudy -B build/scene-study -A x64 -DCMAKE_CONFIGURATION_TYPES=Release "-DCMAKE_PREFIX_PATH=$kit"
cmake --build build/scene-study --config Release --parallel 1
ctest --test-dir build/scene-study -C Release --parallel 1 --output-on-failure
.\Tools\SceneStudy\Measure.ps1 -Executable build\scene-study\Release\CosmicSceneStudy.exe -OutputDirectory build\scene-results -Repeat 3
```

## Large scene files

[An otherwise valid 56,156,467-byte scene](../build/core124/roundtrip/before-262144.log) loaded and accepted a 1,024-object edit, undo and redo. Saving failed. The JSON writer widened 32-bit values to doubles, increasing a smaller [65,537-object example](../build/core124/roundtrip/before-65537.log) from 14.00 to 21.08 MB. At the object limit this exceeded the 64 MiB file limit. A [regression fixture](../build/core124/roundtrip/negativeCase.log) reproduced the expansion independently.

The [revised writer](../Engine/Scene/Document.cpp) uses decimals appropriate for the stored floats. The [native checks](../Tests/SceneDocument.cpp) compare bit patterns for signed zero, subnormals, maximum finite values and 12,288 random finite translations. They cover escaped names, 65,536 material slots, partial and full batches, trailing data and malformed numbers. The in-place file reader owns its padded input until every value has been copied. The writer holds up to 128 objects' worth of JSON nodes in memory, ending a batch early for heavy binding lists. The compiled world and the complete output string still consume memory proportional to scene size.

[DocumentScale](../Tests/Managed/Checks/DocumentScale.cs) generates a fresh file with the .NET JSON writer. It groups 262,144 transforms into 32,768 hierarchies. Every ID exceeds 2⁵³. The check refuses another object and a subtree duplication, edits 1,024 roots as one transaction, undoes and redoes it, saves and reopens the copy and compares every name, ID, parent and all local and world matrix bits. It then varies material references to save and reopen exactly 67,108,864 bytes and reject 67,108,865 bytes without a partial output. These last boundary tests are outside the timing window.

After building the managed checks, run [MeasureDocuments](../Tools/MeasureDocuments.ps1) with a new output directory. It needs no GPU. Allow about 300 MiB of temporary file space and additional memory for the two loaded projects. The [standalone run](../build/core124/roundtrip/standalone/summary.csv) exercises an even number of trials. Optional paired comparisons require a second copy of the same check and managed assemblies with a different native bridge. The tool [rejects mismatched harnesses and identical engine binaries](../build/core124/roundtrip/rejected.log).

```powershell
.\Tools\BuildManaged.ps1
.\Tools\MeasureDocuments.ps1 -Repeat 5
```

[Five paired runs](../build/core124/roundtrip/results/trials.csv) used [identical managed checks and libraries](../build/core124/roundtrip/results/binaries.csv). Both bridges already had the float precision correction. The reference built a complete second tree for writing. The new bridge parses its owned input in place and writes in batches. The [medians](../build/core124/roundtrip/results/summary.csv) include a peak working set sampled from process startup through each phase, including fixture generation and the test harness.

| 262,144 objects | Before batching | Current |
| --- | ---: | ---: |
| Load | 205.776 ms | 197.840 ms |
| First edit of 1,024 roots | 0.930 ms | 1.095 ms |
| Save | 264.613 ms | 225.814 ms |
| Reopen with first project still loaded | 200.424 ms | 194.117 ms |
| Peak through load | 306.06 MiB | 252.40 MiB |
| Peak through save | 425.07 MiB | 252.40 MiB |
| Peak through reopen | 425.07 MiB | 364.66 MiB |
| File size | 56,158,314 bytes | 56,420,458 bytes |

Median save time fell by 14.7% and peak working set through save by 40.6%. The first edit took longer in all five pairs. These single cold edits are separate from steady update costs. One line break per object accounts for the extra 262,144 bytes on disk. The writer drops those breaks when needed to fit the byte limit.

The [three runs with the packaged ABI 9 bridge](../build/core124/authoring/finalDocuments/summary.csv) repeated the 262,144-object round trip. Median load took 199.75 ms, first edit 1.10 ms, save 223.81 ms and reopen 204.26 ms. Peak working set through save was 253.32 MiB. Opening a second copy increased it to 365.52 MiB. These operations remain too large to put on a frame deadline.

## Grouped authoring

A [native comparison](../build/core124/authoring/comparison.log) added 1,024 objects to a scene containing 8,192. Individual creation took 1,854 ms. Duplicating an equivalent subtree took 1.59 ms. The difference exposed the cost of rebuilding the entire hierarchy for each separate action. Duplication also required an existing prototype.

The [new command](Managed.md#creating-objects-together) creates a hierarchy with names, transforms, attachments and optional components in a single transaction. The [native session](../Engine/Scene/Session.cpp) validates incoming records, builds the replacement transform graph and reserves space for the result before changing any existing object. Unchanged rows retain their dynamic storage. This still rebuilds a graph in proportion to scene size. Structural editing belongs outside a gameplay tick.

[Managed creation](../Engine/Scripting/Creation.cs) uses three pooled buffers and one call across the native boundary. [CPU and stdio tests](../build/core124/authoring/bridgeFinalCpu.log) include competing 1,024-object commands with one revision. One succeeded, the other got a conflict. The test ran the new scripts, undid the entire group and restored its IDs. A [short stress run](../build/core124/authoring/stress.log) alternated the [moon example](../Tools/ManagedKit/AddMoon.json) with single-object edits over 1,024 cycles.

To reproduce the timings on a machine with the managed build, use a fresh output directory.

```powershell
.\Tools\MeasureCreation.ps1 -Repeat 6
```

[The fixture](../Tests/Managed/Checks/CreationScale.cs) loads each scene twice and alternates the order of the two operations between processes. One path issues separate creation and attachment commands and applies transforms together. The other creates the same objects as one batch. The fixture checks IDs above 2⁵³, selection, parent links, component data, undo and redo. Both paths must save the same bytes. Times exclude initial loading, verification and file writing. Managed allocation counts include pool growth on the calling thread. They exclude native heap and GPU allocations.

[Six current runs](../build/core124/authoring/results/trials.csv) and [four runs with the earlier native bridge](../build/core124/authoring/previousResults/trials.csv) used the same managed harness and library. For each scene size, all [ten pairs of save hashes](../build/core124/authoring/compare.log) agreed across the two ways of creating the objects and the two native implementations. Every new object had a name, transform, mesh, material and script. The table shows median times in milliseconds.

| Existing | Added | Separate edits | One group | Group undo | Group redo | Managed bytes for the group |
| ---: | ---: | ---: | ---: | ---: | ---: | ---: |
| 1,024 | 32 | 2.589 | 0.257 | 0.095 | 0.096 | 72 |
| 8,192 | 256 | 292.077 | 1.704 | 1.109 | 1.245 | 43,128 |
| 8,192 | 1,024 | 1,030.543 | 2.024 | 0.906 | 1.153 | 172,152 |
| 65,536 | 1,024 | 8,515.100 | 12.703 | 8.235 | 8.560 | 72 |

The [earlier implementation](../build/core124/authoring/previousResults/summary.csv) copied existing objects and their bindings on membership changes. At 65,536 objects, its group cost 25.06 ms and undo took 24.13 ms. Reusing the existing records cut [those medians](../build/core124/authoring/results/summary.csv) by 49% and 66%. The smaller allocation count in the final row reflects reuse of the buffers rented for the preceding 1,024-object group. Separate calls measured zero managed bytes on the calling thread but required repeated native rebuilds. The two versions were measured in separate series, so small differences merit a fresh paired test.

Use groups when importing or authoring a hierarchy. Even the current 12.70 ms edit exceeds one 120 Hz tick. These measurements omit MCP transport, JSON editing requests and rendering. The retained history is one action for the group. Separate commands can exceed the undo limit before creating all children.
