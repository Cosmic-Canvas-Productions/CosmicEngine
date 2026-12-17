# Cosmic Engine · Phase 2A implementation report

Last updated 17 December · 02:45 Athens time

**In progress on `codex/phase-2a`.** The local tag `baseline-phase-1c` and GitHub branch `codex/phase-1c` identify the starting source at `6674e31`. The [verified Phase 1C payload](Phase1CVerification.md#package-identity) came from `da646bd`. Preserve the original output, art, projects, saves, exports, historical builds, Hub and verification evidence. New measurements use private directories under `out/`.

## Decisions

Cosmic owns the measurement format and supports optional external profilers. Design for 120 FPS with scalable quality and an independent 120 Hz simulation. Use games and synthetic workloads. Make lightweight counters available across builds and enable detailed traces on demand. Retain compact milestone summaries and selected captures. Repeat suspicious comparisons against workload-specific tolerances and block acceptance of confirmed significant regressions.

## Progress

| Step | Goal | Status and evidence |
| --- | --- | --- |
| 2A.1 | Baselines, calibration and comparison | Passed · [Repeatability and policy](Benchmarks/Phase2A.1.json) |
| 2A.2 | Capture format and lifecycle | Passed · [Native sample](../out/Benchmarks/P2A-Core/core.json) and [external trace](../out/Benchmarks/P2A-Core/events.json) |
| 2A.3 | CPU, jobs and fixed simulation | Passed · [Workload results](Benchmarks/Phase2A.3.json) |
| 2A.4 | GPU, memory and streaming | Passed · [Starline](../out/Benchmarks/P2A-Trace01/Verified.json), [Sunspire and Moonwake](../out/Benchmarks/P2A-Travel03/Verified.json) |
| 2A.5 | Shared inspection in Studio and MCP | Passed · [live viewport](../out/Logs/2aViewport01.log), [control and export checks](../out/Logs/2aStudio02.log) |
| 2A.6 | Local failure diagnostics | Passed · [isolated failure checks](../out/Temporary/BuildLogs/933a4d47e86140d290564e931f41b5ea.log), [real Player](../out/Logs/2aPerfJournal02.log) |
| 2A.7 | Focused improvements and verification | In progress · all four primary comparisons and focused suites passed, full Windows integration next |

## Journal

### 17 December · 01:25 · Baseline

Started from a clean checkout. Created the local recovery tag and development branch. [The design review](../out/Reports/Phase2A-Plan.md) records the six choices and proposed acceptance checks. Use existing results to test the first comparisons before rebuilding. Keep raw diagnostic data local. No merge or publication is planned.

### 17 December · 01:26 · Preflight passed

The [read-only preservation check](../out/Logs/2aStart.log) verified 165,193 protected records and 2,242 hashes. New output occupies 33.583 GiB of the 50 GiB allowance. There are 654.97 GiB free and no redirected entries. Existing Starline runs and both assembled 1C kits are available. The comparison tool will distinguish steady rendering, startup and camera cuts, and protect the reference inputs.

### 17 December · 01:29 · Baseline and controls passed

[Ten comparison tests](../out/Logs/2aComparisons01.log) covered tolerances, repeated observations, context, missing or incorrect data, raw deadline checks, malformed input, and file preservation. A [historical check](../out/Benchmarks/P2A-Calibration/History.json) identified Starline's earlier startup spread and distinguished camera cuts from steady Sponza frames. Copied data with an injected 5 ms p99 delay required a repeat and then blocked acceptance. Reusing the first series was inconclusive. An incorrect world failed.

Ten launches of the verified `da646bd` game took 94.55 s. Both private caches began empty. First submission took 4,155.04 ms and 360.134 ms with identical results and zero application hits. All eight warmed trials matched the world, UI, audio and final image. Of 12,768 steady submission intervals, three exceeded 1/120 s and none exceeded 1/60 s. Median warm first submission was 318.69 ms. The median of per-run p99 intervals was 6.8142 ms. [Raw observations](../out/Benchmarks/P2A-Calibration/Series.json) and the [compact summary and frozen tolerances](Benchmarks/Phase2A.1.json) record the same inputs.

I selected initial [Starline floors](../Tools/Performance/StarlineLimits.json) before comparing code revisions. The allowance is the greatest of a player-impact floor, a fraction of the reference median and twice the median absolute difference in calibration pairs. Under this policy the control allowance for steady p99 was 1.1018 ms. Existing deadline misses remain visible independently of regression decisions. These measurements cover the local RTX 5070 Ti and offscreen playback only.

### 17 December · 01:32 · CPU-only recorder tests passed

The first [offline Release run](../out/Logs/2aCore01.log) passed all 11 CPU tests. The recorder exercised 65,536 capture-off and 65,536 capture-on cycles without new C++ allocations on the measured path. Four writers published 40,000 records while a reader checked sequence numbers and overwritten counts. The tests also covered forced allocation failure, stale settings, late completion after reset, nested contexts, failure tagging and label escaping. Build output grew by 1,034,080 bytes.

### 17 December · 01:33 · Capture format and external conversion passed

The [13 CPU-side tool tests](../out/Logs/2aTraceCore.log) include cursor gaps, incompatible units and an external trace conversion. [A native trace](../out/Benchmarks/P2A-Core/core.json) with an escaped label round-tripped through the [converter](../Tools/Performance/Trace.py). The converted file has a CPU span, a memory sample and a GPU duration associated with the original submission. GPU timestamps become available at a later fence. The converter keeps them as measurements.

### 17 December · 01:35 · Job, clock and synthetic workload results

The new `Test -Suite Performance` path passed the [native and Python checks](../out/Temporary/BuildLogs/8e4d0af14dec40b9a9a4040de852fef7.log). Four discarded-return warnings in test code were corrected. The [full CPU rerun](../out/Temporary/BuildLogs/eb0994d919184536867a209b2cd69589.log) compiled without warnings and passed all 11 cases. A render retry did not repeat gameplay. Failed batches reported failure, every helper inherited the right world and tick, and the next batch still completed.

[Six rotated rounds](Benchmarks/Phase2A.3.json) of a synthetic 65,536-slot workload covered one and four workers, each with no session, counters and full tracing. The 4,608 measured ticks allocated no C++ memory, missed no 120 Hz deadlines and produced one final hash. Paired median differences for counters were −1.075 and −0.15 µs versus no session. Full tracing measured +0.50 and −1.00 µs. The spread covers small effects in both directions. The no-session case uses the instrumented binary. These measurements do not establish a speedup over 1C.

### 17 December · 01:41 · Renderer checks and storage

All four [renderer checks](../out/Logs/2aRenderer01.log) passed. This was the first build of the Sponza scene test in the primary development tree with its active sample configuration. It depends on `SponzaAssets`. The build performed five asset operations, adding 1,217,796,013 bytes including the test binaries. Total development output reached 34.74 GiB. Keep the 1C clean tree and its cooked reference separate. The new path attaches GPU passes to their original submission and samples heap and process memory at bounded intervals. There is no queue drain for telemetry. The Player and cross-checks are next.

### 17 December · 01:44 · Starline replay and GPU correlation

The focused 480 × 270 Release check completed with validation in 93.60 seconds. It reused all shaders, ran two asset operations and made one private export. The 6,420 ticks produced 2,568,000 stereo frames. The original and current game assemblies have different SDK revision stamps. The source and API hashes match and the trusted method comparison matched all 52 bodies and signatures. Keep assembly identity explicit in performance comparisons.

The [720p trace check](../out/Benchmarks/P2A-Trace01/Verified.json) validated all 1,605 frames, 6,420 ticks and 315 final world matrices, the HUD, audio and image against the reference. All 44,941 GPU pass measurements matched the CSV with a worst difference of zero nanoseconds. The 13,912,337-byte trace holds 69,115 events, including 14 samples each for allocator usage and reservation, driver usage and budget, working set and private commit. Validation reported zero errors. Streaming needs a separate multi-level workload.

### 17 December · 01:48 · First travel run and follow-up checks

Copied the 34 verified Moonwake and Sunspire source files into a private fixture. Both indexed Sunspire exports passed the east route at 640 × 360, with four background preparations, 1,592 ticks, 63 matching final matrices and zero validation errors per run. Each mode matched its own historical PNG. Those two historical PNG hashes differ. On demand installed graphics four times. Preload skipped all four installs. The Moonwake run matched 60 matrices, 1,848 ticks and the historical 720p PNG.

The first version recorded initial payload bytes but started the detailed capture after the player read the index. Extended the opt-in path to cover index opening and the first model read and added reuse and payload peak samples. The ordinary entry points are unchanged. The incremental Player check passed with 138 Orbit matrices and no validation errors. [Travel assertions](../Tests/TelemetryTravel.py) compare the new events with the independent player diagnostics.

### 17 December · 01:50 · Corrected a multi-level verification lifetime bug

The second private Sunspire export exposed a native access violation during `--verify-build`. The inspection driver commits a new scene for each registered level, replacing its recorder. The outer player scope had borrowed that recorder across the callback. It now holds a strong reference until the scope ends. The affected V1 and V2 test exports stay excluded from acceptance and use.

[Retest evidence](../out/Benchmarks/P2A-Travel03/Verified.json) covers fresh V3 exports and [18 additional inspections](../out/Logs/2aPlayer03.log), six per game and mode. All passed. The 20,492 on-demand events, 20,382 preload events and 23,602 Moonwake events include every completed GPU frame. The first model read is inside index opening. All five sets of payload, peak, reuse and upload values in each Sunspire trace match the player diagnostics. Peak CPU payload reached 81,547,116 bytes on demand and 84,682,192 bytes preloaded. These are validation runs. Use validation-off measurements for performance decisions.

### 17 December · 01:54 · Diagnostics transport passed

The [managed suite and dedicated stdio test](../out/Logs/2aManaged02.log) and [standalone MCP suite](../out/Logs/2aMcp01.log) passed. Two concurrent readers received the same page. One of two simultaneous capture changes succeeded. Invalid, stale and foreign cursors were rejected. A failing script left an attributable gameplay event. Wrapping the 8,192-entry ring and clearing its history preserved exact missed counts and lifetime totals. The original timing and logging checks remain in place. The two new tools are available only in diagnostics-enabled hosts.

### 17 December · 01:56 · Studio and MCP inspected the same events

The [live Relay test](../out/Logs/2aViewport01.log) covered 250 calls, 578 GPU intervals in 16 submissions, a consistent replay image and document replacement. A stale cursor and mode change from the previous document failed. The focused Studio suite also passed recovery, clock, handles, PNG and launch checks.

A compact-layout assertion caught the first event list expanding beyond its window. After constraining the lists to the viewport, both the [compact view](../out/Benchmarks/P2A-Studio02/CompactTrace.png) and [full view](../out/Benchmarks/P2A-Studio02/EngineTrace.png) passed. The WPF and MCP pages matched exactly. The [saved trace](../out/Benchmarks/P2A-Studio02/EngineSummary.json) has 1,200 events, zero missed and no failures. The exercise rejected a stale clear and a repeated save to the same file. It also checked the original 2,360 recorded and 20 unrecorded ticks. Added these checks to the focused Studio and managed suites.

### 17 December · 02:02 · Isolated post-exit reporting

The optional Windows supervisor gives the child a 64 KiB local memory mapping. A bounded journal stores numeric context and fixed stage names. It omits free text, command lines, paths, dump data and task payloads. Nothing is sent off the machine. The [first tests](../out/Logs/2aFailure01.log) covered normal return, a failed gameplay scope, simulated device loss, an abrupt exit without cleanup, a pre-engine failure and torn or foreign records. The abrupt-exit report retained the last completed frame and tick, outstanding work, error phase, memory and upload bytes through wraparound.

The first monitored Orbit verification mixed the last renderer context with the later headless replay. The supervisor now retains [the rendering session and the final process activity separately](../out/Benchmarks/P2A-OrbitWatch03-Trace/Report.json). The engine-only build omitted Orbit's demo assembly as intended. Running the Player suite supplied the demo. Both monitored runs reproduced the unmonitored image, all 138 matrices and zero validation errors. The next check covers the final tick of a frame, retries and a native failure before the scene opens.

### 17 December · 02:03 · Failure reporting and frame identities verified

The [performance and failure checks](../out/Temporary/BuildLogs/933a4d47e86140d290564e931f41b5ea.log) passed. The report test forces the second runtime past 256 events and checks the rendering session stays intact. The four connected reports were 14,629–17,127 bytes. Real Orbit checks passed with the supervisor alone and with detailed recording. The last rendered frame is 8 at tick 32, verified independently at step 32. GPU submission 8 is identifiable. CPU retries and subframes now have explicit labels and do not replace the last completed frame.

A missing scene produced one [failed native Player event](../out/Benchmarks/P2A-OrbitWatch04/Failure.json). An occupied destination failed before engine initialization without disturbing the file. [Process and replay results](../out/Logs/2aPerfJournal02.log) preserve distinctions between the two failures. Device loss uses a test signal and the Vulkan mock suite. No live device was forced to fail.

### 17 December · 02:14 · Tours calibrated and level installation isolated

[Lightwell and Sponza](../out/Benchmarks/P2A-Scenes01/Lightwell/Verified.json) now support the same bounded trace as the engine. A 365-frame check of each of the board, uniform tour and adaptive tour matched 43,435 pass intervals exactly against the CSV. There were 1,460 fixed steps in Lightwell. Each tour had four memory samples. Rebuilding the two samples compiled one application source each. Moving optional trace and CSV argument handling earlier in the parser resolved the MSVC nesting limit without changing defaults.

Separate repeatability trials used the verified 1C programs, independent caches, four alternating warmed pairs and two validation images per scene. All primary metrics were within their predeclared limits. The paired median change in slowest cut was −0.035 ms in [Sponza](../out/Benchmarks/P2A-Control-Sponza/Verdict.json) and −0.308 ms in [Lightwell](../out/Benchmarks/P2A-Control-Lightwell/Verdict.json). On Sponza the historical gather pass rose from about 2.94 ms steady to 11.71 ms on a cut. Adaptive cuts have a different image, so they will be evaluated separately.

[Sunspire before the change](../out/Benchmarks/P2A-Install04/Demand/Player.log) matched all 63 matrices and the historical image. Four graphics installations took 103.56, 100.90, 120.28 and 101.08 ms. Each reread and uploaded 7,301,384 bytes of the same display tables. Measure storage at publication, static transfers and activation latency before deciding whether to reuse that resource. The surface cache alone took 52–64 ms per crossing in this run.

### 17 December · 02:18 · Sunspire control and resource lifetime

A harness check caught a clock mismatch in the first control. Player ticks are cumulative (226, 685, 900, 1,346). Each published world has its own clock (226, 459, 215, 446 at the corresponding exits). The revised check matches frame, both clocks, world and nested installation. [Ten fresh reference trials](../out/Benchmarks/P2A-Control-Sunspire02/Series.json) showed exactly 54,375,928 static transfer bytes across the four crossings and 472,447,120 bytes of maximum live allocation at publication. Both byte tolerances are zero. [Time tolerances](../out/Benchmarks/P2A-Control-Sunspire02/Policy.json) include the measured noise.

Moved the immutable display table to the owning renderer device. New devices still read and validate it. Replacement views reuse the same storage. A failed replacement leaves the old views and table intact. The [validation run](../out/Benchmarks/P2A-Travel05/Verified.json) passed all three exports, images and world checks. Every game retained zero managed fixed callback allocations. The candidate made one table read at startup and none at crossings, with 25,170,392 static transfer bytes at those crossings. Use the paired validation-off series for memory and latency conclusions. Both Sunspire builds have byte-identical scripts and data. The game compilation used the reference game revision, independent of engine identity.

The comparison tests now reject disguised duplicate IDs, malformed policies and ambiguous numeric IDs. An early crash during a repeat fails even without a complete device description. All 16 checks passed. Output occupies 36.607 GiB with no redirected entries.

### 17 December · 02:24 · Independent transfer and allocation measurements

[Six focused GPU cases](../out/Logs/2aViewportPressure01.log) covered allocation failures with the original library still active, multiple live views, picking, presentation, headless restart and windowed restart. They passed in 137.41 seconds. The renderer suite also passed. Its dependencies rebaked the BC7 block cache once after the core library changed. The 1C reference tree was untouched.

All four metrics in the [first paired series](../out/Benchmarks/P2A-Compare-Sunspire01/Verdict.json) passed. The paired median difference in per-run median activation was −9.54 ms, inside the 16.05 ms noise-based allowance. An additional exact test caught an eight-byte difference between transfer and allocation savings. Vulkan Memory Allocator now reports individual buffer allocations under `resourceBytes`, with the allocator totals kept separate. The [new validation run](../out/Benchmarks/P2A-Travel06/Verified.json) measured 7,301,392 bytes of display storage for the 7,301,384-byte data stream. It also named the individual shader jobs and separated coverage, layer indexing and transfer from the full surface-cache time. All three validation runs passed. Keep the first comparison and require the new paired test to match both independent values on every crossing.

### 17 December · 02:28 · Matched travel proof and startup investigation

The [Sunspire comparison](Benchmarks/Phase2A.Sunspire.json) passed against the unchanged travel policy. [Twenty matched crossings](../out/Benchmarks/P2A-Compare-Sunspire02/Proof.json), including both private cache preparations, each saved 7,301,384 transfer bytes and exactly one measured 7,301,392-byte device allocation. That is 29,205,536 fewer static transfer bytes per replay. The median paired difference in median activation was −8.27 ms. The allowance was 16.05 ms. One activation reached 129.80 ms with 73.64 ms in the layer index. Run an extra series to check that outlier.

The [separate mode check](../out/Benchmarks/P2A-TravelModes06/Verified.json) saw total activation times of 88.56–94.78 ms on demand and 0.159–2.912 ms preloaded. Preloading raised peak retained payload by 3,135,076 bytes and increased the initial upload. It requires its own CPU, GPU and upload budgets. The defaults and historical images are unchanged.

[Starline's normal build](../out/Logs/2aStarline02.log) passed. The private [timing export](../out/Benchmarks/P2A-Fixture01/Verified.json) matched all 52 game methods, then matched the entire original compiled game and all candidate engine files by SHA-256. The game SDK revision is pinned only in this test, leaving both inputs unchanged. Corrected an import collision with the game-specific trace checker before launching the first probe.

With independent empty application caches, [the eight-frame startup probe](../out/Benchmarks/P2A-Startup01/Summary.json) measured 3,776.49 ms then 392.70 ms to first submission. The queued pipeline batch took 2,891.44 and 52.49 ms. Four warmed launches reported 19/19 hits each. The longest first-use job was the reference integrator at 2,874.59 ms, overlapping the 2,813.10 ms overlay and 2,170.26 ms lighting jobs. Fixed-library managed games cannot switch to reference rendering. Check whether omitting only that job preserves output, worker coverage and all other pipelines.

### 17 December · 02:33 · Startup work removed, travel repeated and Starline accepted

The [fresh second Sunspire series](../out/Benchmarks/P2A-Compare-Sunspire03/Verdict.json) stayed within the same policy. The 129.80 ms activation did not recur. Four warmed candidate maxima were 94.46–97.15 ms. [Across both series](../out/Benchmarks/P2A-Compare-Sunspire03/Proof.json), all 40 matched crossings passed both exact byte checks. Median layer-index construction was 40.07 ms and surface upload was 2.83 ms among the first 16 warmed candidate crossings. The on-demand activation budget remains unresolved.

The [startup check](Benchmarks/Phase2A.Startup.json) verified that only `pathTrace` was removed in the fixed-library managed game. Starline now creates six queued jobs and 18 total pipelines on the test device. The reference renderer remains available to other clients. All twelve short probes matched image, world, HUD and audio. First use changed from 3,776.49 to 3,344.50 ms and the four warmed medians from 323.16 to 329.30 ms. Driver caches were left intact. The proof is one eliminated job. Cold startup variability remains.

The normal candidate [built one C++ source and reused the art](../out/Logs/2aStarline03.log). The [separate comparison fixture](../out/Benchmarks/P2A-Fixture02/Verified.json) passed its byte checks. The [full 1080p comparison](Benchmarks/Phase2A.Starline.json) passed all five limits against `da646bd`. Paired changes were −11.75 ms to warm first submission, −0.0092 ms median interval, +0.0131 ms interval p99, +0.0616 ms GPU p99 and −3,440,640 bytes of peak working set. [Validation with the normal export](../out/Benchmarks/P2A-Trace03/Verified.json) matched the original 720p image and all 44,941 pass durations exactly. The Windows desktop build is reusing the existing tree at 37.87 GiB total output. The driver forecasts 41.87 GiB, above the 40 GiB warning and within the 50 GiB allowance.

### 17 December · 02:40 · Default-quality tours passed and Windows coverage expanded

The [Windows Release build](../out/Logs/2aWindowsNative01.log) compiled 59 sources, performed one asset operation and reused every shader. It added 355,904,178 bytes, bringing development output to 38.20 GiB. No compiler warnings or errors were reported. The owner authorized crossing the 50 GiB planning allowance for necessary verification while avoiding excessive use. Keep the existing warning and default policy unchanged. The full offline verification will use the explicit override for this run with a fresh destination and a projected total well below 100 GB. The isolated 1C kits, source projects and recovery areas remain protected.

Each default tour passed all four predeclared limits and its validation image. [Sponza](Benchmarks/Phase2A.Sponza.json) had 1,420 warmed candidate steady frames across four paired runs. All met 60 FPS and missed 120 FPS. All eight cuts exceeded 16.67 ms, with a worst frame of 20.89 ms. The median of per-run steady p99s was 12.79 ms. [Lightwell](Benchmarks/Phase2A.Lightwell.json) had four 120 Hz misses among 1,416 steady frames and no 60 Hz misses. Its 12 cuts missed 120 Hz but all met 60 Hz. The repeatability checks and deadlines answer different questions.

Added a [user and engineering guide](Phase2A.md), a comparison of quality presets, a live gameplay check of capture overhead, and build-policy checks for CPU-only tools. Eighteen Python controls passed locally. Next verify quality settings separately, measure the cost of detailed tracing and run the Windows integration stages.

### 17 December · 02:43 · Quality choices and real capture overhead measured

On the [same Sponza build](Benchmarks/Phase2A.Quality.json), median cut cost fell from 19.89 ms to 16.25 ms with adaptive sampling, then 10.69 ms with adaptive sampling at 1440 × 810 internal resolution and 1080p output. The corresponding GPU gather medians were 11.15, 7.76 and 4.47 ms. Cuts missing 60 Hz fell from eight of eight to four and then zero. Every cut still missed 120 Hz. At the lower scale, 316 of 1,420 steady intervals exceeded 8.33 ms. Each setting has its own separately checked image. Existing defaults stay in place. [Trace checks](../out/Logs/2aScenes03.log) matched 43,435 pass durations across Sponza, adaptive Sponza and Lightwell with zero error.

[Starline capture overhead](Benchmarks/Phase2A.TraceCost.json) used one 720p offscreen export with two empty-cache launches and four warmed off/on pairs in alternating order. All ten replays verified. Each detailed run contained 67,525 events including 43,336 compared GPU pass durations with Vulkan validation off. Median paired changes were +0.005375 ms for median interval, +0.06495 ms for p99, +85.747 ms over the process lifetime including file output, +18,034,688 bytes of peak working set and +14,577,664 bytes of peak commit. The five individual traces are about 13.56 MB each. The two initial runs are kept separate.

### 17 December · 02:45 · Release suites and recovery checks passed before integration

[Focused checks](../out/Logs/2aMoreCases01.log) passed for Performance, Managed, MCP, BuildPolicy and Shader. The [performance suite](../out/Temporary/BuildLogs/19bc818d430949d1a68ca1d9607eec4e.log) covered 18 Python tests and isolated process failures. [Managed checks](../out/Temporary/BuildLogs/b9a1b3d369f04769b4268c681b9c7303.log) passed concurrent readers, mode races and overwrite reporting. [MCP](../out/Temporary/BuildLogs/02cbab80d2044abd8af3d95eb72aebae.log) advertised 41 tools in its tested stdio mode. The [quick CPU example](../out/Benchmarks/P2A-CoreFinal01/Jobs.json) reproduced the final hash over 4,608 measured ticks with zero simulation deadline misses. [Orbit and its supervisor](../out/Logs/2aMoreCases02.log) passed again, including failed scene startup and preservation of an existing capture.

The integrated offline run checks the clean Git revision and the content of completed stages. To keep those checkpoints reusable, updates during the run will go into the local [Windows progress log](../out/Reports/Phase2A-Verification.md) and then join this journal. The paired Sponza and Lightwell comparisons above cover the reference workload. Keep the 1C clean tree and original installation untouched.
