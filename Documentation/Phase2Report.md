# Cosmic Engine · Phase 2 overnight report

Last updated 17 December · 06:43 Athens time

**In progress · 2G.** [Open the live Windows journal for current updates](../out/Reports/Phase2G-Verification.md). The verifier checks the same clean Git revision at the start and end. Results from the journal will be merged here afterward.

[Phase 2A results](Phase2AReport.md) · [Roadmap](Roadmap.md#phase-2-engine-foundations) · [Build guide](Phase1CBuild.md)

## Progress

| Phase | Deliverable | Current result |
| --- | --- | --- |
| 2A | Profiling and repeatable comparisons | Verified at `303dddc`, report at `584ccef` |
| 2B | Scheduling and worker coordination | [Verified](Phase2B.md) · 24 stress repetitions and 12,288 paired ticks passed. |
| 2C | Allocation budgets, ownership and lifetimes | [Verified](Phase2C.md) · bounded scratch, repeated lifetimes, memory inspection and GPU recovery passed. |
| 2D | Background preparation and safe level changes | [Verified](Phase2D.md) · 28 of 28 candidate entries prepared. Warm native median 0.346 ms, maximum combined interruption 6.961 ms. |
| 2E | World storage and ECS comparison | [Verified](Phase2E.md) · paired native and managed results. One extended slowdown retained for 2G investigation. |
| 2F | C# interoperability, persistence and recovery | [Verified](Phase2F.md) · fixed batches, reload, four scene versions, 24 original saves and checkpoint recovery passed. |
| 2G | Stability, compatibility and integrated verification | [Live Windows verification](../out/Reports/Phase2G-Verification.md) · 17 performance checks passed. |

## Scope and acceptance

Continue autonomously through the remaining engine foundations. Stop before Phase 3. Preserve existing behavior, the earlier kits, snapshots, artwork, exports, projects, saves, recovery copies and the independent Hub workspace. Use local checkpoints on `codex/phase-2`. Keep build and test output in fresh locations under `out/` and reuse the configured trees. Monitor total output against 75, 85 and 90 GB review points and a 100 GB ceiling. Never delete earlier evidence to make room.

Use the 120 Hz fixed simulation, identical replay inputs, correctness checks and matched timing experiments. Measure CPU, GPU and memory separately. Report target misses independently from regression verdicts. Repeat suspicious results. A confirmed significant regression, broken compatibility or data loss prevents acceptance. Favor the existing implementation when the replacement fails these checks. Keep GPU runs serial. Use focused tests between milestones and full Windows verification for the final candidate.

## Journal

### 17 December · 04:25 · Start

The checkout was clean at `584ccef`. Created local tag `baseline-phase-2a` and branch `codex/phase-2`. The [previous inventory](../out/Reports/Phase2A-Storage.json) counted 56.20 GB of output. Baseline verification is running. The first targets are contention, safe worker lifetimes and preserving the synchronous `WorkBatch` contract. Phase 2A measured 94.69 ms median activation for on-demand Sunspire travel. The layer index took 40.07 ms at the median in the first 16 warmed candidate crossings. Use this workload to check the later streaming changes.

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
