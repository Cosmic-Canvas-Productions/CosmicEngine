# Shared editing checks

A person and an MCP client can edit one Cosmic Studio project. This report follows a command from a scene revision to the matching viewport. It also covers typing during remote edits, paused playback and opening a second project. The [first Studio report](StudioEvidence.md) describes the earlier clock, document integrity, memory measurements and object hierarchy.

The machine used Windows x64, a Ryzen 7 5700X and an RTX 5070 Ti. The editor tests use a real WPF dispatcher, usually with the window hidden. GPU tests use Vulkan with a 1280 × 720 viewport. The window captures show the layout. They cannot establish latency to the physical monitor.

## Applying multiple edits before a refresh

One editing session can alter labels, structure and components between two consecutive tree refreshes. The old path could reconstruct the entire tree after two independent commands. That made even a short run of creates expensive.

- [The native history](../Engine/Scene/OutlineHistory.cpp) stores up to 128 ranges. A group can append several noncontiguous changes in one revision. If its first range has already expired, the editor asks for the whole outline. The producer uses fixed scratch storage. It composes changes in their original order, then describes the final rows to insert, replace or remove.
- [The window](https://github.com/Cosmic-Canvas-Productions/CosmicEngine/blob/618496d8ef7be5a54ca1d06ffc0bc0d770ba2c1d/Studio/Editor/OutlinePatch.cs) fetches only the new rows on the incremental path. It updates parent links, ID lookup and the virtual list. [The hierarchy check](../build/core137/logs/auditranges4.log) compared 8,311 edits against independent reads. It observed 2,861 ranges, 2,246 parent changes and 616 batches of metadata. It validated 76,558 visible row bindings. The test recorded 767 patches and six full scans.
- The [native tests](../Tests/SceneSession.cpp) include multi-range updates, changes that cancel before refresh, overflow and sparse references after deletion. Earlier [Release](../build/core137/logs/testReleasecpu6.log), [Debug](../build/core137/logs/testDebugcpu1.log) and [AddressSanitizer](../build/core137/logs/testReleaseasan2.log) runs passed all 17 CPU tests.

[The study](https://github.com/Cosmic-Canvas-Productions/CosmicEngine/blob/618496d8ef7be5a54ca1d06ffc0bc0d770ba2c1d/Tests/Managed/StudioChecks/BurstStudy.cs) adds transform objects to four Orbit objects. Only the four initial objects had game content. The larger counts exercise the hierarchy and transform system. A separate command worker uses the same scene service as MCP. It delivers each group between two refreshes. A reader samples dispatcher and command waits. Short waits can fall between samples.

### What the measurements include

The next four tables use an explicit refresh so the first pair isolates editing and layout and the second adds a matching rendered image. They omit the wait until Studio schedules its next refresh, JSON and the interprocess transport. The initial comparison used 12 measured cycles of 18 operations per size without graphics and eight cycles with graphics. Samples include garbage collections. Total process memory, driver work and bytes allocated by other threads are outside the UI allocation column.

### 65,540 objects with window layout

The [earlier run](../build/core137/Burst8/Summary.csv) and [updated run](../build/core137/Burst9/Summary.csv) record time through the window layout update. Times are medians in milliseconds. The allocation columns show median managed KiB on the UI thread.

| Group | Earlier ms | Updated ms | Update maximum ms | Earlier KiB | Updated KiB |
| --- | ---: | ---: | ---: | ---: | ---: |
| 32 children | 71.69 | 8.15 | 11.00 | 9690.72 | 477.55 |
| 16 parent changes | 22.07 | 5.40 | 7.43 | 9662.08 | 230.65 |
| 8 creates, names and parent changes | 23.42 | 6.88 | 11.46 | 9684.35 | 270.59 |
| Remove 9 scattered rows | 32.98 | 8.89 | 10.39 | 9602.34 | 284.54 |
| Undo scattered removal | 32.72 | 8.94 | 13.98 | 9599.06 | 285.30 |
| 96 objects in one batch | 6.71 | 8.04 | 10.97 | 476.05 | 479.83 |
| 96 separate creates | 72.45 | 9.37 | 11.64 | 9694.64 | 479.66 |
| 96 undos | 21.58 | 6.56 | 9.30 | 9626.14 | 412.80 |

Whole-tree reloads during the measured groups fell from 108 to 0. The maximum [sampled command wait](../build/core137/Burst9/Waiting.csv) was 9.18 ms, compared with [the earlier](../build/core137/Burst8/Waiting.csv) 100.20 ms. The longest observed dispatcher wait was 40.70 ms. Generation 2 collection counts went from 54 to 1.

### 262,020 objects with window layout

The [earlier run](../build/core137/Burst11/Summary.csv) and [updated run](../build/core137/Burst10/Summary.csv) record time through the window layout update. Times are medians in milliseconds. The allocation columns show median managed KiB on the UI thread.

| Group | Earlier ms | Updated ms | Update maximum ms | Earlier KiB | Updated KiB |
| --- | ---: | ---: | ---: | ---: | ---: |
| 32 children | 118.32 | 7.70 | 12.08 | 35520.87 | 489.20 |
| 16 parent changes | 56.25 | 9.13 | 13.07 | 35491.57 | 241.84 |
| 8 creates, names and parent changes | 57.94 | 10.32 | 13.39 | 35516.23 | 281.82 |
| Remove 9 scattered rows | 86.71 | 19.23 | 22.93 | 35424.81 | 284.66 |
| Undo scattered removal | 98.10 | 20.51 | 28.73 | 35420.62 | 285.42 |
| 96 objects in one batch | 6.58 | 7.25 | 12.02 | 488.72 | 490.84 |
| 96 separate creates | 107.01 | 8.72 | 12.73 | 35521.31 | 491.18 |
| 96 undos | 48.90 | 5.76 | 8.55 | 35446.95 | 412.84 |

Whole-tree reloads during the measured groups fell from 108 to 0. The maximum [sampled command wait](../build/core137/Burst10/Waiting.csv) was 13.63 ms, compared with [the earlier](../build/core137/Burst11/Waiting.csv) 145.36 ms. The longest observed dispatcher wait was 25.27 ms. Generation 2 collection counts went from 57 to 1.

### 65,540 objects with the Vulkan viewport

The [earlier run](../build/core137/Burst12/Summary.csv) and [updated run](../build/core137/Burst13/Summary.csv) record time through delivery of the matching image and an idle dispatcher. Times are medians in milliseconds. The allocation columns show median managed KiB on the UI thread.

| Group | Earlier ms | Updated ms | Update maximum ms | Earlier KiB | Updated KiB |
| --- | ---: | ---: | ---: | ---: | ---: |
| 32 children | 79.71 | 16.01 | 16.50 | 9695.66 | 484.38 |
| 16 parent changes | 33.28 | 15.61 | 16.69 | 9666.99 | 237.95 |
| 8 creates, names and parent changes | 22.92 | 15.70 | 16.73 | 9688.84 | 277.55 |
| Remove 9 scattered rows | 38.74 | 15.85 | 16.81 | 9606.91 | 290.52 |
| Undo scattered removal | 36.38 | 15.98 | 17.11 | 9603.99 | 291.29 |
| 96 objects in one batch | 12.05 | 15.22 | 83.95 | 483.01 | 485.98 |
| 96 separate creates | 76.83 | 15.47 | 16.60 | 9699.23 | 486.28 |
| 96 undos | 39.77 | 15.95 | 16.28 | 9630.39 | 419.47 |

Whole-tree reloads during the measured groups fell from 72 to 0. The maximum [sampled command wait](../build/core137/Burst13/Waiting.csv) was 76.93 ms, compared with [the earlier](../build/core137/Burst12/Waiting.csv) 92.24 ms. The longest observed dispatcher wait was 79.55 ms. Generation 2 collection counts went from 36 to 1.

### 262,020 objects with the Vulkan viewport

The [earlier run](../build/core137/Burst15/Summary.csv) and [updated run](../build/core137/Burst14/Summary.csv) record time through delivery of the matching image and an idle dispatcher. Times are medians in milliseconds. The allocation columns show median managed KiB on the UI thread.

| Group | Earlier ms | Updated ms | Update maximum ms | Earlier KiB | Updated KiB |
| --- | ---: | ---: | ---: | ---: | ---: |
| 32 children | 138.58 | 17.84 | 18.33 | 35526.22 | 494.55 |
| 16 parent changes | 70.69 | 15.65 | 17.12 | 35497.17 | 246.86 |
| 8 creates, names and parent changes | 66.57 | 16.13 | 18.07 | 35522.10 | 282.41 |
| Remove 9 scattered rows | 102.67 | 22.11 | 24.59 | 35431.26 | 280.29 |
| Undo scattered removal | 110.96 | 24.68 | 30.72 | 35425.86 | 281.01 |
| 96 objects in one batch | 14.35 | 14.96 | 18.75 | 495.68 | 497.16 |
| 96 separate creates | 132.41 | 15.82 | 18.74 | 35527.45 | 496.94 |
| 96 undos | 75.41 | 13.70 | 16.82 | 35451.90 | 417.91 |

Whole-tree reloads during the measured groups fell from 72 to 0. The maximum [sampled command wait](../build/core137/Burst14/Waiting.csv) was 21.74 ms, compared with [the earlier](../build/core137/Burst15/Waiting.csv) 166.77 ms. The longest observed dispatcher wait was 23.22 ms. Generation 2 collection counts went from 36 to 1.

## Waiting for a matching view

Studio now [signals the dispatcher](https://github.com/Cosmic-Canvas-Productions/CosmicEngine/blob/618496d8ef7be5a54ca1d06ffc0bc0d770ba2c1d/Studio/Editor/Shell.xaml.cs) when the command service changes state, a camera moves or the renderer publishes an image. Pending requests share a single queued refresh. If a command still holds the scene gate, a short retry lets the dispatcher continue accepting input. A 125 ms timer remains for housekeeping.

The following run used both the graphics and command workers. The study sent ordinary edits and waited until the matching revision reached the window and the dispatcher became idle. The test did not explicitly trigger a refresh. It measured ten cycles per size, in milliseconds. Nearest-rank p95 equals the maximum for ten samples. The middle column isolates the new tree algorithm with the earlier timer.

### 65,540 objects, including the wait to refresh

| Work | [Initial timer](../build/core137/Burst23/Summary.csv) | [Tree changes](../build/core137/Burst19/Summary.csv) | [With notifications](../build/core137/Burst18/Summary.csv) | p95 with notifications | Worst with notifications |
| --- | ---: | ---: | ---: | ---: | ---: |
| Single create | 11.89 | 12.83 | 4.78 | 6.69 | 6.69 |
| Rename | 14.54 | 14.63 | 3.06 | 5.36 | 5.36 |
| Move 16 | 36.52 | 17.66 | 6.78 | 10.64 | 10.64 |
| Names, moves and new objects | 32.45 | 17.03 | 8.08 | 10.32 | 10.32 |
| Remove 9 scattered rows | 34.51 | 16.94 | 8.40 | 12.31 | 12.31 |
| 96 in one command | 14.09 | 18.38 | 9.66 | 91.90 | 91.90 |
| 96 commands | 91.00 | 18.44 | 9.87 | 12.44 | 12.44 |
| 96 undos | 27.14 | 13.72 | 7.42 | 9.49 | 9.49 |

### 262,020 objects, including the wait to refresh

| Work | [Initial timer](../build/core137/Burst22/Summary.csv) | [Tree changes](../build/core137/Burst20/Summary.csv) | [With notifications](../build/core137/Burst21/Summary.csv) | p95 with notifications | Worst with notifications |
| --- | ---: | ---: | ---: | ---: | ---: |
| Single create | 12.30 | 13.85 | 5.92 | 9.89 | 9.89 |
| Rename | 14.93 | 14.12 | 2.92 | 3.50 | 3.50 |
| Move 16 | 73.08 | 21.35 | 8.82 | 12.97 | 12.97 |
| Names, moves and new objects | 63.38 | 19.31 | 12.73 | 16.83 | 16.83 |
| Remove 9 scattered rows | 101.02 | 33.28 | 23.13 | 28.09 | 28.09 |
| 96 in one command | 17.88 | 13.68 | 11.20 | 74.19 | 74.19 |
| 96 commands | 136.47 | 18.48 | 10.91 | 14.04 | 14.04 |
| 96 undos | 67.24 | 12.48 | 8.04 | 18.45 | 18.45 |

Median time improved on the repeated commands. A single batch of 96 still took as long as 91.90 ms on the smaller scene and 74.19 ms on the larger one. A [longer run](../build/core137/Burst24/Bursts.json) and its [second scene](../build/core137/Burst25/Bursts.json) had six waits above 50 ms across 864 groups. The recorded garbage collection pauses were shorter than these waits.

## Inspector stalls and editing

A separate instrumented build timed each phase of a refresh. Five delays of 52.69 to 61.89 ms occurred inside text assignment. The [phase data](../build/core137/Burst29/UiTimes.csv) showed 1.5 to 2.7 million UI thread cycles during those assignments. [Sampled stacks](../build/core137/Timeline31.tsv) from another run showed WPF's text services entering a dispatcher wait while responding to an editor update. The trace used [EventPipe](https://learn.microsoft.com/en-us/dotnet/core/diagnostics/eventpipe). Builds and other tests were active during diagnosis. Those traces locate the delay and are excluded from the following comparison.

An [inspector value](https://github.com/Cosmic-Canvas-Productions/CosmicEngine/blob/618496d8ef7be5a54ca1d06ffc0bc0d770ba2c1d/Studio/Editor/InspectorValue.cs) now displays a label until the user, keyboard focus or an accessibility client activates the text control. Inactive fields can track remote edits without writing into a text editor. The active field keeps native text input. Selecting another object resets the field’s text history. [The input check](../build/core137/logs/auditfields1.log) covered Unicode, focus, cancellation, command undo, accessibility, repeated selection and 256 remote updates.

For the repeat comparison both versions used notifications. The order was old then new for the smaller scene and new then old for the larger scene. It included 24 cycles per size with 18 groups each. Across all 1,728 groups, the earlier 50 ms delays did not recur in **either** version. The worst times for the active text controls were 29.88 and 28.92 ms. The revised inspector recorded 20.30 and 28.10 ms. Some larger-scene medians increased by up to 1.46 ms among the operations below. This run supports the reduced allocation figures for those operations. It cannot establish how frequently the earlier text service waits recur in a busy session.

### 65,540 objects in the inspector comparison

The [earlier run](../build/core137/Burst33/Summary.csv) and [updated run](../build/core137/Burst34/Summary.csv) record time through delivery of the matching image and an idle dispatcher. Times are medians in milliseconds. The allocation columns show median managed KiB on the UI thread.

| Group | Earlier ms | Updated ms | Update maximum ms | Earlier KiB | Updated KiB |
| --- | ---: | ---: | ---: | ---: | ---: |
| 32 children | 7.83 | 8.13 | 11.45 | 482.87 | 478.84 |
| 16 parent changes | 5.98 | 5.85 | 7.40 | 234.83 | 232.79 |
| 8 creates, names and parent changes | 7.10 | 6.90 | 8.47 | 273.88 | 267.47 |
| Remove 9 scattered rows | 7.89 | 7.59 | 10.34 | 284.60 | 279.15 |
| Undo scattered removal | 8.39 | 8.17 | 13.48 | 285.78 | 278.73 |
| 96 objects in one batch | 7.57 | 7.71 | 10.23 | 484.98 | 480.16 |
| 96 separate creates | 8.08 | 8.20 | 15.70 | 488.83 | 483.23 |
| 96 undos | 5.43 | 5.78 | 9.52 | 417.07 | 416.29 |

Neither run reloaded the tree. The maximum [sampled command wait](../build/core137/Burst34/Waiting.csv) was 6.39 ms, compared with [the earlier](../build/core137/Burst33/Waiting.csv) 25.32 ms. The longest observed dispatcher wait was 19.76 ms. Each run recorded one generation 2 collection.

### 262,020 objects in the inspector comparison

The [earlier run](../build/core137/Burst36/Summary.csv) and [updated run](../build/core137/Burst35/Summary.csv) record time through delivery of the matching image and an idle dispatcher. Times are medians in milliseconds. The allocation columns show median managed KiB on the UI thread.

| Group | Earlier ms | Updated ms | Update maximum ms | Earlier KiB | Updated KiB |
| --- | ---: | ---: | ---: | ---: | ---: |
| 32 children | 10.43 | 10.93 | 13.59 | 493.44 | 490.05 |
| 16 parent changes | 9.07 | 9.21 | 10.64 | 244.38 | 243.66 |
| 8 creates, names and parent changes | 12.00 | 12.39 | 24.32 | 281.99 | 278.93 |
| Remove 9 scattered rows | 20.84 | 21.87 | 26.69 | 279.50 | 279.27 |
| Undo scattered removal | 21.20 | 22.66 | 28.10 | 279.09 | 278.85 |
| 96 objects in one batch | 9.57 | 10.10 | 13.23 | 494.55 | 491.47 |
| 96 separate creates | 9.93 | 10.26 | 21.54 | 499.27 | 496.29 |
| 96 undos | 7.23 | 7.21 | 14.62 | 416.34 | 416.10 |

Neither run reloaded the tree. The maximum [sampled command wait](../build/core137/Burst35/Waiting.csv) was 11.57 ms, compared with [the earlier](../build/core137/Burst36/Waiting.csv) 20.88 ms. The longest observed dispatcher wait was 23.61 ms. Each run recorded one generation 2 collection.

## From a command to a viewport over MCP

The [client](../Tests/Managed/StudioChecks/TransportStudy.cs) ran against the 126-object Relay scene in a separate process. Each of three versions ran two sessions of 462 calls. After three warm-up cycles in each session, it measured 96 cycles per version. It checked the selected ID, revision, view token, saved state and center pick against expected values. In every cycle the old token was rejected after a rename. A read after undo had to match a second read byte for byte.

[The raw sessions](../build/core137/Round12/RoundTrips.json) record executable hashes and per-cycle values. The [summary](../build/core137/ClientTimes.csv) pools cycles within each version. Times are end to end in milliseconds, including the transport, conversion and hashing by the client when it received a PNG. A preliminary comparison exercised the original timer and the new notifications. The last two columns of medians come from a later four-session comparison in opposite orders halfway through. Run-to-run variation matters, especially for submillisecond work.

| Operation | Timer median | Notification median | Updated PNG median | Updated p95 | Updated maximum |
| --- | ---: | ---: | ---: | ---: | ---: |
| Query state | 0.62 | 0.63 | 0.73 | 1.13 | 1.36 |
| Pick at the center | 30.31 | 3.93 | 3.98 | 4.93 | 5.50 |
| Rename and pick | 61.96 | 16.46 | 16.81 | 23.02 | 31.35 |
| Undo and read image | 120.15 | 95.99 | 74.96 | 108.12 | 116.85 |
| Read same image again | 90.66 | 84.45 | 29.75 | 61.13 | 70.97 |
| PNG size in bytes | 837,922 | 837,922 | 831,806 | 835,358 | 836,465 |

- [A pending viewport read](https://github.com/Cosmic-Canvas-Productions/CosmicEngine/blob/618496d8ef7be5a54ca1d06ffc0bc0d770ba2c1d/Studio/Editor/StudioCommands.cs) waits for the matching presentation, rechecks both tokens and reports cancellation, stale requests or a failed renderer. Only one reader can wait for an image at a time. [Contended reads](../build/core137/logs/auditreaders2.log) covered cancellation, token changes and closing a window.
- [The image writer](https://github.com/Cosmic-Canvas-Productions/CosmicEngine/blob/618496d8ef7be5a54ca1d06ffc0bc0d770ba2c1d/Studio/Editor/ViewportPng.cs) chooses a predictor on a small sample of each scanline and uses [ZLibStream](https://learn.microsoft.com/en-us/dotnet/api/system.io.compression.zlibstream?view=net-10.0) for [PNG](https://www.w3.org/TR/png-3/) compression. Studio keeps one encoding of the current image. A newer presentation invalidates it, including when a previous encoder is still running. Each reply includes the current metadata. The encoded bytes can change between encoders even when pixels are identical.
- [The codec tests](../build/core137/logs/auditpng2.log) exercised 47 images with independent checksums, scalar and vector paths, and an independent Windows decoder. All 5,928,805 pixels matched. Images from [Relay](../build/core137/logs/auditcompare1.log), [Orbit](../build/core137/logs/auditmatched1Orbit.log), [Meridian](../build/core137/logs/auditmatched1Meridian.log) and [Switchyard](../build/core137/logs/auditmatched1Switchyard.log) also matched the earlier encoder at all 24 test views.

An unchanged view still took nearly 30 ms at the median. Requesting status, object data or a pick is cheaper than asking for repeated images. A new picture after undo took about 75 ms at the median and exceeded 100 ms at the 95th percentile.

## Keeping a person’s unfinished edits

[The inspector](https://github.com/Cosmic-Canvas-Productions/CosmicEngine/blob/618496d8ef7be5a54ca1d06ffc0bc0d770ba2c1d/Studio/Editor/InspectorDrafts.cs) retains the original object ID, baseline and dirty sections in the window. Selecting another object, including via MCP, leaves unfinished values attached to the original object. An agent sees the target ID and number of pending sections in `studio_status`. Typed values stay private. A scene save and Play use only committed values.

On Apply, the editor compares each edited field with the latest object. Independent changes can merge. Changes to the same value prompt a review. The editor releases the command gate before a dialog, then checks the input and scene revision again before writing. Undo can restore a deleted target. A pending edit also protects against accidental scene replacement. This is a local draft, with no crash recovery for fields the user has yet to apply.

[The 202-call test](../build/core138/logs/auditdrafts7.log) intentionally caused validation errors, removed a script and camera, deleted an edited object and issued another edit during a conflict dialog. The test checked the [pinned fields](../build/core138/Draft7/Pinned.png), [Play state](../build/core138/Draft7/Playing.png) and [resolved state](../build/core138/Draft7/Resolved.png) in a real window. The extra command for driving inspector controls exists only in [the test host](https://github.com/Cosmic-Canvas-Productions/CosmicEngine/blob/618496d8ef7be5a54ca1d06ffc0bc0d770ba2c1d/Tests/Managed/StudioChecks/DraftTests.cs).

## Reading paused games

The first package comparison matched 20 of 21 views. The fan angle was correct at 105 degrees, but the image varied when Studio displayed an earlier tick before the last step. The [viewport host](../Studio/Viewport/Viewport.cpp) now resets lighting history for a paused snapshot. A read also requires the exact requested simulation stamp. This work applies to paused captures in Studio.

[The project test](../build/core138/logs/auditcadence2.log) compared a [direct step](../build/core138/Cadence2/Updated.png), a [delayed one](../build/core138/Cadence2/Delayed.png) and [two separate steps](../build/core138/Cadence2/Split.png). All three matched. [The sample test](../Tests/Managed/StudioChecks/AgentTests.cs) also checks the game state and the image at tick 180 with and without a visible stop at tick 60. Switchyard starts the simulation with the dispatch action pressed so the test observes a real change in gameplay. [The package comparison](../build/core138/Sequence3.csv) then matched all 21 views.

## Opening a second project

The previous implementation could write the Vulkan pipeline file only after closing the first window. A project created from that window could also use a different cache. Now [the Studio path](../Engine/Renderer/Vulkan/Renderer.cpp) can publish a [pipeline snapshot](https://docs.vulkan.org/refpages/latest/refpages/source/vkGetPipelineCacheData.html) after its first successful frame and retain the shutdown save. The [file writer](../Engine/Renderer/Vulkan/PipelineCache.cpp) skips identical data. Studio can [reuse it](https://docs.vulkan.org/refpages/latest/refpages/source/VkPipelineCacheCreateInfo.html) in a second window. The kit supplies an explicit directory. A privately configured project keeps its private cache by default. Launching another project carries over only an explicitly chosen cache, with no inherited MCP authoring or save permissions.

A separate change lets [Vulkan preparation](https://github.com/Cosmic-Canvas-Productions/CosmicEngine/blob/618496d8ef7be5a54ca1d06ffc0bc0d770ba2c1d/Studio/Editor/RenderWorker.cs) run during [the SDK build](https://github.com/Cosmic-Canvas-Productions/CosmicEngine/blob/618496d8ef7be5a54ca1d06ffc0bc0d770ba2c1d/Studio/Editor/Program.cs). Studio shows progress while opening a project. Startup enables commands and exposes the MCP service only after the project is ready.

[The fault test](../build/core139/Launch3/Startup.json) kept an initial Relay instance open. It created a 94-object Desk fan, reopened the project, opened Relay again, damaged a cache file, deliberately broke a script and tested a path blocked by a regular file. It checked the cache envelope, preserved unrelated data and compared both game images with the originals. [Canceling a compile](../build/core139/logs/auditcancel1.log) exercised the dispatcher while the compiler held its lease, then verified the sources, scene, release of the lease and a clean rebuild.

[The startup study](../Tests/Managed/StudioChecks/StartupTests.cs) rotated three versions through all six possible orders. Each trial used its own new pipeline directory and four processes, keeping the initial one open. The private configuration uses the earlier application. The shared configuration publishes at first frame and keeps one directory. The third additionally overlaps loading and compilation. The operating system, compiler and graphics driver could retain internal caches between trials.

The [72 launch times](../build/core139/LaunchTimes.csv) and [summary](../build/core139/LaunchSummary.csv) measure elapsed seconds in the table from before process start until the MCP client has the image bytes. This includes a real WPF window, Vulkan validation, the check harness and transport. Each median uses six observations. The same two images appeared in all runs, one per scene.

| Window | Private median | Shared median | Shared and overlapped median | Range with overlap |
| --- | ---: | ---: | ---: | ---: |
| First Relay, new cache folder | 14.04 | 14.36 | 14.34 | 14.08–15.87 |
| New fan project, compile | 17.41 | 6.17 | 4.27 | 4.21–4.34 |
| Reopen the fan | 2.64 | 2.65 | 2.36 | 2.32–2.41 |
| New Relay process | 2.69 | 2.58 | 2.59 | 2.55–2.67 |

The shared file was available before the initial Relay window closed in all 12 trials using the newer cache path. Starting a new project benefitted most. The median time to the first Relay image rose by 0.30 seconds. The first client connection to a new fan also took longer, from 3.82 to 4.15 seconds at the median. Opening a second Relay process was already fast in the earlier version despite no file in the application cache. These figures cannot isolate the effect of driver caches or predict first use on a different GPU.

## Continuous gameplay inside Studio

For each game the viewport trace recorded 630 presentations in the hidden editor. The first 30 intervals were excluded from the steady statistics. Interval is time between images available to the window. Work is the time recorded for the rendering worker. The timer targets 60 presentations and 120 simulation steps per second.

| Game | Ready per second | Interval p99, ms | Worst interval, ms | Intervals over 16.67 ms | Worker p99, ms | Most ticks behind |
| --- | ---: | ---: | ---: | ---: | ---: | ---: |
| [Orbit](../build/core139/Frames1/Orbit/Frames.csv) | 60.00 | 17.99 | 19.27 | 255 | 5.51 | 0 |
| [Meridian](../build/core139/Frames1/Meridian/Frames.csv) | 60.00 | 22.35 | 23.01 | 278 | 13.14 | 1 |
| [Relay](../build/core139/Frames1/Relay/Frames.csv) | 60.00 | 18.06 | 19.23 | 303 | 5.41 | 0 |
| [Switchyard](../build/core139/Frames1/Switchyard/Frames.csv) | 59.99 | 18.30 | 21.86 | 299 | 10.61 | 1 |

All four runs reported zero dropped simulation time. The 60 Hz average hides short and long intervals around the 16.67 ms target. Of the 2,400 steady intervals, 1,135 exceeded the exact 60 Hz period. None exceeded 25 ms. The first image after Play took 66 to 147 ms.

## Script and edit measurements

[MeasureFields.ps1](../Tools/MeasureFields.ps1) ran five versions of an 8,192-script scene with 65,536 transforms. Each moving parent has six children and a stationary anchor outside its subtree. The test checks the end of each group and the anchor. Only the transform update uses worker threads. The C# script callbacks run sequentially. There is no physics, rendering or network activity in these measurements.

Four separate processes alternated traversal order. After 48 warmup ticks each combination ran 1,200 timed ticks per process. The table shows milliseconds for each [pool of 4,800 ticks](../build/core139/Fields1/simulation.csv).

| Component values | 1 worker median | 1 worker p99 | 1 worker maximum | 4 workers median | 4 workers p99 | 4 workers maximum |
| --- | ---: | ---: | ---: | ---: | ---: | ---: |
| Script defaults | 1.16 | 1.89 | 2.58 | 0.81 | 1.31 | 5.82 |
| Overridden values | 1.15 | 1.74 | 2.24 | 0.81 | 1.20 | 1.57 |
| One shared target | 1.17 | 1.83 | 3.01 | 0.82 | 1.26 | 1.76 |
| Individual targets | 1.25 | 2.16 | 3.17 | 0.89 | 1.34 | 1.97 |
| Links between scripts | 1.16 | 1.73 | 2.33 | 0.82 | 1.38 | 2.12 |

All 48,000 timed ticks met 8.33 ms. The longest took 5.82 ms. During the timed ticks the test recorded zero managed bytes allocated on the calling thread or in a callback and no garbage collections. Opening a scene and starting play are separate costs. Across the ten combinations the median start took 8.82 to 20.44 ms and allocated 524,312 to 542,752 managed bytes.

The [authoring trial](../build/core139/Fields1/authoring.csv) alternated the gain on 1,024 scripts in reverse order. A group is one undoable command. Submitting them separately creates 1,024 commands. In 64 trials the separate calls took a median 3.126 ms. For 8,192 groups the median was 0.353 ms, p99 was 0.623 ms and the slowest took 4.18 ms. Median undo and redo took 0.013 and 0.013 ms. Every one of 256 extra groups with an invalid last entry failed without applying earlier entries.

After warming the command buffers, submission, undo and redo used zero managed bytes on the measured thread. The [private memory readings](../build/core139/Fields1/memory.csv) every 32 groups peaked at 99.75 MiB. They can miss brief peaks. [These tests](../build/core139/logs/fieldMeter1.log) cover local project calls. The MCP client, protocol, server and native memory use have separate costs.

## Native gameplay loop

The [Switchyard probe](../build/core139/Probe04.csv) ran four warmup rounds and 512 measured rounds inside the native game module. The 469,504 measured updates took 1.0 µs at the median, 1.9 µs at the 99th percentile and 172.8 µs at the maximum. No call to the Flecs allocation hooks or C++ allocation operators was recorded during these updates. This isolates the four-cart gameplay loop. The [longer integrated study](SwitchyardEvidence.md#from-c-through-the-scene-graph) includes managed dispatch and scene transforms.

## Native games at 1080p

In the [first comparison](../build/core139/Measured1/Games/summary.csv) and [second comparison](../build/core139/Measured2/Games/summary.csv), 32 processes ran 730 frames each, alternating between milestones 136 and 139. Both native executables changed. See the [binary identities](../build/core139/NativeIdentities.csv). The [first](../build/core139/Measured1/Games/captures.csv) and [second](../build/core139/Measured2/Games/captures.csv) capture sets matched.

Activity counters covered every launch. The [first](../build/core139/Measured1/Coverage.csv) and [second](../build/core139/Measured2/Coverage.csv) series recorded 480 samples with no simultaneous Cosmic games detected. Other processes can still compete for time between readings. Each launch contributes eight startup frames. The remaining frames include six camera changes in Lightwell or four in Sponza. The table gives [pooled steady times](../build/core139/NativeTimings.csv) in milliseconds, excluding both startup and cuts. All p99 values use nearest rank.

| Game | Frames | Median | p99 | Maximum | Late frames | Late intervals | Late GPU |
| --- | ---: | ---: | ---: | ---: | ---: | ---: | ---: |
| Lightwell 136 | 5,728 | 6.72 | 8.21 | 9.85 | 0 | 0 | 0 |
| Lightwell 139 | 5,728 | 6.72 | 8.20 | 10.57 | 0 | 0 | 0 |
| Sponza 136 | 5,744 | 11.15 | 13.38 | 14.34 | 0 | 0 | 0 |
| Sponza 139 | 5,744 | 11.14 | 13.57 | 14.93 | 0 | 0 | 0 |

In 139, 17 of 128 startup frames exceeded 16.67 ms. The longest took 44.76 ms for Lightwell and 83.20 ms for Sponza. All 48 Lightwell cuts met the budget. All 32 Sponza cuts exceeded it, with 32 late GPU readings, a median frame time of 21.45 ms and a maximum of 23.55 ms. See [individual runs](../build/core139/NativeRuns.csv). The [earlier intermittent delays](ComponentEvidence.md#native-sample-timing) still need investigation.

## Managed games at 1080p

[MeasureOrbit](../Tools/MeasureOrbit.ps1) ran each configuration three times with hardware tracing, no validation, four ticks per frame and a pipeline cache reused within the group. Switchyard ran 1,080 frames per process. Orbit and Meridian ran 1,200. The first eight frames count as startup. Times in milliseconds measure offscreen work and exclude display latency. Each run checked the player against a headless replay. The [Orbit and Meridian](../build/core139/meters/ActivityFrames02/Summary.csv) and [Switchyard](../build/core139/meters/ActivityYard01/Summary.csv) activity logs had 354 samples, including 314 with active rendering. No simultaneous Cosmic game was detected.

| Game | Steady frames | Median | p99 | Maximum | Late steady | Late startup | Maximum including startup |
| --- | ---: | ---: | ---: | ---: | ---: | ---: | ---: |
| [Orbit](../build/core139/meters/OrbitFrames02/summary.csv) | 3,576 | 7.10 | 8.48 | 14.58 | 0 | 3 | 18.08 |
| [Meridian from source](../build/core139/meters/MeridianFrames02/summary.csv) | 3,576 | 11.47 | 12.86 | 14.41 | 0 | 3 | 31.18 |
| [Meridian from a pack](../build/core139/meters/PackedFrames02/summary.csv) | 3,576 | 11.49 | 12.93 | 13.97 | 0 | 3 | 29.15 |
| [Switchyard from source](../build/core139/meters/YardYard01/summary.csv) | 3,216 | 8.52 | 10.25 | 11.80 | 0 | 0 | 15.67 |
| [Switchyard from a pack](../build/core139/meters/CargoYard01/summary.csv) | 3,216 | 8.58 | 10.16 | 11.70 | 0 | 0 | 15.51 |

Across [Orbit and Meridian](../build/core139/meters/Frames02-summary.csv) and [Switchyard](../build/core139/meters/Yard01-summary.csv), all 17,160 steady frames, submission intervals and GPU readings met 16.67 ms. Nine frames exceeded the budget during [Orbit and Meridian startup](../build/core139/meters/Frames02-late.csv). See the [audit of all six player configurations](../build/core139/meters/PlayerLate-audit.csv).

All six Switchyard runs advanced 4,320 fixed ticks, reporting zero dropped ticks, dropped events, retries or managed callback bytes. All ended at world digest `94125ecafc8b73e9`. The p99 scene time was 0.10 ms with source art and 0.09 ms with a pack. This combines several tasks in the player. The game loop in isolation has different costs.

## Relay at 1080p

The [offscreen player](../build/core139/meters/Relay01/settings.json) ran 16 laps at 1920 × 1080 with hardware ray queries, four fixed ticks per rendered frame and validation off. Each lap replayed 828 ticks and checked the final 126 matrices against the headless simulation. All 13,248 ticks completed without a dropped tick, dropped input event, retry or measured allocation in the managed callbacks. Every replay ended at the expected world digest `e1c28f9184922bb9`.

The [frame data](../build/core139/meters/Relay01-summary.csv) separates the first eight frames of each launch from the remaining 199. The table shows steady times in milliseconds. The last column counts readings above 16.67 ms during startup. The different rows can be late on the same frame.

| Metric | Steady samples | Median | p95 | p99 | Maximum | Late steady | Late startup |
| --- | ---: | ---: | ---: | ---: | ---: | ---: | ---: |
| Frame | 3,184 | 4.94 | 6.10 | 6.37 | 7.62 | 0 | 0 |
| Scene | 3,184 | 0.07 | 0.11 | 0.15 | 0.33 | 0 | 0 |
| Submission interval | 3,184 | 4.94 | 6.10 | 6.37 | 7.62 | 0 | 0 |
| GPU | 3,184 | 4.92 | 6.04 | 6.33 | 7.56 | 0 | 0 |

The longest frame including startup took 15.59 ms. A [separate activity trace](../build/core139/meters/ActivityRelay01/Summary.csv) recorded 61 samples with 28 during rendering and no simultaneous game detected. Other processes reached 11.00% 3D usage. Sampling can miss short overlaps. These results exclude desktop presentation and the time to initialize graphics.
