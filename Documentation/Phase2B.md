# Phase 2B · Scheduling and worker coordination

[Live report](Phase2Report.md) · [Phase 2A](Phase2AReport.md) · [Engine Core](EngineCore.md)

## Decision

Use a shared, bounded CPU team for overlapping indexed page reads and a short-lived team for Vulkan pipeline creation. Keep the existing dedicated `WorkBatch` behavior for fixed updates, character work, transforms and rendering loops. The paired measurements do not support replacing those loops for speed. The player still ticks independently at 120 Hz. Physics, windowing, Vulkan device submission, presentation, scripting and scene publication retain their existing owners.

| Work | Ownership and limits |
| --- | --- |
| Indexed startup and restore | Normal priority. Each pack owns a shared reader team via the player. A request can retain it past player shutdown. |
| Background pages | Lower priority. Each caller has its own file handle per lane, checks its stop token inside the reader and shares spare helpers. Existing thresholds of 1 MiB and up to eight lanes apply. |
| Pipeline construction | Frame priority, up to 16 lanes, default stays at half hardware concurrency capped at six. Sort largest shader first, run independent pipeline creation, join before the owning thread continues. No queue submission from helpers. |
| Existing dedicated batches | Original single-client overlap check, synchronous completion, exceptions and public constructor retained. |
| Long-lived workers | Texture I/O, script reload, recording and physics retain their own synchronization and cancellation. The scheduler does not execute user scripts, graphics submission or physics steps. |

## Contracts

[JobScheduler](../Engine/Core/JobScheduler.hpp) owns up to 63 joinable helpers. Concurrency includes one submitting caller. Additional clients supply their own calling threads. Only the scheduler's own helpers count against this limit. If a thread cannot be created the team reports the smaller actual width. There is no global singleton.

- `run` accepts up to 64 dependency masks. Set bit `i` to wait for predecessor `i`. A mask may name only earlier jobs. Validation precedes callbacks. The completion lock makes predecessors' writes visible to successors. Siblings must not race or rely on execution order.
- `parallelFor` takes an item count through `SIZE_MAX − 64`. It reserves a first item per lane and distributes the remaining indices with an atomic counter. The scheduler lock is taken per lane. There is no heap node per item.
- The default capacity is 16 groups, adjustable from 1 to 64. One group slot is reserved for frame work when capacity exceeds one. A helper checks frame, normal and background in that order, rotating within a class. A pool with two or more helpers keeps at least one away from background work. Jobs already executing are cooperative. Long operations must check `JobContext::cancelled()` at bounded intervals.
- The caller continues its own group even under contention. `Busy` and `Closed` have no callback side effects. Cancellation drops waiting jobs. A failure stops successors and propagates an original exception after siblings finish. Do not have a job block on future work in the same team. Direct recursive submission and shutdown from a callback are rejected.
- The caller owns masks, callback, trace recorder and all borrowed data through return. No worker retains that data after return. Shutdown stops admission and drains admitted groups. Join all submitting threads before destroying the scheduler. Shared `WorkBatch` adapters borrow the scheduler and may be used concurrently. A stopped or saturated adapter reports an exception to its synchronous caller.
- The existing trace records batch, ready-to-dispatch delay, worker execution and join time under the caller's frame, world and request IDs. Labels report the priority class. `stats()` adds rejected groups, assistance, high-water concurrency and task counts. The trace reports lanes for dynamic loops.

### Larger dependency graphs

The current scheduler also accepts a compiled `JobGraph` through `runGraph`. Supply one `JobGraph::Node` per task, each listing distinct earlier parents by zero-based 32-bit index. Construction copies the lists and rejects forward or repeated dependencies. The same graph can serve concurrent submissions with independent callback state. Each submission takes one group slot and allocates its counters, ready queue and optional trace stamps before any callback starts. Keep the graph alive and unchanged through the join.

Use the inline `run` path for graphs that fit its 64 masks. Use `parallelFor` for independent items. The measurements below describe the original mask and parallel-loop paths. The current [scheduler tests](../Tests/JobScheduler.cpp) also exercise 4,098-node jobs alongside a background client, cancellation, failure recovery and a 65,537-node chain.

## Reproduce

From the repository root in PowerShell, use an unused output name. The size override applies to this workspace under the [agreed limits](Phase2Report.md#scope-and-acceptance).

```powershell
.\Cosmic.ps1 Test -Suite Core -Configuration Release -Offline -AllowLarge
ctest --test-dir out/Build/win-x64/Core -C Release -R '^core.jobs$' --repeat until-fail:24 --output-on-failure
$results = New-Item -ItemType Directory -Path "out/Benchmarks/Workers-$([guid]::NewGuid().ToString('N'))"
& out/Build/win-x64/Core/Release/CosmicJobTests.exe --measure > "$results/Jobs.csv"
python Tools/Performance/Workers.py "$results/Jobs.csv" "$results/Jobs.json"
```

The same process alternates old and new dispatch in eight pairs per width, 16 warm-up and 128 measured ticks per side. Each tick updates 65,536 packed slots over 128 ranges. Hashing and output are outside the measured interval. The test executable counts global C++ allocations on all threads during measured loops. The Python reader checks every ordinal, final hash and deadline. Median and nearest-rank p99 are paired per round. Review changes larger than all three of the absolute floor (15 or 50 µs), 10% of the reference and twice the median absolute deviation of paired changes. Repeat any suspicious result. This synthetic run isolates dispatch on a CPU workload. It cannot predict GPU or I/O performance.

## Evidence

[Baseline](../out/Benchmarks/P2B-Control01/Jobs.json) · [First paired run](../out/Benchmarks/P2B-Worker01/Jobs.json) · [Stress](../out/Logs/p2bRepeat01.log) · [Renderer](../out/Logs/p2bRenderer01.log)

| Workers | Dedicated median | Paired median change | Dedicated p99 | Paired p99 change |
| --- | ---: | ---: | ---: | ---: |
| 1 | 108.80 µs | −0.05 µs | 158.45 µs | −3.40 µs |
| 4 | 50.10 µs | +2.425 µs | 81.30 µs | −1.05 µs |

No 120 Hz deadline miss in 4,096 timed ticks. Hash `4998783142752506661` matched the control. No tracked allocations in the warmed timing loops or the 2,048 recorded dependency groups. The separate stress tests cover 1, 2, 4 and 8 worker fan-out and join, pre-cancellation, saturation, failure propagation, cooperative cancellation, two simultaneous shutdown callers, priority selection and eight concurrent producers. All 24 repetitions passed.

The [second run](../out/Benchmarks/P2B-Worker02/Jobs.json) following compilation had a higher one-worker baseline (150.15 µs) and +13.375 µs paired change within the measured variability. A [quiet repeat](../out/Benchmarks/P2B-Worker03/Jobs.json) returned to 112.15 µs, +0.725 µs. Four-worker changes were −2.025 µs and −3.925 µs. Across all three experiments the 12,288 measured ticks kept the hash and deadlines. No dispatch speedup claim is warranted.

[Final Core](../out/Logs/p2bCore03.log) and [Performance](../out/Logs/p2bPerf01.log) passed. The [indexed-content fixture](../out/Logs/p2bLevels01.log) passed three repetitions with concurrent loads, cancellation, corruption, independent leases and exact material bytes. The four renderer checks include pipeline order, overlap and exceptions. [Orbit](../out/Logs/p2bPlayer01.log) replay matched 138 matrices after 32 ticks with no dropped ticks or validation errors. The broader game, package, scene and long-duration checks belong to Phase 2G.
