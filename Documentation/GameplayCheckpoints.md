# Game-triggered checkpoints

Use [component upgrades](Phase2F.md#saved-components) for an explicit saved-state schema change. The game validates the detached snapshot before choosing whether to commit with the original slot revision.

[Balance](Balance.md#progress-between-launches) saves progress at three stations. This exercise joins the [save archive and local slots](CheckpointEvidence.md), fixed-step execution and the exported Windows player. Use [the guide](Checkpoints.md#save-at-a-milestone) for the public C# API and [the measurements](PlayStartupEvidence.md) for the larger workloads.

## When a save becomes eligible

A script can ask for a checkpoint in `FixedUpdate` or `AfterPhysics`. A successful request still depends on the rest of that tick. The [native host](../Engine/Interop/ScriptWorld.cpp) confirms after validating all pose changes and committing the simulation. A rejected update never reaches this confirmation. The callback has no live row, field, binding, solver or body pointers. Its generation and tick must match the play session.

The [C# writer](../Engine/Scripting/CheckpointRequests.cs) captures one immutable snapshot on the thread that owns the simulation. Disk work happens after detachment. Repeated requests in the same tick share the snapshot. A request on a later tick can be rejected while the writer is occupied. No list of pending snapshots grows with the duration of a slow write. The caller can keep a flag and retry the newest state. Serializing the values can itself take appreciable time.

Only an opted-in host can enable this path. A manual restore, a Studio editing session and a replay have separate policies. The [exported player](../Player/Managed/PlayerSave.cs) can grant the requested game slot on interactive launch. A save triggered at exit and one triggered during play must use the same slot if both are enabled.

## Failure behavior

- [Component tests](../Tests/Managed/Checks/CheckpointRequestChecks.cs) include an invalid transform, a later component throwing in the same update, a bad serializer, a retry, a busy slot, a stale revision and a cleanup failure. A failed tick cannot serialize its request. A later successful tick can retry a serialization failure. A stale revision cannot overwrite an external winner.
- [The development run](../build/core169/logs/saveChecks1.log) advanced 65,536 ticks with no requests. The measured fixed callbacks allocated zero managed bytes. One of 128 requests in a burst was accepted in that run and reached disk. The acceptance count depends on when the device completes a write. The invariant is that accepted requests in this test become generations and pending requests stay bounded.
- [The physics exercise](../build/core169/logs/playBodies1.log) requested a save after a dynamic sphere moved. The saved pose matched the committed Y value of −1.2360169 at tick 60. Invalid pose output and a failure after the request both left the empty slot unchanged.
- [Player checks](../Tools/TestGameSaves.ps1) compare an uninterrupted 16-tick motor run with a resumed one. Both reached world `a999196c0980c215`. One process restored game tick 4, requested a save at session tick 4 and failed on session tick 5. The [second generation](../build/core170/Fault1/Preserved.log) remained readable at game tick 8. A failed serializer left that generation unchanged. An independent player could continue to game tick 12.

## Completing Balance across restarts

[The component](../Templates/Beam.cs.in) stores 28 bytes. The game archive has 156 bytes including the record directory and checksum. Score and elapsed game time persist. The tilt, hold threshold and three station coordinates tell the script whether the current course still matches. Published progress omits an in-progress hold, contact manifolds, the ball’s velocity, its position and renderer state.

The [editor pilot](../Tests/Managed/StudioChecks/BalanceTests.cs) played separate sessions, recorded their inputs and produced [these expectations](../build/core171/Pilot2/Stations.json). [The exported game test](../Tools/TestStationSaves.ps1) launched a fresh player for every segment, checked the exact checkpoint digest at each station and checked world transforms at the last displayed frame. One displayed frame can include four ticks. The save therefore can precede the end of the frame.

| Segment | Saved game tick | Version | Result |
| --- | ---: | ---: | --- |
| [First station](../build/core171/Stations1/Station1.png) | 458 | 1 | First score restored on the next launch |
| [Second station](../build/core171/Stations1/Station2.png) | 740 | 2 | Two markers restored |
| [Third station](../build/core171/Stations1/Station3.png) | 1,129 | 3 | Finished game survives a restart |
| [Completed](../build/core171/Stations1/Complete.png) | 1,129 | 3 | Another 120 ticks left the finished checkpoint intact |
| [Restart](../build/core171/Stations1/Restart.png) | 1,130 | 4 | Clearing the course published a reset |

The [reset game](../build/core171/Stations1/Resumed.png) and the [fresh control](../build/core171/Stations1/Fresh.png) matched the restart image exactly. All three reached world `7a57f7b5ccfaca29`. [The seven receipts](../build/core171/Stations1/Views.csv) include image hashes. Each process checked Vulkan validation, tick count and fixed callback allocations. [The other pilot](../build/core171/logs/auditpilot2.log) still completed a single uninterrupted session at tick 1,397. It continued to tick 1,524 for the same replay comparison. The two routes play different input sequences because resuming starts the ball from its authored pose.

The Windows kit runs the same exercise through [PackageStudio](../Tools/PackageStudio.ps1). [The kit receipts](../build/Windows-171/StudioKit/Balance/Checkpoints/Views.csv) use the delivered player and a project made from the extracted template.

## Script and edit measurements

[MeasureFields.ps1](../Tools/MeasureFields.ps1) ran five versions of an 8,192-script scene with 65,536 transforms. Each moving parent has six children and a stationary anchor outside its subtree. The test checks the end of each group and the anchor. Only the transform update uses worker threads. The C# script callbacks run sequentially. There is no physics, rendering or network activity in these measurements.

Four separate processes alternated traversal order. After 48 warmup ticks each combination ran 1,200 timed ticks per process. The table shows milliseconds for each [pool of 4,800 ticks](../build/core171/Fields1/simulation.csv).

| Component values | 1 worker median | 1 worker p99 | 1 worker maximum | 4 workers median | 4 workers p99 | 4 workers maximum |
| --- | ---: | ---: | ---: | ---: | ---: | ---: |
| Script defaults | 1.29 | 2.09 | 2.65 | 0.90 | 1.50 | 2.90 |
| Overridden values | 1.17 | 1.88 | 2.46 | 0.84 | 1.40 | 2.73 |
| One shared target | 1.27 | 2.27 | 4.11 | 0.92 | 1.49 | 2.15 |
| Individual targets | 1.29 | 2.16 | 3.46 | 0.93 | 1.56 | 6.84 |
| Links between scripts | 1.21 | 2.09 | 7.05 | 0.83 | 1.41 | 2.39 |

All 48,000 timed ticks met 8.33 ms. The longest took 7.05 ms. During the timed ticks the test recorded zero managed bytes allocated on the calling thread or in a callback and no garbage collections. Opening a scene and starting play are separate costs. Across the ten combinations the median start took 4.25 to 18.58 ms and allocated 524,312 to 542,752 managed bytes.

The [authoring trial](../build/core171/Fields1/authoring.csv) alternated the gain on 1,024 scripts in reverse order. A group is one undoable command. Submitting them separately creates 1,024 commands. In 64 trials the separate calls took a median 4.429 ms. For 8,192 groups the median was 0.368 ms, p99 was 0.768 ms and the slowest took 6.15 ms. Median undo and redo took 0.013 and 0.013 ms. Every one of 256 extra groups with an invalid last entry failed without applying earlier entries.

After warming the command buffers, submission, undo and redo used zero managed bytes on the measured thread. The [private memory readings](../build/core171/Fields1/memory.csv) every 32 groups peaked at 100.25 MiB. They can miss brief peaks. [These tests](../build/core171/logs/fieldMeter1.log) cover local project calls. The MCP client, protocol, server and native memory use have separate costs.

## Native gameplay loop

The [Switchyard probe](../build/core171/Probe04.csv) ran four warmup rounds and 512 measured rounds inside the native game module. The 469,504 measured updates took 1.1 µs at the median, 2.4 µs at the 99th percentile and 102.2 µs at the maximum. No call to the Flecs allocation hooks or C++ allocation operators was recorded during these updates. This isolates the four-cart gameplay loop. The [longer integrated study](SwitchyardEvidence.md#from-c-through-the-scene-graph) includes managed dispatch and scene transforms.

## Native games at 1080p

In the [first comparison](../build/core171/Measured1/Games/summary.csv) and [second comparison](../build/core171/Measured2/Games/summary.csv), 32 processes ran 730 frames each, alternating between milestones 165 and 171. The two versions used identical native executables. See the [binary identities](../build/core171/NativeIdentities.csv). The [first](../build/core171/Measured1/Games/captures.csv) and [second](../build/core171/Measured2/Games/captures.csv) capture sets matched.

Activity counters covered every launch. The [first](../build/core171/Measured1/Coverage.csv) and [second](../build/core171/Measured2/Coverage.csv) series recorded 479 samples with no simultaneous Cosmic games detected. Other processes can still compete for time between readings. Each launch contributes eight startup frames. The remaining frames include six camera changes in Lightwell or four in Sponza. The table gives [pooled steady times](../build/core171/NativeTimings.csv) in milliseconds, excluding both startup and cuts. All p99 values use nearest rank.

| Game | Frames | Median | p99 | Maximum | Late frames | Late intervals | Late GPU |
| --- | ---: | ---: | ---: | ---: | ---: | ---: | ---: |
| Lightwell 165 | 5,728 | 6.77 | 8.20 | 9.76 | 0 | 0 | 0 |
| Lightwell 171 | 5,728 | 6.81 | 8.52 | 11.61 | 0 | 0 | 0 |
| Sponza 165 | 5,744 | 11.12 | 13.42 | 14.85 | 0 | 0 | 0 |
| Sponza 171 | 5,744 | 11.10 | 13.41 | 14.61 | 0 | 0 | 0 |

In 171, 16 of 128 startup frames exceeded 16.67 ms. The longest took 61.03 ms for Lightwell and 85.72 ms for Sponza. Lightwell exceeded budget on 0 of 48 cuts. Sponza exceeded it on 32 of 32, with 32 late GPU readings, a median frame time of 21.61 ms and a maximum of 23.20 ms. See [individual runs](../build/core171/NativeRuns.csv). The [earlier intermittent delays](ComponentEvidence.md#native-sample-timing) still need investigation.

## Managed games at 1080p

[MeasureOrbit](../Tools/MeasureOrbit.ps1) ran each configuration three times with hardware tracing, no validation, four ticks per frame and a pipeline cache reused within the group. Switchyard ran 1,080 frames per process. Orbit and Meridian ran 1,200. The first eight frames count as startup. Times in milliseconds measure offscreen work and exclude display latency. Each run checked the player against a headless replay. The [Orbit and Meridian](../build/core171/meters/ActivityFrames02/Summary.csv) and [Switchyard](../build/core171/meters/ActivityYard01/Summary.csv) activity logs had 353 samples, including 313 with active rendering. No simultaneous Cosmic game was detected.

| Game | Steady frames | Median | p99 | Maximum | Late steady | Late startup | Maximum including startup |
| --- | ---: | ---: | ---: | ---: | ---: | ---: | ---: |
| [Orbit](../build/core171/meters/OrbitFrames02/summary.csv) | 3,576 | 7.40 | 8.89 | 12.67 | 0 | 3 | 18.96 |
| [Meridian from source](../build/core171/meters/MeridianFrames02/summary.csv) | 3,576 | 11.18 | 12.29 | 15.02 | 0 | 3 | 27.23 |
| [Meridian from a pack](../build/core171/meters/PackedFrames02/summary.csv) | 3,576 | 11.38 | 12.93 | 14.87 | 0 | 3 | 30.15 |
| [Switchyard from source](../build/core171/meters/YardYard01/summary.csv) | 3,216 | 8.37 | 9.60 | 12.18 | 0 | 0 | 16.22 |
| [Switchyard from a pack](../build/core171/meters/CargoYard01/summary.csv) | 3,216 | 8.39 | 9.64 | 11.06 | 0 | 0 | 15.27 |

Across [Orbit and Meridian](../build/core171/meters/Frames02-summary.csv) and [Switchyard](../build/core171/meters/Yard01-summary.csv), 0 of 17,160 steady frames, 0 steady submission intervals and 0 steady GPU measurements exceeded 16.67 ms. 9 frames exceeded the budget including startup. [Orbit and Meridian overruns](../build/core171/meters/Frames02-late.csv)

All six Switchyard runs advanced 4,320 fixed ticks, reporting zero dropped ticks, dropped events, retries or managed callback bytes. All ended at world digest `94125ecafc8b73e9`. The p99 scene time was 0.08 ms with source art and 0.08 ms with a pack. This combines several tasks in the player. The game loop in isolation has different costs.

## Relay at 1080p

The [offscreen player](../build/core171/meters/Relay01/settings.json) ran 16 laps at 1920 × 1080 with hardware ray queries, four fixed ticks per rendered frame and validation off. Each lap replayed 828 ticks and checked the final 126 matrices against the headless simulation. All 13,248 ticks completed without a dropped tick, dropped input event, retry or measured allocation in the managed callbacks. Every replay ended at the expected world digest `e1c28f9184922bb9`.

The [frame data](../build/core171/meters/Relay01-summary.csv) separates the first eight frames of each launch from the remaining 199. The table shows steady times in milliseconds. The last column counts readings above 16.67 ms during startup. The different rows can be late on the same frame.

| Metric | Steady samples | Median | p95 | p99 | Maximum | Late steady | Late startup |
| --- | ---: | ---: | ---: | ---: | ---: | ---: | ---: |
| Frame | 3,184 | 5.10 | 5.59 | 5.79 | 6.15 | 0 | 3 |
| Scene | 3,184 | 0.07 | 0.12 | 0.14 | 0.27 | 0 | 0 |
| Submission interval | 3,184 | 5.11 | 5.59 | 5.79 | 6.15 | 0 | 0 |
| GPU | 3,184 | 5.11 | 5.54 | 5.76 | 6.16 | 0 | 0 |

The longest frame including startup took 17.11 ms. [Individual overruns](../build/core171/meters/Relay01-late.csv) include frame numbers and phases. A [separate activity trace](../build/core171/meters/ActivityRelay01/Summary.csv) recorded 64 samples with 28 during rendering and no simultaneous game detected. Other processes reached 12.19% 3D usage. Sampling can miss short overlaps. These results exclude desktop presentation and the time to initialize graphics.
