# Gameplay storage study

This standalone program asks where Cosmic should keep frequently changing gameplay data. It compares a deliberately small set of packed component arrays with two configurations of Flecs 4.2.0. All three use the same fixed-tick workload, Cosmic scene serialization and an optional Cosmic transform hierarchy. The SDK has no Flecs dependency. [Switchyard](../../Documentation/Switchyard.md) tests Flecs in a separate game module.

## Build and check

Run these commands from the checkout in PowerShell 7. Point `$kit` at an extracted Windows native SDK containing `lib/cmake/Cosmic`. For this revision use a Release kit containing `Scene/PoseBindings.hpp`. Older kits still support the earlier study at `49d1a59`. CMake downloads the pinned Flecs archive and verifies its SHA-256. For offline builds, pass `-DFETCHCONTENT_SOURCE_DIR_FLECS=<path>` for a verified local copy of those sources.

```powershell
$kit = (Resolve-Path $env:COSMIC_KIT).Path
$out = 'out/Build/win-x64/GameplayStudyKit'
cmake -S Tools/GameplayStudy -B $out -A x64 "-DCMAKE_PREFIX_PATH=$kit"
cmake --build $out --config Release --target CosmicGameplayStudy CosmicSaveStudy --parallel 1
ctest --test-dir $out -C Release --output-on-failure --repeat until-fail:3
```

To compile the engine core directly, use a fresh build directory and `-DCOSMIC_GAMEPLAY_FROM_SOURCE=ON`. This uses the headless scene dependencies. For AddressSanitizer, compile C and C++ with the same sanitizer settings and use the matching Visual Studio x64 developer shell. For example, use the following configuration and repeat the build and CTest commands above with the new `$out`.

```powershell
$out = 'out/Build/win-x64/GameplaySanitized'
cmake -S Tools/GameplayStudy -B $out -A x64 -DCOSMIC_GAMEPLAY_FROM_SOURCE=ON `
    '-DCMAKE_EXE_LINKER_FLAGS_RELEASE=/INCREMENTAL:NO /DEBUG /OPT:REF /OPT:ICF' `
    '-DCMAKE_CXX_FLAGS_RELEASE=/O2 /DNDEBUG /fsanitize=address /Z7' `
    '-DCMAKE_C_FLAGS_RELEASE=/O2 /DNDEBUG /fsanitize=address /Z7'
```

## What must agree

[Scenario.hpp](Scenario.hpp) defines a parcel yard on an integer grid. At each 120 Hz boundary, apply changes, move undocked carts, recover charge and heat, process conveyors and publish positions by slot. Entity order must have no effect. Three systems run in this order even when their independent rows use four workers. A separate serial implementation visits each object once and uses the same arithmetic kernels.

| Command name | Storage and scheduling |
| --- | --- |
| `pools`, `pools4` | [Packed arrays](Pools.hpp) indexed by stable slots, sparse sets for optional data and a byte for docking. WorkBatch splits each of the three passes into four parts in the threaded version. This baseline only implements operations for this workload. |
| `shared`, `shared4` | [Flecs](Storage.hpp) stores a prefab for each family and an `IsA` pair on each instance. A local `Tune` overrides inherited values. Removing it immediately restores inheritance. |
| `indexed`, `indexed4` | Flecs stores a family index in the key. A cached query looks up optional owned tuning, falling back to an array of defaults. This supports a single level of defaults. |

All Flecs systems run through `world.progress`. The two four-worker versions enable parallel execution on each system. Each backend publishes on the caller after simulation. [Bulk creation](Spawn.hpp) groups initial rows by component types and inheritance target, stages columns and calls `ecs_bulk_init`. Runtime replacements still destroy and create individual entities. The system tests restore the halfway checkpoint using individual creation.

| Scenario | Work per tick at 65,536 slots |
| --- | --- |
| `dense` | All carts have motors, cells and conveyors. All start undocked. |
| `sparse` | 1,024 carts have motors and cells. Static rows remain in the scene. |
| `variants` | 32,768 carts have motors. Change four shared defaults and toggle 1,024 per-instance overrides. |
| `churn` | All carts have motors. Toggle 512 docking flags and 256 conveyors. Destroy and replace 64 carts, each with a fresh persistent ID. |

The default is 64 families. Set `-DCOSMIC_GAMEPLAY_FAMILIES=1` or `1024` at configuration time to test other counts. The single-family case changes its one default. Keys are deliberately above the largest consecutive integer representable in a binary64 number. [Checkpoints](Checkpoint.hpp) store decimal IDs, object references, the simulation tick, the ID high-water mark, tuning, overrides and optional components in a real [Cosmic document](../../Documentation/Scenes.md). Script numbers 9200–9202 are private to the experiment. No Flecs handle or pointer goes on disk.

Each backend's CTest case checks all 4,096 rows and both world matrices per slot for every tick in all four scenarios. At tick 40 it saves the state, decodes it, checks the re-encoded bytes, destroys the runtime, constructs another and continues to tick 80. The separate [publication test](Publication.hpp) covers stale IDs, a partial packet list, a nonfinite pose, rollback, retry and an actor replaced without moving.

The graph has two persistent render proxies per slot. Each child has an offset and rotated basis. The actor ID is checked against the current slot owner before applying changed roots. A failed batch preserves the previous poses and IDs. The test reuses proxies during churn. It does not rebuild an authored hierarchy or simulate arbitrary changes to graph membership. Parallel packed storage shares its worker pool with the graph. Parallel Flecs storage uses separate workers for the graph after all ECS jobs have joined.

## Measure

Use a fresh output directory for each series. Keep other CPU and GPU workloads idle. The full default run launches 144 processes and keeps four canonical scene files. A quick check can use `-Slots 4096 -Warmup 8 -Ticks 16 -Repeat 1`.

```powershell
$exe = 'build/GameplayStudy/Release/CosmicGameplayStudy.exe'
$measure = './Tools/GameplayStudy/Measure.ps1'
& $measure -Executable $exe -OutputDirectory build/StudyGameplay
& $measure -Executable $exe -OutputDirectory build/StudyGraph -Graph
& $measure -Executable $exe -OutputDirectory build/StudyIndividual -Individual
```

[Measure.ps1](Measure.ps1) rotates the six backends across all six order positions and varies scenario order. By default each process warms up for 48 ticks, including the first, then measures 360. The [runner](Runner.hpp) extracts every row, saves and reloads the document, compares with the serial simulation, destroys and rebuilds the runtime and checks the next tick. This validation is outside the timing interval. Every later process for that scenario compares the entire serialized byte stream with the first. The script checks changed-actor counts per tick and the binary and checkpoint hashes at the end.

- `Binary.csv` identifies the executable. `Checkpoints.csv` lists the reference files with SHA-256. Compare those hashes across runs with the same slots, family count, warmup and tick count.
- `Setup.csv` in each trial reports startup, the first tick, private process bytes on Windows, table counts including Flecs internals, extraction, encoding, decoding and reconstruction. Private memory is a snapshot delta after the first tick. It can include allocator retention and worker stacks. Other platforms report zero.
- `Ticks.csv` separates boundary changes, systems, position collection and optional transform updates. Total time is measured directly. `-Graph` includes producing the edits, validating identities and committing the transforms. `-Individual` selects individual Flecs initialization and rebuild. The array baseline is unchanged.
- `Runs.csv` records each process and its order. `Summary.csv` gives per-configuration pooled medians, nearest-rank p95 and p99, maxima, count above 8.33 ms, allocation counters and medians across process setup measurements. Phase medians need not sum to the median total.
- Allocation counters cover C++ allocation operators across threads and Flecs OS allocation calls during the measured ticks. They cannot establish zero total process allocations. The test excludes editor commands, scripting, physics, the renderer and display timing.

See the [earlier transform study](../../Documentation/CoreEvidence.md#scene-storage) for the separate decision to keep the compiled transform graph.

## Phase 2E scale comparison

Set `COSMIC_KIT` to the extracted SDK directory for the kit build above. To build just the study from current source, first prepare the matching offline dependencies and Switchyard source checkout. In either case keep the Release executable fixed throughout a run. Reuse an existing CMake directory only with the same compiler, configuration and source mode.

```powershell
$out = 'out/Build/win-x64/GameplayStudy'
$flecs = (Resolve-Path 'out/Build/win-x64/Switchyard/_deps/flecs-src').Path
cmake -S Tools/GameplayStudy -B $out -G 'Visual Studio 18 2026' -A x64 `
    -DCOSMIC_GAMEPLAY_FROM_SOURCE=ON -DCOSMIC_BUILD_TESTS=OFF -DCOSMIC_OFFLINE=ON `
    "-DCOSMIC_DEPENDENCY_CACHE=$PWD/out/Cache/Dependencies" "-DFETCHCONTENT_SOURCE_DIR_FLECS=$flecs"
cmake --build $out --config Release --target CosmicGameplayStudy --parallel 1
ctest --test-dir $out -C Release -R '^gameplay.study.' --no-tests=error --output-on-failure
$label = 'MyBinding01'
python Tools/GameplayStudy/Scale.py --suite binding --name $label --revision (git rev-parse HEAD) `
    --warmup 10 --ticks 100 --repeats 4
python Tools/GameplayStudy/ReviewScale.py "out/Benchmarks/$label" "out/Benchmarks/$label/Summary.json"
```

Use a fresh label per comparison. For a different binary pass `--program <path>`. Use an accurate source label for a modified checkout. The four suites cover different costs.

| Suite | Population | Work measured |
| --- | --- | --- |
| `simulation` | 10k, 100k and 1M | Gameplay, structural changes and packet extraction. No scene nodes. |
| `single` | 10k and 100k | One-worker gameplay plus display hierarchies. |
| `hierarchy` | 10k and 100k | Four-worker gameplay with Cosmic or an experimental Flecs display hierarchy, including inherited variants. |
| `binding` | 10k and 100k | Same four-worker gameplay and Cosmic hierarchy with the general edit adapter or precompiled pose bindings. |

The scale command is separate from the original power-of-two checkpoint benchmark. It uses decimal counts and compares a full reconstructed state plus a further tick. Each display has an actor proxy and child. No GPU or actual drawing is timed. The case order reverses on successive launches. Review verifies the plan, process order, raw row digests, tick accounting, changed-row counts, IDs and outcome equality before combining timings. Compare like cases within one suite. The private byte delta includes runtime and allocator effects across setup and warmup. Keep warmed timing, allocation counts, retained capacity and process growth separate. See [the decision and measured limits](../../Documentation/Phase2E.md).
