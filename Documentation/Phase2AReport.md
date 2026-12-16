# Cosmic Engine · Phase 2A implementation report

Last updated 17 December · 01:35 Athens time

**In progress on `codex/phase-2a`.** The local tag `baseline-phase-1c` and GitHub branch `codex/phase-1c` identify the starting source at `6674e31`. The [verified Phase 1C payload](Phase1CVerification.md#package-identity) came from `da646bd`. Preserve the original output, art, projects, saves, exports, historical builds, Hub and verification evidence. New measurements use private directories under `out/`.

## Decisions

Cosmic owns the measurement format and supports optional external profilers. Design for 120 FPS with scalable quality and an independent 120 Hz simulation. Use games and synthetic workloads. Make lightweight counters available across builds and enable detailed traces on demand. Retain compact milestone summaries and selected captures. Repeat suspicious comparisons against workload-specific tolerances and block acceptance of confirmed significant regressions.

## Progress

| Step | Goal | Status and evidence |
| --- | --- | --- |
| 2A.1 | Baselines, calibration and comparison | Passed · [Repeatability and policy](Benchmarks/Phase2A.1.json) |
| 2A.2 | Capture format and lifecycle | Passed · [Native sample](../out/Benchmarks/P2A-Core/core.json) and [external trace](../out/Benchmarks/P2A-Core/events.json) |
| 2A.3 | CPU, jobs and fixed simulation | Passed · [Workload results](Benchmarks/Phase2A.3.json) |
| 2A.4 | GPU, memory and streaming | Planned |
| 2A.5 | Shared inspection in Studio and MCP | Planned |
| 2A.6 | Local failure diagnostics | Planned |
| 2A.7 | Focused improvements and verification | Planned |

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
