# Starting a managed game and resuming its state

See [earlier measurements](PlayMeasurements.md) for the initial separation of edit and play. These comparisons use a different run on the same development PC. Compare builds within each series. None measures launching a process, compiling code or presenting a Vulkan frame.

## Opening a native play world

The [driver](../build/core156/Comparison/Measure.cpp) compares three builds. **Indexed** is the previous two-bit scene index (157). **Graph** adds a reusable traversal and tracks whether each sibling chain is in canonical order (166). **Rows** also counts distinct read-only targets and prepares script rows directly in their final buffers (167). Each backend receives the same native callback and one worker. C# construction is measured separately below.

Two passes reverse the order. The [process results](../build/core156/Results6/PlayRuns.csv) and [distributions](../build/core156/Results6/PlayTimes.csv) cover 1,800 measured starts after four warmups per case and process. The driver checks binding order, poses and callback allocations. The three build columns give the median in milliseconds. Late counts starts over the 60 Hz period on the last build.

| Layout | Objects | Bindings | Indexed | Graph | Rows | Rows p95 | Rows max | Late |
| --- | --- | ---: | ---: | ---: | ---: | ---: | ---: | ---: |
| Roots | 65,536 | 0 | 1.47 | 1.47 | 1.57 | 2.21 | 2.86 | 0 |
| Roots | 262,112 | 0 | 6.39 | 6.61 | 6.51 | 7.70 | 9.29 | 0 |
| Chain | 65,536 | 0 | 1.88 | 1.52 | 1.51 | 1.68 | 1.87 | 0 |
| Chain | 262,112 | 0 | 8.08 | 6.75 | 6.75 | 7.83 | 10.01 | 0 |
| Sparse scripts | 65,536 | 64 | 1.79 | 1.58 | 1.60 | 1.93 | 2.22 | 0 |
| Sparse scripts | 262,112 | 256 | 7.54 | 6.85 | 6.90 | 7.73 | 9.64 | 0 |
| Linked | 65,536 | 8,192 | 3.54 | 3.50 | 2.87 | 4.29 | 5.70 | 0 |
| Linked | 262,112 | 32,764 | 16.58 | 16.17 | 15.30 | 18.08 | 18.99 | 8 |
| Shuffled | 65,536 | 8,192 | 5.63 | 3.98 | 3.69 | 4.66 | 5.69 | 0 |
| Shuffled | 262,112 | 32,764 | 31.57 | 21.52 | 20.91 | 23.91 | 27.58 | 60 |

Across 600 starts per build, 88, 81 and 68 took longer than 16.67 ms respectively. The 262,112-object shuffled scene moved from 31.57 to 20.91 ms at the median. Its longest start was 27.58 ms.

These allocation totals cover C++ requests at 262,112 objects. Calls and time columns refer to the rows build. Binding gathers actors, fields and reference targets. Entry includes the play graph and initial callbacks. Stop releases the running world. The phases have independent medians.

| Layout | Indexed bytes | Graph bytes | Rows bytes | Calls | Bind ms | Enter ms | Stop ms |
| --- | ---: | ---: | ---: | ---: | ---: | ---: | ---: |
| Roots | 42,991,020 | 42,991,020 | 42,991,020 | 9 | 0.01 | 6.50 | 1.40 |
| Chain | 42,991,020 | 42,991,020 | 42,991,020 | 9 | 0.01 | 6.74 | 1.41 |
| Sparse scripts | 44,163,311 | 44,163,311 | 44,160,456 | 15 | 0.27 | 6.62 | 1.47 |
| Linked | 59,864,792 | 59,864,792 | 59,504,271 | 15 | 3.41 | 11.97 | 2.93 |
| Shuffled | 59,864,792 | 59,864,792 | 59,504,271 | 15 | 6.95 | 13.92 | 4.31 |

The [graph tests](../Tests/SceneSession.cpp) include reparenting, holes, a changed sibling order and independent edit and play handles. The [script bridge](../Engine/Interop/ScriptWorld.cpp) must fill every observable row before calling game code. Editing values in a callback cannot poison read-only data in a later call.

## Restoring C# state

See [the checkpoint protocol](CheckpointEvidence.md#measuring-a-managed-checkpoint) for the controls. Both passes used the same application source and verified individual runtime identities. Four builds separate the effects of graph and binding changes (167), managed dispatch and buffer growth (168), and the post-commit notification (169) from the starting point (165). The managed library was byte-identical between 165 and 167. The native library was byte-identical between 167 and 168.

Each row contains two 25-iteration passes. The four version columns report median milliseconds. This workload restores explicit snapshots in a host without a script writer. A separate [checkpoint request test](GameplayCheckpoints.md) actually enables the writer.

| Scripts | Layout | Operation | 165 | 167 | 168 | 169 | 169 p95 | 169 max |
| --- | --- | --- | ---: | ---: | ---: | ---: | ---: | ---: |
| 8,192 | ordered | Play | 1.804 | 1.870 | 1.697 | 1.703 | 3.028 | 3.882 |
| 8,192 | ordered | Restore | 2.116 | 2.407 | 1.856 | 1.786 | 3.791 | 4.071 |
| 8,192 | ordered | Capture | 0.168 | 0.726 | 0.186 | 0.198 | 0.933 | 1.234 |
| 8,192 | ordered | ResumeTick | 0.430 | 0.439 | 0.414 | 0.441 | 0.668 | 0.799 |
| 8,192 | striped | Play | 2.345 | 4.331 | 1.684 | 1.862 | 3.270 | 4.410 |
| 8,192 | striped | Restore | 2.257 | 4.323 | 1.842 | 1.973 | 3.736 | 4.561 |
| 8,192 | striped | Capture | 0.236 | 0.206 | 0.222 | 0.228 | 1.020 | 1.348 |
| 8,192 | striped | ResumeTick | 0.435 | 0.411 | 0.410 | 0.460 | 0.674 | 0.774 |
| 65,536 | ordered | Play | 12.257 | 11.678 | 12.601 | 12.524 | 21.766 | 28.948 |
| 65,536 | ordered | Restore | 12.991 | 12.036 | 13.079 | 13.004 | 22.082 | 26.561 |
| 65,536 | ordered | Capture | 1.823 | 2.020 | 1.348 | 1.292 | 3.679 | 6.542 |
| 65,536 | ordered | ResumeTick | 4.065 | 3.997 | 4.183 | 3.967 | 5.441 | 6.684 |
| 65,536 | striped | Play | 17.959 | 17.609 | 12.312 | 12.763 | 28.069 | 30.858 |
| 65,536 | striped | Restore | 19.437 | 18.806 | 13.207 | 13.146 | 23.001 | 24.061 |
| 65,536 | striped | Capture | 2.313 | 2.396 | 1.706 | 1.705 | 3.419 | 7.482 |
| 65,536 | striped | ResumeTick | 4.020 | 3.953 | 3.852 | 4.067 | 5.332 | 6.057 |

At 65,536 scripts with eight interleaved types, the median restore time fell from 19.44 to 13.15 ms. The one-type median stayed close to 13 ms. The first capture allocated 5,767,488 managed bytes per call in both layouts, down from 8,389,112. It still allocates several megabytes. Reserve a pause or transition for large restores and profile save frequency against the size of the actual game state.

The following table shows median managed allocations on the measured thread, in bytes. A native allocator is measured separately in the [opening test](#opening-a-native-play-world).

| 65,536 scripts | Operation | 165 | 167 | 168 | 169 |
| --- | --- | ---: | ---: | ---: | ---: |
| ordered | Play | 5,242,928 | 5,242,928 | 5,242,928 | 5,242,928 |
| ordered | Restore | 5,242,928 | 5,242,928 | 5,242,928 | 5,242,928 |
| ordered | Capture | 8,389,112 | 8,389,112 | 5,767,488 | 5,767,488 |
| ordered | Repeat | 5,767,488 | 5,767,488 | 5,767,488 | 5,767,488 |
| ordered | ResumeTick | 0 | 0 | 0 | 0 |
| striped | Play | 5,242,928 | 5,242,928 | 5,244,720 | 5,244,720 |
| striped | Restore | 5,242,928 | 5,242,928 | 5,242,928 | 5,242,928 |
| striped | Capture | 8,389,112 | 8,389,112 | 5,767,488 | 5,767,488 |
| striped | Repeat | 5,767,488 | 5,767,488 | 5,767,488 | 5,767,488 |
| striped | ResumeTick | 0 | 0 | 0 | 0 |

The C# dispatcher now counts by script type and scatters instances into stable order. It reads the saved component values before startup. The state writer grows from the previous payload size when a restored image supplies a hint. It copies only used bytes when it needs a larger buffer. A hint can be stale when the format changes. The [checkpoint tests](../Tests/Managed/Checks/CheckpointChecks.cs) exercise a larger record on the next save.

## Current timing distribution

[Runtime hashes](../build/core168/Measurements1/Sources.csv), [per-process receipts](../build/core168/Measurements1/Trials.csv) and [full timing distributions](../build/core168/Measurements1/Timings.csv) include build 169. The [analysis script](../build/core168/CheckMeasurements.py) verifies the two final generations from each process and checks both content identity and continuation across builds. The table shows median milliseconds for this revision.

| Scripts | Layout | Capture | Repeat | Commit | Read | Play | Restore | Next tick |
| --- | --- | ---: | ---: | ---: | ---: | ---: | ---: | ---: |
| 1 | ordered | 0.003 | 0.001 | 25.879 | 0.623 | 0.015 | 0.006 | 0.001 |
| 1 | striped | 0.003 | 0.001 | 25.508 | 0.619 | 0.016 | 0.005 | 0.001 |
| 1,024 | ordered | 0.114 | 0.114 | 20.310 | 4.481 | 0.311 | 0.356 | 0.075 |
| 1,024 | striped | 0.121 | 0.115 | 17.474 | 4.647 | 0.329 | 0.372 | 0.063 |
| 8,192 | ordered | 0.198 | 0.201 | 13.080 | 4.900 | 1.703 | 1.786 | 0.441 |
| 8,192 | striped | 0.228 | 0.233 | 24.310 | 4.965 | 1.862 | 1.973 | 0.460 |
| 65,536 | ordered | 1.292 | 1.313 | 36.191 | 6.771 | 12.524 | 13.004 | 3.967 |
| 65,536 | striped | 1.705 | 1.607 | 69.353 | 6.666 | 12.763 | 13.146 | 4.067 |

The next table isolates the 65,536-script cases. Overrun counts use exact 120 and 60 Hz frame periods. Gen 2 counts full collections observed during the measured intervals. A collection can start because of work from an earlier phase.

| Phase | Layout | p95 ms | Max ms | Median bytes | Max bytes | Gen 2 | Over 8.33 | Over 16.67 |
| --- | --- | ---: | ---: | ---: | ---: | ---: | ---: | ---: |
| Capture | ordered | 3.679 | 6.542 | 5,767,488 | 5,767,488 | 10 | 0 | 0 |
| Capture | striped | 3.419 | 7.482 | 5,767,488 | 5,767,488 | 10 | 0 | 0 |
| Repeat | ordered | 1.973 | 2.086 | 5,767,488 | 5,775,512 | 8 | 0 | 0 |
| Repeat | striped | 2.985 | 7.341 | 5,767,488 | 5,767,488 | 12 | 0 | 0 |
| Commit | ordered | 102.142 | 129.562 | 0 | 8,136 | 0 | 50 | 29 |
| Commit | striped | 103.235 | 143.777 | 0 | 0 | 0 | 50 | 50 |
| Read | ordered | 8.589 | 9.457 | 5,767,376 | 5,767,376 | 2 | 5 | 0 |
| Read | striped | 8.043 | 8.814 | 5,767,376 | 5,775,512 | 2 | 1 | 0 |
| Play | ordered | 21.766 | 28.948 | 5,242,928 | 5,243,376 | 4 | 50 | 5 |
| Play | striped | 28.069 | 30.858 | 5,244,720 | 5,246,520 | 4 | 50 | 7 |
| Restore | ordered | 22.082 | 26.561 | 5,242,928 | 5,243,152 | 0 | 50 | 9 |
| Restore | striped | 23.001 | 24.061 | 5,242,928 | 5,244,720 | 0 | 50 | 9 |
| ResumeTick | ordered | 5.441 | 6.684 | 0 | 0 | 0 | 0 | 0 |
| ResumeTick | striped | 5.332 | 6.057 | 0 | 0 | 0 | 0 | 0 |

At 65,536 scripts, all 100 captures and all 100 first ticks after restore met the 8.33 ms budget. Every restore took longer. Eighteen of those restores also exceeded 16.67 ms. The longest commit took 143.78 ms. The two snapshot passes check repeatability. A normal save needs one capture. A game can schedule it at a pause or transition. Moving the write to a worker only addresses the disk portion of the cost.
