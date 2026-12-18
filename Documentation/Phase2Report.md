# Cosmic Engine · Phase 2 overnight report

Last updated 17 December · 08:10 Athens time

**Complete · Phase 2 verified locally.** The tag `baseline-phase-2` preserves the final report at `f15065e`. [Windows results](../out/Tests/Windows-a8e7ec6eb33941b99800e721ecacfd9c/Verification.md) · [Portable evidence](Benchmarks/Phase2G.Verification.json) · [Final comparisons](#what-changed-for-game-teams) · [Preservation and limits](Phase2G.md#preservation-and-local-scope). Stopped before Phase 3.

[Phase 2A results](Phase2AReport.md) · [Roadmap](Roadmap.md#phase-2-engine-foundations) · [Build guide](Phase1CBuild.md)

## Progress

| Phase | Deliverable | Current result |
| --- | --- | --- |
| 2A | Profiling and repeatable comparisons | Verified at `303dddc`, report at `584ccef` |
| 2B | Scheduling and worker coordination | [Verified](Phase2B.md) · 24 stress repetitions and 12,288 paired ticks passed. |
| 2C | Allocation budgets, ownership and lifetimes | [Verified](Phase2C.md) · bounded scratch, repeated lifetimes, memory inspection and GPU recovery passed. |
| 2D | Background preparation and safe level changes | [Verified](Phase2D.md) · 28 of 28 candidate entries prepared. Warm native median 0.346 ms, maximum combined interruption 6.961 ms. |
| 2E | World storage and ECS comparison | [Verified](Phase2E.md) · paired native and managed results. The 206 ms slowdown did not recur under sustained checks. |
| 2F | C# interoperability, persistence and recovery | [Verified](Phase2F.md) · fixed batches, reload, four scene versions, 24 original saves and checkpoint recovery passed. |
| 2G | Stability, compatibility and integrated verification | [Verified locally](Phase2G.md) · 14 Windows stages, 152 native tests, 23 Starline stages and all 17 paired performance checks passed. |

## What changed for game teams

The fixed simulation still runs at 120 Hz independently of rendering. Use explicit destination preparation in a streamed game. Native games can publish stable pose rows from their own gameplay storage, while Cosmic owns scene identity and edit history. C# scripts can opt into a fixed batch when many consecutive instances share a type. Existing callbacks still work. The Studio trace panel and MCP `play_trace` expose the same memory counters.

| Final paired measurement | Earlier control | Current run | Interpretation |
| --- | ---: | ---: | --- |
| [Sunspire](Phase2G.md#current-games-and-paired-timing) warm native activation, median across 24 crossings | 92.391 ms | 0.293 ms | Fully prepared at all 24 warm and four first-use entries. Maximum interruption including waits was 6.156 ms. |
| Sunspire warm frame p99 | 94.320 ms | 5.657 ms | Six crossing frames over 8.33 ms. None over 16.67 ms. |
| [Starline](Benchmarks/Phase2G.Starline.json) steady interval p99 | 6.670 ms | 6.622 ms | All 6,384 warm steady intervals were below 8.33 ms. |
| [Lightwell](Benchmarks/Phase2G.Lightwell.json) steady frame p99 | 7.658 ms | 7.670 ms | Five of 1,416 steady frames exceeded 8.33 ms. |
| [Sponza](Benchmarks/Phase2G.Sponza.json) steady frame p99 | 12.945 ms | 12.977 ms | Every steady frame exceeded 8.33 ms. The worst camera cut was 22.102 ms. |

All 17 frozen regression checks passed. The [full measurements](Phase2G.md) separate first use, preparation, waits, full frames and pass timings. Sunspire uses the matching pre-streaming control. The other three comparisons use the same Phase 1C reference as Phase 2A. No timing here establishes a universal frame deadline.

**Compatibility.** Keep projects pinned to their original kit. The managed assembly gained APIs and changed fingerprint while the display label stayed `0.1.0-dev.1`. Use a reviewed upgrade copy for a different kit. No original project needs to be modified.

**Remaining evidence gaps.** Software tracing under validation was slow, and a single 206.322 ms script stress tick remains unexplained. It did not repeat over 30,720 more measured ticks. Historical GPU failures did not reproduce on this machine. Their causes remain open. The activation measurements cover prepared routes on this device. A cold or unsupported path can still block.

## Scope and acceptance

Continue autonomously through the remaining engine foundations. Stop before Phase 3. Preserve existing behavior, the earlier kits, snapshots, artwork, exports, projects, saves, recovery copies and the independent Hub workspace. Keep local checkpoints throughout Phase 2. Keep build and test output in fresh locations under `out/` and reuse the configured trees. Monitor total output against 75, 85 and 90 GB review points and a 100 GB ceiling. Never delete earlier evidence to make room.

Use the 120 Hz fixed simulation, identical replay inputs, correctness checks and matched timing experiments. Measure CPU, GPU and memory separately. Report target misses independently from regression verdicts. Repeat suspicious results. A confirmed significant regression, broken compatibility or data loss prevents acceptance. Favor the existing implementation when the replacement fails these checks. Keep GPU runs serial. Use focused tests between milestones and full Windows verification for the final candidate.

## Journal

### 17 December · 04:25 · Start

The checkout was clean at `584ccef`. Tagged the starting point `baseline-phase-2a` before beginning Phase 2. The [previous inventory](../out/Reports/Phase2A-Storage.json) counted 56.20 GB of output. Baseline verification is running. The first targets are contention, safe worker lifetimes and preserving the synchronous `WorkBatch` contract. Phase 2A measured 94.69 ms median activation for on-demand Sunspire travel. The layer index took 40.07 ms at the median in the first 16 warmed candidate crossings. Use this workload to check the later streaming changes.

### 17 December · 04:27 · Worker inventory and unchanged CPU control

The [preservation check](../out/Logs/p2Start.log) matched 165,193 protected records and 2,242 hashes. The [unchanged control](../out/Benchmarks/P2B-Control01/Jobs.json) measured 4,608 ticks with the same hash and no missed deadlines. Output started at 56.202 GB.

The current `WorkBatch` allocates its helper team once, rejects overlap and waits for every helper before returning an exception. Scripted transforms, visual bounds, indexed readers, content loaders and pipeline compilation each create separate teams. A texture queue, reload owner and physics module have independent scheduling needs. Preserve their ownership and avoid changing the proven small fixed-tick path blindly. The first new pool will support multiple callers, dependencies, explicit priorities, bounded admission, cooperative cancellation and joined completion. Measure contention, one and several lanes, deterministic outputs and steady-state allocations before broad adoption.

### 17 December · 04:31 · First scheduler build

Implemented a fixed-size CPU team, dependency graphs, priorities, a reserved frame slot, cancellation and draining shutdown. Each submission borrows caller data only until its jobs join. The [first Core build](../out/Logs/p2bCore01.log) caught an MSVC capture error for a local constant graph in a test. Changed that declaration and started the incremental retry. For the paired CPU comparison, keep the old hot path when new dispatch costs repeatedly exceed the larger of 10%, twice the paired median absolute deviation and 15 µs for median or 50 µs for p99. Require exact hashes and zero missed 120 Hz deadlines independently.

### 17 December · 04:34 · Paired CPU result and first adopters

All 12 [Core tests](../out/Logs/p2bCore02.log) passed. The [first paired run](../out/Benchmarks/P2B-Worker01/Jobs.json) covered 4,096 ticks in alternating order. Every run reached `4998783142752506661`, with zero measured allocations and no missed 120 Hz deadlines. Median paired changes were −0.05 µs with one worker and +2.425 µs with four. Paired p99 changes were −3.4 and −1.05 µs. No threshold crossed. The new reader validates order, hashes, tick counts and deadlines. Its Python suite passed 19 tests.

Pipelines now use bounded dynamic lanes. Indexed page readers use the same persistent team for normal and background batches, avoiding the old try-lock fallback when reads overlap. Kept dedicated fixed-update teams. Renderer and Player validation is under way. Added deterministic priority tests and eight concurrent clients sharing the adapters.

### 17 December · 04:37 · Worker milestone verified

[Phase 2B implementation and reproduction](Phase2B.md). [Core](../out/Logs/p2bCore03.log), [Performance](../out/Logs/p2bPerf01.log), [renderer](../out/Logs/p2bRenderer01.log) and [Player](../out/Logs/p2bPlayer01.log) passed. [24 scheduler repetitions](../out/Logs/p2bRepeat01.log) covered priority selection, simultaneous clients and shutdown. [Three content runs](../out/Logs/p2bLevels01.log) preserved the foreground bytes and released speculative leases. Orbit matched all 138 matrices, zero validation errors. All three CPU comparisons passed, 12,288 ticks total. A slower serial reference after compilation recovered on the [quiet repeat](../out/Benchmarks/P2B-Worker03/Jobs.json). The renderer dependency graph recooked two assets in the build tree. Use focused native targets between milestone builds. Output measured 56.206 GB.

### 17 December · 04:40 · Memory audit and allocation control

Saved Phase 2B locally at `93c6feb`. Existing PMR tracking covers runtime services. Indexed content has a shared reservation limit, Vulkan checks allocation requirements against the device cap, and frame slots already guard display pipelines. Reuse these contracts. Focus the first changes on temporary command and camera lists, idle retirement and paired memory inspection.

The [13-test Core suite](../out/Logs/p2cCore01.log) passed. The [allocation control](../out/Logs/p2cScratch01.log) staged 2,048 synthetic pose and ID batches. The reference requested 4,096 upstream allocations. The reusable arena took one on the first pass and zero on the warm pass, with 45,056 live bytes at peak in a 65,536-byte page. Identical hash `4073983340410234880`. This measures temporary storage only. Tests also cover over-alignment, exhaustion, injected upstream failure, 4,096 jobs under a shared budget and cancellation after a failed job.

### 17 December · 04:46 · Real GPU leases and shared inspection path

The [offscreen Vulkan check](../out/Logs/p2cGPU01.log) passed. One submitted frame pinned the display pipeline and an idle queue released it. A deliberately insufficient GPU cap preserved the live binding, revision and reference image. The test also required a nonempty GPU sample with event recording disabled. Both [desktop hosts](../out/Logs/p2cHosts01.log) compiled.

Seven temporary argument lists now use the per-runtime arena. Multi-camera validation uses bounded stack storage. The existing Studio trace panel and MCP `play_trace` share read-only runtime, scratch, history, trace, asset and device memory data. Samples include submission, world and age. Added stress tests for concurrent sampling, 512 edits with undo and redo, and 128 play cycles.

### 17 December · 04:49 · Memory milestone verified

[Implementation and ownership guide](Phase2C.md). [Real command tests](../out/Logs/p2cBridgeEvidence02.log) verified 512 edits with one 64 KiB page. All 128 stopped states returned to 159,744 tracked bytes. Four 4,096-object bursts peaked at 327,680 scratch bytes and returned to zero. Exact and insufficient level limits, native script hot allocations, a 262,144-object hierarchy, the [ray path](../out/Logs/p2cRays01.log), [Managed](../out/Logs/p2cManaged02.log), [MCP](../out/Logs/p2cMCP02.log) and [Studio](../out/Logs/p2cStudio02.log) passed. Output was 56.217 GB. Next compare the 2A Sunspire fixtures with bounded CPU prework and graphics preparation while retaining exact visual, failure and cancellation checks.

### 17 December · 04:55 · Sunspire control and worker preparation

Phase 2C checkpoint `be7bc83` is the fresh comparison build. Copied and verified [34 fixture inputs](../out/Logs/p2dFixtures01.log). The first export rejected an absent API folder. Added the matching API binary to each private copy and [verified the three-level export](../out/Logs/p2dExport02.log). Its native module hashes to the compiled 2C Player. The 2A private export used a different script artifact hash, so use the new fixed fixture path on both sides.

[Six unchanged control runs](../out/Benchmarks/P2D-Control01/Series.json) matched all 1,592 ticks, 398 frames, crossings and final pixels per replay. Activation medians ranged from 98.42 to 111.79 ms. New CPU surface preparation runs coverage and indexing on independent background lanes. It checks cancellation, immutable library identity, source spans, capabilities and estimated bytes. The separately tracked derived buffer cap is the smaller of one upload and 96 MiB. Testing the exact and insufficient limits, interleaved loads and the direct fallback.

### 17 December · 04:59 · First measured improvement

[CPU comparison](../out/Benchmarks/P2D-Surface01/Series.json) with two alternating warmed pairs, eight crossings per side, plus separate cache warm-ups. Median native activation fell from 100.637 ms to 46.899 ms. The full managed activation median fell from 102.136 ms to 47.769 ms. Maximum wait for preparation rose from 0.882 ms to 4.529 ms. Median native preparation grew from 22.589 ms to 68.644 ms. Peak prepared lookup and upload storage was 19,990,360 bytes. The eight warmed crossings consumed all eight prepared results. Gameplay and final pixels matched. [Graph and GPU tests](../out/Logs/p2dGraph01.log) and the [ray path](../out/Logs/p2dRays01.log) passed. This remains above both transition targets. The next steps are bounded texture batches on the graphics owner, reuse of uniform environment resources and staged installation before commit.

### 17 December · 05:05 · Render-owner preparation

The CPU preparation checkpoint is `ca56549`. The next experiment limits texture copies to 16 MiB per render step and other geometry uploads to 32 MiB. The active binding remains in control until publication. I added tests for abandonment, budget changes, retries, intermediate frames and partial commits. Validation is running.

### 17 December · 05:09 · First staged travel result

Both GPU checks passed, including ray queries with synchronization validation. The first export comparison rejected a different embedded Git revision in the managed game assembly. I fixed the revision for the unchanged private test script, reverified the exports and kept the strict binary check. `P2D-Stage02b` then passed all six replays, with zero dropped events or ticks, exact final image, matrices and world. Across eight warm crossings per build, native activation dropped from 105.24 ms median and 118.29 ms worst to 6.82 ms and 9.70 ms. Overlap fell from 465,145,728 to 447,549,312 bytes. A preparation step still took up to 13.45 ms, including waits on previous graphics work. I am separating those waits and measuring the complete frame.

### 17 December · 05:13 · Bounded transfers passed

`P2D-Stage03` passed two warm pairs and two cold cache runs, plus both GPU rendering checks. Mesh and atlas transfers retain their staging memory until the existing graphics drain. Maximum warm preparation step fell to 6.30 ms. Warm native activation measured 7.31 ms median and 7.68 ms worst against 98.16 and 125.77 ms. The full managed call reached 11.20 ms. Frame p99 improved from 99.18 to 13.43 ms including the final screenshot. One cold activation took 18.28 ms. Parallel page evaluation is next, with deterministic assembly and a bounded scalar fallback.

### 17 December · 05:15 · Short-lead experiment caught a fallback

`e54cb13` preserves the verified GPU transfer implementation. The first page split passed unit tests and exact output on ten replays, but `P2D-Pages04` showed it rebuilding the whole index sequentially after exhausting temporary storage. Across 16 warm crossings, native activation regressed to 11.59 ms median and 18.10 ms worst. This experiment is excluded. I am testing bounded temporary capacity with deterministic output selection and a test at a deliberately partial chart limit.

### 17 December · 05:17 · Index correction verified

`d6dab1b` passed byte-for-byte comparisons across 2, 4 and 8 workers, reverse page order, a partial chart and zero extra capacity. In `P2D-Pages05` the observed working scratch peaked at 11,332,700 bytes within the separate allowance. Median surface work fell to 26.44 ms, all eight warm bindings were prepared and cold activation peaked at 7.94 ms. Warm worst was 10.73 ms. Ten matched control launches established an unchanged comparison policy in `P2D-Control02`. Development output is 57.466 GB. Next I am testing retirement of one previous binding using a graphics queue fence.

### 17 December · 05:21 · Fenced retirement passed

`P2D-Retire06` passed four warm pairs, two cold-cache launches, the frozen policy and a fresh audit of every replay. Fully prepared native activations measured 0.348 ms median and 1.139 ms worst. They covered 13 of 16 warm entries. Across all entries, native median dropped from 99.85 to 0.36 ms and frame p99 from 100.64 to 7.93 ms. The following frame never exceeded 4.84 ms. Three partial warm entries still blocked up to 18.85 ms including managed work and load wait. A cold crossing took 24.35 ms. The next test allows two disjoint batches in flight while retaining one submission and at most 16 MiB per texture frame.

### 17 December · 05:24 · All 28 candidate crossings prepared

[Six warm pairs and two cold cache launches](../out/Benchmarks/P2D-Double07/Series.json) passed the [frozen policy](../out/Benchmarks/P2D-Double07/Verdict07.json) and [independent replay audit](../out/Benchmarks/P2D-Double07/Proof07.json). All 24 warm candidate crossings and all four cold crossings had a complete binding. Warm native activation fell from 102.707 to 0.346 ms median, worst 1.262 ms. Including managed work and preparation wait, worst blocking was 6.961 ms. Frame p99 moved from 100.859 to 7.302 ms. Seven crossing frames missed 120 Hz, none missed 60 Hz. The six warm frames above 16.67 ms were the six final screenshot frames. Maximum overlap decreased by 17,596,416 bytes. Running separate validation and fault suites.

### 17 December · 05:25 · Phase 2D verified

Both Sunspire modes and Moonwake passed [separate Vulkan validation](../out/Benchmarks/P2D-Validation07/Verified.json) with exact historical images and no dropped ticks or managed fixed callback allocations. [Twelve fault-test repetitions](../out/Logs/p2dStreamFaults01.log), the [performance suite](../out/Logs/p2dPerformance01.log) and [managed suite](../out/Logs/p2dManaged01.log) passed. The [implementation report](Phase2D.md) records limits, misses and recovery. Starting the world and component-storage comparison with the existing gameplay study and Switchyard pilot.

### 17 December · 05:28 · World baseline and scale limits

Phase 2D checkpoint `3e8bd54` is local. The existing [seven storage and publication tests](../out/Logs/p2eStudy01.log) passed with the pinned Flecs 4.2.0 dependency and current headless scene core. The previous study accepts only powers of two through 65,536. The separate scale comparison adds decimal populations and checks the full serial state, publication and reconstructed next tick. Actors have IDs above 2⁵³. At 10,000 and 100,000 actors the display has one root and child each. The million-row test is simulation and packet extraction only. The authored document limit stays at 262,144.

### 17 December · 05:31 · Three world comparisons verified

[Four-worker hierarchy](../out/Benchmarks/P2E-Hierarchy01/Results.json), [single-worker hierarchy](../out/Benchmarks/P2E-Single01/Results.json) and [lightweight simulation](../out/Benchmarks/P2E-Simulation01/Results.json) passed 212 isolated processes and 14,720 measured ticks. At 100,000 dense actors the four-worker indexed backend took 0.398 ms for gameplay and 5.374 ms for Cosmic hierarchy publication. The two-level Flecs display cost 6.756 ms and used 139.3 MiB versus 74.6 MiB for the indexed hybrid. At one million lightweight actors, indexed Flecs was faster on dense and sparse populations. The packed array case won under churn and frequent overrides. No universal backend wins. Keeping Cosmic scene ownership and implementing a validated gameplay-to-scene pose binding, shared by either storage strategy.

### 17 December · 05:37 · Compiled bindings and rollback tests

The scale comparison is preserved at `49d1a59`. The new SDK pose binding accepts translation or matrix rows, verifies the world and binding stamp, and only changes visible actors once all affected transforms validate. [Transform, binding and motion tests](../out/Logs/p2ePoseTests01.log) passed with 1, 2, 4 and 8 workers. Across [64 paired launches](../out/Benchmarks/P2E-Bound01/Results.json), indexed dense ticks at 100,000 actors fell from 5.124 to 4.026 ms median. Sparse ticks increased from 0.124 to 0.147 ms. Testing a compact input set for sparse activity and the managed component workload.

### 17 December · 05:41 · Paired publication measurements and headless tests

[128 alternating launches](../out/Benchmarks/P2E-Bound02/Summary.json) with 12,800 measured ticks passed state and changed-actor checks. For 100,000 dense indexed actors, the new binding reduced the median from 4.788 to 4.074 ms and p99 from 6.334 to 5.259 ms. The compact sparse case used 59.8 MiB instead of 61.3 MiB and cost an extra 0.010 ms at the median. The existing edit path stays available, especially for sparse or variant-heavy worlds. All 13 study tests and [45 headless tests](../out/Logs/p2eHeadless02.log) passed. Added a packaged SDK consumer for the final Windows verification.

### 17 December · 05:44 · Managed state and real game checks

The [managed suite](../out/Logs/p2eManaged02.log) and [two passes of all four Switchyard tests](../out/Logs/p2eSwitchyard01.log) passed. Two [matched C# blocks](../out/Benchmarks/P2E-CsNext02/Comparison.json) covered 96 processes, 9,600 measured updates and 4,800 restored updates. All scene hashes, saved payloads, midpoints, final worlds and changed-row counts agreed. Four additional 65,537-script runs agreed on the dense and churn cases. No measured caller, callback or repeat callback bytes and no measured Gen 0 collections. The short C# timings varied in both managed dispatch and native publication. Repeating in both run orders with optimized JIT from startup and a longer warmup to isolate the cause.

### 17 December · 05:47 · World architecture verified

[Phase 2E](Phase2E.md) preserves Cosmic ownership, with opt-in native pose bindings and workload-specific gameplay storage. The [optimized managed grid](../out/Benchmarks/P2E-CsNext04/Comparison.json) passed, as did six default-runtime pairs each for [dense](../out/Benchmarks/P2E-XL0Next10/Comparison.json) and [churn](../out/Benchmarks/P2E-XL3Next10/Comparison.json) at 131,073 objects. Median totals were 4.212 to 4.141 ms and 5.062 to 4.862 ms respectively. One churn trial accounts for all 44 candidate ticks over 60 Hz. At tick 291 all stages slowed together, peaking at 206.322 ms overall. Five subsequent candidate runs peaked below 7.34 ms. This outlier remains in the results, with recurrence checks planned in 2G.

### 17 December · 05:49 · Script and persistence inventory

Phase 2E is saved at `daa66c0`. The native bridge already uses one callback per ordinary tick and an optional confirmation. The larger cost in repeated components is building and dispatching individual managed contexts. Designing opt-in batch callbacks for consecutive attachments, compiled at bind time with stable order and scoped references. Levels with only passive attachments can skip unobserved updates once both sides agree. Existing games, profiled frames, physics, pooled actors, audio, UI, checkpoints and older libraries need explicit compatibility checks. After dispatch, verify reload transactions, large scenes, storage recovery and migrations.

### 17 December · 05:53 · Idle callback negotiation and managed batches

[Two passes of the native tests](../out/Logs/p2fIdle01.log) covered the v50 C boundary and script allocations. An opted-in passive world with 4,096 attachments skipped 510 of 512 fixed callbacks while honoring both profiled ticks and the final clock. [Existing managed checks](../out/Logs/p2fManaged01.log) passed. Two [matched grid blocks](../out/Benchmarks/P2F-CsNext02/Comparison.json) covered 96 processes, 18,432 measured updates and 9,216 restored updates. At 8,192 dense indexed actors and four workers, batches reduced the median total from 0.918 to 0.440 ms and managed dispatch from 0.676 to 0.202 ms. Per-tick pose changes, saved data and all worlds matched with zero measured managed allocations or collections. Longer and larger tests are next.

### 17 December · 05:58 · First-tick allocation, older hosts and longer gameplay

The new mixed test initially exceeded the existing 1,024-object creation limit. It now issues four legal batches. A cold comparison of two `FixedTime` values then exposed 88 bytes of lazy comparer initialization. Repeating with and without record equality isolated it to the first tick. Direct typed equality and hashing preserve value semantics. The optional native capability import initially broke prelink on an older v50 host, so the probe now lives outside required imports. The [current](../out/Logs/p2fFixed05.log) and [older native host](../out/Logs/p2fPreviousHost02.log) both passed exact equality, zero-allocation checks, all profiler modes, inactive pool gaps, level activation, exception attribution, rollback and restart. At 65,537 scripts and four workers, four paired trials gave [dense](../out/Benchmarks/P2F-XL0Next04/Comparison.json) 3.716 to 3.195 ms median and [churn](../out/Benchmarks/P2F-XL3Next04/Comparison.json) 4.207 to 3.725 ms. The [unprofiled grid](../out/Benchmarks/P2F-CsNext04/Comparison.json) confirms a benefit at 8,192 actors.

### 17 December · 06:00 · Reload verification completed

[Managed checks](../out/Logs/p2fManaged03.log) and [local plus MCP replacement tests](../out/Logs/p2fReload01.log) passed. There was one winner per race across 64 pairs. The new one-use prepared replacement rejected cancellation, a conflicting callback, foreign, discarded and stale attempts. A batched replacement ran 4,096 ticks and unloaded. Retired managed code was collected after a separate 65,536-tick test. MCP ran 64 replacement cycles and failure recovery in 584 calls. A blocked unload handler did not block the scene. The optimized-from-start [comparison grid](../out/Benchmarks/P2F-CsNext06/Comparison.json) also passed. The existing [native save control](../out/Logs/p2fDocumentControl01.log) is preserved for matched large-scene tests.

### 17 December · 06:05 · Validated scene save comparison

The [45 headless checks](../out/Logs/p2fHeadless01.log) passed with direct and paged session writers. Standalone mutable documents still compile and validate before encoding. The [four paired trials](../out/Benchmarks/P2F-Documents01/summary.csv) each opened 262,144 objects, changed 1,024 roots, undid and redid them, saved and reopened the scene, checked every local and world transform, then exercised the 64 MiB boundary. Save median fell from 226.285 to 201.654 ms (10.9%). Load medians were 235.176 and 235.200 ms. All eight outputs were 56,420,458 bytes with SHA-256 `86ce66bae7a22a93ca6ca6e660868598d410143c647deac3b516b4d831057afb`. The process peak was already set by loading. No process memory reduction claimed.

### 17 December · 06:07 · Versioned upgrades and original save continuations

[Managed checks](../out/Logs/p2fManaged04.log) and [existing save tests](../out/Logs/p2fState01.log) passed. The [detached upgrade](../out/Logs/p2fUpgrade02.log) changed 65,532 of 65,536 records while preserving level, owner-zero, already current and opaque records. A bounded growth allowance reduced managed allocation from 10,748,688 to 5,505,584 bytes. Covered future versions, truncated or trailing data, cancellation, stale writes and a cross-session replay with IDs above 2⁵³. [All 24 old continuations](../out/Tests/P2F-Legacy01/Continuations.csv) matched both historical manifests after 240 ticks on each of six backends. Original checkpoints remained hash-identical. Verifying project and catalog rejection paths next.

### 17 December · 06:11 · Scene readers, project preflight and checkpoint clients

[Scene compatibility](../out/Logs/p2fUpgrade03.log) read all four scene versions and rejected missing assets, scripts and parents, damaged data and stale input without replacing the open project. [Installed and checkout preflight](../out/Logs/p2fPreflight01.log) agreed on a private legacy copy and rejected future, duplicate, missing and invalid level cases. The new API fingerprint requires an explicit reviewed copy for old pins. Actual copy upgrades with the matching final installed-kit layout remain in 2G. [15 CLI commands and 26 MCP calls](../out/Logs/p2fState02.log) covered checkpoint permissions, stale clients and recovery. Restored 435 continuation points across 29 four-level files, rejected 13 starts, tested 27 writer boundaries, 8,192 live holds and 16 write bursts.

### 17 December · 06:12 · Phase 2F accepted

[Managed and MCP suites](../out/Logs/p2fSeries05.log) passed with both sets of new checks enabled. [Phase 2F](Phase2F.md) records the opt-in fixed-update contract, profiling behavior, older v50 support, prepared script reload, byte-identical scene writes, component conversion and compatibility boundaries. Output measured 60.16 GB during the managed run. The next step is sustained combined validation, including a follow-up to the long update seen during 2E.

### 17 December · 06:14 · Integrated stability checks underway

2F is checkpointed at `56579f8`. The [first sustained case](../out/Benchmarks/P2G-Long01Scalar01/Report.json) ran 65,537 attached scripts through 3,840 measured ticks with a mid-run save, then replayed 1,920 ticks using another store. No measured collection and a worst measured update of 8.218 ms. The series alternates scalar and batched dispatch. A second series will drain the profiler in chunks to retain the timing of every tick within the existing bounded ring. Next come repeated Studio and MCP control, world and object lifetimes, failed writes, multi-level travel, graphics stability, Windows integration and the game and upgrade matrix.

### 17 December · 06:17 · Sustained script timings and replay

Eight long processes supplied 30,720 measured ticks and 15,360 from restored saves. The [uninstrumented comparisons](../out/Benchmarks/P2G-Long01Batch02/Comparison.json) gave scalar and batched medians of 4.645 and 4.256 ms, with 9.572 and 11.432 ms maxima. [Every profiled tick](../out/Benchmarks/P2G-Long02Batch02/Comparison.json) was retained in bounded chunks. Medians were 4.554 and 3.977 ms. One scalar tick took 20.304 ms, including 13.462 in commit. The worst batched tick took 10.512 ms. No measured collection or callback/caller allocation. The longest replay tick across all eight was 14.854 ms. All audited worlds, poses, checkpoints and saved payloads matched. The 206 ms incident did not recur here. Its original cause remains open.

### 17 December · 06:19 · Simulated overnight session, scene churn and Studio control

[Continuous play](../out/Tests/P2G-Soak01/Report.json) advanced 64 persistent walkers over 4,194,304 ticks on four workers. This is 9 h 42 min 33 s of simulated time at 120 Hz, accelerated. Every 262,144 ticks it committed and reread the save. A new one-worker session restored the midpoint and replayed 2,097,152 ticks. Every final payload and world `fe6af2629f287325` matched with no measured fixed callback allocations. The same process exercised 64 subtrees of 16,384 children, deletion, stale rejection, undo and redo, 2,048 loaded/empty scene pairs and collection of stopped scripts. Peak working set 101,990,400 bytes. [The Studio suite](../out/Logs/p2gStudio01.log) passed. [Relay contention](../out/Tests/P2G-Clocks01/Report.json) produced 1,521 manual and 527 Studio winners across 2,048 races at the shared command lock. The 4,096 play sessions and pauses and 2,048 restarts preserved the authored world `fa77e5824ea9b5c4`. The separate MCP transport run is underway.

### 17 December · 06:21 · Studio process and overlapping MCP requests

The [real Studio host](../out/Tests/P2G-Studio01/RoundTrips/RoundTrips.json) passed 894 MCP calls over 96 measured and three warm cycles. An initial [64 contested cycles](../out/Tests/P2G-Studio02/RoundTrips/Races.json) showed how quickly a local client could pause. Strengthened the test to require real-time advancement and reject the previous token during each new run. [128 contested cycles and 1,664 calls](../out/Tests/P2G-Studio03/RoundTrips/Races.json) passed. There were 119 two-tick and nine three-tick winners. Studio advanced 1 to 18 more ticks before pause. [The ordinary round trip](../out/Tests/P2G-Studio04/RoundTrips/RoundTrips.json) passed again. [Phase 2G](Phase2G.md) includes repeat instructions. Next up are controlled pressure, spotlight and software path tests.

### 17 December · 06:25 · Reproduced a pressure-test failure

[Two CPU passes](../out/Logs/p2gPipeline01.log) covered nested and isolated pipeline recording. The [spotlight pilot](../out/Logs/p2gProbe02.log) passed. The [instrumented](../out/Logs/p2gProbe01.log) and [ordinary](../out/Logs/p2gProbePlain01.log) pressure tests both failed on the fourth library allowance. A replacement expected to throw actually succeeded. Initial inspection shows the old test prices a second copy of the default lighting maps even though 2D can now reuse them. Testing the exact byte threshold and a separate environment with the same pixels. All original refusal points and image checks remain required.

### 17 December · 06:28 · Pressure threshold explained, renderer matrix and save recovery passed

The [ordinary](../out/Logs/p2gPressurePlain02.log) and [instrumented](../out/Logs/p2gPressure02.log) checks measured 178,688,016 active bytes for the shared exchange, below the old 193,231,135-byte threshold. Setting the limit to 178,688,015 refused the next allocation and retained identical pixels. Independently owned maps with the same pixels still force all five original refusals. Kept the wide partial viewport and recovery checks. [All 22 serial launches](../out/Tests/P2G-Graphics01/Report.json) passed with synchronization validation, 464 deliberate refusals, 66 pipeline batches, 492 matched starts and finishes, stable adapter and shader identities under one, three and six workers, file cache off and on. Both deep software traversal and headless recovery passed twice. No recurrence of the older crashes. The original causes remain unproven. [16 repetitions each](../out/Logs/p2gInterruptions01.log) covered detached storage, archive corruption, slots, three abrupt process exits per recovery run and damaged content. Preparing the sustained camera and background travel exercises.

### 17 December · 06:34 · Camera cuts, streamed textures and matched games

The [hardware Sponza run](../out/Logs/p2gTour01.log) covered 12,000 frames, 24,000 submissions, 666 cuts and 15,932 MiB uploaded. All 40 windows reported the same 530 active allocations, 16 blocks and 884,359,488 active bytes. No failed transfers or validation errors. The 150.376 ms maximum was in the first interval. This is a validation workload with a 640 × 360 view plus inset. [Raster](../out/Logs/p2gTravelGPU01.log) and [ray-traced](../out/Logs/p2gTravelRay01.log) level swaps passed failed upload, cancellation, pixel and steady allocation checks. [Three fresh exports](../out/Logs/p2gExport01.log) use the current runtime API for validation. Separate [Starline](../out/Logs/p2gTimingFixture02.log) and [Sunspire](../out/Logs/p2gTimingFixture03.log) benchmarks verified the original game scripts and assets with the current runtime. The software-traced camera tour is running now.

### 17 December · 06:37 · Sponza, Lightwell and streamed game integrity

The [software fallback](../out/Logs/p2gTour02.log) rendered 1,440 frames at 320 × 180 with 39 cuts and 2,060 MiB transferred. Every sample showed 534,367,376 active bytes, 58 allocations and 11 blocks. No transfer or validation failure. Average GPU time 112.378 ms under validation, well over a real-time frame. [Sunspire on demand and preloaded](../out/Benchmarks/P2G-Validation01/Verified.json) reached tick 1,592, world `520f8bc36e6a83d7`. Moonwake reached tick 1,848, world `4c5c911ff4fa9bce`. All historical images, final transforms and zero-allocation checks passed. [Lightwell](Benchmarks/Phase2G.Lightwell.json) and [Sponza](Benchmarks/Phase2G.Sponza.json) passed all eight frozen performance checks in four paired blocks each. Steady p99 was 7.670 ms and 12.977 ms. Sponza camera cuts still exceed a 60 Hz frame. Measuring Starline and Sunspire next.

### 17 December · 06:40 · Seventeen comparisons within limits

All four workloads completed without a repeat. Starline p99 was 6.622 ms with 318,982,144 bytes peak working set as the median across four candidate processes. [Sunspire replay](../out/Benchmarks/P2G-Sunspire01/Proof.json) confirmed 28 prepared arrivals across six warm runs and one cold run. Warm native activation fell from 92.391 to 0.293 ms median. The maximum measured interruption was 6.156 ms. Six of 24 warm crossing frames exceeded 8.33 ms and none exceeded 16.67 ms. Preparing the checkpoint for Windows verification.

### 17 December · 06:43 · API checks and the Windows checkpoint

[Reflection checks](../out/Logs/p2gScriptAPI01.log) retained all 159 previous public types and 2,764 public or protected declarations. Reverse and strict negative controls rejected differences. Added migration coverage for earlier pins with the same label. [All 17 paired results](Phase2G.md#current-games-and-paired-timing) are recorded. Total output was 61.515 GB with 631.21 GiB free. A 14 GiB working allowance for the full check projects about 76.55 GB. Review at 75 GB, then bound follow-up checks separately. The Windows verifier requires a clean source revision throughout, so the [local Windows journal](../out/Reports/Phase2G-Verification.md) will carry updates until the run ends.

### 17 December · 06:44 · Offline Windows verification started

Clean revision `713bf80` in [run `a8e7ec6e`](../out/Tests/Windows-a8e7ec6eb33941b99800e721ecacfd9c/Verification.md). The storage check forecast 71.29 GiB (76.55 GB) including the allowance. Offline dependencies and the existing desktop build tree were accepted. The [native build](../out/Tests/Windows-a8e7ec6eb33941b99800e721ecacfd9c/Logs/Build.log) is running. Each stage has its own checkpoint and log. The previous Windows output is separate.

### 17 December · 06:46 · Scene targets compiling and Player inputs identified

The [native build](../out/Tests/Windows-a8e7ec6eb33941b99800e721ecacfd9c/Logs/Build.log) listed 77 project outputs through scene publication without a compiler warning or error at this point. It is reusing the existing build directory. The native and managed hashes for both historical Player layouts matched the [Phase 1B record](../build/Phase1B/Logs/AbiKit.log). After packaging, use the historical 120 and 144 byte versions with the current 152 byte version for the [nine layout checks](../Tools/TestPlayerCompatibility.py).

### 17 December · 06:47 · Native build and physics passed

[Native build](../out/Tests/Windows-a8e7ec6eb33941b99800e721ecacfd9c/Logs/Build.log) passed in 172.9 seconds. It listed 91 Visual Studio project outputs with no compiler diagnostics. The [physics and C17 check](../out/Tests/Windows-a8e7ec6eb33941b99800e721ecacfd9c/Logs/Physics.log) passed all 16 tests including parallel simulation and allocations. [Managed Player and MCP](../out/Tests/Windows-a8e7ec6eb33941b99800e721ecacfd9c/Logs/Managed.log) started. A second audit of the earlier evidence recalculated median, p99, maxima, missed deadlines and allocation totals across all eight sustained script runs, checked continuous and restored tick counts, read both Studio contest reports and verified the trace and image hashes for all three travel runs.

### 17 December · 06:49 · Headless suite, fixed callbacks and component saves

All 45 headless cases passed, including `core.jobs`, `core.scratch`, `scene.bindings` and `core.telemetry`. The [managed log](../out/Tests/Windows-a8e7ec6eb33941b99800e721ecacfd9c/Logs/Managed.log) reported 41 MCP tools, competing edits, independent readers, script reload, pooled batches and fault recovery. The save conversion widened 65,532 of 65,536 records, using 5,505,584 managed bytes. Detached migration, cancellation and stale writes passed. Recomputed the comparison and portable records for all [four measured workloads](Phase2G.md#current-games-and-paired-timing) from 36 paired launches and eight first-use runs against their original policy files. All four canonical report identities matched.

### 17 December · 06:51 · Managed Player, MCP and physics agreement passed

[Managed checks](../out/Tests/Windows-a8e7ec6eb33941b99800e721ecacfd9c/Logs/Managed.log) completed in 227.7 seconds. Raster, repeat, authored and remapped playback agreed at tick 60. Meridian solved four times with both reset modes. Relay completed 6 of 6 in 699 ticks via 152 MCP calls. Replay on one, two, four and eight workers produced `e1c28f9184922bb9` with zero callback bytes. [Physics tick comparison](../out/Tests/Windows-a8e7ec6eb33941b99800e721ecacfd9c/Logs/PhysicsRows.log) matched eight workloads and six shape-query traces in 5.5 seconds. The [Switchyard check](../out/Tests/Windows-a8e7ec6eb33941b99800e721ecacfd9c/Logs/Gameplay.log) is next.

### 17 December · 06:53 · Switchyard passed and Studio recovered a checkpoint

[Switchyard](../out/Tests/Windows-a8e7ec6eb33941b99800e721ecacfd9c/Logs/Gameplay.log) passed four native tests. Live MCP observations led to 12 of 12 deliveries by tick 2,160. The source and packed games both matched headless play, including all 129 matrices at world `94125ecafc8b73e9`. The 53-tick keyboard replay matched too. [Studio](../out/Tests/Windows-a8e7ec6eb33941b99800e721ecacfd9c/Logs/Studio.log) has checked project creation, eight rejected imports, independent source copies, cancellation and retry, templates, preview, undo, conflicting files and local checkpoint recovery. It resumed at tick 121 and reached 241, refusing stale play and disk changes.

### 17 December · 06:56 · Independent agent and editor sessions agreed

The [Studio log](../out/Tests/Windows-a8e7ec6eb33941b99800e721ecacfd9c/Logs/Studio.log) now covers 172 project agent calls, 90 checkpoint calls across two processes, 192 model agent calls and 132 prefab library calls across two sessions. Checks included independent grants, one staged source conflict, rejected lossy redo, replacement script motion, placement, internal links, undo and reopen. A packed model and replay reproduced the Studio world `3402e60df1ebdf94` at tick 92. Three matching views were checked for each checkpoint pose.

### 17 December · 06:58 · Exports, level changes and checkpoint recovery

[Studio](../out/Tests/Windows-a8e7ec6eb33941b99800e721ecacfd9c/Logs/Studio.log) checked export permission denials, compiler failures, the live scene and two matching builds in 15 calls. It recovered from 11 invalid configurations. The level checks preserved 94 matching IDs through two cancellations, rejected startups, stale changes, a cleanup warning and checkpoint recovery. Saved and re-opened scripted and camera-only levels with undo. Cross-level recovery, exact 64-bit values, rejection of non-finite fields, pool retirement and reuse and MCP agreement passed.

### 17 December · 07:00 · Studio and agent streaming budgets

[Studio](../out/Tests/Windows-a8e7ec6eb33941b99800e721ecacfd9c/Logs/Studio.log) tested a level workspace with two editors, 26 refusals and an unsaved export. The level MCP client completed 66 calls with 23 expected refusals. Shift passed 129 travel calls, 48 checkpoint calls and eight export operations. Independently authorized readers and writers recovered matching frames. The streamed export rejected five malformed and two undersized budgets and verified the compact layout, level edits, start scene pin, source retention and Player.

### 17 December · 07:02 · Character, audio and game UI passed

[Studio](../out/Tests/Windows-a8e7ec6eb33941b99800e721ecacfd9c/Logs/Studio.log) checked character import, cancellation, clip control, 53 MCP calls, six views, five resource limits, corruption and replay. Audio covered 30 calls, 11 samples, five invalid requests, 64,000 stereo frames, independent hashes and a save in the middle of a fade. UI checks included 18 calls, 12 expected refusals, three views, stale generation and edit recovery. Toggling display visibility changed 361,990 pixels and reproduced the hidden replay.

### 17 December · 07:04 · Studio integration completed

[Studio](../out/Tests/Windows-a8e7ec6eb33941b99800e721ecacfd9c/Logs/Studio.log) passed in 720.5 seconds. The hierarchy filtered 65,536 rows 21 times with Unicode, stable identity, selection and virtualized rows intact. File conflicts, recovery, failed opens, save points and scene replacement passed. Relay, Orbit, Meridian and Switchyard each recovered unsaved history across two copies and matched at tick 180. Their final MCP sessions recorded 245, 190, 186 and 184 calls respectively. Proceeding to binary identity and external package checks.

### 17 December · 07:06 · 103 binaries checked, external binding consumer passed

[Identity checks](../out/Tests/Windows-a8e7ec6eb33941b99800e721ecacfd9c/Logs/Identity.log) passed. An independent SHA-256 read of all 103 unique entries matched [Binaries.csv](../out/Tests/Windows-a8e7ec6eb33941b99800e721ecacfd9c/Binaries.csv). Found `PoseBindings.hpp` in the extracted kit. The external `sdk.bindings` consumer compiled and passed on that copy in 0.11 seconds. The [SDK suite](../out/Tests/Windows-a8e7ec6eb33941b99800e721ecacfd9c/Logs/Native.log) is finishing graphics and character checks.

### 17 December · 07:08 · External SDK passed, inspector and MCP matched

The [native SDK](../out/Tests/Windows-a8e7ec6eb33941b99800e721ecacfd9c/Logs/Native.log) finished all 21 cases and both Lightwell runs of 7,200 physics steps with ordered targets in 165.2 seconds. It produced private SDK and Lightwell archives for final hashing. The [managed starter](../out/Tests/Windows-a8e7ec6eb33941b99800e721ecacfd9c/Logs/Starter.log) generated an external game. Its startup diagnostic identified the requested object, script and speed. At tick 43 the inspector read the live fields and agreed with MCP. The starter client reported 57 tools.

### 17 December · 07:10 · External game files and launcher replay verified

[Starter checks](../out/Tests/Windows-a8e7ec6eb33941b99800e721ecacfd9c/Logs/Starter.log) verified 21 game files and 18 objects in a private path with Unicode. A texture edit reused 13 meshes and 12 materials, decoded two images, baked no charts and installed in 1.132 ms after 19.041 ms preparation. SDL input, raster fallback, bindings, edit and preview recovery passed. Both bundled launchers reproduced `4ae89bdeb169e005` at tick 60.

### 17 December · 07:12 · Starter package passed, extracted Studio exercising MCP

The [managed starter](../out/Tests/Windows-a8e7ec6eb33941b99800e721ecacfd9c/Logs/Starter.log) passed in 263.6 seconds with 106 verified files. A confirmed checkpoint request survived a later failed tick. Sixteen resumed ticks matched continuous play at world `a999196c0980c215`. The two replay recordings had identical hashes. The [extracted Studio](../out/Tests/Windows-a8e7ec6eb33941b99800e721ecacfd9c/Logs/StudioKit.log) is repeating the level, route, shared permissions and checkpoint checks through generated MCP settings. The first 251 calls across these checks passed, including expected refusals.

### 17 December · 07:14 · Extracted kit recovered streamed levels and audio output

[Packaged Shift](../out/Tests/Windows-a8e7ec6eb33941b99800e721ecacfd9c/Logs/StudioKit.log) matched four Studio worlds and three replays. Six damaged builds were rejected with the home level retained. The model course matched Studio through two crossings in 240 ticks and continued after an entry save, direct resume and return. Eight invalid exports and 13 altered players were refused. Missing and dummy output devices produced the same audio hash `c1be3385b3017bf4` across three starts, mutes, retries and pauses per mode.

### 17 December · 07:16 · Studio kit matched UI replay and Balance

The [extracted kit](../out/Tests/Windows-a8e7ec6eb33941b99800e721ecacfd9c/Logs/StudioKit.log) reproduced UI hash `b5f760674e883746` with the agent, pointer, recorded input and headless simulation. It passed 86 checkpoint calls across two processes, 133 prefab calls across two sessions, and 175 project agent calls. Lossy redo and obsolete field keys were rejected. Balance completed all three goals through 269 MCP calls, with 267 transforms. The exported Player matched the Studio world through 1,524 ticks.

### 17 December · 07:19 · Packaged games and image captures

The [packaged checks](../out/Tests/Windows-a8e7ec6eb33941b99800e721ecacfd9c/Logs/StudioKit.log) verified all three saves and four launches after completion for both Balance and Moonwake. Fresh and reset images were byte-identical. Highline matched Studio in 932 ticks and 10 observations. Moonwake matched in 1,848 ticks and nine observations with world `4c5c911ff4fa9bce`. Authoring produced 16 images and rejected 28 invalid requests without advancing simulation. The extracted Relay project reproduced tick 180 with dirty history restored.

### 17 December · 07:20 · Studio package and recording passed

All 131 [Studio package files](../out/Tests/Windows-a8e7ec6eb33941b99800e721ecacfd9c/Logs/StudioKit.log) passed. The [development and extracted checks](../out/Tests/Windows-a8e7ec6eb33941b99800e721ecacfd9c/StudioComparison/Summary.json) matched 134 captures, 41 data files and 300 live steps. [Offline recording](../out/Tests/Windows-a8e7ec6eb33941b99800e721ecacfd9c/Logs/Film.log) matched both games at 24, 30, 40, 60 and 120 fps, including stereo, UI and partial last frames. It rejected 21 invalid requests without publishing output. Extracted Switchyard is checking the game, shared library, CLI, scripts and agent against the earlier results.

### 17 December · 07:21 · The extracted game matched. Full native run started

[Switchyard](../out/Tests/Windows-a8e7ec6eb33941b99800e721ecacfd9c/Logs/Switchyard.log) passed in 44 seconds with 77 verified files, rebuilt scripts, independent session IDs and equal delivery ledgers. Every shipment agreed between the packaged library, Player, command line and agent. [The full suite](../out/Tests/Windows-a8e7ec6eb33941b99800e721ecacfd9c/Logs/Tests.log) passed cases 1 to 65, including the three additions, picking, graphics pressure and shadow storage. The next cases run graphics workloads serially.

### 17 December · 07:23 · First 88 native checks passed

[Native release cases 66–88](../out/Tests/Windows-a8e7ec6eb33941b99800e721ecacfd9c/Logs/Tests.log) passed. Coverage includes viewport handling, headless restart, soak, Lightwell simulation, scene editing, presentation and performance budgets. The native suite includes long serial graphics cases. Test counts indicate coverage, with most rendering time still ahead.

### 17 December · 07:25 · Renderer pipelines and rays verified in the full suite

[Native cases 89–102](../out/Tests/Windows-a8e7ec6eb33941b99800e721ecacfd9c/Logs/Tests.log) passed. This includes Lightwell, pipeline creation, the display reference, single-sample rendering, the orrery, instancing, forward rendering, velocity, ambient occlusion history and ray queries. The earlier full-suite spotlights and software traversal cases also passed. Historical failures have not recurred here and remain unattributed.

### 17 December · 07:27 · Path tracing, surface lighting and fog passed

[The next three native cases](../out/Tests/Windows-a8e7ec6eb33941b99800e721ecacfd9c/Logs/Tests.log) passed. The path tracing case took 33.48 s, surface global illumination 49.93 s and fog 49.18 s. These are test durations, including the prescribed reference work. The separate paired timing records remain the source for frame comparisons.

### 17 December · 07:29 · Lens, metering and wet surfaces passed

[Cases 106–108](../out/Tests/Windows-a8e7ec6eb33941b99800e721ecacfd9c/Logs/Tests.log) passed. The full software traversal test is running. It was the longest native case in the previous run. Hardware and software tracing are verified separately, including the earlier sustained runs in the [2G results](Phase2G.md#rapid-camera-changes-and-streaming).

### 17 December · 07:31 · Software rendering and material checks passed

[The software reference test](../out/Tests/Windows-a8e7ec6eb33941b99800e721ecacfd9c/Logs/Tests.log) passed in 96.09 seconds, followed by fabric and atmosphere. This adds full-suite coverage to the earlier 1,440-frame software tour, in which the average GPU time under validation was 112.378 ms at 320 × 180. The slow fallback remains a performance concern. No earlier device loss has been reproduced.

### 17 December · 07:33 · Weather, materials and direct lights passed

[Native tests 112–117](../out/Tests/Windows-a8e7ec6eb33941b99800e721ecacfd9c/Logs/Tests.log) passed. Coverage added weather, furnace, sheets, solar, raster lights and emitters. Glass is next. The log still shows zero failed tests.

### 17 December · 07:35 · Glass and defocus passed

[Glass and defocus](../out/Tests/Windows-a8e7ec6eb33941b99800e721ecacfd9c/Logs/Tests.log) passed in 39.79 and 77.12 seconds respectively. The next reference check exercises shutter behavior. The remaining package digest, historical game, upgrade and preservation checks still need the finished Windows receipt.

### 17 December · 07:38 · Shutter and upscaling passed

[Tests 120 and 121](../out/Tests/Windows-a8e7ec6eb33941b99800e721ecacfd9c/Logs/Tests.log) passed. This is still the first Windows run on `713bf80`. The next sampling reference check was among the longer cases on the 2A build.

### 17 December · 07:40 · Full renderer memory and Sponza streaming checks passed

[Tests 122–125](../out/Tests/Windows-a8e7ec6eb33941b99800e721ecacfd9c/Logs/Tests.log) passed. Sampling took 114.03 s and renderer memory 11.15 s. The Sponza restart and streaming tests took 6.09 s and 33.42 s. These results complement the pressure, cancellation, recovery and rapid-cut runs already recorded in [2G](Phase2G.md).

### 17 December · 07:42 · Texture detail, compressed blocks, HDR and reference lighting

[Cases 126–129](../out/Tests/Windows-a8e7ec6eb33941b99800e721ecacfd9c/Logs/Tests.log) passed. This includes both texture streaming cases, temporal HDR and the reference for an attached moving light. Each passed on the first attempt.

### 17 December · 07:44 · Moving lights, relighting, refresh and decals passed

[Tests 130–133](../out/Tests/Windows-a8e7ec6eb33941b99800e721ecacfd9c/Logs/Tests.log) passed. Coverage added moving lights, software relighting, cache refresh, and decals in sun and shadow. The garden case is running. Development and package results remain on the same clean revision.

### 17 December · 07:46 · Garden, motion tracking and deformation passed

[Tests 134–136](../out/Tests/Windows-a8e7ec6eb33941b99800e721ecacfd9c/Logs/Tests.log) passed. Garden took 51.78 s, motion tracking took 43.75 s and deformation took 75.79 s. Skinning is under test. All 136 completed native cases passed.

### 17 December · 07:49 · Skinning and exposure passed

[Tests 137 and 138](../out/Tests/Windows-a8e7ec6eb33941b99800e721ecacfd9c/Logs/Tests.log) passed. The skinning reference completed in 70.77 s and exposure in 60.00 s. Layered surface rendering is next. Both the live and packaged development evidence remain available for the final audit.

### 17 December · 07:51 · Surface layers, gather and daylight passed

[Tests 139–141](../out/Tests/Windows-a8e7ec6eb33941b99800e721ecacfd9c/Logs/Tests.log) passed. This includes the renderer layer tests alongside the earlier scalar and parallel surface construction checks from [2D](Phase2D.md). Eleven native cases remain, starting with local exposure.

### 17 December · 07:53 · Local exposure, shadow edges and sky motion passed

[Tests 142–144](../out/Tests/Windows-a8e7ec6eb33941b99800e721ecacfd9c/Logs/Tests.log) passed. Local exposure took 17.42 s, penumbra 65.57 s and sky motion 51.00 s. The inset Sponza view and last renderer cases follow.

### 17 December · 07:55 · First 150 native tests passed

[Tests 145–150](../out/Tests/Windows-a8e7ec6eb33941b99800e721ecacfd9c/Logs/Tests.log) passed. This includes the Sponza inset, motion, photometry, reference ambient occlusion, G-buffer velocity and first visibility case. Two visibility cases and the final receipts remain in this Windows run. Separate packaged comparisons and the preservation audit follow.

### 17 December · 07:56 · All 14 Windows stages passed, receipt checked

[Full Windows verification](../out/Tests/Windows-a8e7ec6eb33941b99800e721ecacfd9c/Verification.md) of `713bf80` passed on the first attempt in 4,323.295 s. [All 152 native tests](../out/Tests/Windows-a8e7ec6eb33941b99800e721ecacfd9c/Results.xml) passed, including 95 GPU cases, with zero skipped, disabled or failed tests. The native suite itself took 2,122.83 s. All 149 earlier test names remain, with three additions. The [checkpoint](../out/Tests/Windows-a8e7ec6eb33941b99800e721ecacfd9c/Checkpoint.json) reached Complete. An independent audit reread all 103 [binary hashes](../out/Tests/Windows-a8e7ec6eb33941b99800e721ecacfd9c/Binaries.csv), [five archives](../out/Tests/Windows-a8e7ec6eb33941b99800e721ecacfd9c/SHA256SUMS.txt), three XML suites and the build receipt. The run added 7,460,519,649 bytes, reaching 68.975 GB. Final game, compatibility and preservation checks continue below.

### 17 December · 07:56 · Independent Switchyard trace and report handoff

Transferred all 37 Windows entries into this report. The [Switchyard run](../out/Benchmarks/P2G-Yard01/Verified.json) preserved all 129 matrices through 2,160 ticks and delivered 12 items. Its 27,620 events covered 540 frames. Each of the 19,441 GPU pass durations matched the CSV exactly in nanoseconds. Both the source and packed reference images matched. The next steps are private historical game replays, full Starline verification, reviewed upgrade copies and preservation checks.

### 17 December · 07:58 · Historical games and saves passed, storage reviewed

[Moonwake and Sunspire](../out/Logs/p2gFinalLegacy01.log) passed in their historical Players and in private builds with the new kit. Moonwake matched 60 matrices after 1,848 ticks. Sunspire matched 63 after 1,592. Both pairs of final images were identical. The two Sunspire routes each passed 52 save points and 1,378 comparisons. Three standalone records matched across four launches. Starline started with 65.083 GiB (69.88 GB) retained. Allowing for the earlier 5.904 GB recording run, the follow-up trace, a 0.397 GB compatibility benchmark and a separate upgrade, the projection crosses 75 GB and remains under 85 GB. Continue with the one planned recording and recheck usage before each operation.

### 17 December · 07:59 · Starline script and headless routes passed

The [gameplay checks](../out/Tests/P2G-StarlineFinal01/Logs/Checks.log) passed rapid resets, countdown cancellation, seven randomized courses, analog control, contact measurements and save continuations. All four headless routes restored the edit scene, with 764 RPC calls and 40 observations across 22,543 ticks. The clean route finished at tick 6,420 with 36 stars. Studio is following the same routes. The report now has a [short comparison table](#what-changed-for-game-teams) above the journal.

### 17 December · 07:59 · Starline editor and archive checks passed

Studio exercised the same four routes through 892 calls and 40 UI and audio checks, restoring each edit scene. [The trace](../out/Tests/P2G-StarlineFinal01/Logs/Trace.log) reports 35,383 updates, 454 restarts, 6,326 comparisons and 1,992,690 local and world pose pairs on the course. [Editing](../out/Tests/P2G-StarlineFinal01/Logs/Editing.log) passed transform, undo, redo, stale requests, save, reopen and changed export. [Archive verification](../out/Tests/P2G-StarlineFinal01/Logs/Assemblies.log) matched 24 payload files and 86,694,182 bytes. The next steps exercise the extracted game, then record and audit it.

### 17 December · 08:01 · Starline direct and resumed images matched the references

[Course audit](../out/Tests/P2G-StarlineFinal01/Course.json) confirmed 58,895 updates, 668 disk restores, 8,449 comparisons, 2,661,435 pose pairs and 93,136 contact frames. Direct and resumed captures each matched their own reference. The packaged 1080p ray query run recorded a 4.754 ms median, 6.719 ms p99 and 7.844 ms maximum over 1,596 steady intervals. These separate one-shot measurements complement the four paired timing blocks. The station film passed its audit. The 3,210-frame 1080p recording is in progress.

### 17 December · 08:03 · Recording in progress, package timings rechecked

The 1080p job has written 1,284 out of 3,210 temporary images, about 1.97 GB so far. The [station recording](../out/Tests/P2G-StarlineFinal01/StationFilm.json) matched 24 images, 38,400 stereo frames, input, world, UI and manifest hashes. Re-reading all five packaged frame CSVs found no interval over 8.33 ms in 7,980 steady samples. The standalone recording still needs publication and an image-by-image audit.

### 17 December · 08:05 · Recording near completion, storage checkpoint

At 2,188 images an intermediate output scan reported 74.358 GB with 619.21 GiB free and unchanged Staging and Clean byte totals. With 2,939 of 3,210 temporary images now present the run is crossing the 75 GB review point as projected. The remaining checks are bounded to private traces and small project copies with individual storage checks. No extra full build or backup cleanup is planned.

### 17 December · 08:06 · All 23 Starline stages and the independent trace passed

[The full verification](../out/Tests/P2G-StarlineFinal01/Stages.csv) passed. The [1080p recording](../out/Tests/P2G-StarlineFinal01/Film.json) matched all 3,210 distinct images, 2,568,000 stereo frames, controls, manifest, world and UI against the preserved result. Both the station and full recordings passed an independent manifest and digest review. The [separate validated replay](../out/Benchmarks/P2G-Trace01/Verified.json) logged 69,130 events with all 44,941 GPU pass durations matching the CSV exactly. The [packaged API](../out/Logs/p2gFinalScriptAPI01.log) and [all nine Player layout combinations](../out/Logs/p2gFinalLayouts01.log) passed. Testing project upgrades from previous kits now.

### 17 December · 08:07 · Archived identities and five template pins verified

The [Hub protocol fixture](../out/Logs/p2gFinalCompatibility01.log) recognized archives 171, 284 and Phase 1B with 42, 59 and 59 verified files. New desk-fan, balance, highline, moonwake and empty projects each received the current kit’s exact pin, starting `9FB34270`. The earlier Phase 2A kit has the same `0.1.0-dev.1` label and the different identity `34E036DE`. Testing refusal of an implicit switch and a reviewed copy upgrade on private fixtures. Hub itself is untouched.

### 17 December · 08:08 · Same-label migration and copy safeguards passed

[Phase 2A’s private fixture](../out/Tests/P2G-Compatibility01/PinReview.json) required migration before edit, play, export, record or MCP on the new kit. The original still matched the old kit. The new copy retained its GUID and creation history. An independent comparison found that only `API/Cosmic.dll` and `Game.cosmicversion` differed among the nine project files. Both CLI planners agreed on the [legacy project](../out/Tests/P2G-Compatibility01/Review.json). The copy compiled and played. A deliberately broken script preserved the source and retained private diagnostics.

### 17 December · 08:08 · Starline migration and all eight follow-up stages passed

The [historical Starline copy](../out/Logs/p2gFinalUpgrade01.log) kept all 61 original files unchanged at source. Its new copy switched the API and gained a pin. Studio reported ready. Playback matched 6,420 ticks, 315 matrices, UI and stereo. [All eight follow-up stages](../out/Logs/p2gPostWindows01.log) passed. The Hub protocol suite verified patch opt-in, rejected altered kits and preserved source data on validation failure. Final checks are reading the historical inventory, the staged release, binary hashes and storage totals.

### 17 December · 08:10 · Protected inventory matched

The final [preservation scan](../out/Logs/p2gFinalPreservation01.log) matched all 165,193 file paths, sizes and timestamps in the protected inventory. The digest pass, staged release verification and final byte totals are still running. All 23 Starline stages and both route recordings have already passed their independent checks.

### 17 December · 08:10 · Phase 2 complete on Windows

[Preservation](../out/Logs/p2gFinalPreservation01.log) passed for 165,193 metadata records and 2,242 hashes. The [staged release](../out/Logs/p2gFinalBaseline01.log) passed 11 checksums including seven archives, all 24 game files, 62 editable project files, 131 Studio files and both reference scenes. The [final storage audit](../out/Reports/Phase2G-Storage.json) counted 76.463 GB versus 56.202 GB initially, with 617.26 GiB free and no skipped links. All six remaining Phase 2 milestones passed their local checks. The verified source is `713bf80`. The [portable verification record](Benchmarks/Phase2G.Verification.json) consolidates the results. Reporting changes after that verification are documentation only. No Phase 3 work, push, installation, cleanup or change to Cosmic Hub.
