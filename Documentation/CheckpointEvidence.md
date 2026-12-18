# Checkpoint verification

Use the [guide](Checkpoints.md) to create a checkpoint or resume from a slot. The Windows tests exercise a versioned archive, local persistence, script callbacks and the same commands from a separate process.

## File format

The native [writer and view](../Engine/Storage/SaveArchive.hpp) operate on caller-owned spans. Pass bytes that remain valid for the lifetime of a view. Ownership stays with the caller. A record writer can fail and retry without advancing the visible directory. The [binary primitives](../Engine/Storage/Binary.hpp) support unaligned buffers. Fixed-width integers and IEEE floating point values use little endian byte order. The 16 game ID bytes use UUID network order. Strings have a bounded byte count, strict UTF-8 and no embedded null.

| Location | Value |
| --- | --- |
| Header, bytes 0–15 | Eight ASCII bytes `COSMSAVE`, a 32-bit format version of 1 and a 32-bit record count. |
| 16–31 | Nonzero game ID. |
| 32–47 | Unsigned 64-bit generation starting at one, then the 64-bit simulation tick. |
| 48–63 | Unsigned 32-bit slot, a zero reserved word and the total size as a 64-bit byte count. |
| Directory starting at 64 | Each 32-byte entry has a 64-bit nonzero type, a 64-bit owner, a positive 32-bit version, a 32-bit byte count and a 64-bit file offset. Keys increase by type and then owner. |
| Payloads | Contiguous bytes in directory order. Gaps, duplicate keys and trailing data are invalid. |
| Last 32 bytes | BLAKE3 over every preceding byte, including all metadata. |

`ISaveState` uses script type and object ID as the key. Other consumers can use their own type registry. Raw payloads remain specific to a game. The [C interface](../Engine/Interop/SaveBridge.h) has a separate ABI version. The C# [snapshot](../Engine/Scripting/SaveSnapshot.cs) holds managed memory, with read-only record views and binary search. The managed [writer and reader](../Engine/Scripting/SavedState.cs) use the same primitive layout.

The [archive tests](../Tests/SaveArchive.cpp) reject 202 truncations, 1,616 one-bit changes and 15 structurally invalid files with recomputed checksums. A separate exercise uses 65,537 entries on an unaligned buffer with allocation checks. A [C17 test](../Tests/SaveBridge.c) checks the lifetime of the retained image, cancellation, copy validation and error reporting across the ABI.

## Publication and interruption

The [slot](../Engine/Storage/SaveSlot.cpp) takes a trusted root directory, game identity and slot number. It creates a separate generation in that slot. It checks the observed revision under an exclusive cooperative lock before creating the next generation. The revision covers the highest serial, the newest intact serial and the selected digest. A newer damaged file therefore cannot silently reuse the same number.

The [Windows adapter](../Engine/Storage/LocalFiles.cpp) opens the slot lock with [exclusive file sharing](https://learn.microsoft.com/en-us/windows/win32/api/fileapi/nf-fileapi-createfilew). It writes a new temporary file, requests a [file flush](https://learn.microsoft.com/en-us/windows/win32/api/fileapi/nf-fileapi-flushfilebuffers) and publishes with [MoveFileExW](https://learn.microsoft.com/en-us/windows/win32/api/winbase/nf-winbase-movefileexw) using write-through and no replacement flag. The alternate path uses [flock](https://man7.org/linux/man-pages/man2/flock.2.html), [link](https://man7.org/linux/man-pages/man2/link.2.html) and [fsync](https://man7.org/linux/man-pages/man2/fsync.2.html) on the file and directory. Linux execution remains unverified.

- A new file cannot replace an existing generation. After publication the reader keeps the last two intact versions. Damaged generations remain for investigation. The scan limits a slot to 16 generations and 256 total directory entries.
- [Slot tests](../Tests/SaveSlot.cpp) include Unicode paths, bad identities, two application revisions, a race between 12 writers, cancellation and allocation failures. A single competing writer succeeded. The failure exercise injected 28 allocation failures and then verified recovery.
- [Process tests](../Tests/RestartSave.cmake) interrupt a writer during a partial write, after flushing and after publication. A second process checks which generation can be loaded. See the [actual restart logs](../build/core160/Work/build/cpu/Testing/Temporary/LastTest.log).
- The managed [concurrency checks](../Tests/Managed/Checks/SaveChecks.cs) exercise simultaneous slots and repeated reads from a detached snapshot. The lookup loop made 65,536 queries without allocating managed memory on the measured thread.

These guarantees assume ordinary local files and cooperating processes. A process kill leaves the operating system and drive cache running. Testing sudden power loss, removable storage and network volumes would require separate evidence.

## Existing gameplay saves

The [Switchyard study](GameplayEvidence.md) uses 65,536 simulated carts per scene. Its original save format represents the cart state in the more general scene document. The [game-specific codec](../Tools/GameplayStudy/StateSave.hpp) now uses three records in the binary archive. This is a separate workload from arbitrary C# script state.

[The first migration](../build/core159/Migration1/Continuations.csv) and [the repeat](../build/core159/Migration2/Continuations.csv) read the same four [original checkpoints](../build/core126/Gameplay/SeriesF1/Checkpoints.csv), checked their SHA-256 values before and after the exercise and produced identical binary files. For every schedule, all six storage and worker configurations resumed at tick 408 and produced the same bytes at tick 648 as uninterrupted execution. The four files shrank from 103,119,911 to 5,457,942 bytes, a reduction of 94.7%.

The [timing loop](../Tools/GameplayStudy/SaveStudy.cpp) alternates format order, verifies every decoded state and compares generated bytes to the reference version. The table gives median times after the first pair from the second run. One allocation in the archive column covers the result buffer. Allocation counters measure C++ requests, and a call incurs counter overhead. These timings cover memory conversion and archive integrity checks. They exclude loading, flushing and renaming files.

| Schedule | Format | Bytes | Write ms | Read ms | Write allocations | Read allocations |
| --- | --- | ---: | ---: | ---: | ---: | ---: |
| [dense](../build/core159/Migration2/dense/Cycles.csv) | Scene | 30,437,013 | 111.39 | 133.56 | 196,822 | 196,819 |
| [dense](../build/core159/Migration2/dense/Cycles.csv) | Archive | 1,638,801 | 2.32 | 1.77 | 1 | 1 |
| [sparse](../build/core159/Migration2/sparse/Cycles.csv) | Scene | 18,212,080 | 89.96 | 91.80 | 196,821 | 196,819 |
| [sparse](../build/core159/Migration2/sparse/Cycles.csv) | Archive | 1,015,385 | 1.50 | 1.54 | 1 | 1 |
| [variants](../build/core159/Migration2/variants/Cycles.csv) | Scene | 24,730,358 | 97.16 | 115.83 | 196,821 | 196,819 |
| [variants](../build/core159/Migration2/variants/Cycles.csv) | Archive | 1,304,783 | 2.54 | 2.07 | 1 | 1 |
| [churn](../build/core159/Migration2/churn/Cycles.csv) | Scene | 29,740,460 | 112.50 | 137.41 | 196,822 | 196,819 |
| [churn](../build/core159/Migration2/churn/Cycles.csv) | Archive | 1,498,973 | 3.54 | 3.07 | 1 | 1 |

The [migration driver](../Tools/GameplayStudy/TestSaves.ps1) keeps its output in a fresh directory. A managed reader and writer also reproduced the four binary files with the same game, slot, generation and record layout. The [native API](../Engine/Storage/SaveArchive.hpp) accepts arbitrary record keys. The C# component protocol below adds its own binding and time rules.

## Component and player behavior

- [Component checks](../Tests/Managed/Checks/CheckpointChecks.cs) cover an upgrade of a saved version, invalid game and component identities, missing or surplus state, rejected recursion, failed initialization and safe reuse. The [test log](../build/core162/logs/saveChecks1.log) includes a continuation with 10,928 bindings across 8,192 objects, a 120-tick save and a second 120 ticks. The measured fixed callbacks allocated no managed memory on the dispatch thread.
- [The player exercise](../Tools/TestGameSaves.ps1) drives separate processes. The [DeskFan views](../build/core164/Fault2/Frames.csv) agree pixel for pixel between the explicit slot and the profile at equal checkpoints. The uninterrupted 64-frame control and a resumed 32-frame run differed in 734,078 pixels. Those captures use different render histories. [The image comparisons](../build/core164/Fault2/Differences.csv) include these controls. Failures during execution and shutdown must leave the previous generation available.
- [Studio checks](https://github.com/Cosmic-Canvas-Productions/CosmicEngine/blob/618496d8ef7be5a54ca1d06ffc0bc0d770ba2c1d/Tests/Managed/StudioChecks/CheckpointEditorTests.cs) operate the actual WPF controls. They reject a changed play tick and a competing writer, keep the damaged generation and resume from the earlier save at game tick 121. After 120 new ticks, the next checkpoint records 241. The local operator can save and restore while a connected client lacks a write grant.
- [An external agent](../Tests/Managed/StudioChecks/CheckpointAgent.cs) repeats the exercise across independent sessions. Compare the [first continuation](../build/Windows-165/Studio/CheckpointAgent/Continuous.png) with the [restored run](../build/Windows-165/Studio/CheckpointAgent/Continued.png). [Development and extracted Studio results](../build/core165/WindowsStudio.csv) include the initial, continuous, restored, continued, reopened and replayed images.

## Measuring a managed checkpoint

[The application](../Tools/CheckpointStudy/Program.cs) references the built engine like a game. [The driver](../Tools/MeasureCheckpoints.ps1) creates a separate process per object count and layout. Each object owns one script with 24 bytes of evolving data. **Ordered** uses a single type and **striped** interleaves eight types. Each trial runs four warmups and 25 measured iterations. Reversing the order repeats the entire series. Each displayed distribution therefore contains 50 measurements.

A single-worker control runs four ticks. The four-worker test runs three, captures twice, commits to a real slot, reads back every record, stops, restores, then advances the fourth tick. A third world measures starting a game with the same constructors and no saved values. The test checks the restored poses, subsequent world digest, payloads, slot versions and measured callback allocations. The ordinary startup and restore times include their own initialization callbacks. They exclude scene loading, fetching the save and rendering.

A 65,536-script snapshot is 3,670,112 bytes including the directory and checksum. Allocation numbers below count managed bytes on the calling thread. They exclude native code and workers. A wall clock can also include garbage collection and scheduling. Disk measurements include the filesystem cache, cooperative locking and the storage device’s response to flush requests. A tick over 8.33 ms cannot fit a 120 Hz budget on this machine.

[Runtime hashes](../build/core168/Measurements1/Sources.csv), [per-process receipts](../build/core168/Measurements1/Trials.csv) and [full timing distributions](../build/core168/Measurements1/Timings.csv) include build 165. The [analysis script](../build/core168/CheckMeasurements.py) verifies the two final generations from each process and checks both content identity and continuation across builds. The table shows median milliseconds for this revision.

| Scripts | Layout | Capture | Repeat | Commit | Read | Play | Restore | Next tick |
| --- | --- | ---: | ---: | ---: | ---: | ---: | ---: | ---: |
| 1 | ordered | 0.002 | 0.001 | 3.985 | 2.339 | 0.012 | 0.005 | 0.001 |
| 1 | striped | 0.003 | 0.001 | 3.972 | 1.945 | 0.013 | 0.005 | 0.001 |
| 1,024 | ordered | 0.139 | 0.111 | 3.725 | 4.489 | 0.288 | 0.256 | 0.081 |
| 1,024 | striped | 0.139 | 0.119 | 12.491 | 4.649 | 0.685 | 0.676 | 0.067 |
| 8,192 | ordered | 0.168 | 0.168 | 13.850 | 5.030 | 1.804 | 2.116 | 0.430 |
| 8,192 | striped | 0.236 | 0.504 | 16.672 | 5.055 | 2.345 | 2.257 | 0.435 |
| 65,536 | ordered | 1.823 | 1.271 | 40.576 | 7.123 | 12.257 | 12.991 | 4.065 |
| 65,536 | striped | 2.313 | 1.487 | 41.446 | 7.009 | 17.959 | 19.437 | 4.020 |

The next table isolates the 65,536-script cases. Overrun counts use exact 120 and 60 Hz frame periods. Gen 2 counts full collections observed during the measured intervals. A collection can start because of work from an earlier phase.

| Phase | Layout | p95 ms | Max ms | Median bytes | Max bytes | Gen 2 | Over 8.33 | Over 16.67 |
| --- | --- | ---: | ---: | ---: | ---: | ---: | ---: | ---: |
| Capture | ordered | 5.123 | 5.330 | 8,389,112 | 8,389,112 | 9 | 0 | 0 |
| Capture | striped | 4.190 | 6.442 | 8,389,112 | 8,389,112 | 10 | 0 | 0 |
| Repeat | ordered | 2.011 | 3.680 | 5,767,488 | 5,775,512 | 6 | 0 | 0 |
| Repeat | striped | 2.441 | 2.630 | 5,767,488 | 5,767,488 | 4 | 0 | 0 |
| Commit | ordered | 99.088 | 102.020 | 0 | 8,136 | 0 | 50 | 30 |
| Commit | striped | 101.808 | 104.760 | 0 | 0 | 0 | 50 | 27 |
| Read | ordered | 8.505 | 10.365 | 5,767,376 | 5,767,376 | 0 | 4 | 0 |
| Read | striped | 8.163 | 8.928 | 5,767,376 | 5,767,376 | 0 | 2 | 0 |
| Play | ordered | 17.142 | 41.531 | 5,242,928 | 5,243,376 | 0 | 50 | 4 |
| Play | striped | 27.649 | 29.749 | 5,242,928 | 5,246,512 | 0 | 50 | 50 |
| Restore | ordered | 30.032 | 32.298 | 5,242,928 | 5,243,376 | 9 | 50 | 15 |
| Restore | striped | 36.745 | 38.314 | 5,242,928 | 5,246,512 | 10 | 50 | 50 |
| ResumeTick | ordered | 6.022 | 6.927 | 0 | 0 | 0 | 0 | 0 |
| ResumeTick | striped | 5.159 | 5.393 | 0 | 0 | 0 | 0 | 0 |

At 65,536 scripts, all 100 captures and all 100 first ticks after restore met the 8.33 ms budget. Every restore took longer. The slowest first tick took 6.93 ms. A commit to local storage took as long as 104.76 ms. The two snapshot passes check repeatability. A normal save needs one capture. A game can schedule it at a pause or transition. Moving the write to a worker only addresses the disk portion of the cost.

## Script and edit measurements

[MeasureFields.ps1](../Tools/MeasureFields.ps1) ran five versions of an 8,192-script scene with 65,536 transforms. Each moving parent has six children and a stationary anchor outside its subtree. The test checks the end of each group and the anchor. Only the transform update uses worker threads. The C# script callbacks run sequentially. There is no physics, rendering or network activity in these measurements.

Four separate processes alternated traversal order. After 48 warmup ticks each combination ran 1,200 timed ticks per process. The table shows milliseconds for each [pool of 4,800 ticks](../build/core165/Fields1/simulation.csv).

| Component values | 1 worker median | 1 worker p99 | 1 worker maximum | 4 workers median | 4 workers p99 | 4 workers maximum |
| --- | ---: | ---: | ---: | ---: | ---: | ---: |
| Script defaults | 1.18 | 1.83 | 3.74 | 0.81 | 1.20 | 1.90 |
| Overridden values | 1.18 | 1.79 | 2.46 | 0.82 | 1.25 | 1.65 |
| One shared target | 1.20 | 2.01 | 3.17 | 0.83 | 1.24 | 1.94 |
| Individual targets | 1.28 | 2.05 | 3.60 | 0.91 | 1.52 | 2.41 |
| Links between scripts | 1.19 | 1.80 | 2.52 | 0.84 | 1.35 | 2.18 |

All 48,000 timed ticks met 8.33 ms. The longest took 3.74 ms. During the timed ticks the test recorded zero managed bytes allocated on the calling thread or in a callback and no garbage collections. Opening a scene and starting play are separate costs. Across the ten combinations the median start took 4.94 to 17.46 ms and allocated 524,312 to 542,752 managed bytes.

The [authoring trial](../build/core165/Fields1/authoring.csv) alternated the gain on 1,024 scripts in reverse order. A group is one undoable command. Submitting them separately creates 1,024 commands. In 64 trials the separate calls took a median 3.414 ms. For 8,192 groups the median was 0.365 ms, p99 was 0.654 ms and the slowest took 4.42 ms. Median undo and redo took 0.013 and 0.013 ms. Every one of 256 extra groups with an invalid last entry failed without applying earlier entries.

After warming the command buffers, submission, undo and redo used zero managed bytes on the measured thread. The [private memory readings](../build/core165/Fields1/memory.csv) every 32 groups peaked at 100.79 MiB. They can miss brief peaks. [These tests](../build/core165/logs/fieldMeter1.log) cover local project calls. The MCP client, protocol, server and native memory use have separate costs.

## Native gameplay loop

The [Switchyard probe](../build/core165/Probe04.csv) ran four warmup rounds and 512 measured rounds inside the native game module. The 469,504 measured updates took 1.1 µs at the median, 2.1 µs at the 99th percentile and 396.3 µs at the maximum. No call to the Flecs allocation hooks or C++ allocation operators was recorded during these updates. This isolates the four-cart gameplay loop. The [longer integrated study](SwitchyardEvidence.md#from-c-through-the-scene-graph) includes managed dispatch and scene transforms.

## Native games at 1080p

In the [first comparison](../build/core165/Measured1/Games/summary.csv) and [second comparison](../build/core165/Measured2/Games/summary.csv), 32 processes ran 730 frames each, alternating between milestones 154 and 165. The two versions used identical native executables. See the [binary identities](../build/core165/NativeIdentities.csv). The [first](../build/core165/Measured1/Games/captures.csv) and [second](../build/core165/Measured2/Games/captures.csv) capture sets matched.

Activity counters covered every launch. The [first](../build/core165/Measured1/Coverage.csv) and [second](../build/core165/Measured2/Coverage.csv) series recorded 474 samples with no simultaneous Cosmic games detected. Other processes can still compete for time between readings. Each launch contributes eight startup frames. The remaining frames include six camera changes in Lightwell or four in Sponza. The table gives [pooled steady times](../build/core165/NativeTimings.csv) in milliseconds, excluding both startup and cuts. All p99 values use nearest rank.

| Game | Frames | Median | p99 | Maximum | Late frames | Late intervals | Late GPU |
| --- | ---: | ---: | ---: | ---: | ---: | ---: | ---: |
| Lightwell 154 | 5,728 | 6.72 | 8.16 | 9.46 | 0 | 0 | 0 |
| Lightwell 165 | 5,728 | 6.73 | 8.18 | 9.48 | 0 | 0 | 0 |
| Sponza 154 | 5,744 | 11.14 | 13.50 | 14.97 | 0 | 0 | 0 |
| Sponza 165 | 5,744 | 11.12 | 13.56 | 15.42 | 0 | 0 | 0 |

In 165, 16 of 128 startup frames exceeded 16.67 ms. The longest took 45.10 ms for Lightwell and 94.44 ms for Sponza. Lightwell exceeded budget on 0 of 48 cuts. Sponza exceeded it on 32 of 32, with 32 late GPU readings, a median frame time of 21.60 ms and a maximum of 23.35 ms. See [individual runs](../build/core165/NativeRuns.csv). The [earlier intermittent delays](ComponentEvidence.md#native-sample-timing) still need investigation.

## Managed games at 1080p

[MeasureOrbit](../Tools/MeasureOrbit.ps1) ran each configuration three times with hardware tracing, no validation, four ticks per frame and a pipeline cache reused within the group. Switchyard ran 1,080 frames per process. Orbit and Meridian ran 1,200. The first eight frames count as startup. Times in milliseconds measure offscreen work and exclude display latency. Each run checked the player against a headless replay. The [Orbit and Meridian](../build/core165/meters/ActivityFrames02/Summary.csv) and [Switchyard](../build/core165/meters/ActivityYard01/Summary.csv) activity logs had 354 samples, including 315 with active rendering. No simultaneous Cosmic game was detected.

| Game | Steady frames | Median | p99 | Maximum | Late steady | Late startup | Maximum including startup |
| --- | ---: | ---: | ---: | ---: | ---: | ---: | ---: |
| [Orbit](../build/core165/meters/OrbitFrames02/summary.csv) | 3,576 | 7.07 | 8.45 | 9.72 | 0 | 2 | 17.86 |
| [Meridian from source](../build/core165/meters/MeridianFrames02/summary.csv) | 3,576 | 11.48 | 12.92 | 14.64 | 0 | 3 | 28.82 |
| [Meridian from a pack](../build/core165/meters/PackedFrames02/summary.csv) | 3,576 | 11.49 | 12.81 | 15.04 | 0 | 3 | 28.40 |
| [Switchyard from source](../build/core165/meters/YardYard01/summary.csv) | 3,216 | 8.52 | 10.12 | 15.31 | 0 | 0 | 15.60 |
| [Switchyard from a pack](../build/core165/meters/CargoYard01/summary.csv) | 3,216 | 8.52 | 10.04 | 12.64 | 0 | 0 | 15.84 |

Across [Orbit and Meridian](../build/core165/meters/Frames02-summary.csv) and [Switchyard](../build/core165/meters/Yard01-summary.csv), 0 of 17,160 steady frames, 0 steady submission intervals and 0 steady GPU measurements exceeded 16.67 ms. 8 frames exceeded the budget including startup. [Orbit and Meridian overruns](../build/core165/meters/Frames02-late.csv)

All six Switchyard runs advanced 4,320 fixed ticks, reporting zero dropped ticks, dropped events, retries or managed callback bytes. All ended at world digest `94125ecafc8b73e9`. The p99 scene time was 0.09 ms with source art and 0.09 ms with a pack. This combines several tasks in the player. The game loop in isolation has different costs.

## Relay at 1080p

The [offscreen player](../build/core165/meters/Relay01/settings.json) ran 16 laps at 1920 × 1080 with hardware ray queries, four fixed ticks per rendered frame and validation off. Each lap replayed 828 ticks and checked the final 126 matrices against the headless simulation. All 13,248 ticks completed without a dropped tick, dropped input event, retry or measured allocation in the managed callbacks. Every replay ended at the expected world digest `e1c28f9184922bb9`.

The [frame data](../build/core165/meters/Relay01-summary.csv) separates the first eight frames of each launch from the remaining 199. The table shows steady times in milliseconds. The last column counts readings above 16.67 ms during startup. The different rows can be late on the same frame.

| Metric | Steady samples | Median | p95 | p99 | Maximum | Late steady | Late startup |
| --- | ---: | ---: | ---: | ---: | ---: | ---: | ---: |
| Frame | 3,184 | 4.95 | 6.12 | 6.33 | 7.10 | 0 | 0 |
| Scene | 3,184 | 0.07 | 0.10 | 0.14 | 0.31 | 0 | 0 |
| Submission interval | 3,184 | 4.96 | 6.12 | 6.34 | 7.10 | 0 | 0 |
| GPU | 3,184 | 4.93 | 6.07 | 6.28 | 7.22 | 0 | 0 |

The longest frame including startup took 15.95 ms. A [separate activity trace](../build/core165/meters/ActivityRelay01/Summary.csv) recorded 62 samples with 29 during rendering and no simultaneous game detected. Other processes reached 13.34% 3D usage. Sampling can miss short overlaps. These results exclude desktop presentation and the time to initialize graphics.
