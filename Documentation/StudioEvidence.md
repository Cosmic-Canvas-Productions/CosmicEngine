# Cosmic Studio · verification and performance

[Studio](Studio.md) shares a live Cosmic project between a desktop editor and a local MCP client. The measurements below used Windows x64, a Ryzen 7 5700X and an RTX 5070 Ti. The [project checks](ProjectEvidence.md) cover creation, compilation, source editing and separate authorization for code changes. The final sections below use the standalone game players.

## Which build was checked

The [Windows verification](../build/Windows-136/Verification.md) covers the integrated checkout, local [binaries](../build/Windows-136/Binaries.csv) and [archives](../build/core136/archives.csv). Earlier runs under `core132` through `core136` isolate the editor, file operations, hierarchy, project workflow and structural edits. These retained intermediate builds support before-and-after comparisons.

- The [development host](../build/Windows-136/Logs/Studio.log) and [freshly extracted kit](../build/Windows-136/Logs/StudioKit.log) reproduced [21 views](../build/core136/WindowsStudio.csv) byte for byte. Six captures per bundled game checked the initial and orbited views, play, stop, reopen and replay. The remaining three covered project creation and a C# change.
- [The development session](../build/core136/WindowsStudioPoses.csv) read 415 objects across four games. The [packaged session](../build/core136/WindowsStudioKitPoses.csv) read 286 across three. At tick 180 every returned object record, local matrix, world matrix and PNG matched after a save, reopen and replay. Switchyard uses a separate native module and kit. Orbit includes test objects created through MCP.
- A [failing comparison](../build/core134/Revise1/Reopen.csv) had identical object state but different pixels in Meridian and Switchyard. Reusing the previous world’s accumulated lighting caused the difference. [The viewport](../Studio/Viewport/Viewport.cpp) now resets lighting history on a new world or a changed upload. The [repeat](../build/core134/Revise2/Reopen.csv) and the [later package](../build/core136/Sequence1.csv) agreed. A camera move alone still keeps the scene’s lighting history.

## Who owns each operation

| Path | Contract | Check |
| --- | --- | --- |
| [Window](https://github.com/Cosmic-Canvas-Productions/CosmicEngine/blob/618496d8ef7be5a54ca1d06ffc0bc0d770ba2c1d/Studio/Editor/Shell.xaml.cs) and [MCP](https://github.com/Cosmic-Canvas-Productions/CosmicEngine/blob/618496d8ef7be5a54ca1d06ffc0bc0d770ba2c1d/Studio/Editor/StudioCommands.cs) | Both use the same validated scene commands. A revision identifies the current world, edit sequence and tick. A separate token identifies the view. | [Two clients competing to start play](../build/core132/logs/audit7.log) could start only one play session. A stale pick or view cannot act on a later frame. |
| [Play stream](https://github.com/Cosmic-Canvas-Productions/CosmicEngine/blob/618496d8ef7be5a54ca1d06ffc0bc0d770ba2c1d/Studio/Editor/PlayStream.cs) | The engine owns 120 Hz simulation. Manual steps and real-time play are mutually exclusive. A new run token invalidates a previous controller. | The clock check exercised 100,000 calls producing 180,000 planned ticks without measured managed allocation. [The agent](../Tests/Managed/StudioChecks/AgentTests.cs) shared camera controls, pause and resume with the window. |
| [Render worker](https://github.com/Cosmic-Canvas-Productions/CosmicEngine/blob/618496d8ef7be5a54ca1d06ffc0bc0d770ba2c1d/Studio/Editor/RenderWorker.cs) | One thread owns the offscreen renderer. It captures the current scene and keeps shared asset data alive while preparing and drawing the frame. A reusable buffer transfers the image into WPF. | [Viewport checks](../build/core132/logs/auditview3.log) exercised picking, stale tokens, content replacement, resizing and play under validation. The editor avoids repeatedly rendering an unchanged idle scene. |
| [Transform controls](https://github.com/Cosmic-Canvas-Productions/CosmicEngine/blob/618496d8ef7be5a54ca1d06ffc0bc0d770ba2c1d/Studio/Editor/SceneHandles.cs) | During a drag, the renderer uses a preview. Releasing produces one edit. Canceling leaves the saved transform unchanged. | [Gesture math](../build/core132/logs/audithandles1.log) and [in-memory window tests](../build/core132/logs/auditshell4.log) exercised translation, rotation, scaling, undo and cancel. |
| [Shutdown](https://github.com/Cosmic-Canvas-Productions/CosmicEngine/blob/618496d8ef7be5a54ca1d06ffc0bc0d770ba2c1d/Studio/Editor/Program.cs) | The close prompt checks the document again before sealing the session. A concurrent edit requires another review. | [An independent client](../build/core132/logs/auditclose1.log) left standard input open while the window closed. |

The editor uses an offscreen render and CPU transfer to a WPF bitmap. The game process has its own presentation path. Core, renderer and runtime code are native. The Windows window, source editor and file dialogs depend on WPF. Other operating systems will need a separate front end or a port.

## Editor frame pacing

Continuous play advances on a dedicated thread. A one-shot deadline uses the remaining fractional tick from [FixedStepClock](../Engine/Core/FixedStepClock.hpp) and subtracts work already done. The [Windows wait](https://github.com/Cosmic-Canvas-Productions/CosmicEngine/blob/618496d8ef7be5a54ca1d06ffc0bc0d770ba2c1d/Studio/Editor/PlayDeadline.cs) requests a high-resolution [waitable timer](https://learn.microsoft.com/en-us/windows/win32/api/synchapi/nf-synchapi-createwaitabletimerexw) and uses a relative [deadline](https://learn.microsoft.com/en-us/windows/win32/api/synchapi/nf-synchapi-setwaitabletimer) with a fallback. Pause, stop and input can interrupt the wait. The play stream requests a frame every two ticks and the window keeps at most one update queued. This lets a slow viewport fall behind without adding an unbounded queue of old images.

The [timing check](https://github.com/Cosmic-Canvas-Productions/CosmicEngine/blob/618496d8ef7be5a54ca1d06ffc0bc0d770ba2c1d/Tests/Managed/StudioChecks/FrameTests.cs) played each game with 630 frame arrivals. The first 30 were excluded. [Two series](../build/core132/FrameCosts.csv) compared the previous scheduling and UI work with the combined changes. The test used the real native clock, script callbacks, Vulkan render worker, readback and WPF dispatcher. It ends at image delivery to the window. Desktop presentation and physical input latency are outside the measurement.

| Game | Earlier fps | Updated fps | Earlier intervals >25 ms | Updated intervals >25 ms | Updated p99 ms | Maximum ms | Maximum tick lag |
| --- | ---: | ---: | ---: | ---: | ---: | ---: | ---: |
| [Relay](../build/core132/logs/auditframesRelay4.log) | [58.96](../build/core132/logs/auditframesRelay3.log) | 60.01 | 83 | 0 | 18.38 | 19.40 | 0 |
| [Meridian](../build/core132/logs/auditframesMeridian4.log) | [43.16](../build/core132/logs/auditframesMeridian3.log) | 60.00 | 291 | 0 | 22.49 | 22.97 | 1 |
| [Switchyard](../build/core132/logs/auditframesSwitchyard4.log) | [46.76](../build/core132/logs/auditframesSwitchyard3.log) | 59.99 | 228 | 0 | 20.03 | 24.51 | 2 |
| [Orbit](../build/core132/logs/auditframesOrbit4.log) | [49.55](../build/core132/logs/auditframesOrbit3.log) | 60.01 | 165 | 0 | 19.05 | 23.56 | 1 |

Across 2,400 measured intervals per version, counts above 25 ms fell from 767 to zero. No fixed ticks were dropped. The highest p99 interval was 22.49 ms. Some intervals still exceeded one 60 Hz refresh. Median managed allocation on the UI thread fell from about 21.3 kB per frame to about 3.5 kB. WPF layout, console changes and control updates can allocate considerably more.

With a fresh pipeline cache the Relay window took about 13.75 s to reach its first image in the revised series. The other games used a shared cache and opened in about 1.3 s. Starting play in an already loaded scene took 64–194 ms to reach the first image. Loading a project and compiling its C# code can add more time. See [the project tests](ProjectEvidence.md).

## File integrity and interrupted sessions

- **Open.** [Scene preparation](../Engine/Scene/SceneFile.cpp) parses and compiles a candidate, checks catalog and script compatibility and makes a separate hierarchy available for indexing. Commit verifies the expected revision and swaps the document and its world. A successful replacement retires the old generation, selection, diagnostics and undo history. [64 open/edit races](../build/core133/logs/files1.log) exercised stale commits. The [MCP client](../build/core133/logs/auditagent1.log) also tried editing while a copy was being opened.
- **Save.** [The authored writer](../Engine/Scripting/SceneFiles.cs) copies bounded pages under the project lock and writes them outside it. A changed document aborts the pending save. A play world is never substituted for the authoring world. [File storage](../Tools/Authoring/SceneStorage.cs) writes a unique temporary file, hashes the contents, flushes it, creates a new file or replaces the expected version with a backup. [Writer tests](../build/core133/logs/auditstorage1.log) covered 64 races, cancellation, locked and changed files and an oversized input.
- **Recover.** [An interrupted process](../build/core133/logs/auditrecovery1.log) left two versions. Corrupting the more recent one still allowed recovery from the earlier copy. The test excluded another active session. [The window test](../build/core133/logs/auditdocuments1.log) covered cancel, new, save, reopen and restore. The [recovery store](https://github.com/Cosmic-Canvas-Productions/CosmicEngine/blob/618496d8ef7be5a54ca1d06ffc0bc0d770ba2c1d/Studio/Editor/Recovery.cs) associates data with the starting scene and project content path. Recovery is limited to completed checkpoints.

These checks exercise cooperating local processes on this file system. A separate program can still modify a file outside the protocol. Preserve independent backups. The crash test ended a process and did not simulate storage hardware failure or a power cut.

## Hierarchies and document operations

A virtual list creates WPF rows on demand. A persistent ID identifies an object across changes, a slot locates the native document row and a depth-first rank gives its location in the tree. [Outline](https://github.com/Cosmic-Canvas-Productions/CosmicEngine/blob/618496d8ef7be5a54ca1d06ffc0bc0d770ba2c1d/Studio/Editor/Outline.cs) keeps these independent. The tests compare the cached view with a full scene read. They include forward parents, a deep chain, script and camera icons, undo, redo, overflow and switching documents.

- The original [selection test](../build/core132/logs/auditindex7.log) took about 33 ms per selection with 262,144 rows. [Reusing controls](../build/core132/logs/auditindex19.log) brought the median to 2.90 ms and p95 to 5.05 ms. The maximum was 34.09 ms. [Polling](../build/core132/logs/poll1.log) was exercised for 16 million calls across independent processes.
- The [metadata test](../build/core134/logs/auditchanges3.log) compared 2,887 label changes in 96 batches with independent scene reads. The [keyboard and layout test](../build/core134/logs/auditindex26.log) initially realized 25 of 262,144 rows.
- [Text search](https://github.com/Cosmic-Canvas-Productions/CosmicEngine/blob/618496d8ef7be5a54ca1d06ffc0bc0d770ba2c1d/Studio/Editor/NameSearch.cs) can move a large name scan off the UI thread, recording matches in a bit set with prefix counts. An exact ID bypasses the scan. A newer query or a scene change invalidates pending results. A search that matches many rows still needs layout and painting on the UI thread.

The [document study](https://github.com/Cosmic-Canvas-Productions/CosmicEngine/blob/618496d8ef7be5a54ca1d06ffc0bc0d770ba2c1d/Tests/Managed/StudioChecks/DocumentStudy.cs) used a generated 262,144-object scene. It timed a warmup and five measured iterations per version, with a second reader probing access roughly every millisecond. These are medians except for the waits. The before and after runs include the same workload.

| Metric | [Before](../build/core134/Trial14/Costs.json) | [After](../build/core134/Trial13/Costs.json) |
| --- | ---: | ---: |
| Open, ms | 337.61 | 306.59 |
| Rename, ms | 106.20 | 9.50 |
| Search by ID, ms | 23.36 | 2.58 |
| Search by Unicode name, ms | 23.64 | 12.87 |
| Clear search, ms | 37.84 | 6.78 |
| Save, ms | 185.54 | 190.41 |
| Longest sampled wait for commands during open, ms | [441.88](../build/core134/Trial14/Waiting.csv) | [15.40](../build/core134/Trial13/Waiting.csv) |
| Longest sampled dispatcher wait during open, ms | 485.38 | 42.97 |

The new open path prepares the hierarchy before the swap and clears a previous selection before replacing the list. An earlier path could construct every incoming row while transferring the selection. Renaming a single object now refreshes a row and its label. Median save time was slightly higher in this sample. The probe samples waits and can miss stalls between probes.

## Creating, moving and removing objects

The [membership test](https://github.com/Cosmic-Canvas-Productions/CosmicEngine/blob/618496d8ef7be5a54ca1d06ffc0bc0d770ba2c1d/Tests/Managed/StudioChecks/StructureStudy.cs) ran one warmup cycle and 16 measured cycles of 14 operations. It used the real scene command service, the Windows inspector and the hierarchy controls. Each cycle verified the restored state. Initial and final cycles checked the entire tree. The harness excluded GPU work, display latency, JSON encoding and the transport to another process. Compilation and the GPU comparison suite were idle. The order of the versions was reversed at the second size.

The [native graph](../Engine/Scene/TransformGraph.cpp) reserves a limited number of rows for edits. An adjacent removal or insert that fits that storage preserves retained world matrices, assigns a new generation and updates child links and object IDs. An edit that exceeds capacity or affects scattered rows can still require a new graph in this version. The [editor](https://github.com/Cosmic-Canvas-Productions/CosmicEngine/blob/618496d8ef7be5a54ca1d06ffc0bc0d770ba2c1d/Studio/Editor/OutlineRanges.cs) can reuse its depth-first order when one changed span and the parent relationships allow it. It invalidates stale views and falls back to a complete read if it cannot prove the mapping.

### 65,536 objects

The [earlier version](../build/core136/Cost13/Summary.csv) and [revised editor](../build/core136/Cost14/Summary.csv) show median time from command to layout in milliseconds. The last two columns report median managed allocation on the UI thread in KiB.

| Action | Earlier ms | Updated ms | Updated maximum ms | Earlier KiB | Updated KiB |
| --- | ---: | ---: | ---: | ---: | ---: |
| Create one | 27.89 | 3.47 | 4.30 | 9456.84 | 110.45 |
| Reparent | 21.15 | 2.17 | 2.90 | 9430.20 | 76.45 |
| Duplicate eight | 27.16 | 3.20 | 8.25 | 9457.07 | 121.77 |
| Delete last eight | 30.92 | 1.63 | 2.20 | 9510.98 | 52.08 |
| Restore last eight | 44.90 | 2.42 | 3.09 | 10279.55 | 91.31 |
| Delete middle eight | 30.62 | 3.50 | 5.17 | 9434.01 | 81.84 |
| Restore middle eight | 28.98 | 4.10 | 4.86 | 9434.98 | 85.75 |

Across 224 measured operations per version, the runtime reported 28 generation 2 collections during the earlier measurements and 1 during the revised measurements. These are process collection counts. Other threads can contribute.

### 262,112 objects

The [earlier version](../build/core136/Cost16/Summary.csv) and [revised editor](../build/core136/Cost15/Summary.csv) show median time from command to layout in milliseconds. The last two columns report median managed allocation on the UI thread in KiB.

| Action | Earlier ms | Updated ms | Updated maximum ms | Earlier KiB | Updated KiB |
| --- | ---: | ---: | ---: | ---: | ---: |
| Create one | 100.51 | 3.48 | 4.53 | 35531.50 | 122.55 |
| Reparent | 42.94 | 2.53 | 3.19 | 35504.93 | 76.78 |
| Duplicate eight | 61.53 | 3.47 | 4.69 | 35531.94 | 134.04 |
| Delete last eight | 102.49 | 1.59 | 2.19 | 35571.23 | 52.14 |
| Restore last eight | 111.84 | 2.42 | 3.14 | 36349.96 | 103.54 |
| Delete middle eight | 98.73 | 9.42 | 11.45 | 35508.76 | 93.91 |
| Restore middle eight | 65.47 | 10.68 | 15.22 | 35509.59 | 97.86 |

Across 224 measured operations per version, the runtime reported 35 generation 2 collections during the earlier measurements and 1 during the revised measurements. These are process collection counts. Other threads can contribute.

The revised editor also reveals the selection. It reuses realized controls and refreshes changed rows for small changes in an expanded unfiltered tree. Restoring a deleted object can reuse the transform controls. Deleting from the middle still shifts a long suffix. Its native command median was 4.79 ms. Creating at the end took 0.02 ms for the command, 1.65 ms to synchronize the window and 1.85 ms for layout. Medians of the parts need not sum to the median of the full operation.

The [native session checks](../Tests/SceneSession.cpp) compared 2,048 mixed edits with a fresh compilation. The [allocation tests](../Tests/ScriptAllocations.cpp) injected failures and required a prepared undo to allocate zero times. [The editor tests](../build/core136/logs/auditranges3.log) compared 4,096 edits against independent reads. The [window checks](../build/core136/logs/auditmember15.log) also tested actual row bindings, folded branches and undo. The CPU suite passed in [Debug](../build/core136/logs/testDebugcpu4.log), [Release](../build/core136/logs/testReleasecpu6.log) and [AddressSanitizer](../build/core136/logs/testReleaseasan2.log).

## Script and edit measurements

[MeasureFields.ps1](../Tools/MeasureFields.ps1) ran five versions of an 8,192-script scene with 65,536 transforms. Each moving parent has six children and a stationary anchor outside its subtree. The test checks the end of each group and the anchor. Only the transform update uses worker threads. The C# script callbacks run sequentially. There is no physics, rendering or network activity in these measurements.

Four separate processes alternated traversal order. After 48 warmup ticks each combination ran 1,200 timed ticks per process. The table shows milliseconds for each [pool of 4,800 ticks](../build/core136/Fields1/simulation.csv).

| Component values | 1 worker median | 1 worker p99 | 1 worker maximum | 4 workers median | 4 workers p99 | 4 workers maximum |
| --- | ---: | ---: | ---: | ---: | ---: | ---: |
| Script defaults | 1.23 | 2.06 | 3.00 | 0.81 | 1.33 | 2.24 |
| Overridden values | 1.19 | 2.00 | 3.22 | 0.85 | 1.58 | 3.34 |
| One shared target | 1.20 | 1.80 | 2.76 | 0.83 | 1.33 | 1.90 |
| Individual targets | 1.28 | 2.10 | 3.13 | 0.90 | 1.52 | 2.58 |
| Links between scripts | 1.35 | 2.15 | 2.92 | 0.89 | 1.50 | 2.41 |

All 48,000 timed ticks met 8.33 ms. The longest took 3.34 ms. During the timed ticks the test recorded zero managed bytes allocated on the calling thread or in a callback and no garbage collections. Opening a scene and starting play are separate costs. Across the ten combinations the median start took 9.49 to 20.76 ms and allocated 524,312 to 542,752 managed bytes.

The [authoring trial](../build/core136/Fields1/authoring.csv) alternated the gain on 1,024 scripts in reverse order. A group is one undoable command. Submitting them separately creates 1,024 commands. In 64 trials the separate calls took a median 3.293 ms. For 8,192 groups the median was 0.353 ms, p99 was 0.677 ms and the slowest took 4.15 ms. Median undo and redo took 0.012 and 0.012 ms. Every one of 256 extra groups with an invalid last entry failed without applying earlier entries.

After warming the command buffers, submission, undo and redo used zero managed bytes on the measured thread. The [private memory readings](../build/core136/Fields1/memory.csv) every 32 groups peaked at 99.29 MiB. They can miss brief peaks. [These tests](../build/core136/logs/fieldMeter1.log) cover local project calls. The MCP client, protocol, server and native memory use have separate costs.

## Native gameplay loop

The [Switchyard probe](../build/core136/Probe04.csv) ran four warmup rounds and 512 measured rounds inside the native game module. The 469,504 measured updates took 1.1 µs at the median, 2.1 µs at the 99th percentile and 172.6 µs at the maximum. No call to the Flecs allocation hooks or C++ allocation operators was recorded during these updates. This isolates the four-cart gameplay loop. The [longer integrated study](SwitchyardEvidence.md#from-c-through-the-scene-graph) includes managed dispatch and scene transforms.

## Native games at 1080p

In the [first comparison](../build/core136/Measured1/Games/summary.csv) and [second comparison](../build/core136/Measured2/Games/summary.csv), 32 processes ran 730 frames each, alternating between milestones 131 and 136. Both native executables changed. See the [binary identities](../build/core136/NativeIdentities.csv). The [first](../build/core136/Measured1/Games/captures.csv) and [second](../build/core136/Measured2/Games/captures.csv) capture sets matched.

Activity counters covered every launch. The [first](../build/core136/Measured1/Coverage.csv) and [second](../build/core136/Measured2/Coverage.csv) series recorded 480 samples with no simultaneous Cosmic games detected. Other processes can still compete for time between readings. Each launch contributes eight startup frames. The remaining frames include six camera changes in Lightwell or four in Sponza. The table gives [pooled steady times](../build/core136/NativeTimings.csv) in milliseconds, excluding both startup and cuts. All p99 values use nearest rank.

| Game | Frames | Median | p99 | Maximum | Late frames | Late intervals | Late GPU |
| --- | ---: | ---: | ---: | ---: | ---: | ---: | ---: |
| Lightwell 131 | 5,728 | 6.77 | 8.17 | 9.77 | 0 | 0 | 0 |
| Lightwell 136 | 5,728 | 6.79 | 8.20 | 10.22 | 0 | 0 | 0 |
| Sponza 131 | 5,744 | 11.14 | 13.51 | 15.12 | 0 | 0 | 0 |
| Sponza 136 | 5,744 | 11.17 | 13.63 | 16.14 | 0 | 0 | 0 |

In 136, 16 of 128 startup frames exceeded 16.67 ms. The longest took 56.20 ms for Lightwell and 87.38 ms for Sponza. Lightwell stayed within budget on all 48 cuts. Sponza exceeded it on all 32, with 32 late GPU readings, a median frame time of 21.54 ms and a maximum of 23.26 ms. See [individual runs](../build/core136/NativeRuns.csv). The [earlier intermittent delays](ComponentEvidence.md#native-sample-timing) still need investigation.

## Managed games at 1080p

[MeasureOrbit](../Tools/MeasureOrbit.ps1) ran each configuration three times with hardware tracing, no validation, four ticks per frame and a pipeline cache reused within the group. Switchyard ran 1,080 frames per process. Orbit and Meridian ran 1,200. The first eight frames count as startup. Times in milliseconds measure offscreen work and exclude display latency. Each run checked the player against a headless replay. The [Orbit and Meridian](../build/core136/meters/ActivityFrames02/Summary.csv) and [Switchyard](../build/core136/meters/ActivityYard01/Summary.csv) activity logs had 356 samples, including 315 with active rendering. No simultaneous Cosmic game was detected.

| Game | Steady frames | Median | p99 | Maximum | Late steady | Late startup | Maximum including startup |
| --- | ---: | ---: | ---: | ---: | ---: | ---: | ---: |
| [Orbit](../build/core136/meters/OrbitFrames02/summary.csv) | 3,576 | 7.17 | 8.60 | 10.07 | 0 | 3 | 20.22 |
| [Meridian from source](../build/core136/meters/MeridianFrames02/summary.csv) | 3,576 | 11.46 | 12.85 | 14.02 | 0 | 3 | 34.00 |
| [Meridian from a pack](../build/core136/meters/PackedFrames02/summary.csv) | 3,576 | 11.52 | 12.86 | 14.49 | 0 | 3 | 31.17 |
| [Switchyard from source](../build/core136/meters/YardYard01/summary.csv) | 3,216 | 8.51 | 10.09 | 11.78 | 0 | 0 | 15.73 |
| [Switchyard from a pack](../build/core136/meters/CargoYard01/summary.csv) | 3,216 | 8.57 | 10.13 | 12.41 | 0 | 0 | 15.50 |

In [Orbit and Meridian](../build/core136/meters/Frames02-summary.csv) and [Switchyard](../build/core136/meters/Yard01-summary.csv), all 17,160 steady frame times, submission intervals and GPU readings stayed within 16.67 ms. The [nine late frames](../build/core136/meters/Frames02-late.csv) all occurred during startup. The [player audit](../build/core136/meters/PlayerLate-audit.csv) also covers Relay.

All six Switchyard runs advanced 4,320 fixed ticks, reporting zero dropped ticks, dropped events, retries or managed callback bytes. All ended at world digest `94125ecafc8b73e9`. The p99 scene time was 0.10 ms with source art and 0.09 ms with a pack. This combines several tasks in the player. The game loop in isolation has different costs.

## Relay at 1080p

The [offscreen player](../build/core136/meters/Relay01/settings.json) ran 16 laps at 1920 × 1080 with hardware ray queries, four fixed ticks per rendered frame and validation off. Each lap replayed 828 ticks and checked the final 126 matrices against the headless simulation. All 13,248 ticks completed without a dropped tick, dropped input event, retry or measured allocation in the managed callbacks. Every replay ended at the expected world digest `e1c28f9184922bb9`.

The [frame data](../build/core136/meters/Relay01-summary.csv) separates the first eight frames of each launch from the remaining 199. The table shows steady times in milliseconds. The last column counts readings above 16.67 ms during startup. The different rows can be late on the same frame.

| Metric | Steady samples | Median | p95 | p99 | Maximum | Late steady | Late startup |
| --- | ---: | ---: | ---: | ---: | ---: | ---: | ---: |
| Frame | 3,184 | 4.95 | 6.13 | 6.37 | 7.39 | 0 | 1 |
| Scene | 3,184 | 0.07 | 0.10 | 0.15 | 0.24 | 0 | 0 |
| Submission interval | 3,184 | 4.95 | 6.14 | 6.38 | 7.40 | 0 | 0 |
| GPU | 3,184 | 4.92 | 6.07 | 6.31 | 7.43 | 0 | 0 |

The longest frame including startup took 20.90 ms. [Individual overruns](../build/core136/meters/Relay01-late.csv) include frame numbers and phases. A [separate activity trace](../build/core136/meters/ActivityRelay01/Summary.csv) recorded 62 samples with 29 during rendering and no simultaneous game detected. Other processes reached 12.22% 3D usage. Sampling can miss short overlaps. These results exclude desktop presentation and the time to initialize graphics.
