# Phase 2E · World ownership and gameplay storage

## Decision

Keep stable object IDs, authored local transforms, parenting, serialization, undo and play isolation in Cosmic. A game can simulate in packed arrays or its own ECS. The game freezes a set of pose rows and publishes them into the play world once per update. Scene consumers, including the renderer, Studio and MCP, continue to use Cosmic’s published state. Gameplay component pointers, table order and ECS entity handles never become persistent scene identity.

[Switchyard](Switchyard.md) remains the real mixed managed and native example. Flecs 4.2.0 stays private to games or studies that choose it. No installed engine target needs Flecs. No game, project, authored file, save format, editor history or scene size limit changed for this decision.

## Integration

[PoseBindings](../Engine/Scene/PoseBindings.hpp) is the native SDK path for long-lived display slots. A typical owner prepares its mapping once, using scene entities resolved in the current play generation. Keep the owner, buffers and workers alive through publication.

```cpp
using Map = cosmic::scene::PoseBindings;
const auto& graph = play.world();
std::array bindings{Map::Binding{0, actorId, graph.at(proxySlot)}};
Map map(graph, 1, bindings);
std::array rows{Map::Translation{actorId, {1, 2, 3}}};

const auto expected = map.stamp(graph);
// Finish gameplay work and freeze rows before calling publish on the owner.
auto changes = map.publish(play, expected, rows, &workers);
```

- A nonzero game ID identifies a row’s actor independently of the scene proxy ID. Binding rows and targets must each be unique. Row capacity is bounded by the compiled world. For larger simulations, allocate compact rows only for visible proxies.
- Translations keep the entire local basis. Matrix rows can rotate or scale. Neither writes visibility, parents or assets. Use normal scene edits when those must change together.
- On reuse call `replace(row, oldId, newId)` before taking the next stamp, then provide the new ID. Replacement invalidates outstanding work even if IDs return to an earlier value. `published(row)` changes only after success, including at the same pose. The stamp checks mapping identity, graph generation and revision. Recreate bindings after entering a new world.
- Publication and replacement run on the owner. Never mutate the source while a publish is running. Validation failures retain local and world transforms, the published actor IDs, the previous change list and revision. A corrected packet can retry against the valid stamp. The source change count excludes descendants, while `affected()` includes them.
- Sparse bindings with at most one mapped row per eight nodes reuse the graph’s existing edit path. Dense bindings share staging, parent-first validation and commit with the managed bridge. The existing managed ABI and ordinary sparse edit API remain available. Neither path allocates per published pose after setup in the native binding test.

## Why this split

[Reproduction instructions](../Tools/GameplayStudy/README.md#phase-2e-scale-comparison) and the [reviewer](../Tools/GameplayStudy/ReviewScale.py) accompany the raw evidence. These are local MSVC x64 Release CPU measurements. Each process reconstructs an independent state and verifies a subsequent update. Comparison verifies the exact tick, state, IDs above 2⁵³ and change counts. Cases reverse order between trials. Measurements include structural edits, simulation, packet extraction and any listed hierarchy work. They exclude loading, the oracle and GPU drawing. Private memory is the median change from before creation to after warmup, in MiB. It includes allocator/runtime effects.

### Display hierarchy

The original 212 processes measured 14,720 ticks. Each display has a proxy and a child per actor. 100,000 actors therefore exercise 200,000 transforms. The Flecs experiment uses a two-level display hierarchy in the same Flecs world as simulation. It measures a specific alternative for updating display matrices. It does not implement Cosmic document editing, stable asset references or undo.

| 100k actors, four workers | Packed + Cosmic | Indexed Flecs + Cosmic | Indexed Flecs + Flecs display |
| --- | ---: | ---: | ---: |
| Dense median tick (ms) | 6.213 | 6.014 | 7.412 |
| Dense median hierarchy (ms) | 5.447 | 5.374 | 6.756 |
| Dense private memory (MiB) | 69.5 | 74.6 | 139.3 |
| Sparse median tick (ms) | 0.165 | 0.129 | 0.151 |
| Variant median tick (ms) | 4.297 | 4.231 | 4.772 |
| Churn median tick (ms) | 5.931 | 6.456 | 7.461 |

[Four-worker measurements](../out/Benchmarks/P2E-Hierarchy01/Summary.json) show that the display cost dominates the dense case. With [one worker](../out/Benchmarks/P2E-Single01/Summary.json), dense totals were close at 8.156, 8.158 and 8.223 ms respectively. The Flecs display still used 138.7 MiB compared with 74.8 MiB for indexed Flecs and Cosmic.

### Lightweight simulation

The [simulation comparison](../out/Benchmarks/P2E-Simulation01/Summary.json) runs up to one million lightweight actors. There are no scene nodes in this trial. Capacity in a real project still depends on scene limits, memory and the work per actor. Two trials of 40 measured ticks each support median comparisons. These runs are too short for p99 conclusions.

| 1M actors, four workers | Packed median ms | Indexed Flecs median ms | Packed / indexed MiB |
| --- | ---: | ---: | ---: |
| Dense | 7.576 | 6.786 | 89.0 / 105.3 |
| Sparse | 0.269 | 0.113 | 57.0 / 87.7 |
| Variants | 8.076 | 15.593 | 71.8 / 110.1 |
| Churn | 9.606 | 17.414 | 89.0 / 124.2 |

The indexed backend does well for stable populations and sparse queries. The cost of changing variants and replacing actors can outweigh a faster systems pass. With variants, inherited Flecs took 20.430 ms and made 6,182 Flecs allocation calls across the two runs. Make storage a per-game measurement. Snapshot and restore logical components and IDs independently of the chosen backend.

### Bound pose publication

[Matched comparison](../out/Benchmarks/P2E-Bound02/Summary.json) with four alternating trials of 100 timed ticks after 10 warmup ticks per case. Each tick includes conversion to the binding’s translation rows. Compare the two adapters within this run. Earlier controls were captured under different system conditions.

| Indexed Flecs, four workers | General edits median / p99 ms | Bound median / p99 ms | General / bound MiB |
| --- | ---: | ---: | ---: |
| 10k dense | 0.424 / 0.814 | 0.300 / 0.539 | 9.3 / 8.9 |
| 100k dense | 4.788 / 6.334 | 4.074 / 5.259 | 74.8 / 67.5 |
| 100k sparse | 0.131 / 0.259 | 0.141 / 0.226 | 61.3 / 59.8 |
| 100k variants | 4.227 / 6.091 | 4.479 / 7.844 | 69.3 / 65.2 |
| 100k churn | 5.652 / 8.684 | 5.014 / 6.574 | 76.2 / 69.0 |

Dense packed publication also improved from 5.051 to 4.335 ms. Sparse adapters already touch few rows. The compact binding reduced sparse memory and narrowed the extra median time seen in the [first trial](../out/Benchmarks/P2E-Bound01/Summary.json). General edits remain a good option for sparse and variant-heavy games. The new path is opt-in. The indexed runs had no measured C++ allocations, though Flecs still allocated during variants and churn. Packed variants also had some gameplay allocations. Allocation checks on publication alone are separate.

## Managed compatibility and verification

[Native binding tests](../Tests/PoseBindings.cpp) passed with one, two, four and eight workers. They cover child-before-parent storage, reversed mapping, a reflected local basis, stale worlds and reused IDs, duplicate rows and targets, invalid late matrices, rollback, play isolation and 64 allocation-checked replacements for each worker count and density. [Headless](../out/Logs/p2eHeadless02.log) passed 45 tests. [Managed](../out/Logs/p2eManaged02.log) passed including profiling and diagnostics. The [13 study tests](../out/Logs/p2eBoundBuild02.log) and [Switchyard simulation, parallel, C client and allocation tests](../out/Logs/p2eSwitchyard01.log) passed, the latter twice. Installed `sdk.bindings` and full play/replay checks are part of the final integrated run.

Using the same .NET 10 driver and game DLLs, change only `CosmicNative.dll` from `849e53fcda52` to `9718f0a2987d` (SHA-256 prefixes). The [initial grid](../out/Benchmarks/P2E-CsNext02/Comparison.json) and [optimized-from-start diagnostic grid](../out/Benchmarks/P2E-CsNext04/Comparison.json) cover 8,192 actors, four scenarios, three storage variants and one or four workers. Each grid has two matched blocks with reversed engine order. Scene SHA-256, midpoint, final world, checkpoint payload and changes per tick agreed across all 192 processes. The game resumed into a different backend and checked all components and poses. No measured caller, callback or resumed callback bytes, or measured Gen 0 collections.

In the short default-runtime grid the four-worker dense indexed median increased from 0.904 to 1.190 ms, including managed dispatch increasing from 0.661 to 0.883 ms with the same managed code. With `DOTNET_TieredCompilation=0` for the separate diagnostic processes and 64 warmup plus 192 measured ticks, total medians were 0.481 and 0.454 ms. Single-worker dense results were 0.602 and 0.619 ms. These observations show a sensitivity to run conditions. They do not establish an across-the-board managed speedup. Runtime settings for games are unchanged.

The larger default-runtime test used 65,537 scripts and 131,073 objects. Six matched pairs per workload reversed engine order, with 192 warmup ticks, 192 measured ticks and 96 restored ticks per process. Each side and case has 1,152 pooled measured ticks. All 24 processes agreed on identity, script state, poses, checkpoint and change history, with zero measured managed allocations or collections.

| Four workers, indexed | Control / current median ms | Control / current p99 ms | Control / current maximum ms |
| --- | ---: | ---: | ---: |
| [Dense](../out/Benchmarks/P2E-XL0Next10/Comparison.json) | 4.212 / 4.141 | 5.925 / 6.303 | 7.770 / 8.109 |
| [Churn](../out/Benchmarks/P2E-XL3Next10/Comparison.json) | 5.062 / 4.862 | 7.930 / 34.854 | 9.878 / 206.322 |

[Trial 05](../out/Benchmarks/P2E-XL3Next05/Report.json) accounts for all 44 candidate churn ticks over 60 Hz and all 97 over 120 Hz. At tick 291, prepare, dispatch and commit took 26.257, 121.305 and 56.508 ms. The unchanged native game’s update alone took 65.741 ms, with no measured C++ or Flecs allocations on that tick. The other five candidate trials peaked at 7.33 ms or less when rounded to two decimals. The cause of the one extended slowdown is undetermined. Keep it in the distribution and investigate recurrence under sustained load. This is a correctness pass with a tail-latency caveat. The opt-in C++ binding’s paired performance is a separate result.

The [sustained 2G follow-up](Phase2G.md#sustained-component-comparison) repeated the 65,537-script churn workload across eight processes with and without profiling. Across 30,720 measured ticks the longest was 20.304 ms. The 206.322 ms episode did not recur. Its cause is still open.
