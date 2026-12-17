# Gameplay storage inside a C# game

Use the two studies below alongside the original [native study](README.md). Every implementation has the same gameplay rules. Compare equivalent work and validate the results before timing it. Keep the game module, checkpoint format and object identity independent of the ECS. These programs are experiments. The engine and the normal build do not link the study libraries.

## Small game with a real renderer

[Dispatch](Dispatch) loads three versions of the Switchyard native module through its public C ABI. Systems uses the sample's scheduled Flecs systems. Query uses a cached query and applies structural changes after iteration. Slots uses a plain array for the 12 carts. The input, C# scripts, scene, presentation and saves stay fixed. All three expose the same functions. They are alternatives for measurement and must remain in separate directories.

Start at the engine root in PowerShell 7 with the normal x64 C++ toolchain, .NET 10, Python 3.11 or newer, built managed projects and a completed Switchyard check including `Express.creplay` and `Switchyard.cpack`. Set `$checks` to that directory. Use a fresh output directory for each run. Both CMake projects pin Flecs 4.2.0. To reuse a local copy, pass `-DFETCHCONTENT_SOURCE_DIR_FLECS=<absolute path>` to each CMake configure command.

```powershell
$study = "$PWD/Tools/GameplayStudy"
$build = "$PWD/build/DispatchStudy"
$managed = "$PWD/build/managed/bin"
$out = "$PWD/build/DispatchResults"
cmake -S "$study/Dispatch" -B $build -A x64
cmake --build $build --config Release --parallel 1
ctest --test-dir $build -C Release --parallel 1 --output-on-failure
python "$study/Dispatch/Batch.py" "$out-batches" "$out-batches.csv" --build $build
& "$study/Dispatch/Measure.ps1" -Build $build -ManagedBin $managed -Assets "$PWD/Samples/Games/Switchyard/Assets" -Checks $checks -OutputDirectory $out -VerifyGame -Render -Rounds 96 -Orders 6
python "$study/Dispatch/Review.py" $out "$out/Summary.csv"
```

The transfer check compares every game frame, exchanges saved state across all implementations and checks the resumed sessions. The native probes count allocations and split the work into gameplay phases. When individual operations take less time than a clock tick, use `Batch.py`. It measures groups of 14,672 operations in all six module orders. Compare the medians across independent processes. A batch percentile describes averages of whole groups. An individual slow operation can be much more expensive.

Omit `-Render` on a machine without Vulkan. With it, inspect the world, final image, steady frame timings and the retained suffix of the tick profile. Separate script timing from complete frame timing. A small reduction in native update time may be hard to distinguish once rendering, managed code and the host are included. A separate build with `-DDISPATCH_ASAN=ON` is useful for corruption checks. Avoid reporting throughput from that build.

## Large scripted scenes

[Components](Components) exercises native storage through C# components that write into the actual scene hierarchy. Use a Windows x64 native SDK in `$kit` and a matched managed runtime in `$managed`. Keep `Cosmic.dll` and `CosmicNative.dll` from the same revision. Build in fresh directories.

```powershell
$study = "$PWD/Tools/GameplayStudy/Components"
$managed = "$PWD/build/managed/bin"
$build = "$PWD/build/ComponentsStudy"
$bin = "$PWD/build/ComponentsDriver"
$out = "$PWD/build/ComponentsResults"
cmake -S $study -B $build -A x64 "-DCMAKE_PREFIX_PATH=$kit"
cmake --build $build --config Release --parallel 1
dotnet build "$study/Components.csproj" -c Release -m:1 "-p:RuntimeBin=$managed/Cosmic.Checks/release" "-p:StudyBin=$build/Release" "-p:BaseIntermediateOutputPath=$bin/obj/" -o $bin
& "$study/Measure.ps1" -Bin $bin -OutputDirectory $out -Count 65536 -Warmup 96 -Ticks 192 -Orders 6
python "$study/Review.py" $out "$out/Summary.csv"
```

Repeat with a fresh `$out` and `-Profile` for phase timings. Without that option the stopwatch still measures complete steps and native phases. The timing window excludes scene construction, warmup, save encoding, restore and the final correctness pass. The driver reports startup, stop, save and restore separately. Use the same actor count, warmup and tick count to compare the two modes.

Each process runs one workload on one implementation with one or four workers. It checks all component data against a serial reference, saves halfway, runs to the end and resumes in another implementation using the same worker count. A controller stores the game state in a regular C# save record. The study also checks persistent IDs, world digests and all parent and child poses. Replacing a gameplay ID in an existing test slot does not measure allocating and destroying an entire authored hierarchy.

- Dense updates all actors each step.
- Sparse attaches movement scripts to one actor in 64.
- Variants attaches movement to half of the population and changes four shared families plus one individual override per 64 actors each step.
- Churn toggles docking on one actor in 128, changes conveyor behavior on one in 256 and replaces a gameplay ID on one in 1,024.

The reviewer reports the median of process medians, the pooled P99 and all steps beyond a 120 Hz interval. Treat that interval as context. A real game also needs time for input, physics, audio, graphics and engine work. Allocation totals cover managed callbacks, the measured calling thread, instrumented C++ allocations and Flecs counters in the study, each with its own scope.

## Comparing engine revisions

[Compare.py](Components/Compare.py) accepts matched `Measure.ps1` directories. The current source-mode study can build `CosmicYardStudy` alongside `CosmicGameplayStudy` in the same standalone build tree. For a native-only change copy and hash-check the same managed driver and game DLLs in both directories, then replace only the engine library in the candidate copy. For a managed change retain separate runtime directories. Record compiler, runtime, power settings if changed and the binary hashes. Use fresh output directories for every measurement and rotate which binary runs first.

```powershell
$study = "$PWD/Tools/GameplayStudy/Components"
$results = "$PWD/out/Benchmarks"
python "$study/Compare.py" --pair "$results/Before01" "$results/After01" `
    --pair "$results/Before02" "$results/After02" --output "$results/After02/Comparison.json"
```

The comparison reruns each grid’s reviewer and checks the authored file, midpoint, final state, script count, saved payload and per-tick change history across binaries. The grid summary includes medians across matched blocks. Its p99 entry is the median of the individual grid p99s. Run the same command with `--single` for repeated profiled single cases, directing each pair to the two case directories containing `Report.json`. That mode uses the median of process medians, pools individual measured ticks for p99, and keeps both halves of each trial. Cold, default-tiered, optimized-from-start and longer-warmup runs each need their own comparison.

## Comparing fixed dispatch

The default Components build runs one `FixedUpdate` per actor. For the other side of a pair use the same release runtime and `CosmicYardStudy.dll`. Compile a second copy in a fresh directory with `-p:CosmicBatch=true`. This changes the actor entry point to `IFixedBatch`. The two builds share the same simulation, per-actor persistence and replay checks. Use both sets of commands from the component study, giving each binary its own output directory.

```powershell
$batch = "$PWD/out/Tests/ComponentsBatch01"
dotnet build "$study/Components.csproj" -c Release -m:1 -p:CosmicBatch=true `
    "-p:RuntimeBin=$managed/Cosmic.Checks/release" "-p:StudyBin=$build/Release" `
    "-p:BaseIntermediateOutputPath=$batch/obj/" -o $batch
& "$study/Measure.ps1" -Bin $batch -OutputDirectory "$PWD/out/Benchmarks/ComponentsBatch01" `
    -Count 65536 -Warmup 96 -Ticks 192 -Orders 6
```

Here `$study` points to `Tools/GameplayStudy/Components`. Compare both grids as above. Repeat with the order reversed and separate instrumented from uninstrumented trials. Record any runtime switches. See the [Phase 2F measurements](../../Documentation/Phase2F.md).

For a sustained single case, run `Components.exe 3 4 65536 192 3840 profile FOLDER` once per binary and repeat in reverse order with new folders. This selects churn with the four-worker indexed store. The driver now drains the profiler between timed chunks without changing the engine ring. Compare these folders with `Compare.py --single`. Repeat with `audit` in place of `profile` and compare those folders with `Compare.py --audit`. The latter requires an empty history. Both modes check the resumed ticks for allocations and report the slowest measured tick and maximum replay time in each process. See the [stability results](../../Documentation/Phase2G.md#sustained-component-comparison).
