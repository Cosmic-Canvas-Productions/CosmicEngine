# Scene settings, scripting and large hierarchies

These tests cover the local Windows development build and the changes that led to it. For the operating instructions, use the [physics panel](ScenePhysics.md#scene-physics-settings) and the [script migration example](ScriptComponents.md#change-a-saved-field). The [progress report](OverallProgress.md) tracks wider engine coverage and release limits.

## Measuring a large branch

Fitting a collider around 262,112 scattered objects after moving a child took **35.69 ms in the direct implementation and 0.45 ms with the index** at the median. On the first query the indexed implementation still scans the branch. The median for that scan in this case was 4.77 ms. See [the four-way comparison](ScenePhysicsEvidence.md#fitting-boxes-in-large-hierarchies) for the 167,936 samples, layouts, memory use, slow paths and other operations. Performance depends on the view, spatial distribution, edits and worker budget.

A branch of at least 8,192 mesh instances becomes eligible for a cached index after the first fit. On a subsequent distinct query, the [index](../Engine/Scene/VisualBoundsIndex.hpp) partitions objects into cells with blocks of up to 128 instances. It first evaluates blocks containing the previous extremes. It visits another block when the conservative bounds could change the result. Projections retain double precision until the outward conversion to float. Translating an earlier result is allowed only if both ends of a conservative uncertainty interval round to the same output value. Ambiguous cases take the exact path.

- [Tests on mixed geometry](../Tests/SceneBounds.cpp) compare the result against a direct scan for every orientation. They exercise tiny and distant pivots, missing meshes, version changes, sparse movement and undo. The [allocation checks](../Tests/ScriptAllocations.cpp) use the session’s tracked memory resource.
- [Partition tests](../Tests/SceneBounds.cpp) compare one, two, four and eight workers on 65,539 objects, including partial trees, empty segments and changed revisions. Reusing an old partition after a structural change fails. The application allows up to four workers for this index. The editor releases the team when starting play.
- The [hierarchy check](../build/core150/logs/auditpanel5.log) inspects the actual row in the viewport. Creating a [physics parent](../build/core150/Panel5/Grouped.png) previously left the selected row outside the visible area. The check now clears a filter hiding the parent, undoes and redoes the edit, and changes selection several times in one dispatcher turn. A separate rename preserves the scroll position chosen by the operator.

## Upgrading C# values

The [native migration pass](../Engine/Scene/ScriptSchema.cpp) stages changes for live components and records on both sides of the undo cursor. It checks compatibility and history size before switching to the new program. A field rename with a stable ID and type leaves its serialized representation unchanged. A change to an ID or type requires an explicit declaration. The [native tests](../Tests/SceneMigrations.cpp) check saved positions inside a history, removal and restoration, conversion errors, references, invalid aliases and value conflicts. The [allocation tests](../Tests/ScriptAllocations.cpp) also cover interrupted upgrades.

The [inspector test](../build/core152/logs/auditedit2.log) saved a speed of 60, changed it to 85 and undid the edit. After rebuilding with a new field ID, the current override and redo value still worked. A save under a new name left the original file unchanged. Reopening the older file upgraded it in memory and restored the prompt to save.

In a [163-call Studio session](../build/core152/logs/auditagent3.log), a proposed conversion from float to integer failed on the value 105.5 in redo even though the current value would have converted exactly. Replacing that history branch with 105 allowed the build. The agent checked the migration metadata, tried the obsolete field ID and compared a [render from the upgraded game](../build/core152/Agent3/Migrated.png) with the earlier result. The [guided exercise](../build/core154/logs/settingsScript1.log) checks both declaration examples and the solver fallback. It covers 1,080 ticks and undo.

Changing a field declaration can still change gameplay. No numeric conversion can establish that the new script treats a value as the author intended. Retain the old sources, game and scene and verify the upgraded copy before replacing anything.

## Physics settings across hosts

![Studio editing gravity and solver capacity.](StudioSettings.png)

The [scene document](../Engine/Scene/Document.cpp) and [solver adapter](../Engine/Physics/Validation.hpp) share [configuration limits](../Engine/Core/BodyRules.hpp). The scene format distinguishes absent settings from a deliberately saved default configuration. A scene can hold settings even with no bodies. The engine passes them to scripts during startup, creates the solver when needed and clears the play scope when the generation ends.

1. The [body tests](../Tests/SceneBodies.cpp) and [solver tests](../Engine/Physics/Tests.cpp) include motion too small to survive squaring in a float. They also check a vector already on the speed boundary with a small additional velocity on a third axis. The [managed validator](../Engine/Scripting/PhysicsWorld.cs) checks the same cases before crossing the native boundary.
2. The [headless clients](../build/core153/logs/physAuthored1.log) exercise setting values, restoring defaults, clearing ownership, recording overrides, undo and invalid budgets. The [scripted comparison](../build/core153/logs/physScripts1.log) runs independent play sessions, failed starts and replays. The [template checks](../Tests/Managed/StudioChecks/BalanceTests.cs) compare the new saved configuration with legacy script setup.
3. The [Studio panel test](../build/core154/logs/auditpanel2.log) checks the numeric editor and the visible checkbox caption. Two independent changes, including edits to separate gravity axes, are merged. A change to the same field requires review. Another edit during that review invalidates approval. Cancel, save, reopen, clear and undo are tested separately.
4. With the [published zero-gravity example](../build/core154/logs/settingsGuide1.log), the sphere stayed at Y = 2 metres with zero linear and angular velocity through tick 360. This tests query and startup ownership. It does not measure solver cost under load.

All 22 native scene tests passed in [Release](../build/core153/logs/testReleasecpu3.log), [Debug](../build/core153/logs/testDebugcpu1.log) and [AddressSanitizer](../build/core153/logs/testReleaseasan1.log). The [dedicated solver suite](../build/core153/Native1/Native.xml) covers a separate build. WPF and CLI clients use the managed API. The solver remains an optional build component.

## Script and edit measurements

[MeasureFields.ps1](../Tools/MeasureFields.ps1) ran five versions of an 8,192-script scene with 65,536 transforms. Each moving parent has six children and a stationary anchor outside its subtree. The test checks the end of each group and the anchor. Only the transform update uses worker threads. The C# script callbacks run sequentially. There is no physics, rendering or network activity in these measurements.

Four separate processes alternated traversal order. After 48 warmup ticks each combination ran 1,200 timed ticks per process. The table shows milliseconds for each [pool of 4,800 ticks](../build/core154/Fields1/simulation.csv).

| Component values | 1 worker median | 1 worker p99 | 1 worker maximum | 4 workers median | 4 workers p99 | 4 workers maximum |
| --- | ---: | ---: | ---: | ---: | ---: | ---: |
| Script defaults | 1.15 | 1.82 | 3.16 | 0.79 | 1.19 | 1.86 |
| Overridden values | 1.14 | 1.76 | 2.27 | 0.79 | 1.21 | 2.95 |
| One shared target | 1.16 | 2.05 | 7.83 | 0.81 | 1.25 | 1.96 |
| Individual targets | 1.23 | 1.93 | 2.63 | 0.86 | 1.39 | 2.20 |
| Links between scripts | 1.16 | 1.74 | 2.45 | 0.80 | 1.29 | 2.73 |

All 48,000 timed ticks met 8.33 ms. The longest took 7.83 ms. During the timed ticks the test recorded zero managed bytes allocated on the calling thread or in a callback and no garbage collections. Opening a scene and starting play are separate costs. Across the ten combinations the median start took 8.96 to 21.59 ms and allocated 524,312 to 543,472 managed bytes.

The [authoring trial](../build/core154/Fields1/authoring.csv) alternated the gain on 1,024 scripts in reverse order. A group is one undoable command. Submitting them separately creates 1,024 commands. In 64 trials the separate calls took a median 3.873 ms. For 8,192 groups the median was 0.355 ms, p99 was 0.617 ms and the slowest took 4.32 ms. Median undo and redo took 0.013 and 0.013 ms. Every one of 256 extra groups with an invalid last entry failed without applying earlier entries.

After warming the command buffers, submission, undo and redo used zero managed bytes on the measured thread. The [private memory readings](../build/core154/Fields1/memory.csv) every 32 groups peaked at 100.16 MiB. They can miss brief peaks. [These tests](../build/core154/logs/fieldMeter1.log) cover local project calls. The MCP client, protocol, server and native memory use have separate costs.

## Native gameplay loop

The [Switchyard probe](../build/core154/Probe04.csv) ran four warmup rounds and 512 measured rounds inside the native game module. The 469,504 measured updates took 1.0 µs at the median, 1.8 µs at the 99th percentile and 82.4 µs at the maximum. No call to the Flecs allocation hooks or C++ allocation operators was recorded during these updates. This isolates the four-cart gameplay loop. The [longer integrated study](SwitchyardEvidence.md#from-c-through-the-scene-graph) includes managed dispatch and scene transforms.

## Native games at 1080p

In the [first comparison](../build/core154/Measured1/Games/summary.csv) and [second comparison](../build/core154/Measured2/Games/summary.csv), 32 processes ran 730 frames each, alternating between milestones 147 and 154. The two versions used identical native executables. See the [binary identities](../build/core154/NativeIdentities.csv). The [first](../build/core154/Measured1/Games/captures.csv) and [second](../build/core154/Measured2/Games/captures.csv) capture sets matched.

Activity counters covered every launch. The [first](../build/core154/Measured1/Coverage.csv) and [second](../build/core154/Measured2/Coverage.csv) series recorded 470 samples with no simultaneous Cosmic games detected. Other processes can still compete for time between readings. Each launch contributes eight startup frames. The remaining frames include six camera changes in Lightwell or four in Sponza. The table gives [pooled steady times](../build/core154/NativeTimings.csv) in milliseconds, excluding both startup and cuts. All p99 values use nearest rank.

| Game | Frames | Median | p99 | Maximum | Late frames | Late intervals | Late GPU |
| --- | ---: | ---: | ---: | ---: | ---: | ---: | ---: |
| Lightwell 147 | 5,728 | 6.74 | 8.16 | 9.69 | 0 | 0 | 0 |
| Lightwell 154 | 5,728 | 6.74 | 8.17 | 13.27 | 0 | 0 | 0 |
| Sponza 147 | 5,744 | 11.16 | 13.54 | 14.89 | 0 | 0 | 0 |
| Sponza 154 | 5,744 | 11.13 | 13.46 | 14.82 | 0 | 0 | 0 |

In 154, 16 of 128 startup frames exceeded 16.67 ms. The longest took 48.38 ms for Lightwell and 87.32 ms for Sponza. Lightwell met budget on all 48 cuts. Sponza exceeded it on all 32, with 32 late GPU readings, a median frame time of 21.59 ms and a maximum of 22.81 ms. See [individual runs](../build/core154/NativeRuns.csv). The [earlier intermittent delays](ComponentEvidence.md#native-sample-timing) still need investigation.

## Managed games at 1080p

[MeasureOrbit](../Tools/MeasureOrbit.ps1) ran each configuration three times with hardware tracing, no validation, four ticks per frame and a pipeline cache reused within the group. Switchyard ran 1,080 frames per process. Orbit and Meridian ran 1,200. The first eight frames count as startup. Times in milliseconds measure offscreen work and exclude display latency. Each run checked the player against a headless replay. The [Orbit and Meridian](../build/core154/meters/ActivityFrames02/Summary.csv) and [Switchyard](../build/core154/meters/ActivityYard01/Summary.csv) activity logs had 355 samples, including 311 with active rendering. No simultaneous Cosmic game was detected.

| Game | Steady frames | Median | p99 | Maximum | Late steady | Late startup | Maximum including startup |
| --- | ---: | ---: | ---: | ---: | ---: | ---: | ---: |
| [Orbit](../build/core154/meters/OrbitFrames02/summary.csv) | 3,576 | 7.22 | 8.44 | 9.86 | 0 | 3 | 19.35 |
| [Meridian from source](../build/core154/meters/MeridianFrames02/summary.csv) | 3,576 | 11.48 | 12.86 | 14.42 | 0 | 3 | 30.38 |
| [Meridian from a pack](../build/core154/meters/PackedFrames02/summary.csv) | 3,576 | 11.51 | 12.86 | 14.39 | 0 | 3 | 29.76 |
| [Switchyard from source](../build/core154/meters/YardYard01/summary.csv) | 3,216 | 8.50 | 10.06 | 11.25 | 0 | 1 | 16.91 |
| [Switchyard from a pack](../build/core154/meters/CargoYard01/summary.csv) | 3,216 | 8.55 | 10.03 | 10.92 | 0 | 1 | 18.50 |

Across [Orbit and Meridian](../build/core154/meters/Frames02-summary.csv) and [Switchyard](../build/core154/meters/Yard01-summary.csv), all 17,160 steady frames, submission intervals and GPU readings met 16.67 ms. Eleven startup frames exceeded the budget. [Orbit and Meridian overruns](../build/core154/meters/Frames02-late.csv) · [Switchyard overruns](../build/core154/meters/Yard01-late.csv)

All six Switchyard runs advanced 4,320 fixed ticks, reporting zero dropped ticks, dropped events, retries or managed callback bytes. All ended at world digest `94125ecafc8b73e9`. The p99 scene time was 0.09 ms with source art and 0.09 ms with a pack. This combines several tasks in the player. The game loop in isolation has different costs.

## Relay at 1080p

The [offscreen player](../build/core154/meters/Relay01/settings.json) ran 16 laps at 1920 × 1080 with hardware ray queries, four fixed ticks per rendered frame and validation off. Each lap replayed 828 ticks and checked the final 126 matrices against the headless simulation. All 13,248 ticks completed without a dropped tick, dropped input event, retry or measured allocation in the managed callbacks. Every replay ended at the expected world digest `e1c28f9184922bb9`.

The [frame data](../build/core154/meters/Relay01-summary.csv) separates the first eight frames of each launch from the remaining 199. The table shows steady times in milliseconds. The last column counts readings above 16.67 ms during startup. The different rows can be late on the same frame.

| Metric | Steady samples | Median | p95 | p99 | Maximum | Late steady | Late startup |
| --- | ---: | ---: | ---: | ---: | ---: | ---: | ---: |
| Frame | 3,184 | 4.97 | 6.12 | 6.37 | 7.56 | 0 | 0 |
| Scene | 3,184 | 0.07 | 0.11 | 0.16 | 0.40 | 0 | 0 |
| Submission interval | 3,184 | 4.98 | 6.12 | 6.37 | 7.57 | 0 | 0 |
| GPU | 3,184 | 4.92 | 6.06 | 6.31 | 7.63 | 0 | 0 |

The longest frame including startup took 14.85 ms. A [separate activity trace](../build/core154/meters/ActivityRelay01/Summary.csv) recorded 61 samples with 27 during rendering and no simultaneous game detected. Other processes reached 10.25% 3D usage. Sampling can miss short overlaps. These results exclude desktop presentation and the time to initialize graphics.
