# Cosmic Engine · Phase 2A implementation report

Last updated 17 December · 04:19 Athens time

**Phase 2A passed local Windows verification.** The Windows run used `303dddc`. The tag `baseline-phase-2a` at `584ccef` includes the subsequent documentation and measurement records. The tag `baseline-phase-1c` identifies the starting source at `6674e31`. The [verified Phase 1C payload](Phase1CVerification.md#package-identity) came from `da646bd`.

[Verification summary](Benchmarks/Phase2A.Verification.json) · [Windows ledger](../out/Tests/Windows-dd09d5f51c464a929152daab6a0c9ac6/Verification.md) · [Starline verification](../out/Tests/P2A-StarlineFinal01/Stages.csv) · [Preservation inventory](../out/Logs/2aFinalPreservation01.log)

All 14 Windows stages passed, including 149 native tests with 95 GPU cases. The installed and development editors matched 134 captures, 41 files and 300 live steps. Switchyard, Moonwake, Sunspire and all 23 Starline stages passed. The [local Phase 2A Studio kit](../out/Tests/Windows-dd09d5f51c464a929152daab6a0c9ac6/StudioKit/Studio%20%26%20games%20%CE%A9/) and [Starline test export](../out/Tests/P2A-StarlineFinal01/Candidate/Starline/) are private verification copies. The Phase 1C installation remains in place. The final development output was 56.20 GB (52.34 GiB). No artifacts were published.

## What the measurements show

On this Windows PC with a GeForce RTX 5070 Ti, all **17 primary metrics across four workloads stayed within their predeclared limits**. Each series compared four warmed pairs after separately recording first use. These results apply to the measured settings on this machine. A regression verdict does not guarantee a frame rate. Timing is in milliseconds unless marked otherwise.

| Workload | Candidate result | Interpretation |
| --- | --- | --- |
| [Starline](Benchmarks/Phase2A.Starline.json) at 1080p offscreen | Median interval 4.72 ms, p99 6.68 ms. All 6,384 steady intervals under 8.33 ms. | The fixed-library Player now requests six startup pipeline jobs instead of seven. [Cold launches](Benchmarks/Phase2A.Startup.json) varied by seconds. Submission is separate from visible presentation. |
| [Lightwell](Benchmarks/Phase2A.Lightwell.json) at 1080p | Steady p99 8.03 ms. Four of 1,416 steady frames and all 12 cuts missed 120 FPS. | All measured steady frames and cuts met the 60 FPS interval. |
| [Sponza](Benchmarks/Phase2A.Sponza.json) at 1080p | Steady p99 12.79 ms. The longest cut was 20.89 ms. | All eight cuts missed 60 FPS. [Adaptive sampling with 75% render scale](Benchmarks/Phase2A.Quality.json) brought all eight under 16.67 ms. Every cut still missed 120 FPS. Defaults are unchanged. |
| [Sunspire](Benchmarks/Phase2A.Sunspire.json) on demand | Median activation 94.69 ms. Each crossing saved 7,301,384 upload bytes. | Reusing immutable display tables saved 29,205,536 static upload bytes over four crossings. Activation still stalls. The two measured time improvements were smaller than the timing tolerance. |

Here, each reported p99 is the median of the four per-run p99s. Starline, Sponza and Lightwell used the preserved 1C reference. Sunspire compared two instrumented 2A builds to isolate graphics replacement. A [720p tracing study](Benchmarks/Phase2A.TraceCost.json) measured an added 0.0054 ms median interval, 0.0650 ms p99 and 17.2 MiB of peak working set as median paired changes. Capture stays off by default.

Use the [operating guide](Phase2A.md) for reproduction, Studio and MCP controls, trace export, bounded storage and failure reporting. Crash exercises covered isolated exits and simulated device loss. They did not induce a physical GPU failure. The [Windows results](../out/Tests/Windows-dd09d5f51c464a929152daab6a0c9ac6/Verification.md) and other `out/` links point to local evidence. [Compact summaries](Benchmarks/) are tracked in Git.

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
| 2A.7 | Focused improvements and verification | Passed · [17 metrics, 14 Windows stages, historical games and 23 Starline stages](Benchmarks/Phase2A.Verification.json) |

## Journal

### 17 December · 01:25 · Baseline

Started from a clean checkout. Created the local recovery tag and development branch. [The design review](../out/Reports/Phase2A-Plan.md) records the six choices and proposed acceptance checks. Use existing results to test the first comparisons before rebuilding. Keep raw diagnostic data local. At this stage the plan covered local verification only.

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

The integrated offline run checks the clean Git revision and the content of completed stages. Updates during the run went into the local [Windows progress log](../out/Reports/Phase2A-Verification.md) and then joined this journal. The paired Sponza and Lightwell comparisons above cover the reference workload. Keep the 1C clean tree and original installation untouched.

### 17 December · 02:45 · Windows checkpoints began

Local revision `303dddc` launched the [offline Release run](../out/Temporary/BuildLogs/dd09d5f51c464a929152daab6a0c9ac6.log) with Sponza, Studio, physics and Switchyard. The driver selected a new [verification directory](../out/Tests/Windows-dd09d5f51c464a929152daab6a0c9ac6/) and enabled checkpoints. The 14 GiB projection brought estimated peak use to 52.372 GiB, starting from 38.372 GiB. The explicit storage override is limited to this verification. No cleanup was requested. Reference comparisons were already run in their own paired suites.

### 17 December · 02:46 · First integration stages passed

The [Windows ledger](../out/Tests/Windows-dd09d5f51c464a929152daab6a0c9ac6/Verification.md) reports a 17.0 s desktop build pass and a 9.7 s physics stage. All [16 physics cases](../out/Tests/Windows-dd09d5f51c464a929152daab6a0c9ac6/Logs/Physics.log) passed, including determinism, parallel execution and allocation checks. The C17 consumer built. The managed Player and MCP stage is now using the separate headless build.

### 17 December · 02:49 · Managed stress tests preserved state across worker counts

The [managed log](../out/Tests/Windows-dd09d5f51c464a929152daab6a0c9ac6/Logs/Managed.log) shows zero callback bytes over 65,536 diagnostic updates and 65,536 page reads. A 16,384-instance scene resumed at tick 12 with 32,770 objects. One, two and four physics workers reached tick 16,800 with pose digest `6be5e6555447ffe7`. Tests also covered rollback of script failures and 200 ticks of checkpoint recovery through the CLI and MCP. The stage is still running.

### 17 December · 02:52 · Managed, headless and cross-language agreement passed

All 42 headless cases passed, including `core.telemetry`. The [Player and MCP stage](../out/Tests/Windows-dd09d5f51c464a929152daab6a0c9ac6/Logs/Managed.log) completed in 293.9 s. Meridian solved four times. Both the CLI and MCP reproduced the 804-tick recording. An unchanged reload reused 13 meshes and 16 materials with no image decoding. Relay delivered all six objectives, with replay digest `e1c28f9184922bb9` on one, two, four and eight workers. The [native and managed comparison](../out/Tests/Windows-dd09d5f51c464a929152daab6a0c9ac6/Logs/PhysicsRows.log) matched eight physics workloads and six shape-query traces.

### 17 December · 02:53 · Switchyard gameplay and assets passed

[Switchyard](../out/Tests/Windows-dd09d5f51c464a929152daab6a0c9ac6/Logs/Gameplay.log) passed four native tests and completed its source and cooked 2,160-tick runs. The Player, CLI and agent agreed on all 12 deliveries and 129 world matrices. Live MCP play delivered 12 of 12 on both the standard and express routes. The neutral control accepted the expected four. The negative case retained the controller error after rollback. The editor integration stage has started.

### 17 December · 02:56 · Editor recovery and shared sessions passed their checks

The [development editor](../out/Tests/Windows-dd09d5f51c464a929152daab6a0c9ac6/Logs/Studio.log) decoded 47 captures, recovered a deliberately damaged cache entry and passed creation with every template. Local checkpoint play resumed at tick 121 and continued to 241. Conflicting edits and changes on disk were rejected. Two processes matched three views per restored pose in 91 calls. A packaged model matched the Studio world at tick 92. Project, model and prefab clients exercised 176, 198 and 130 calls, respectively. Export, viewport and other editor cases continue.

### 17 December · 02:59 · Export, recovery and level management passed their checks

Two private exports matched. The editor recovered after an interrupted process and corruption of the newest checkpoint, including a separate live window. The storage tests passed 64 publication conflicts and recovery at a 376-character path. Balance and Moonwake reproduced their world digests in MCP. Cross-level checks retained exact 64-bit values. The level workspace and MCP cases verified editor conflicts, independent rights, canceled changes, undo, save, reopen and replay. [Editor log](../out/Tests/Windows-dd09d5f51c464a929152daab6a0c9ac6/Logs/Studio.log). The last storage reading was 39.248 GiB with no redirected entries.

### 17 December · 03:02 · Streaming and character checks passed in Studio

The [development editor](../out/Tests/Windows-dd09d5f51c464a929152daab6a0c9ac6/Logs/Studio.log) completed three Shift round trips. Readers and writers restored identical frames. A streamed model matched Studio after two crossings and 240 ticks. Budget checks covered five malformed and two undersized limits. The character stage completed 10,585 state comparisons from 145 starts. The character and Harbor exports matched replay. Missing and dummy audio drivers both produced `c1be3385b3017bf4` across three starts, mutes, retries and pauses each.

### 17 December · 03:06 · Development Studio and binary identity stages passed

[Studio](../out/Tests/Windows-dd09d5f51c464a929152daab6a0c9ac6/Logs/Studio.log) passed in 753.5 s. Human and MCP readers agreed on the engine pages. A stale clear failed and a stopped trace saved without overwriting an existing file. Studio's clock test advanced 180,000 ticks in 100,000 calls with zero managed bytes. Viewport picking, resize, asset reloads and play passed. Studio MCP sessions made 244, 187, 178 and 182 calls for Relay, Orbit, Meridian and Switchyard. The first pair advertised 60 tools each and the second pair 64 each, including the trace tools. [100 binary identities](../out/Tests/Windows-dd09d5f51c464a929152daab6a0c9ac6/Binaries.csv) are pinned for the final hash comparison. The first SDK archive is in the verification directory.

### 17 December · 03:09 · Extracted native SDK and Lightwell passed

All 656 files matched after SDK extraction. [SDK checks](../out/Tests/Windows-dd09d5f51c464a929152daab6a0c9ac6/Logs/Native.log) passed 20 of 20, including graphics, streaming, character rendering, reload and picking. Both Lightwell runs completed 7,200 physics steps and met the ordered targets. The native packaging stage took 199.9 s. Managed verification has moved to the extracted starter and external game.

### 17 December · 03:15 · Managed starter and external game passed

[Starter verification](../out/Tests/Windows-dd09d5f51c464a929152daab6a0c9ac6/Logs/Starter.log) took 292.8 s. The 106-file starter and a newly created 21-file game passed. The rebuilt game matched the bundled image. The save test preserved the last valid record through injected startup, update, serialization, cleanup and comparison failures. A resumed 32-frame image matched the fresh 32-frame reference from the same starting angle. The 64-frame continuous control had the same pose with different accumulated rendering history. The [1C test](../out/Clean/out/Tests/Windows-be0eb807c5094b1586b9c9343376d543/Logs/Starter.log) reported the same difference. A later failed tick preserved the accepted checkpoint and 16 resumed ticks matched continuous play. The extracted Studio install verified five templates and 67 file hashes.

### 17 December · 03:18 · Extracted games matched Studio and independent replays

[Installed Studio and generated MCP settings](../out/Tests/Windows-dd09d5f51c464a929152daab6a0c9ac6/Logs/StudioKit.log) passed Shift's four worlds, live and scripted replay checks, six damaged builds and save recovery. A streamed export matched Studio over two crossings, then restored directly and returned. Animation matched independent controls through a mid-fade resume. Audio matched 64,000 stereo frames across a mid-fade save. The UI matched through pointer input, recorded input, MCP and headless play. Packaging and cross-build comparisons are continuing.

### 17 December · 03:22 · Exported gameplay and installed trace checks advanced

The [installed clients](../out/Tests/Windows-dd09d5f51c464a929152daab6a0c9ac6/Logs/StudioKit.log) passed 91 checkpoint calls and 134 prefab calls. Balance matched 1,524 recorded ticks, three saves and four launches after completion. Reset and fresh captures were byte-identical. Highline matched 932 ticks and all ten observations. Moonwake recovered the three waves and its restart. The installed Studio viewport recorded 578 intervals in 16 submissions during a shared agent session. The last storage reading was 43.640 GiB. No cleanup or changes to the earlier staged games were required.

### 17 December · 03:24 · Twelve Windows stages passed, including package comparisons

The [installed Studio kit](../out/Tests/Windows-dd09d5f51c464a929152daab6a0c9ac6/Logs/StudioKit.log) passed in 535.8 s with 131 files verified. [Matched against the development build](../out/Tests/Windows-dd09d5f51c464a929152daab6a0c9ac6/StudioComparison/Summary.json), all 134 captures, 41 data files and 300 live steps agreed. [Offline film](../out/Tests/Windows-dd09d5f51c464a929152daab6a0c9ac6/Logs/Film.log) matched two games at five frame rates, including audio, UI and partial last frames. [Extracted Switchyard](../out/Tests/Windows-dd09d5f51c464a929152daab6a0c9ac6/Logs/Switchyard.log) passed after the scripts were rebuilt. The [full native suite](../out/Tests/Windows-dd09d5f51c464a929152daab6a0c9ac6/Logs/Tests.log) is running 149 tests serially. The remaining Windows stage rechecks binaries and archive checksums.

### 17 December · 03:28 · First 82 native cases passed

The [serial Windows suite](../out/Tests/Windows-dd09d5f51c464a929152daab6a0c9ac6/Logs/Tests.log) passed its first 82 cases. This includes `core.telemetry`, all scene visibility paths, storage recovery, film, the performance recorder, character and streaming GPU cases, renderer pressure with synchronization validation, multiple viewports, restart, soak, raster fallback, presentation and benchmark summaries. The standard pressure case does not reproduce the historical extreme-load incident. No stress run outside the ordinary suite was launched.

### 17 December · 03:33 · Pipeline, display and reference rendering tests passed

[Native cases 83–101](../out/Tests/Windows-dd09d5f51c464a929152daab6a0c9ac6/Logs/Tests.log) passed. Coverage includes performance budgets, benchmark feedback, Lightwell, window restart, library replacement, pipelines, display reference output, motion, ambient occlusion history, rays, path tracing and surface global illumination. The fixed-library Player change is intentionally narrow. The reference renderer remains available to other paths. Budget test success does not imply a sustained 120 FPS for the workload tours.

### 17 December · 03:38 · Software rendering and material checks passed

Cases 102–107 passed for fog, lens effects, metering, wet surfaces, software rendering and fabric. Software rendering took 136.18 s. These durations cover entire validation cases. The last storage check found 45.008 GiB under `out/`, 643.52 GiB free and no redirected entries.

### 17 December · 03:43 · Reference rendering checks reached 115 of 149

Atmosphere, weather, the furnace test, sheets, solar lighting, raster lights, emitters and glass all passed. All 115 completed native checks have passed in the same [Windows run](../out/Tests/Windows-dd09d5f51c464a929152daab6a0c9ac6/Verification.md). The reference scene cases are being run one at a time to avoid overlapping GPU work.

### 17 December · 03:47 · Camera and sampling reference checks passed

Tests 116–121 passed, covering defocus, shutter, upscaling, sampling, renderer memory and a Sponza restart. All 121 completed cases passed on the first integrated attempt. Sponza streaming is next. The earlier quality observations remain separate from this correctness run.

### 17 December · 03:51 · Sponza streaming, texture tiers and temporal HDR passed

The native suite passed cases 122–125. Sponza streaming covered local and full cache updates and shuttered path tracing under an upload limit. Tier checks included edge tiles and incomplete block rows. The compressed-block and temporal HDR comparisons passed. All 125 completed tests passed. The original clean comparison and the new development tree remain separate.

### 17 December · 03:56 · Lighting and motion checks reached 132 of 149

[Checks 126–132](../out/Tests/Windows-dd09d5f51c464a929152daab6a0c9ac6/Logs/Tests.log) passed. Coverage included an attached moving light against a 512-sample reference, software relighting, refresh, sunlit and shaded decals, foliage and motion tracking. Deformation and skinning are still in the queue. No failed or skipped cases have appeared.

### 17 December · 04:01 · Deformation, skinning, exposure and layers passed

Tests 133–136 passed. The skinning reference cross-checked CPU and GPU poses across both traversal backends. Exposure compared an explicit shutter against the mean of independent path traces at matching sample indices, including a cut and a closed-shutter restart. Layer tests covered both queues. The following gather comparison exercises a pass identified in the separate Sponza investigation.

### 17 December · 04:05 · Seven native cases remained after the Sponza inset check

Tests 137–142 passed. Indirect lighting, daylight, local exposure, penumbra, sky motion and the Sponza inset view all cleared their reference checks. Plan for the final verification is to cross-check the native XML, checkpoint records, 100 binaries and five archives, then use the same verified kits for private Switchyard, Moonwake, Sunspire and Starline checks.

### 17 December · 04:08 · All 14 Windows stages passed

[Full Release verification](../out/Tests/Windows-dd09d5f51c464a929152daab6a0c9ac6/Verification.md) of `303dddc` completed in 4,967.47 s on the first attempt with no resume. [All 149 native cases](../out/Tests/Windows-dd09d5f51c464a929152daab6a0c9ac6/Results.xml) passed with no failures, skips or disabled tests. They included 95 GPU cases. The native suite took 2,616.15 s. It closed with motion, photometry, reference ambient occlusion, velocity and all three Sponza visibility cases. Checkpoints marked the run complete. A second read verified 100 binary hashes, [five archives](../out/Tests/Windows-dd09d5f51c464a929152daab6a0c9ac6/SHA256SUMS.txt), the three XML suites and the cross-build results.

The [build receipt](../out/Logs/2aWindowsFull01.log) reports 191 source compilations across native targets, zero shader compilations and zero cooks. The run added 8,189,779,822 bytes and left 49,391,629,296 bytes (46.000 GiB) under `out/`. Source and checkpoint identities remained stable. Game-specific verification continues separately with the extracted kits.

### 17 December · 04:09 · Switchyard capture matched every frame and pass

A [fresh replay](../out/Logs/2aFinalYard01.log) used the development Player and verified packed library at 960 × 540 with validation enabled. Both image hashes, the 12 deliveries and all 129 matrices matched. The [27,619-event recording](../out/Benchmarks/P2A-Yard01/Verified.json) retained every event for 540 frames and 2,160 ticks. The GPU frame values and 19,441 pass comparisons matched the CSV with a worst difference of zero nanoseconds. There were no managed callback allocations, retries, dropped ticks or validation errors. The next checks use isolated copies of the original Moonwake and Sunspire inputs.

### 17 December · 04:10 · Historical and new Moonwake and Sunspire games matched

[PriorGames](../out/Logs/2aFinalLegacy01.log) passed. The harness verified 34 original project files, prepared a private 113-file input set and checked the inputs again afterward. Historical and rebuilt Moonwake matched 1,848 ticks, 60 matrices, world `4c5c911ff4fa9bce` and the reference image. Historical and rebuilt Sunspire matched 1,592 ticks, 63 matrices, world `86eb81680d9bf89f` and the reference image. Each route covered 52 saves and 1,378 comparisons. Studio completed 251 requests and 14 views. Five checkpoint images and both existing slot histories matched. The test detected no silent pin on the original projects.

[Starline verification](../out/Logs/2aFinalStarline01.log) is using the extracted Phase 2A kits with rendering, recording and reference comparisons enabled in a new destination. Starting output was 46.844 GiB.

### 17 December · 04:12 · Starline builds, authoring and route comparison passed

The [first 15 stages](../out/Tests/P2A-StarlineFinal01/Stages.csv) passed for Starline. The freshly extracted project contained 62 files. Eight gameplay harness routes included 97 airborne saves. Four headless routes and their four Studio counterparts completed. The [trace comparison](../out/Tests/P2A-StarlineFinal01/Logs/Trace.log) counted 35,383 updates, 454 restarts, 6,326 comparisons, 1,992,690 pose pairs, 892 RPC calls and 40 UI and audio checks. [Both exports](../out/Tests/P2A-StarlineFinal01/Logs/Assemblies.log) matched across 24 files totaling 86,632,742 bytes. The first 1080p run reached tick 6,420 with the expected world, UI and audio.

### 17 December · 04:15 · Starline course and station film passed

[Starline](../out/Tests/P2A-StarlineFinal01/Course.json) passed 58,895 updates, 668 disk restores, 8,449 comparisons, 2,661,435 pose pairs and 93,136 contact frames. The original direct and resumed images both matched. All four 720p and 1080p ray-query and raster trials finished with the same world, HUD and audio. Each later trial had 1,596 steady intervals and no misses at either frame target. The separate first 1080p ray-query run recorded one 120 Hz miss at 8.8925 ms and no 60 Hz misses. First submission took 3,311.86 ms on first use and 333.981 ms on the later 1080p ray-query run. These are isolated playback tests. Use the paired study above for regression decisions.

The [24-frame station movie](../out/Tests/P2A-StarlineFinal01/StationFilm.json) matched the 1C hashes at 720p and 30 FPS with 38,400 stereo frames. The long 1080p recording and its audit are the last two Starline stages.

### 17 December · 04:16 · Preservation inventories matched

[The historical audit](../out/Logs/2aFinalPreservation01.log) repeated the initial checks and matched all 165,193 protected records and 2,242 hashes. Coverage includes snapshots, recovery data, project descriptors, artwork, exports and the files listed by the existing preservation procedure. [The Phase 1C reference audit](../out/Logs/2aFinalReferences01.log) verified all 11 release checksums including seven archives, 24 game files, 62 editable project files and 131 Studio files. The original Starline payload, scripts, assets and replay matched the control. The preserved Sponza and Lightwell programs and all nine runtime input entries matched their calibration hashes. Verification read these inputs without installing or upgrading the originals.

### 17 December · 04:19 · Phase 2A complete · Starline recording and independent audit passed

[All 23 Starline stages](../out/Tests/P2A-StarlineFinal01/Stages.csv) passed in the private extracted installation. The [full recording audit](../out/Tests/P2A-StarlineFinal01/Film.json) validated 3,210 distinct images at 1920 × 1080 and 60 FPS, 6,420 ticks, the final world and HUD, 2,568,000 stereo frames, the recorded controls and the complete frame manifest. The game and station manifests, controls and audio hashes matched the preserved 1C results. Image payload was 4,876,332,942 bytes. This is offline recording. The encoded frame rate does not measure live gameplay speed.

[The final verification summary](Benchmarks/Phase2A.Verification.json) records the inputs, stage identities, coverage, isolated game runs and hashes. The final [storage inventory](../out/Reports/Phase2A-Storage.json) counted 56,202,130,893 bytes (56.20 GB or 52.34 GiB) under `out/`, an increase of 20,142,123,287 bytes (18.76 GiB). The previous clean and staged trees kept the same byte totals. Free space was 636.17 GiB with no redirected entries. Storage warnings and defaults are unchanged. The run did not remove prior evidence, publish a kit or start Phase 2B.
