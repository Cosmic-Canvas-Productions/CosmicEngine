# Script replacement · evidence from milestone 130

**14 December 2026 · Windows x64 Release**

The [workflow](ScriptReload.md) replaces trusted assemblies between plays. The editor keeps its authored scene and command history. Starting a new play constructs new behaviours. The tests below cover compatibility, competing edits, resource use and recovery. No test migrates a running game.

## Rebuild while a session stays open

A client started the [Orbit exercise](ScriptReload.md#try-it-with-orbit) with a freshly extracted C# starter. In one connection it played for 120 ticks, rebuilt the drive with twice its original rate, accepted the new build and repeated the same input. It then restored the original source and checked the pose a third time. The first element of the drive’s world matrix changed from 0.45288628 to −0.89156836 and back to 0.45288628. All [18 tool calls](../build/core130/logs/example2.log) completed in order, including a request to reload the unchanged build. See the [independent client](../build/core130/Guide.py).

In the [managed starter check](../build/Windows-130/Logs/Starter.log), a new game’s sprint multiplier changed from two to four while the old play was still open. Rebuilding the DLL alone kept the old result. Once the client stopped play and accepted the build, the new result appeared with the same authored speed of 0.75. The check compared the saved scene with a copy produced through the command line. The [Switchyard kit](../build/Windows-130/Logs/Switchyard.log) also exercised a managed game with a private native module.

## Compatibility and recovery

The [native validator](../Engine/Scene/Session.cpp) checks live script attachments and every retained side of an edit under one revision. That includes deleted subtrees and overrides used only by undo or redo. The [scene tests](../Tests/SceneSession.cpp) cover branch changes, large IDs and inclusive numeric endpoints, including a single-precision value of 0.1. A [C17 consumer](../Tests/ScriptBridge.c) checks stale and invalid requests. The native bridge passed [Release](../build/core130/logs/testReleasecpu3.log), [Debug](../build/core130/logs/testDebugcpu1.log) and [AddressSanitizer](../build/core130/logs/testReleaseasan1.log).

[Eight fixture builds](../Tools/TestScriptReload.ps1) exercise the public C# API and the stdio MCP server. The [test driver](../Tests/Managed/Checks/ReloadChecks.cs) checks six saved property kinds, undo, redo, logs, missing dependencies, invalid assemblies, duplicate IDs, changed hashes, a locked file, a changed native module, input bindings and recording compatibility. A racing edit and replacement had exactly one winner in each of 64 trials. Failed updates kept the original dispatcher usable.

Three issues required specific changes.

- **First callback.** [The first run with allocation counts](../build/core130/logs/reload2.log) reached the expected pose but allocated 312 bytes. The [dispatcher](../Engine/Scripting/Scripting.cs) now prepares the fixed callback for collectible types before play. The [same exercise](../build/core130/logs/reload19.log) completed 65,536 ticks without a measured managed callback allocation. A separate forced-collection check released the old assembly.
- **Unloading during a command.** The [first blocked-unload test](../build/core130/logs/reload15.log) failed. A handler can now pause during retirement without blocking scene inspection. Competing replacements remain excluded. The [new test](../build/core130/logs/reload20.log) releases the handler, makes it throw, and checks that the new build still runs and exactly one error is reported. The [loader](../Tools/CommandLine/ScriptSource.cs) makes a bounded second attempt to retire the context. This follows the ordering in the [.NET 10 loader implementation](https://github.com/dotnet/runtime/blob/v10.0.0/src/libraries/System.Private.CoreLib/src/System/Runtime/Loader/AssemblyLoadContext.cs). Recheck the failure path after runtime upgrades.
- **Assembly lifetime.** Holding the managed image after resolving the references increased retention. In two early runs with a 4 MiB resource and 192 changes, sampled private memory peaked at [142.04 MiB](../build/core130/Replacements9.csv) and then [46.14 MiB](../build/core130/Replacements10.csv) after the loader released those bytes sooner. The second run was slower. These development runs were under different loads and cannot establish a speed change. A [pooling experiment](../build/core130/Replacements17.csv) reached 989.82 MiB in the working set, so that variant was discarded.

## Repeated changes in one process

The client alternated two prebuilt games and their private dependency in a single server process. Each measured cycle first checked the on-disk fingerprint, timed one `scene_reload_scripts` call from the client, started the game, checked the expected version and stopped it. The time includes protocol and loader work. It excludes compilation, the preceding status call and the following play. The [audit](../build/core130/AuditReload.py) checks alternating hashes, call counts and the raw traces. Percentiles use nearest rank.

| Build | Replacements | All MCP calls | Median ms | p95 ms | p99 ms | Maximum ms |
| --- | ---: | ---: | ---: | ---: | ---: | ---: |
| [Small](../build/core130/Replacements19.csv) | 4,096 | 28,741 | 3.00 | 4.36 | 46.74 | 93.27 |
| [4 MiB resource](../build/core130/Replacements20.csv) | 512 | 3,653 | 18.64 | 51.14 | 55.43 | 61.32 |

| Build | Peak private MiB | End private MiB | Peak working set MiB | Peak handles | Peak pending contexts | Final pending |
| --- | ---: | ---: | ---: | ---: | ---: | ---: |
| Small | 57.98 | 51.29 | 122.32 | 1,058 | 370 | 100 |
| 4 MiB resource | 46.62 | 33.42 | 128.21 | 340 | 8 | 6 |

The counters were sampled once per cycle. The final pending count is the last sample, before shutdown. It decreased 49 times in the first test and 245 times in the second. Collection is [cooperative](https://learn.microsoft.com/en-us/dotnet/standard/assembly/unloadability) and depends on external references as well as pressure on the managed heap. These samples cannot prove the absence of leaks. The longest replacement exceeded a display frame in both runs. Keep it off the gameplay path.

## Reproduce the checks

After a managed build, use a fresh output directory for each run. These commands create test projects under `build`. The longer variants compile all eight fixtures before starting the timed loop.

```powershell
.\Tools\TestScriptReload.ps1 -OutputDirectory build\ReloadSmall -Cycles 4096
.\Tools\TestScriptReload.ps1 -OutputDirectory build\ReloadLarge -Cycles 512 -ResourceMiB 4
```

The [Windows verification](../build/Windows-130/Verification.md) includes the smaller integration version of this test. The longer runs above used a separate build of the same code. The following workloads use the integrated binaries.

## Script and edit measurements

[MeasureFields.ps1](../Tools/MeasureFields.ps1) ran five versions of an 8,192-script scene with 65,536 transforms. Each moving parent has six children and a stationary anchor outside its subtree. The test checks the end of each group and the anchor. Only the transform update uses worker threads. The C# script callbacks run sequentially. There is no physics, rendering or network activity in these measurements.

Four separate processes alternated traversal order. After 48 warmup ticks each combination ran 1,200 timed ticks per process. The table shows milliseconds for each [pool of 4,800 ticks](../build/core130/Fields1/simulation.csv).

| Component values | 1 worker median | 1 worker p99 | 1 worker maximum | 4 workers median | 4 workers p99 | 4 workers maximum |
| --- | ---: | ---: | ---: | ---: | ---: | ---: |
| Script defaults | 1.49 | 2.46 | 4.01 | 1.05 | 1.72 | 3.76 |
| Overridden values | 1.52 | 2.54 | 3.75 | 1.10 | 1.80 | 3.19 |
| One shared target | 1.54 | 2.64 | 6.42 | 1.16 | 1.76 | 6.04 |
| Individual targets | 1.89 | 2.99 | 4.73 | 1.28 | 2.00 | 4.80 |
| Links between scripts | 1.68 | 2.60 | 8.07 | 1.21 | 2.45 | 4.00 |

All 48,000 timed ticks met 8.33 ms. The longest took 8.07 ms. During the timed ticks the test recorded zero managed bytes allocated on the calling thread or in a callback and no garbage collections. Opening a scene and starting play are separate costs. Across the ten combinations the median start took 11.25 to 30.05 ms and allocated 524,312 to 542,752 managed bytes.

The [authoring trial](../build/core130/Fields1/authoring.csv) alternated the gain on 1,024 scripts in reverse order. A group is one undoable command. Submitting them separately creates 1,024 commands. In 64 trials the separate calls took a median 4.961 ms. For 8,192 groups the median was 0.413 ms, p99 was 0.673 ms and the slowest took 6.01 ms. Median undo and redo took 0.013 and 0.012 ms. Every one of 256 extra groups with an invalid last entry failed without applying earlier entries.

After warming the command buffers, submission, undo and redo used zero managed bytes on the measured thread. The [private memory readings](../build/core130/Fields1/memory.csv) every 32 groups peaked at 97.91 MiB. They can miss brief peaks. [These tests](../build/core130/logs/fieldMeter1.log) cover local project calls. The MCP client, protocol, server and native memory use have separate costs.

## Native games at 1080p

In the [first comparison](../build/core130/Measured1/Games/summary.csv) and [second comparison](../build/core130/Measured2/Games/summary.csv), 32 processes ran 730 frames each, alternating between milestones 129 and 130. The two versions used identical native executables. See the [binary identities](../build/core130/NativeIdentities.csv). The [first](../build/core130/Measured1/Games/captures.csv) and [second](../build/core130/Measured2/Games/captures.csv) capture sets matched.

Activity counters covered every launch. The [first](../build/core130/Measured1/Coverage.csv) and [second](../build/core130/Measured2/Coverage.csv) series recorded 482 samples with no simultaneous Cosmic games detected. Other processes can still compete for time between readings. Each launch contributes eight startup frames. The remaining frames include six camera changes in Lightwell or four in Sponza. The table gives [pooled steady times](../build/core130/NativeTimings.csv) in milliseconds, excluding both startup and cuts. All p99 values use nearest rank.

| Game | Frames | Median | p99 | Maximum | Late frames | Late intervals | Late GPU |
| --- | ---: | ---: | ---: | ---: | ---: | ---: | ---: |
| Lightwell 129 | 5,728 | 6.83 | 8.57 | 50.84 | 1 | 1 | 0 |
| Lightwell 130 | 5,728 | 6.77 | 8.29 | 17.71 | 1 | 1 | 0 |
| Sponza 129 | 5,744 | 11.21 | 13.64 | 18.30 | 2 | 2 | 0 |
| Sponza 130 | 5,744 | 11.23 | 13.64 | 23.80 | 3 | 3 | 1 |

In milestone 130, 17 of 128 startup frames exceeded 16.67 ms. The longest took 50.58 ms for Lightwell and 96.51 ms for Sponza. Lightwell met the budget on all 48 cuts. Sponza exceeded it on all 32, with 32 late GPU readings, a median frame time of 21.50 ms and a maximum of 30.86 ms. See [individual runs](../build/core130/NativeRuns.csv) and [late steady samples](../build/core130/NativeLate.csv). The [earlier intermittent delays](ComponentEvidence.md#native-sample-timing) still need investigation.

The [late steady samples](../build/core130/NativeLate.csv) in milestone 130 occurred in the first series. Frame 606 in [Lightwell run six](../build/core130/Measured1/Games/Lightwell-after-6.csv) took 17.71 ms, of which 16.62 ms was in presentation. Frames 182 and 184 of [Sponza run two](../build/core130/Measured1/Games/Sandbox-after-2.csv) and frame 518 of [run three](../build/core130/Measured1/Games/Sandbox-after-3.csv) spent between 16.86 and 23.00 ms in presentation. Only the first of those three frames had a GPU time over budget. Scene work on all four late frames took less than 0.018 ms per frame. The second series had no steady misses in the new build. The reference build also had intermittent waits, including 49.60 ms in presentation at frame nine of [one Lightwell run](../build/core130/Measured2/Games/Lightwell-before-4.csv). These measurements cannot establish the cause.

The [separate Switchyard module run](../build/core130/Probe04.csv) completed 512 rounds and 469,504 measured ticks. Its median was 1.1 microseconds, p99 was 2.1 microseconds and the longest tick took 328.3 microseconds. The [allocation check](../build/core128/CheckModule.py) found no recorded Flecs heap calls or C++ `new` allocations. This test excludes managed gameplay, rendering and presentation.

## Managed games at 1080p

[MeasureOrbit](../Tools/MeasureOrbit.ps1) ran each configuration three times with hardware tracing, no validation, four ticks per frame and a pipeline cache reused within the group. Switchyard ran 1,080 frames per process. Orbit and Meridian ran 1,200. The first eight frames count as startup. Times in milliseconds measure offscreen work and exclude display latency. Each run checked the player against a headless replay. The [Orbit and Meridian](../build/core130/meters/ActivityFrames02/Summary.csv) and [Switchyard](../build/core130/meters/ActivityYard02/Summary.csv) activity logs had 350 samples, including 307 with active rendering. No simultaneous Cosmic game was detected.

| Game | Steady frames | Median | p99 | Maximum | Late steady | Late startup | Maximum including startup |
| --- | ---: | ---: | ---: | ---: | ---: | ---: | ---: |
| [Orbit](../build/core130/meters/OrbitFrames02/summary.csv) | 3,576 | 7.14 | 8.40 | 13.98 | 0 | 2 | 16.96 |
| [Meridian from source](../build/core130/meters/MeridianFrames02/summary.csv) | 3,576 | 11.03 | 12.76 | 17.46 | 1 | 4 | 28.28 |
| [Meridian from a pack](../build/core130/meters/PackedFrames02/summary.csv) | 3,576 | 10.98 | 12.55 | 15.21 | 0 | 4 | 26.73 |
| [Switchyard from source](../build/core130/meters/YardYard02/summary.csv) | 3,216 | 8.20 | 9.57 | 11.70 | 0 | 0 | 16.24 |
| [Switchyard from a pack](../build/core130/meters/CargoYard02/summary.csv) | 3,216 | 8.25 | 9.58 | 12.60 | 0 | 0 | 15.92 |

Across [Orbit and Meridian](../build/core130/meters/Frames02-summary.csv) and [Switchyard](../build/core130/meters/Yard02-summary.csv), one of 17,160 steady frames, one steady submission interval and no steady GPU measurements exceeded 16.67 ms. Including startup, 11 frames exceeded the budget. [Orbit and Meridian overruns](../build/core130/meters/Frames02-late.csv)

The one [Meridian source frame](../build/core130/meters/MeridianFrames02/Meridian-2.csv) above budget was frame 1,045 in run two. It took 17.46 ms. The CPU wait phase took 14.99 ms against a steady median of 8.71 ms for this run. GPU time was 11.17 ms and scene work was 0.02 ms. These measurements do not identify the cause of the delay.

An [earlier Switchyard session](../build/core130/meters/ActivityYard01/Activity.csv) produced an implausible Windows counter reading at 00:12:31 UTC despite consistent [driver readings](../build/core130/meters/ActivityYard01/Clocks.csv). The [frame timings from that session](../build/core130/meters/Yard01-summary.csv) came from the player and are preserved separately. The table uses a fresh repeat of both configurations.

All six Switchyard runs advanced 4,320 fixed ticks, reporting zero dropped ticks, dropped events, retries or managed callback bytes. All ended at world digest `94125ecafc8b73e9`. The p99 scene time was 0.11 ms with source art and 0.11 ms with a pack. This combines several tasks in the player. The game loop in isolation has different costs.
