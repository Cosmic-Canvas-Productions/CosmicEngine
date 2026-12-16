# Cosmic Engine · Phase 1B handoff

> **Archived plan.** The owner subsequently approved Phase 1B. The [integration report](Phase1B.md) and [local run log](../build/Phase1B/README.md) record the completed work. The original discussion and proposed sequence follow for reference.

**16 December 2026 · Phase 1A complete · Phase 1B discussed only**

**Resume in discussion mode.** The owner asked to plan the integration and hand it off. No implementation branch, engine changes, builds or test runs have started for Phase 1B. Unless the owner gives a new instruction to proceed, answer questions and keep the workspace unchanged. The roadmap and the sequence below are proposals.

## What the next chat needs to know

- Continue in `D:\CosmicEngineNew` on Windows. The owner is keeping this directory. The working engine, original projects and historical comparisons are here.
- Cosmic is a custom general-purpose 3D engine with AAA visual ambitions. The stack is C++23, Vulkan, Slang, SDL3, CMake, Jolt and .NET 10. Windows x64 comes first. The engine owns startup, input, 120 Hz simulation, rendering and shutdown. Creators attach C# components. People and authorized MCP agents should share validated operations, project state and undo in Studio.
- The immediate goal is **one engine capable of opening, editing, playing, exporting and recording Starline** while existing projects keep working. Keep the larger directory reorganization for Phase 1C, the ECS decision for Phase 2 and major renderer improvements for later.
- The owner wants concise progress reports during long work, a Markdown record of milestones, measured performance and careful disk use. Avoid repeated full builds and long planning loops.

## Read in this order

1. [General handoff](NewChatHandoff.md), [renderer progress](RendererProgress.md), [rendering architecture](RenderingArchitecture.md) and [repository README](../README.md) for existing behavior and constraints.
2. [Overall progress](OverallProgress.md), [seven-phase roadmap](Roadmap.md) and [building from Git](BuildingFromGit.md) for current scope and verification history.
3. [Local Phase 1A report](../build/Phase1A/README.md), [cleanup record](../build/Phase1A/Cleanup/README.md), [integration notes](../Recovery/Phase1A/README.md#integration-notes) and [per-file inventory](../Recovery/Phase1A/Integration.csv) before touching either development tree.

## Source of truth and protected files

| Location | Role |
| --- | --- |
| [Private GitHub repository](https://github.com/Cosmic-Canvas-Productions/CosmicEngine) | Local `main` and `origin/main` both pointed to `76dfef3` at handoff. The annotated tag `baseline-284` points to `4cac64d`. Start from current main to retain later fixes. |
| [Windows 284](../build/Windows-284/Verification.md) and [284 comparison build](../build/snapshots/284-sound-and-scenery/Runnable) | Last verified Studio package and reference for comparisons. Preserve all 137 directories under `build/snapshots`. |
| [UI 285](../build/core285/README.md) | `build/core285/Work` contains the game UI, native canvas, C# API, editor and MCP changes. |
| [Starline 286](../build/core286/Ready1/README.md) | [Editable project](../build/core286/Starline14/Game.cosmicproject), [authored source inventory](../build/core286/Source14/Files.csv), generators, scripts, checks, replay and matching player. |
| [Recorder 287](../build/core287/Work/Managed/Player/PlayerFilm.cs) | `build/core287/Work` adds offline capture to the UI development line. [Recorder checks](../build/core287/Work/Tools/TestFilm.ps1) cover invalid requests and output handling. |
| [Existing exports](../Exports/README.md) | Preserve Moonwake, Sunspire and the Starline [player](../Exports/Starline/Play.exe), [ZIP](../Exports/Starline-Windows-x64.zip) and [video](../Exports/Starline.mp4). Export candidates elsewhere and use isolated save profiles. |

**Local Git state at handoff.** The roadmap and this handoff were new, untracked Markdown files. The general handoff had a local documentation edit. These notes are outside the published `76dfef3` revision. Preserve them when switching branches and review any newer changes before proceeding.

**The local development files are present.** The reviewed 70 UI files and 10 recorder files matched the inventory at handoff. Four paths overlap, giving 76 unique engine paths. Starline's project and authoring tools are a separate inventory. A fresh clone lacks these local materials. If a file is missing, consult `D:\CosmicRecovery\README.md` and recover into a separate location for comparison. Both recovery sets are on drive D. Leave `Recovery/Phase1A` and `D:\CosmicRecovery` intact.

**Never clean the entire `build` directory in this workspace.** It contains authored work. Also protect the original Sponza FBX and textures under `ArtExamples/main_sponza`, user levels and saves, `build/core270`, preview folders and `build/Cosmic-284`. Hub and its Studio 224 installation have a separate owner-managed workflow. Keep them unchanged.

## Proposed sequence after approval

| Step | Work and acceptance check |
| --- | --- |
| **1B.0** | Recheck Git status, local changes, inventory hashes and free space. Preserve the local roadmap and handoff files. Create a dedicated branch such as `integration/phase-1b` from current main. Keep each stage reversible. |
| **1B.1** | Integrate the optional native canvas and Vulkan pass. Compare Sponza and Lightwell with no UI attached. Check images, allocations and CPU and GPU timings. |
| **1B.2** | Integrate C# UI and input. Route pointer taps through gameplay actions. Check fixed-step timing, input replay, pause, restart, save and restore. |
| **1B.3** | Integrate Studio, MCP and package changes. Compare human and agent actions, stale revision rejection and return to edit mode. Exercise the [UI example](../build/core285/Work/Tools/TestGameUI.ps1) from an extracted kit. |
| **1B.4** | Add opt-in offline recording. Verify synchronized frames, audio and input, bounded memory and disk usage, clean failures and unchanged normal playback when disabled. |
| **1B.5** | Bring Starline into a standard editable sample location, proposed as `Samples/Starline/`. Rebuild its assets, open, edit, save, reopen, export and run independently of the old workspaces. |
| **1B.6** | Run focused checks throughout integration, then one comprehensive [Windows verification](../Tools/VerifyWindows.ps1) at the integration milestone. Compare behavior and performance against 284 and the original games. |
| **1B.7** | Prepare a unified release candidate. Confirm that the extracted kit opens the editable project and exports a working game without relying on the historical folders. Document the results, any regressions and how to revert before proposing the merge. |

## Conflicts to resolve explicitly

- **Use the inventory as the change list.** Copying a whole development tree would omit 89 documents and regress the gameplay study README. Review UI first, then the recorder delta. The shared paths are `CMakeLists.txt`, `Managed/Player/CaptureAuthored.cs`, `Managed/Player/Program.cs` and `Samples/Orbit/Player.cpp`. Preserve the second UI revision's pointer-tap initialization.
- **Keep both main-branch corrections.** Register the new checks in [StudioChecks](../Tests/Managed/StudioChecks/Program.cs) while retaining `MeasurePlayClock` and its zero-byte assertion. Keep the extracted SDL revision validation in [PackageRenderer.ps1](../Tools/PackageRenderer.ps1) when adding the canvas to the SDK.
- **Separate the two film tests.** [Tests/Film.cpp](../Tests/Film.cpp) already implements `testWaterFilm()` for the renderer. The [recorder test](../build/core287/Work/Tests/Film.cpp) has its own `main()`. Give it a distinct file and test target.
- **Check native and managed compatibility.** Windows x64 player settings occupy 120 bytes in 284, 144 in 285 and 152 in 287. The script ABI stays at 50. Retain the explicit structure-size checks, package matching binaries and test mixed versions for clean rejection.
- **Remove hidden Starline dependencies.** [StarlineChecks.csproj](../build/core286/Checks/StarlineChecks.csproj) defaults to the old 285 runtime. [Course.py](../build/core286/Checks/Course.py) assumes historical output paths. The project can pick up a local `API/Cosmic.dll`. Resolve the selected engine explicitly. Preserve project ID `fcaa6573-d445-4a5f-8d02-441d3355e19f`, authored scripts, scene IDs, art and score generators, [character tooling](../Tools/CharacterStudy/Aster.py) and save compatibility. Keep caches and old binaries out of sample source.

## What counts as evidence

The [full Windows run](../build/Phase1A/Windows2/Verification.md) at `f93bc66` passed 14 stages and 144 native tests, including 94 GPU cases. Later clock and SDK fixes passed focused checks. The integrated UI and recorder have yet to pass that full suite. Count new tests separately. Preserve the existing coverage for Sponza, Lightwell, Orbit, Meridian, Switchyard, Relay, Marble Rack, Balance, Highline, Moonwake and Sunspire.

Use the [Starline reference run](../build/core286/Ready1/README.md) and [recorded input](../build/core286/Proof14/clean/Starline.creplay) to compare the candidate.

| Check | Existing result |
| --- | --- |
| Perfect course | 6,420 ticks, 36 stars, 10 jumps, zero impacts, 11,200 points and zero dropped ticks |
| State and authoring | 668 disk restores and 40 matching Studio and headless observations. Compare transforms, UI, sound and the restored edit scene. |
| Offline recording | 53.5 seconds, 3,210 frames at 60 fps and 2,568,000 stereo sample frames at 48 kHz |
| Visual comparisons | Direct and replay outputs matched. Restarting a process reset renderer history and caused a small image difference. Compare equivalent restart schedules. |
| Performance | Warm 1080p offscreen GPU medians on one RTX 5070 Ti were 4.82 ms with ray queries and 1.52 ms with raster rendering. Measure cold startup, slow frames, allocations and peak memory separately. |

The earlier graphics pressure crash remains unresolved. Other hardware and clean deployments still need verification. Keep public release separate from this integration decision.

**Disk discipline.** The cleanup removed 466.10 GiB of generated files on D. The proposed 50 GiB allowance for additional Phase 1B output is a planning estimate. Check current disk space, reuse incremental builds, isolate fresh verification output and retain useful evidence. Avoid simultaneous GPU benchmarks. No further cleanup was requested.
