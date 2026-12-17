# Phase 2G · Integration and stability

The [overnight report](Phase2Report.md) records the current decision and the order of the runs. All evidence is local to this checkout. Logs and generated reports under `out` are excluded from Git. Keep every output directory new. Timing numbers describe this machine.

## Continuous play and scene ownership

[FoundationSoak](../Tests/Managed/Checks/FoundationSoak.cs) ran a fixed update on 64 persistent actors with IDs above 2⁵³. Each row checked identity, tick progression and the pose from the previous world. Every four blocks of 65,536 ticks it wrote and read an actual slot and compared all saved payloads. A second project on a single worker restored the midpoint captured with four workers, checked that world, advanced to the end and compared every component and the final world. Retired scripts were checked with weak references after explicit collections between stages.

[The 64-block run](../out/Tests/P2G-Soak01/Report.json) advanced 4,194,304 ticks plus 2,097,152 restored ticks. This represents 9 hours 42 minutes 33 seconds of continuous simulated time at 120 Hz, accelerated. The final world was `fe6af2629f287325`. No measured fixed callback allocations occurred. A separate scene exercise in that process loaded, played, deleted, undid and redid 64 subtrees of 16,384 children, rejecting invalid and stale candidates. Then 2,048 populated/empty pairs checked fresh generation, no inherited history and stopped script reclamation. Peak working set was 101,990,400 bytes. The sample series shows managed collections and process memory. Disposed resources can leave reusable runtime pools.

## Sustained component comparison

[The component study](../Tools/GameplayStudy/GameComparisons.md#comparing-fixed-dispatch) now drains bounded profiler windows outside timed steps, including partial windows at checkpoints. The engine buffer size stays fixed. Two pairs per mode ran in forward and reverse order with 65,536 churning actors, 65,537 attached scripts, 131,073 objects, indexed storage and four workers. Each process included 192 warm, 3,840 measured and 1,920 restored ticks. Cross-process checks audit scene, identity, state, saved payload and per-tick profile coverage. Median is the median of process medians and p99 pools measured ticks.

| Capture | Dispatch | Median ms | p99 ms | Maximum ms | Above 120 Hz interval | Above 60 Hz interval |
| --- | --- | ---: | ---: | ---: | ---: | ---: |
| [Off](../out/Benchmarks/P2G-Long01Batch02/Comparison.json) | Scalar | 4.645 | 6.539 | 9.572 | 3 | 0 |
| Off | Batched | 4.256 | 6.498 | 11.432 | 7 | 0 |
| [Phase timings](../out/Benchmarks/P2G-Long02Batch02/Comparison.json) | Scalar | 4.554 | 6.678 | 20.304 | 17 | 1 |
| Phase timings | Batched | 3.977 | 5.864 | 10.512 | 5 | 0 |

All 30,720 measured ticks and 15,360 replay ticks passed. There were no measured managed callback or caller allocations and no collections recorded during the measured windows. The longest replay tick was 14.854 ms. Scalar tick 1,642 in the second profiled process spent 1.532 ms in prepare, 5.297 in dispatch and 13.462 in commit. The earlier [206 ms slowdown](Phase2E.md) did not recur here. Its original cause remains undetermined.

## Studio and MCP

[The shared lock check](../Tests/Managed/StudioChecks/FoundationClocks.cs) starts the Studio play clock and a manual step using the same Relay revision. Both owners meet at a barrier. One must win. Each run then checks a pause, stale requests, token retirement, stop and restart during clock ownership, replay and edit restoration. [2,048 races](../out/Tests/P2G-Clocks01/Report.json) yielded 1,521 manual and 527 Studio winners, 4,096 play sessions and pauses, 2,048 restarts and the unchanged authored digest `fa77e5824ea9b5c4`. At 128 cycles the process had 331 handles and 15 threads. At 2,048 it had 334 handles and 15 threads.

[Studio over stdio](../out/Tests/P2G-Studio01/RoundTrips/RoundTrips.json) passed 96 measured cycles plus three warm cycles in 894 calls, with read-only picks, selection, stale images, rename, undo, captures and 1280 × 720 frame identity. [The first overlap test](../out/Tests/P2G-Studio02/RoundTrips/Races.json) passed 64 cycles and exposed a measurement gap. The local MCP client could pause before the first real-time tick. The follow-up explicitly observes clock advancement and tests stale tokens across successive runs.

The [extended run](../out/Tests/P2G-Studio03/RoundTrips/Races.json) passed 128 contested cycles in 1,664 actual MCP calls. Exactly one step won per cycle, with 119 two-tick and nine three-tick winners. Each run advanced between one and 18 additional real-time ticks before pausing. Reusing the preceding run token while a new run was live always failed. The [ordinary round trip](../out/Tests/P2G-Studio04/RoundTrips/RoundTrips.json) passed again after the extension.

### Repeating the checks

Use a Release tree with the Managed and Studio test targets built. Use new paths each time. These long tests are opt-in. The Studio transport launches a controlled test host and uses the Relay sample read-only.

```powershell
$bin = "$PWD/out/Managed/bin"
$checks = "$bin/Cosmic.StudioChecks/release/Cosmic.StudioChecks.exe"
$hostDll = "$bin/Cosmic.Studio/release/Cosmic.Studio.dll"
$run = New-Item -ItemType Directory -Path "$PWD/out/Tests/Foundations-$([Guid]::NewGuid().ToString('N'))"
dotnet "$bin/Cosmic.Checks/release/Cosmic.Checks.dll" --foundation-soak "$run/Session" 64
& $checks --foundation-clocks "$PWD" "$bin" "$run/Clocks" 2048
& $checks --roundtrip "$PWD" "$bin" $hostDll "$run/RoundTrips" 96
& $checks --transport-races "$PWD" "$bin" $hostDll "$run/Contention" 128
```

Run each command only after the previous one succeeds. The progress files use one JSON object per line. A complete run also writes a final JSON report.
