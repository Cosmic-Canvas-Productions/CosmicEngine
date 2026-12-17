# Phase 2D · Streaming and resource management

[Live Phase 2 report](Phase2Report.md) · [Scheduling](Phase2B.md) · [Memory](Phase2C.md) · [Original performance evidence](Phase2AReport.md)

## Ownership and ordering

Sunspire streams a destination while its current world continues to receive 120 Hz fixed updates. Game code requests an explicit destination through `TryPrepare` and chooses when to enter. The existing managed request queue serializes releases and keeps the latest unopened request. The player does not guess routes, run new scripts early or change the preload policy.

1. The player snapshots active asset leases, surface-cache features and limits on its owner thread. The loader reads and verifies the indexed pack, reuses matching mesh and material pages and stages immutable model streams. Background work uses the existing capped reader scheduler. The scheduler shares its pool between normal and speculative reads.
2. As soon as the model is immutable the worker publishes a weak reference under a short lock. An epoch prevents late workers from replacing a newer prefetch. The worker keeps all renderer and window handles out of the request. The owner releases its borrowed reference after each step.
3. Coverage and disjoint page groups can run together. Before splitting, the index builder checks that chart pages follow the canonical packed layout. Workers write independent pages and reserve table spans within a bounded scratch allocation. The join compacts entries in the original page and cell order, applying the exact scalar capacity rule, including skipped entries and partial tables. Only accepted cells contribute to projection bounds. Scratch exhaustion falls back to the original scalar builder. Custom layouts retain the direct path.
4. The owner may submit resident RGBA layers while analysis is running. It reads completed surface data only after acquiring the worker's completion flag. The device profile and allocation limit are restored between steps. Mesh and atlas transfers carry their own fences. The application still renders only the current level.
5. The final transaction checks the scene, library identity, geometry and target revisions, device limit, extent, presentation state and render options. It verifies uploads before handing over the swapchain and callbacks. An incomplete candidate can finish synchronously. An obsolete candidate is discarded. The direct path also covers software tracing, custom displays, secondary cameras, streaming texture arrays and deformation.
6. A complete resident binding can submit a queue marker for the old library. The old pipelines, frames and descriptor sets remain charged, including their display leases. The owner collects timing results and releases the previous library by the next frame after the first successor submission, or earlier on an explicit drain or another transition. Only one predecessor may remain. Constrained devices use the synchronous drain. A device loss remains terminal.

An abandoned prefetch cannot publish a world. Cancellation, invalid data and speculative memory errors leave the current binding available. Persistent failures reach game code through the ordinary checked level activation. A successfully published model releases its temporary surface upload with the request. The renderer retains the small lookup data it needs. Default immutable sky, BRDF and ray distribution resources are shared only within one device. Custom environments stay separate.

## Budgets

| Resource | Bound |
| --- | --- |
| Source assets and contiguous upload | Existing exported limits, including page reuse and overlap |
| Derived CPU tables and temporary page data | At most the smaller of one configured upload and 96 MiB. Insufficient capacity skips precomputation |
| Speculative texture work | At most 16 MiB and 32 layers per step. Two independent slots, each protected by its own fence |
| Speculative mesh and atlas work | At most 32 MiB combined per step. Includes the selected accelerated or original atlas |
| Submission rate | One speculative step per player frame, including retries |
| Device allocation | Existing global limit, with speculative headroom of one eighth capped at 64 MiB. Overlap retirement requires live use at or below half of a configured limit |

The byte limits do not guarantee a frame time. The ordinary blocking path can finish larger uploads when an application enters too soon. The separate derived cap is additional to source and contiguous storage. Neither the engine's working set nor total startup latency can be inferred from one of these counters.

## Experiment history

| Run under `out/Benchmarks` | Finding |
| --- | --- |
| `P2D-Surface01` | Moving coverage and layer preparation to the loader cut warm native activation from 100.64 ms to 46.90 ms median |
| `P2D-Stage02b` | Initial GPU staging reached 6.82 ms median, but a preparation step took 13.45 ms |
| `P2D-Stage03` | Retaining upload buffers through a fence reduced the largest warm staging step to 6.30 ms |
| `P2D-Pages04` | Rejected. Scratch exhaustion repeated the index sequentially and pushed the activation median to 11.59 ms |
| `P2D-Pages05` | Bounded scratch and ordered selection reduced median surface analysis from 46.03 to 26.44 ms |
| `P2D-Retire06` | Fenced retirement brought 13 fully prepared warm activations to 0.348 ms median. Three short-lead crossings were only partially prepared |

The original export of the GPU experiment was excluded before timing. A new checkout revision appeared in the unchanged C# game's assembly metadata. For private benchmark exports only, `SourceRevisionId` was fixed to the control game source revision `be7bc83b39a64438786790874d27bb15d230951a`. Asset, script and project hashes must be identical across the comparison. The native Player under test has its own recorded hash and revision. Historical exports and games remain read-only.

## Reproduction and interpretation

Use verified private indexed exports with the same game sources. The control Player is `be7bc83`. For on-demand Sunspire the player limits are 78 MiB of payload, 75 MiB of contiguous upload, 2048 MiB of GPU allocations and no preload. Keep validation separate from performance. Run GPU cases serially and use a fresh name and fresh output files each time.

- [Travel.py](../Tools/Performance/Travel.py) checks manifests, the four crossing ticks, linked stages, exact final PNG, world digest and 63 replayed transforms. It records the initial cache miss separately for each side, then alternates warmed pairs. Each launch uses 398 frames and 1,592 ticks at 640 × 360 with hardware ray queries.
- [Compare.py](../Tools/Performance/Compare.py) freezes the [existing tolerances](../Tools/Performance/TravelLimits.json) from a control against itself. Use the same harness, inputs, worker configuration, device and driver for the candidate.
- [PreparedTravel.py](../Tests/PreparedTravel.py) reopens all raw observations, checks retirement ordering and memory allowances and measures total interruption, crossing frames and successor frames. It reports missed 120 and 60 Hz deadlines independently.
- [TelemetryTravel.py](../Tests/TelemetryTravel.py) also checks the fully preloaded export and Moonwake. [StreamRenderer.cpp](../Tests/StreamRenderer.cpp) checks allocation rejection, cancellation, recovery, old-frame pixels, in-flight slot ownership and a partial return. [SurfaceRefresh.cpp](../Tests/SurfaceRefresh.cpp) compares exact packed words in reverse order and across worker counts and budgets.

Native activation covers the level exchange. Blocking time includes the managed call and any wait for preparation. The complete frame includes unrelated gameplay and rendering work. Frame statistics retain the final screenshot. Cache state describes the application's pipeline cache only.

## Measured result on the development machine

The [unchanged control](../out/Benchmarks/P2D-Control02/Series.json) established the [policy](../out/Benchmarks/P2D-Control02/Policy.json) with four pairs. The [final comparison](../out/Benchmarks/P2D-Double07/Series.json) passed that [policy](../out/Benchmarks/P2D-Double07/Verdict07.json). The [independent audit](../out/Benchmarks/P2D-Double07/Proof07.json) checked all fourteen launches from their logs, trace files, per-frame measurements and saved images. The table covers six warm pairs, 24 crossings and 2,388 frames per build.

| Warm metric | 2C control | 2D candidate |
| --- | ---: | ---: |
| Native activation median / worst | 102.707 / 125.208 ms | 0.346 / 1.262 ms |
| Managed activation plus wait median / worst | 103.525 / 130.735 ms | 0.390 / 6.961 ms |
| Preparation median / worst | 22.999 / 34.276 ms | 48.806 / 63.588 ms |
| Complete crossing frame median / worst | 109.514 / 139.907 ms | 7.251 / 16.481 ms |
| Following frame median / worst | 0.812 / 1.528 ms | 3.362 / 6.838 ms |
| All frame median / p99 | 2.856 / 100.859 ms | 2.853 / 7.302 ms |
| All frames exceeding 120 Hz / 60 Hz | 36 / 30 | 19 / 6 |
| Peak live GPU bytes at exchange | 465,145,728 | 447,549,312 |
| Static vertex and index bytes across four visits | 25,170,392 | 25,170,392 |

All 24 warm entries had full bindings. All four entries with an initially empty application cache also finished preparation. Their worst native activation was 1.172 ms and their worst blocking time was 6.748 ms. All candidate activations met the 8.33 ms target. Seven warm crossing frames exceeded 8.33 ms. The longest warm step was 6.189 ms and the longest release was 6.128 ms. The global 40.513 ms maximum includes screenshot capture. Each of the six warm frames above 16.67 ms was the last frame of its run. These figures describe this route and machine. Shorter lead times and constrained devices can still require blocking work.

Peak source residency was 81,547,116 bytes, largest source upload was 78,306,180 bytes, peak additional page scratch was 11,332,700 bytes and the largest step transferred 25,164,808 bytes. The first entry reused 67,970,792 bytes of existing asset pages. The extra worker time, retained candidate allocations and successor frame cleanup are the costs of the reduction in activation time.

## Compatibility and failure cases

- [Validation runs](../out/Benchmarks/P2D-Validation07/Verified.json) passed with zero Vulkan validation errors. The two Sunspire modes each reproduced 1,592 ticks, 398 frames, digest `520f8bc36e6a83d7` and 63 transforms. Moonwake reproduced 1,848 ticks, 462 frames, digest `4c5c911ff4fa9bce` and 60 transforms. The three historical PNGs matched exactly. Fixed callbacks allocated zero managed bytes.
- [Graph and raster checks](../out/Logs/p2dGraph07.log) and [ray queries with synchronization validation](../out/Logs/p2dRays07.log) passed. Two partial layer transfers can be cancelled together. A stricter limit invalidates staged work and an unchanged scene can retry. In-flight frames remain charged until reclamation. Returning with one layer prepared reproduced the original pixels and steady allocations.
- [Twelve content repetitions](../out/Logs/p2dStreamFaults01.log) covered corrupt and truncated input, resource sharing, cancellation, parallel admission, hard limits and restoration of the original identity. [Performance tests](../out/Logs/p2dPerformance01.log) checked measurements, including rejected cross-frame associations.
- The [phase journal](Phase2Report.md) records the trial sequence. Local evidence under `out` is intentionally excluded from Git. No authored content, import format, game API, historical export, project manifest or Hub contract changed.

The [managed suite](../out/Logs/p2dManaged01.log) passed including level lifecycle, diagnostic retention, independent MCP readers and stale operations. Broader packaged and endurance coverage is tracked under Phase 2G.
