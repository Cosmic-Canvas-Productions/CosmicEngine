# Milestone 126 · Gameplay storage study

Cosmic needs a place for changing gameplay data and a way to run systems while keeping the existing scene hierarchy, saved IDs, scripts and renderer working. This is a separate [Windows experiment](../Tools/GameplayStudy/README.md) using the extracted Cosmic SDK. The choice of gameplay ECS remains open. The next step is a real game using indexed defaults as the first Flecs candidate. Cosmic continues to own scene IDs, transforms and rendering.

## What was measured

The test simulates a parcel yard at 120 Hz. A family supplies speed, drain and cooling defaults. The main test uses 64 families. Each tick applies structural and tuning changes, moves carts, updates charge and cooling, runs conveyors and publishes local positions by stable slot. Each run has 65,536 slots. A separate serial implementation applies the same arithmetic to a different representation. No candidate can use table iteration order to determine a result.

| Workload | Activity on every tick |
| --- | --- |
| Dense | All carts have motors, cells and conveyors. None start docked. |
| Sparse | Only 1,024 carts have motors and cells. The other slots stay in the scene. |
| Variants | 32,768 motorized carts. Four shared defaults change and 1,024 local overrides are toggled. |
| Churn | Toggle 512 docking flags and 256 conveyors. Destroy and replace 64 actors, each with a new persistent ID. |

The [array baseline](../Tools/GameplayStudy/Pools.hpp) implements only the operations this example needs. It keeps two permanent columns, packed optional components and a byte for docking. The [Flecs versions](../Tools/GameplayStudy/Storage.hpp) use the same three ordered systems. The shared version uses inherited data on prefabs and local overrides. The indexed version keeps a Cosmic family number with each key, looks up defaults in a separate array and uses Flecs for owned overrides. It supports a single level of defaults. This distinction matters for projects that need nested prefabs.

Each version uses either one worker or four. The four-worker array implementation uses Cosmic's work batch. The four-worker Flecs implementations use parallel systems with `world.progress`. Publishing positions happens on the caller after simulation. Timings exclude renderer work, physics and script dispatch. The four-worker graph test reuses the array workers. With Flecs, it uses Cosmic's separate workers after the ECS jobs have joined.

The [optional transform pass](../Tools/GameplayStudy/Publication.hpp) maps the 65,536 actors onto 131,072 persistent transform proxies. Every cart has a root and a rotated child. A change to a slot owner requires a new persistent ID even if the pose is unchanged. This test reuses proxies. An arbitrary edit to the authored hierarchy can cost more.

## Correctness

The [serial model](../Tools/GameplayStudy/Scenario.hpp) and the storage candidates agree on every simulated row, publication and proxy transform in the small tests. They save and reload halfway, then continue with a new runtime. The [checkpoint format](../Tools/GameplayStudy/Checkpoint.hpp) uses a real version 2 Cosmic scene with decimal IDs above 2⁵³, references, optional components, local overrides, tick count and ID high-water mark. No transient storage handles are saved.

The separate publication test rejects a stale ID, missing packet or invalid matrix without installing a partial update. It verifies the retry and a replacement that does not move. [Seven checks](../build/core126/logs/gameplayTests4.log) cover the default 64-family case. The [one-family](../build/core126/logs/gameplayTestsOne1.log) and [1,024-family](../build/core126/logs/gameplayTestsMany1.log) builds passed. A [full AddressSanitizer build](../build/core126/logs/gameplayTestsAS2.log) instrumented the study, Flecs and Cosmic and passed three repetitions of all seven checks.

## Simulation and publication

The [six-round series](../build/core126/Gameplay/SeriesF1/Summary.csv) ran on a Ryzen 7 5700X under Windows x64, using Release builds of [Flecs 4.2.0](../Tools/GameplayStudy/CMakeLists.txt) and the Cosmic 126 SDK. Each of the 144 fresh processes warmed up for 48 ticks and measured 360. Each backend occupied each of the six [run positions](../build/core126/Gameplay/SeriesF1/Runs.csv) once per workload.

Each cell gives the median and p99 in milliseconds for **one complete tick without the transform graph**. Values include structural edits, the three simulation passes and position collection. The 8.33 ms simulation budget also needs to cover everything else in the game.

| Implementation | Dense | Sparse | Variants | Churn |
| --- | ---: | ---: | ---: | ---: |
| Arrays, one worker | 0.597 / 0.946 | 0.013 / 0.027 | 0.422 / 0.660 | 0.794 / 1.313 |
| Arrays, four | 0.396 / 0.761 | 0.021 / 0.074 | 0.261 / 0.508 | 0.444 / 0.819 |
| Flecs inherited, one | 0.687 / 1.121 | 0.037 / 0.079 | 0.761 / 1.547 | 0.946 / 2.137 |
| Flecs inherited, four | 0.395 / 0.723 | 0.072 / 0.182 | 0.749 / 1.409 | 0.813 / 1.423 |
| Flecs indexed, one | 0.538 / 0.905 | 0.007 / 0.012 | 0.416 / 0.829 | 0.637 / 1.078 |
| Flecs indexed, four | 0.320 / 0.634 | 0.022 / 0.061 | 0.327 / 0.782 | 0.540 / 1.024 |

All 51,840 measured ticks finished within 8.33 ms. The longest took 4.11 ms. Indexed Flecs had the fastest median for dense movement. The custom arrays led with four workers for structural changes. In the sparse case, using four workers increased the median in every implementation. Most work on the 1,024 mobile carts fits on one worker.

The [allocation counters](../Tools/GameplayStudy/Runner.hpp) saw zero C++ allocation calls during those ticks. Flecs OS counters recorded no calls during dense or sparse simulation. With four workers, inherited tuning recorded 1,830 allocation calls across the six variants runs and 5,676 across churn. Indexed tuning recorded zero and 66 respectively. The one-worker counts matched. These are counts of calls through the instrumented APIs. They do not measure bytes or cover every source of process allocations.

## With the scene hierarchy

The same [144-process test with transforms](../build/core126/Gameplay/SeriesF2/Summary.csv) also checks published identities, builds edits, applies them to 131,072 transforms and commits the accepted packets. The [four checkpoint hashes](../build/core126/Gameplay/SeriesF2/Checkpoints.csv) matched the [first series](../build/core126/Gameplay/SeriesF1/Checkpoints.csv). The typical number of changed roots varied by workload. For example, a moving cart can spend a tick charging without changing position.

| Workload | Median changed roots | Four-worker indexed Flecs median | Of which, transform pass median | Total p99 | Ticks above 8.33 ms |
| --- | ---: | ---: | ---: | ---: | ---: |
| Dense | 51,092 | 3.965 ms | 3.587 ms | 6.680 ms | 2 / 2,160 |
| Sparse | 686 | 0.113 ms | 0.083 ms | 0.305 ms | 0 / 2,160 |
| Variants | 23,988 | 2.616 ms | 2.038 ms | 4.317 ms | 0 / 2,160 |
| Churn | 38,664 | 3.929 ms | 3.195 ms | 6.262 ms | 2 / 2,160 |

Across the three storage models, 564 of 25,920 single-worker ticks and 27 of 25,920 four-worker ticks exceeded 8.33 ms. The longest took 22.46 ms with four workers, packed arrays and churn. The four-worker dense medians were 3.95 ms for arrays, 4.00 ms for inherited defaults and 3.96 ms for indexed defaults. The pose update accounts for most of this cost. The next comparison needs to include transform validation, composition, memory traffic and worker scheduling.

## Loading, memory and persistence

The [individual creation test](../build/core126/Gameplay/SeriesF3/Summary.csv) replaces [bulk loading](../Tools/GameplayStudy/Spawn.hpp) with one entity at a time. Both paths use individual operations for replacements during simulation. Here are process medians with four workers, 64 families, churn and no transforms. The startup figures exclude the first tick. Rebuild uses decoded rows and excludes parsing and validation of the scene file.

| Storage | Initial build | First tick | Rebuild | Private memory after first tick |
| --- | ---: | ---: | ---: | ---: |
| Arrays | 2.51 ms | 0.99 ms | 2.68 ms | 6.12 MiB |
| Flecs inherited, individual | 95.58 ms | 2.10 ms | 95.30 ms | 13.07 MiB |
| Flecs inherited, bulk | 10.20 ms | 1.55 ms | 9.78 ms | 12.07 MiB |
| Flecs indexed, individual | 42.85 ms | 0.90 ms | 44.54 ms | 10.88 MiB |
| Flecs indexed, bulk | 7.02 ms | 0.83 ms | 6.12 ms | 9.82 MiB |

Private memory is the increase from before construction to just after the first tick, including retained allocations. It is not a peak. Indexed bulk creation with the transform graph included took 19.47 ms and used 49.54 MiB on the same measurement. These were separate process series. Even the unchanged array baseline varied between them. The difference in Flecs load times is large enough to favor bulk creation for known initial rows.

The churn checkpoint was 29,740,460 bytes. With four workers and indexed bulk creation, [extracting the full state](../build/core126/Gameplay/SeriesF1/Runs.csv) took a median 11.53 ms, encoding 116.58 ms and decoding 147.38 ms. A game should avoid putting any of those operations on a fixed tick. Freeze or copy at a safe boundary, then serialize separately. A scenario-specific checkpoint does not yet solve persistence for arbitrary components.

## Many kinds of actors

The final two series use [one family](../build/core126/Gameplay/SeriesF5/Summary.csv) or [1,024 families](../build/core126/Gameplay/SeriesF4/Summary.csv), three rounds each. The single family shares every change. The other cases change four families per tick during the variants workload. Table counts include Flecs internals.

| Variants with four workers | Inherited tables | Indexed tables | Inherited median / p99 | Indexed median / p99 |
| --- | ---: | ---: | ---: | ---: |
| 1 family | 300 | 292 | 0.475 / 0.807 ms | 0.348 / 0.689 ms |
| 64 families | 930 | 292 | 0.749 / 1.409 ms | 0.327 / 0.782 ms |
| 1,024 families | 9,759 | 292 | 4.157 / 7.844 ms | 0.491 / 0.886 ms |

At 1,024 families, inherited tuning with four workers used 35.13 MiB of private memory in the variants test, against 9.16 MiB for indexed tuning. The former recorded 38,781 Flecs OS allocation calls in 1,080 timed ticks, the latter zero. Across the two worker counts, variants and churn had 76 late ticks with inheritance. The longest took 36.93 ms during single-worker churn. The indexed runs had no late ticks. This measures a specific distribution of component combinations and inheritance targets. Inspect a game's actual table counts before deciding how to store its defaults.

## Reproducing the results

[Measure.ps1](../Tools/GameplayStudy/Measure.ps1) runs each backend in a fresh process. The [combined results](../build/core126/Gameplay.csv) contain 120 rows across 576 processes and 207,360 timed ticks. Each process also checked the complete state against the independent model and verified the next tick after reloading. The [simulation](../build/core126/Gameplay/SeriesF1/Checkpoints.csv), [graph](../build/core126/Gameplay/SeriesF2/Checkpoints.csv) and [individual](../build/core126/Gameplay/SeriesF3/Checkpoints.csv) series produced identical file hashes for each workload. The other family counts intentionally change the serialized rows. Each family count has its own reference files. An independent pass recalculated every median, p99, maximum, overrun and allocation count from all 207,360 per-tick rows, checked run order and changed-actor counts and rehashed all 20 reference scene files.

## Engineering decision

**Keep the current scene and transform graph. Pilot Flecs with indexed defaults in a playable project before choosing the runtime.** The data supports using Flecs for optional gameplay components and scheduled systems. Cosmic needs to keep the permanent identity, the authored hierarchy and one validated route to publish render poses. The packed reference is faster on some workloads and smaller here. It would also require building query, lifetime and scheduling facilities that the experiment leaves out.

The pilot should retain a reference simulation for comparison and test a developer's full loop. Load a saved level, edit a setting, create and remove actors during play, let scripts read the result, stop and replay the same inputs through the player and MCP. Check determinism, memory and the end-to-end fixed step with the renderer running. Include a separate case for nested inheritance if a game needs that feature. A single indexed family cannot represent it.

See the [source and run guide](../Tools/GameplayStudy/README.md) and [earlier transform study](CoreEvidence.md#scene-storage). All results come from one development machine. Different component sizes, table populations, system dependencies, script workloads, hierarchies or worker pools can change the ranking.
