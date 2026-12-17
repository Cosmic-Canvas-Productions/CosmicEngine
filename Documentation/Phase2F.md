# Phase 2F · Scripting, scene files and saved games

## Fixed updates

Existing `Behaviour.FixedUpdate` overrides keep their semantics. The dispatcher classifies each script once and plans runs when it validates a scene, including a prepared level. Entirely scalar worlds keep their regular loop. Entirely passive worlds can skip the managed callback. The v50 native host advertises `COSMIC_IDLE_FIXED` through an optional function, keeping the original callback structures. The managed library checks for the function separately from required prelink. Older v50 hosts retain the callback. Timing, profiling, physics and other lifecycle hooks still run as requested.

A script with many adjacent instances can instead implement [IFixedBatch](../Engine/Scripting/FixedBatch.cs). A script declaring both fixed entry points fails validation. The first instance receives each consecutive active run of that script. A different script or a dormant pool member ends a run, so there may be several calls for a type in one tick. Keep state on the member, never assume the receiver represents the complete type.

```csharp
public void FixedUpdateBatch(FixedBatch batch)
{
    for (int i = 0; i < batch.Count; ++i)
    {
        var mover = batch.Component<Mover>(i);
        if (!mover.Moving) continue;
        ref var pose = ref batch.Local(i);
        pose.M41 += mover.DistancePerTick;
    }
}
```

`Mover` here derives from `Behaviour` and implements `IFixedBatch`. The borrowed view provides typed instances, object IDs, frozen world matrices, time, game ticks, and the per-member script context. Accessing a local by writable reference marks its row, so skip inactive rows before taking the reference. The full profiler charges the run to its first attachment. A thrown exception identifies the last member touched, or the leader before any access. Pending pose edits roll back under the same fault rules as ordinary callbacks. Start, ready, pool, collision, save and stop handling remain per instance.

[Native checks](../out/Logs/p2fIdle01.log) observed 510 skipped callbacks across 512 ticks of 4,096 passive attachments and both profiled callbacks. [Mixed dispatch](../out/Logs/p2fFixed05.log) and [the older host](../out/Logs/p2fPreviousHost02.log) covered order, masks, dormant gaps, activation, faults and restart. A cold comparison of `FixedTime` allocated 88 bytes before switching to typed value comparisons. The original zero-allocation checks now pass.

## Measurements

Compare the same simulation with [scalar and batched drivers](../Tools/GameplayStudy/GameComparisons.md#comparing-fixed-dispatch). The initial [grid](../out/Benchmarks/P2F-CsNext02/Comparison.json) covered four workloads, three stores and one or four workers in two paired blocks, reversing the engine order. Across 96 processes, 18,432 measured updates and 9,216 restored updates matched in pose changes, world, identity and save payload. Measured managed allocations and collections were zero. Repeat grids covered [uninstrumented updates](../out/Benchmarks/P2F-CsNext04/Comparison.json) and [optimized code from launch](../out/Benchmarks/P2F-CsNext06/Comparison.json) with tiering disabled.

The table reports indexed storage and four workers. Units are milliseconds for one simulated update. Timings include the engine update with the indicated instrumentation. These are CPU measurements on this workstation.

| Workload | Scalar median | Batched median | Scalar p99 | Batched p99 |
| --- | ---: | ---: | ---: | ---: |
| 8,192 dense, initial profiled grid | 0.918 | 0.440 | — | — |
| 8,192 dense, tiering off | 0.377 | 0.328 | — | — |
| 8,192 sparse, tiering off | 0.028 | 0.029 | — | — |
| [65,536 dense](../out/Benchmarks/P2F-XL0Next04/Comparison.json) | 3.716 | 3.195 | 5.155 | 4.674 |
| [65,536 churn](../out/Benchmarks/P2F-XL3Next04/Comparison.json) | 4.207 | 3.725 | 10.229 | 5.683 |

The large cases each used four pairs with 131,073 objects, 65,537 scripts and 192 warm, 192 measured and 96 restored ticks per process. Reported medians aggregate process medians and p99 pools measured ticks. Sparse scripts can do better on the scalar path. Batching remains opt-in.

## Replacement

`Project.PrepareScripts` validates the edit revision and stopped state, then reflects and compiles trusted code outside the scene lock. The caller can schedule this on a worker and inspect actions and script types. The disposable candidate retains the source identity and revision. The caller owns its assembly load context. `Project.PublishScripts` consumes it once under the owning gate and validates the scene and both history directions before swapping dispatchers. Dispose unused candidates. Reprepare after failure. The synchronous convenience method and shared Studio and MCP authoring path use the same contract.

The [replacement suite](../out/Logs/p2fReload01.log) checked 64 racing pairs with one winner each, 65,536 ticks and collection of retired code, 4,096 ticks in a batch replacement, 64 MCP cycles and 584 calls. Cancellation, discarded candidates, stale and foreign candidates, conflicting hooks and a blocked unload handler were included.

## Scene files

Session edits already validate the graph. The revision-checked session writer and a complete, generation-checked [paged copy](../Engine/Scene/SceneFile.cpp) can encode that authored state without rebuilding another graph. An independent mutable `Document` still compiles and validates before encoding. The destination must be new. A stale revision, incomplete copy, active play save attempt or existing file is rejected.

[Four paired trials](../out/Benchmarks/P2F-Documents01/summary.csv) opened 262,144 objects, changed 1,024 roots, undid and redid them, saved, reopened and verified every local and world transform, including the 64 MiB boundary cases. Median save time fell from 226.285 to 201.654 ms (10.9%). Load medians were 235.176 and 235.200 ms. Each output held 56,420,458 bytes with SHA-256 `86ce66bae7a22a93ca6ca6e660868598d410143c647deac3b516b4d831057afb`. Loading already set the process peak. Repeat using [MeasureDocuments](../Tools/MeasureDocuments.ps1) with `-RequireIdenticalOutput`.

## Saved components

[UpgradeComponents](../Engine/Scripting/ComponentUpgrade.cs) handles direct schema conversions in an immutable snapshot. The game specifies a unique nonzero script type, inclusive minimum version, target version and deterministic converter. The converter reads the entire old payload and writes the new representation using bounded state primitives. It receives the persistent key, old version and game tick. Avoid external side effects. Cancellation cannot undo user code.

1. Read the slot once and keep its revision and original snapshot. Check game identity and limits.
2. Supply explicit `ComponentUpgrade` rules. A directory preflight rejects an unsupported targeted version before conversion. Current versions, unknown records, level and game-wide data with owner zero are preserved. An unchanged plan returns the original snapshot.
3. Validate the detached result using the destination game. Check required objects, scripts, restored state and continuation. [The cross-session test](../Tests/Managed/Checks/ComponentUpgradeChecks.cs) demonstrates the flow, including large persistent IDs.
4. Commit explicitly with `slot.Commit(previous.Revision, upgraded.Snapshot)`. A stale writer must reread the slot. Failed conversion, malformed input or disposal never replaces a slot.

The [65,536-record check](../out/Logs/p2fUpgrade03.log) converted 65,532 records and retained four. A bounded allowance of up to eight bytes per conversion reduced allocations from 10,748,688 to 5,505,584 managed bytes in this case. Reader tests accepted scene versions 1 to 4. Missing script, asset or parent, damaged data and stale input left the owner unchanged. [Historical continuations](../out/Tests/P2F-Legacy01/Continuations.csv) matched both prior result sets in all 24 cases after 240 ticks each. [Client and writer tests](../out/Logs/p2fState02.log) covered 435 continuation points, interrupted writes, stale slots, 8,192 holds and 16 bursts.

## Projects and Hub

The [planner check](../Tests/Compatibility.py) compares the checkout and kit on a private legacy copy. [Both preflights](../out/Logs/p2fPreflight01.log) agreed and rejected unsupported versions, duplicate keys, missing data and invalid levels. The managed public API has changed. A project pinned to a different API fingerprint retains its original kit even when the display label matches. Use the reviewed copy-upgrade workflow and validate that copy with the exact destination kit. Integration exercises the packaged workflow in [Phase 2G](Phase2G.md). No Hub registry, installation, user project or source slot was modified.

[Headless](../out/Logs/p2fHeadless01.log), [managed](../out/Logs/p2fManaged05.log) and [MCP](../out/Logs/p2fMCP05.log) suites passed. Re-run the release suites with `Cosmic.ps1 Test -Suite` and the relevant suite name. The complete Windows verification also runs the managed save, level and reload checks. See the [journal](Phase2Report.md) for additional evidence.
