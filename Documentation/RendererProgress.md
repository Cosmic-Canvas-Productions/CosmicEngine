# Cosmic renderer progress and handoff

For the 23–24 December integration, see the [renderer worklog](RendererWorklog.md), [native High timings](RendererWorklog.md#where-a-frame-spends-time) and [Studio lighting controls](Studio.md#light-a-scene). This page records the earlier handoff.

13 December 2026 · Windows x64 · C++23, Vulkan 1.3 and Slang

**Native and managed samples use the [shared engine loop](EngineCore.md).** The renderer can already run multiple independent projects. The [Sponza walkthrough](../Showcase.cmd) exercises visual quality. [Lightwell](../Samples/Lightwell) is a small playable game with its own [editable level](UsingRenderer.md#edit-a-level), cameras, object selection and simulation. It builds from the [local development kit](../build/Cosmic-124/Cosmic-Windows-x64-Release.zip) without the engine checkout or Sponza assets. The [Orbit player](Managed.md) exercises the same renderer with a serialized scene and C# script components.

| Decision | Recommendation | Remaining work |
| --- | --- | --- |
| Use the shared scene model | **Implemented** | [Validation](CoreEvidence.md) covers hierarchy changes, scene extraction, stale picks, script execution and material editing. |
| Build an editor around the API | **Ready for a prototype** | Build the hierarchy and inspector around [scene commands](Scenes.md) and the [catalog](AssetCatalog.md). |
| Offer a public download | **Hold** | Investigate two stability issues, verify more hardware, stabilize frame pacing and test packaging on clean machines. Review redistribution rights. |

[Try the evening scene](../Evening.cmd) · [Edit the board](../EditBoard.cmd) · [Run the game](../build/GalleryDemo/Release/CosmicLightwell.exe) · [Extract the player ZIP](../build/Cosmic-124/Lightwell-Windows-x64.zip) · [Use the kit](LocalSDK.md) · [See the measurements](RendererEvidence.md)

![Sponza in Cosmic at twilight](Sponza-Twilight.png)

**Windows handoff.** The [extracted player](RendererEvidence.md#using-the-renderer-from-a-game) passed automatic, raster and software tracing checks here. Run `CosmicLightwell.exe --runtime-check 4` from the extracted directory for a driver-only check on a second PC. The standalone game is the smallest package to move to another machine.

## When to move the main effort

**The first playable editing test passed.** The [Lightwell editor](UsingRenderer.md#edit-a-level) moved a ring through the second camera, saved and reloaded a copy, then deleted and restored the ring before collecting a GPU click. The restored ring kept its game ID and received a fresh renderer handle. All [24 play sessions](../build/firstEdit117.log) restored identical board images and 211,760,608 active bytes. This is a small game-specific implementation.

**The shared scene milestone now runs.** [Tests](../Tests/ScenePublication.cpp) load the Sponza column topology, remap material slots, move the parent and restore a deleted child. A separate GPU fixture renders repeated edit, undo and play cycles. Delayed clicks fail after a generation change and fresh clicks resolve again. The installed SDK repeats the CPU and GPU fixture checks.

[Core evidence](CoreEvidence.md) includes the old and new native games, a scene storage comparison, an independent managed replay and the [interactive Orbit sample](Managed.md). The outstanding engine work includes import dependencies and asynchronous loading, gameplay ECS policy, physics, script reload and editor UI. Keep scene changes behind the [publication boundary](Scenes.md#simulation-and-rendering).

## What works today

| Area | Running code | Remaining limit |
| --- | --- | --- |
| Frame execution | Dynamic rendering, a [compiled graph](../Engine/Renderer/Vulkan/FrameGraph.cpp), barriers, transient reuse, pipeline cache, timestamps and memory reports | One graphics queue and one presentation window per renderer. The native display pass is the public replacement point. |
| Geometry and assets | Visibility, G-buffer and forward paths, GPU culling, indirect draws, [keyed instances](SceneExtraction.md), skinning, cloth and [bounded texture streaming](TextureStreaming.md) | Streaming can now select three resolutions per pair. Sparse pages remain open. Geometry library swaps are blocking. Deformation is shared by instances of each primitive. |
| Lighting | Sun, mesh lights, [spotlights](LocalLights.md), shadow maps, inline ray queries, software traversal, [GTAO](Renderer.md#hierarchical-depth-and-gtao), surface-cache GI, reflections and progressive path tracing | Dense changes and camera cuts can exceed the frame budget. Raster-only fallback lacks full local-light visibility. |
| Materials and atmosphere | GGX, cutouts, transmissive sheets, glass, wet stone, area emitters, sky, clouds and volumetric fog | The [material API](../Engine/Renderer/Standard.hpp) covers a fixed set of surface types. General artist-defined materials remain future work. |
| Cameras and output | [Picking](UsingRenderer.md#picking-on-the-gpu), [camera groups](UsingRenderer.md#several-cameras-in-one-frame), [windowless rendering](UsingRenderer.md#rendering-without-a-window), temporal AA and upscaling, lens, shutter, metering, ACES 2.0, AgX, EXR and PNG | Additional cameras render to textures. Display output is SDR. |
| Diagnostics | Vulkan validation, CPU tests, debug views, timing percentiles, [device diagnostics and restart](UsingRenderer.md#device-diagnostics-and-restart) | Hardware measurements come from one Windows RTX 5070 Ti. Selecting software rays there does not establish performance on another GPU. |

## Evidence and budget

The supplied Sponza FBX contains 3,746,962 triangles. The full garden and fabric test reaches 5,731,928 triangles, 421 draw packets, 15 plants, 30,674 joints and seven cloth panels.

| Profile on this PC | Steady frame p95 | Camera change | Result |
| --- | ---: | ---: | --- |
| Lightwell, 1080p High | 7.40 ms | 7.61 ms GPU peak | Inside 16.7 ms in steady play |
| Palace, 1080p High | 11.52 ms | 18.62 ms | Steady 60 fps budget met |
| Animated garden, 1080p High | 26.41 ms | 35.07 ms | Steady 30 fps budget met |
| Animated garden, 960p → 1440p High | 24.23 ms | 31.68 ms | 30 fps budget met through all ten changes |
| Animated garden, native 1440p High | 37.80 ms | 55.67 ms | Over 33.3 ms even in steady play |

The [Sponza tests](RendererEvidence.md#presentation-feedback) used immediate presentation and adaptive lighting on camera changes, twice through a 915-frame script per profile. P95 covers 1,804 steady frames. The camera column includes waits up to two submissions after each change. These figures measure engine work through presentation. The [Lightwell test](UsingRenderer.md#verify-the-boundary) used 360 frames and reports only GPU time for the cut.

**For a 1440p display on this PC**, try the [walkthrough](../Showcase.cmd) with `--size 2560x1440 --render-scale .6666667 --cut-sampling adaptive`. It reconstructs a 1707 × 960 input. The [scripted test](../Tools/MeasureRenderer.ps1) uses both fabric types, automatic metering and 0.003 fog. The walkthrough uses banners, a different lens setup and 0.0025 fog.

* The [two-camera endurance run](Stability.md#measured-run) covered 108,000 offscreen frames, 599 cuts and 46,636 MiB of uploads. Active renderer allocations held at 1,513.14 MiB across 120 checkpoints with zero validation or texture failures. That is one hour of simulated time.
* [Presentation timing](RendererEvidence.md#presentation-feedback) returned 18,298 driver reports in 18,300 single-camera frames. In the reconstructed 1440p garden with FIFO, three of 1,579 usable output intervals reached 50 ms. A fast engine call does not guarantee a smooth display. The windows were hidden and physical latency remains unmeasured.
* [Two independent game builds](RendererEvidence.md#using-the-renderer-from-a-game) produced the same final image after 24 reloads apiece. All 110 [GPU picks](../Tests/Picking.cpp) passed. Publishing 65,536 moving parts from an ordered snapshot took a [median 2.84 ms](SceneExtraction.md#verification) with four CPU workers. This excludes game simulation, scene traversal and GPU uploads.
* The [93-test run](../build/release118.log) passed 92 cases. A hidden-window timing test stopped submitting while waiting for presentation feedback. The revised test keeps submitting unmeasured frames. It received [all 1,280 requested IDs](../build/clock119c/results.csv) in 20 repeat runs and passed a [focused retest](../build/focus121.log). The driver can still omit individual timing stages. The [first shared-loop run](../build/core124/release.log) subsequently passed all 100 then-registered tests. The [current 110-test run](../build/core124/meter110.log) passed with all 88 GPU cases. The [sample timing recorder](CoreEvidence.md#timing-recorder) now reserves benchmark history to avoid a measured stall on long runs. See the [steady timings and cut comparisons](CoreEvidence.md#sustained-1080p-runs).
* [Intermediate mip streaming](TextureStreaming.md#image-quality-under-a-fixed-budget) reduced average RGB error from 1.53% to 1.23% on an 80-frame lit tour at a 96 MiB detail limit. It transferred 65.00 MiB instead of 82.67 MiB. The peak error on initial loading rose from 3.48% to 3.76%. This remains an option to evaluate per game.
* [The portable build](../build/compat115suite.log) passed 32 of 32 tests with Sponza, BC7 cooking and the optional driver timing code disabled. [Removing a redundant shadow map](RendererEvidence.md#lighting) saved 64 MiB with all six Sponza HDR comparisons identical. An earlier [full run](../build/release109.log) exposed an intermittent access violation in the spotlight test. Three repeats and twelve additional launches with fresh or partially populated caches passed. A [separate diagnostic build](../build/spotStress110/output.log) then completed 32 cycles of four renderer lifetimes. Another [60 launches](../build/spotRound111/passes.csv) completed 240 renderer lifetimes. The cause remains open.
* [Software ray tracing](RendererEvidence.md#software-ray-tracing) lost the device during a moving flashlight test. After separating receiver selection from tracing, all nine full-scene HDR frames matched the full lighting rebuild exactly. Reusing the 22 fixed lights cut the median moving-light capture from **167 ms to 4.7 ms** in this short diagnostic. The first fill and indirect pass remain expensive. The updated solver finished a 900-frame diagnostic loop and [1,800 fully shaded frames](../build/litRelay116.csv) across two views. Validation stayed clean. The original cause and behavior on a non-RT device remain open.

## Work remaining before public release

| Priority | Risk | Evidence to close it |
| --- | --- | --- |
| 1 | Crash and recovery | Identify the [spotlight failure](RendererEvidence.md#startup-and-shutdown) and test [software GI stability](RendererEvidence.md#software-ray-tracing) on an additional driver under load. Repeat the complete suite and stress renderer startup and teardown. Validate recovery on real driver failures when available. [Controlled restarts](RendererEvidence.md#recovery) already work. |
| 2 | Frame pacing | Use [driver presentation feedback](UsingRenderer.md#measuring-presentation-timing) alongside CPU and GPU intervals during long sessions with input, cuts, streaming, resizing and two cameras. Set budgets for specific hardware tiers. Resolve or document the slowest garden cuts. |
| 3 | Asset and memory pressure | Test slower storage and constrained GPUs. Extend the first partial mip implementation to finer-grained paging and mesh residency. Verify that library replacement and upload cancellation preserve valid bindings. |
| 4 | Portability and distribution | Run the installed game and SDK on clean Windows systems with additional GPU families, including a non-RT device. Confirm feature fallbacks, binary compatibility and licenses for libraries, tools and example content. |

The [long-term design](RenderingArchitecture.md#01--product-decisions) also includes virtualized geometry, tiled textures, shadow pages, more physical materials and visual authoring. Schedule those against specific game or editor needs. The scene and simulation work can proceed in parallel with renderer testing.

![Lightwell, a separately built application using Cosmic](Lightwell.png)
