# Cosmic Engine

Cosmic is a Windows-first 3D game engine with a C++23 runtime, a Vulkan renderer, C# scripting and the Avalonia-based Cosmic Studio editor.

## Start developing on Windows

Use `main` for current work. Install the [Windows x64 toolchain](Documentation/BuildingFromGit.md#toolchain) and run these commands in **PowerShell 7.4 or newer**. The first build downloads dependencies. The editor and core tests work without the optional Sponza artwork.

```powershell
git clone https://github.com/Cosmic-Canvas-Productions/CosmicEngine.git
Set-Location CosmicEngine
.\Cosmic.ps1 Doctor
.\Cosmic.ps1 Test -Suite Core -Configuration Release
.\Cosmic.ps1 Build -Target StudioKit -Configuration Release
.\OpenStudio.ps1
```

**StudioKit** includes the editor, Player, command-line tools and MCP. After a successful Release build, `OpenStudio.cmd` opens the project chooser without rebuilding. Choose **New project**, enter a name and a location outside the engine’s generated folders, then select **Create project**.

| I want to… | Start here |
| --- | --- |
| Check the CPU core without .NET or a graphics SDK | [Core build and tests](Documentation/BuildingFromGit.md#1-check-the-core-in-isolation) |
| Work on the editor or build a game | [Studio guide](Documentation/Studio.md) · [C# projects](Documentation/Projects.md) · [Sample games](Documentation/GameExamples.md) |
| Change engine code and run focused tests | [Developer workflow](Documentation/BuildingFromGit.md#everyday-development) · [Build and storage](Documentation/Phase1CBuild.md) |
| Test the renderer with independent assets | [Lightwell](Documentation/UsingRenderer.md) · [Optional Sponza reference](Documentation/BuildingFromGit.md#with-the-284-visual-reference) |
| Review the latest checks and known issues | [Implementation record](Documentation/GeneralPurposeFixes.md) · [Asset import requirements](Documentation/AssetImportRequirements.md) |

A clone contains source, templates, tests and tracked sample assets. Local build outputs, recovery folders, project exports and the original Sponza art stay on the machine that created them. See [what to transfer separately](Documentation/BuildingFromGit.md#inputs-and-local-files) when handing off a game.

<details>
<summary>Milestones, packaged releases and earlier verification</summary>

The [milestone tags](Documentation/BuildingFromGit.md#milestone-tags) preserve each completed phase. To try the earlier Phase 3 Studio without building, download `Phase3-Studio.zip` from the [Windows release](https://github.com/Cosmic-Canvas-Productions/CosmicEngine/releases/tag/phase-3-studio-review), extract it and run `Open Studio.cmd`.

**[Cosmic Studio 3A–3L](Documentation/Phase3Report.md) is ready for Windows review.** The [Avalonia application](Documentation/Studio.md) is the only editor. See the [single-editor Windows results](Documentation/Benchmarks/Phase3.Single.json). From a prepared checkout, run `OpenStudio.cmd` or `.\OpenStudio.ps1` in PowerShell 7. Both open the project chooser. See [package and C# tools](Documentation/StudioPackages.md), [Bellwater](Templates/Bellwater/README.md), [verification](Documentation/OrbitVerification.md) and [screenshots and timings](Documentation/StudioReview/README.md).

**[Phase 2 engine foundations](Documentation/Phase2Report.md) passed local Windows verification.** [Scheduling](Documentation/Phase2B.md) · [Memory](Documentation/Phase2C.md) · [Streaming](Documentation/Phase2D.md) · [World and ECS](Documentation/Phase2E.md) · [Scripts and persistence](Documentation/Phase2F.md) · [Stability checks](Documentation/Phase2G.md)

**[Phase 2A performance and diagnostics](Documentation/Phase2A.md) passed local Windows verification.** [Implementation and verification report](Documentation/Phase2AReport.md) · [Measured workloads](Documentation/Benchmarks/)

**Phase 1C passed local verification.** The [Starline project](Samples/Starline/README.md) is in Git. The original `out/Staging/Phase1C-RC/` candidate contains `Play Starline.cmd` with isolated saves, `Open Starline.cmd`, `README.md` and `SHA256SUMS.txt`.

The [Phase 1C migration report](Documentation/Phase1CMigrationReport.md) records the migration, verification milestones, issues and disk use. Use `.\Cosmic.ps1 Doctor` and `.\Cosmic.ps1 Plan -Target StudioKit -Configuration Release` to inspect the local setup. All new build output belongs under `out/`.

**[Phase 1C decisions and implementation](Documentation/Phase1C.md)** · [Build and storage](Documentation/Phase1CBuild.md) · [Engine versions, upgrades and Hub](Documentation/Phase1CCompatibility.md) · [Verification ledger](Documentation/Phase1CVerification.md)

**[Build from a fresh Git checkout](Documentation/BuildingFromGit.md)** for the CPU core, Lightwell, Studio or the full Sponza comparison. Links under `out/`, `build/` and `Exports/` refer to local files.

**[Phase 1B](Documentation/Phase1B.md)** brings [game UI](Documentation/GameUI.md), [offline recording](Documentation/OfflineRecording.md) and [editable Starline](Samples/Starline/README.md) into one source tree. Keep the previous candidate (`build/Phase1B/RC/README.md`) and its private saves available for recovery.

[Overall development progress](Documentation/OverallProgress.md) covers the engine core, renderer, playable projects, measured performance and remaining work. See [script components](Documentation/ScriptComponents.md) to expose C# fields, link scene objects and change settings from the inspector or MCP.

</details>

## Engine core

Lightwell and Sponza use the same [application lifecycle and frame scheduler](Documentation/EngineCore.md). **Space** pauses Lightwell and **F6** advances one fixed tick while paused. Both samples accept `--diagnostics` to report frame retries and tracked application memory.

To edit Relay, build it with `.\Cosmic.ps1 Build -Target Relay -Configuration Release` alongside the Release StudioKit, then run `.\OpenStudio.ps1 -Sample Relay -Raster`. Press **F5** to play. To [create a game and attach C# scripts](Documentation/Projects.md), choose **New project** in the [Studio launcher](OpenStudio.cmd). Review projects before opening them with code execution enabled. See [controls](Documentation/Studio.md#navigate) and [MCP in the same session](Documentation/Studio.md#working-with-an-mcp-client).

If you have the historical Sunspire export, launch `Exports/Sunspire/Play.exe`. Move with **WASD**, jump with **Space** and enter a gate with **E**. Complete both islands and return to the observatory. Follow [the level guide](Documentation/GameLevels.md) to create a two-room game with shared progress in C#.

[Animate Mica](Documentation/CharacterGames.md) in the matching Studio kit. Generate the example GLB, create a project with `NewGame.ps1 -Character`, then use the attached C# component to blend between idle, walk and wave. See [native animation](Documentation/Animation.md) and the local verification notes in `build/core279/README.md`.

[Import and play sounds from C#](Documentation/AudioGames.md) and inspect the live mix in Studio or through MCP. The local comparison in `build/core284/README.md` covers exported samples. The historical recording `build/core281/Aster-Station.mp4` shows a character and rigid scenery from the same model.

Use the **Highline** template for character movement or **Moonwake** for reusable gameplay objects. The original machine also has a standalone export at `Exports/Moonwake/Play.exe`. Extract a complete Studio kit in a fresh directory and keep it separate from the launcher workspace.

Run `.\NewGame.ps1 -Template Balance -Name Balance -Destination ..\Balance` from the kit to [play and change a game](Documentation/Balance.md) built with [scene physics](Documentation/ScenePhysics.md). Open **Tools → Physics and contacts** for solver settings. For a new C# field ID or numeric type, see [upgrading saved values](Documentation/ScriptComponents.md#change-a-saved-field). Use **Build → Windows build profiles** to [make a local Windows player](Documentation/Export.md).

Try [Marble Rack](Documentation/BodyPools.md) in the Studio kit to see two physics bodies alternate between a socket and the track. Change the impulse in the inspector or through MCP. [Compare the two simulation paths](Documentation/BodyPoolEvidence.md).

[Play Relay](PlayRelay.cmd) to roll a marble around a six-pad course. Use **WASD** to roll and **Space** to brake. [Learn the course](Documentation/Relay.md), [attach rigid bodies in C#](Documentation/Physics.md) or inspect the [physics and game tests](Documentation/PhysicsEvidence.md). The optional Jolt module uses the same fixed clock in the player and MCP sessions.

[Play Switchyard](PlaySwitchyard.cmd) to run a 3D dispatch game. Press **Space** and match each cart to its platform with **W**, neutral or **S**. The [game guide](Documentation/Switchyard.md) includes the Windows download, how to build it and how to play through MCP. [The pilot](Documentation/SwitchyardEvidence.md) uses Flecs in one game module. The engine owns execution, input, C# components, transforms and rendering.

[Play Meridian](PlayMeridian.cmd) to run a C# game built from [imported glTF assets](Documentation/Content.md). Use **A/D** and **W/S** to turn the sun and moon beneath the red marker, then release the keys. **R** resets the puzzle. **F5** reloads compatible art changes. Run `.\PlayMeridian.cmd --check` to verify the scripted solution with a headless replay. The [starter guide](Tools/ManagedKit/README.md) shows how to create a new game from your own model, attach a script and make a standalone content pack.

[Define game actions](Documentation/Actions.md) in the C# project. The player supports keyboard, mouse and gamepad bindings. Use F7 to pause and F6 to step while paused. A human or an agent can record a session, replay a fixed range and [inspect the resulting scene through MCP](Documentation/Actions.md#give-a-recording-to-an-agent).

[Play Orbit](PlayOrbit.cmd) to run a serialized 3D scene with attached C# scripts. Use **A/D** to change the orbit and **W/S** to lift the ivory moon. Cosmic drives input, fixed ticks, scene publication and rendering. The [managed quickstart](Documentation/Managed.md) covers the optional .NET 10 build, writing a component and launching a local MCP server. The [scene guide](Documentation/Scenes.md) covers native commands, stable IDs, undo and isolated play. The [asset catalog](Documentation/AssetCatalog.md) connects authored IDs to the model. Humans and agents can [create a complete hierarchy](Documentation/Managed.md#creating-objects-together) with script attachments in one action, query asset references and request a Vulkan preview of the edit or play state.

```powershell
# After configuring the full Windows build below
.\Tools\BuildManaged.ps1 -Player
.\PlayOrbit.cmd
```

[Replace a C# build between plays](Documentation/ScriptReload.md) to keep the scene, settings, selection and undo history in one MCP session. The operator must explicitly enable replacement for a trusted assembly. See [the repeat tests](Documentation/ScriptReloadEvidence.md).

[Script diagnostics](Documentation/ScriptDiagnostics.md) identify the failing object, component and tick. Use the same records from the inspector, C# or an MCP client. See the [failure tests and measurements](Documentation/DiagnosticEvidence.md).

The Windows starter (`out/Staging/Phase1C-RC/Archives/Cosmic-Managed-Windows-x64.zip` in the historical staging area) lets you build C# gameplay and print an MCP configuration without rebuilding C++. See [the starter instructions](Tools/ManagedKit/README.md), [import, live reload and game measurements](Documentation/ContentEvidence.md) and [script component measurements](Documentation/ComponentEvidence.md). [Milestone 127](Documentation/SimulationEvidence.md) covers controls, transform timing, editing and recording. [Windows verification](Documentation/Phase1CVerification.md) lists the tested builds. The historical comparison files are `out/Clean/out/Tests/Windows-be0eb807c5094b1586b9c9343376d543/Verification.md`, `build/Phase1B/Windows/Verification.md` and `build/Windows-284/Verification.md`. [Earlier core measurements](Documentation/CoreEvidence.md) cover [sustained frame times](Documentation/CoreEvidence.md#sustained-1080p-runs), [continuous scripted simulation](Documentation/CoreEvidence.md#one-continuous-simulated-hour), CPU and allocation checks, [large scene files](Documentation/CoreEvidence.md#large-scene-files), [group creation](Documentation/CoreEvidence.md#grouped-authoring), [MCP stress tests](Documentation/CoreEvidence.md#long-running-mcp-session), the first Flecs evaluation and the rendered C# replay. The [gameplay study](Documentation/GameplayEvidence.md) compares Flecs with packed arrays for motion, optional components, defaults, structural changes and scene updates.

Build the simulation, playback controls and diagnostics tests without the Vulkan SDK, Slang, SDL or scene assets in a separate build directory.

```powershell
cmake -S . -B out/Build/win-x64/Core -A x64 -DCOSMIC_CORE_ONLY=ON
cmake --build out/Build/win-x64/Core --config Release --parallel 1
ctest --test-dir out/Build/win-x64/Core -C Release --output-on-failure
```

For the core and scene tests with GLM and yyjson, use a separate CPU build. Add `-DCOSMIC_CONTENT=ON` for the CPU importer and cooker. Add `-DCOSMIC_MANAGED=ON` to include content and test the scripting DLL with a [C17 client](Tests/ScriptBridge.c). The native tests run without .NET.

```powershell
cmake -S . -B out/Build/win-x64/Scene -A x64 -DCOSMIC_SCENE_ONLY=ON
cmake --build out/Build/win-x64/Scene --config Release --parallel 1
ctest --test-dir out/Build/win-x64/Scene -C Release --output-on-failure
```

An exported [Balance](Documentation/Balance.md#progress-between-launches) game can now continue from the last station. The [gameplay checks](Documentation/GameplayCheckpoints.md) include separate player launches and a failed tick immediately after a successful save. See the [startup and allocation comparison](Documentation/PlayStartupEvidence.md).

[Save and resume](Documentation/Checkpoints.md) walks through a script-controlled checkpoint. Choose **Desk fan** and use **Checkpoints** beside Play in a project. See the [storage and recovery tests](Documentation/CheckpointEvidence.md) and [play startup measurements](Documentation/PlayMeasurements.md).

In a trusted project with an editable library, use **Assets → Import model…** (glTF, GLB, FBX or OBJ) to [add models](Documentation/Studio.md#import-place-and-repair-art) and place copies. Studio and MCP share model IDs. Importing files through MCP requires an explicit grant. Studio can [reuse imported assets](Documentation/ContentCache.md) after reopening a project.

In a game project, press **Ctrl+P** to save a [prefab](Documentation/Prefabs.md) or place copies. The Studio library and local MCP tools use the same scene commands. Each placement makes independent objects that can be undone together.

## Sponza walkthrough

Sponza is the reference scene for renderer development and visual comparisons. It requires [separately supplied artwork and a reference build](Documentation/BuildingFromGit.md#with-the-284-visual-reference). Use the same camera preset and sampling settings for before-and-after captures.

[Launch the live tour](Showcase.cmd) after a Release build or [record the nine-shot walkthrough](Documentation/Showcase.md).

![Sponza at twilight with moving fabric, citrus trees and reflections on wet stone](Documentation/Sponza-Twilight.png)

[Walk the courtyard at dusk](Evening.cmd) to see [spotlights and volumetric beams](Documentation/LocalLights.md). Press **K** to switch on the handheld light.

Sponza uses a sun disk, the Kloppenheim HDR panorama and 22 [mesh lights](Documentation/Transport.md#mesh-lights) sampled on the original FBX diffusers and bulbs. Use `--sky atmosphere` for [physical daylight and twilight](Documentation/Transport.md#atmospheric-daylight). The [lighting and camera guide](Documentation/Transport.md) covers ray-traced shadows, the world-space surface cache, reflections, temporal AA, volumetric scattering, wet stone and progressive reference captures. The [lighting and display controls](Documentation/Renderer.md#lighting-and-display) let you compare ACES 2.0 and AgX at the same exposure. Supported devices use a single-sample visibility buffer, deferred lighting and [temporal GTAO](Documentation/Renderer.md#hierarchical-depth-and-gtao). See [render paths and diagnostic views](Documentation/Renderer.md#visibility-and-deferred-shading) for controls, the G-buffer layout and image comparisons.

The [window glass](Documentation/Transport.md#window-glass) reflects the surrounding scene and transmits light to the rooms behind it. Add [two-sided textiles](Documentation/Transport.md#textile-reflection-and-transmission) with `--fabric both`. Append [`--breeze 3.8 2.3`](Documentation/Deformation.md) to simulate all six banners and the sunshade. For a moving daylight study, try `--tour --clouds 0.60 --wind 14 -5 --fog 0.003 --meter auto --local-exposure 0.8`. The [cloud and wind controls](Documentation/Transport.md#clouds-and-wind) change both the visible sky and the light reaching the building.

For a moving sun and a fixed camera, try `--sun-time 2026-06-21T11:24:00Z --day-rate 480 --meter auto --local-exposure .9 --garden both --fabric banners`. The [solar clock](Documentation/Transport.md#solar-clock) accepts a UTC date, location, world orientation and time scale.

See the [renderer progress report](Documentation/RendererProgress.md) for running features, measured frame costs and the handoff to scene and gameplay work. Read the [rendering architecture draft](Documentation/RenderingArchitecture.md) for the approved direction, technical proposals and review questions.

Sponza 2022 by Frank Meinl and Anton Kaplanyan, Intel Sample Library. See the credits and terms in `ArtExamples/main_sponza/credits_license.txt` supplied with the scene.

[Texture streaming](Documentation/TextureStreaming.md) is optional. Add `--texture-mib 256` to keep a coarse version of the entire scene and stream high detail into a bounded pool. For offline captures use `--wait-textures` or keep the fully resident default. The optional [BC7 cooker](Documentation/TextureStreaming.md#compressed-detail) fits all 32 garden pairs and exact cutout masks into that 256 MiB detail budget.

## Try the renderer in a separate game

[Lightwell](Documentation/UsingRenderer.md) uses the standard rendering library and a separate level. Run `.\out\Build\win-x64\Desktop\GalleryDemo\Release\CosmicLightwell.exe` after a full build. To test on another Windows x64 machine, extract the standalone player produced by [the packaging script](Documentation/LocalSDK.md) and run `.\CosmicLightwell.exe --runtime-check 4`. Move the blue marble through the glowing rings by clicking or with **WASD**, switch cameras with **C**, change board styles with **V** and reload with **R**. You can also build Lightwell on its own without the Sponza files. Open [EditBoard.cmd](EditBoard.cmd) or press **F2** in Lightwell to [edit the level](Documentation/UsingRenderer.md#edit-a-level). Press **Enter** to play or return to editing.

For a local Windows x64 development kit, see [packaging and verification](Documentation/UsingRenderer.md#precompiled-windows-kit). A separate CMake project can link the Release libraries without building the engine or shaders.

To run the Windows checks together, use [VerifyWindows.ps1](Tools/VerifyWindows.ps1) after configuring the full engine with samples and tests. It records progress in `Verification.md` under a new output directory, verifies the extracted archives, runs CTest serially and checks that the tested executables stayed unchanged. Add `-Managed` to build the .NET player and test the C# starter. Use `-Switchyard` to include those checks and the Flecs game with its own extraction and replay tests. Use `-Physics` for the Jolt module, C# callbacks and Relay. Add `-Studio` to include the editor, its own kit and the project workflow. Studio also selects the managed and physics checks. With both native games available, `-ReferenceDirectory` optionally points to a previous runnable build for image and frame-time comparisons.

```powershell
.\Tools\VerifyWindows.ps1 -Managed
```

## Run the sample

Double-click `Showcase.cmd` for the moving garden scene. Left-click a surface to inspect its name, primitive, position and depth in the title bar. Shift-click to include glass. Press **Tab** to toggle a [second camera](Documentation/UsingRenderer.md#several-cameras-in-one-frame) and **Shift + Tab** to cycle its angle. Both views support picking. Drag with the right mouse button to take over, press **F** to rejoin the tour, or use **H** to change the light.

Run `.\out\Build\win-x64\Desktop\Release\CosmicSandbox.exe` for the default scene. You need a Vulkan 1.3 graphics driver. The executable finds the `Assets` folder beside it or one directory up, independently of the working directory. The camera flies freely through geometry. The [grouped gather](Documentation/Transport.md#grouped-indirect-lighting) automatically batches similar indirect rays on supported GPUs. For [temporal upscaling](Documentation/Transport.md#temporal-upscaling) at 1440p, try `--size 2560x1440 --render-scale .6666667`. The default renders at native resolution. Try `--fabric both --fog 0.003 --wet 0.53 --puddles 0.85` for the [optional textiles](Documentation/Transport.md#cutout-materials) and their reflections.

| Input | Action |
| --- | --- |
| Right drag | Look around |
| W A S D | Move forward, left, back and right |
| Q / E | Descend / ascend |
| Shift / wheel | Boost / adjust speed |
| 1 / 2 / 3 | Courtyard / upper gallery / arcade |
| C | Add a duplicate column in the courtyard, move it, then remove it. Use [`--animate-column`](Documentation/Transport.md#local-recapture) for a continuous sweep instead |
| H | Cycle lighting presets or advance the [solar clock](Documentation/Transport.md#solar-clock) by one hour |
| F / Space | Toggle the tour / pause or resume animation |
| J | Toggle water on the paving |
| P | Toggle the progressive path tracer when available |
| M | Toggle automatic exposure when started with `--meter auto` |
| B | Toggle [local exposure](Documentation/Transport.md#local-exposure) when started with `--local-exposure 1` |
| L | Switch between the normal composite and the sample luminance pass |
| T | Cycle ACES 2.0, AgX, filmic and neutral |
| Tab / Shift + Tab | Toggle the inset camera / cycle its angle |
| U / Shift + U | Change [render scale](Documentation/UsingRenderer.md#changing-resolution-while-playing) on the main camera / inset |
| [ / ] | Decrease / increase exposure by half a stop |
| R | Return to the starting view |
| Esc | Exit |

## Build on Windows

For the editor and Player, follow [Start developing on Windows](#start-developing-on-windows). The following instructions cover the optional renderer reference build.

Use a recent Visual Studio installation with Desktop development with C++, CMake 3.28 or newer with a matching Visual Studio generator, and a [Vulkan SDK](https://vulkan.lunarg.com/sdk/home#windows) containing `slangc`, Vulkan headers and the validation layer. The first configure downloads versioned source archives for [SDL3](https://github.com/libsdl-org/SDL), [GLM](https://github.com/g-truc/glm) and [Vulkan Memory Allocator](https://github.com/GPUOpen-LibrariesAndSDKs/VulkanMemoryAllocator). The [dependency inventory](Dependencies/Inputs.json) records the hashes, versions, consumers and licenses. [CMake](cmake/Inputs.cmake) checks each archive before use.

The renderer builds [SPIRV-Reflect](https://github.com/KhronosGroup/SPIRV-Reflect) from the SDK's `Source/SPIRV-Reflect` directory to check display shader interfaces. If your SDK omits those sources, point `-DCOSMIC_SPIRV_REFLECT_DIR=...` at a SPIRV-Reflect source checkout.

Keep the original `ArtExamples/main_sponza/NewSponza_Main_Yup_003.fbx`, `textures/` folder and `credits_license.txt` together. The [importer](Tools/ImportSponza.cpp) uses [ufbx](https://github.com/ufbx/ufbx/tree/v0.23.0) at build time. Its version 2 cache preserves mesh-local geometry, transforms into a meter-based world, UV channels and per-instance material assignments. CMake rebuilds the roughly 681 MiB cache when the FBX, textures or importer change. Normal launches reuse the cache. [BakeEnvironment](Tools/BakeEnvironment.cpp) processes `textures/kloppenheim_05_4k.hdr` into a separate 16 MiB lighting cache. [BakeSurfaces](Tools/BakeSurfaces.cpp) also builds `Sponza.ccards` for surface-cache GI and `Sponza.cbvh` for optional [software triangle traversal](Documentation/Transport.md#software-traversal). Both scenes use the precomputed [display table](Engine/Renderer/Display.clut), copied to `Assets/Display.clut` at build time. Blender and OpenColorIO are only needed to regenerate this file. Use `-DCOSMIC_SPONZA=OFF` to build without the Sponza assets.

With the Sponza sources in place, run these commands from the repository root in PowerShell.

```powershell
cmake --preset reference
cmake --build out/Build/win-x64/Desktop --config Release --target CosmicSandbox CosmicGraphTests CosmicSceneTests --parallel 1
.\out\Build\win-x64\Desktop\Release\CosmicSandbox.exe
```

The tested toolchain used Visual Studio 2026, CMake 4.4.4 and Vulkan SDK 1.4.363.0. CMake generates shader headers from the Slang sources. Rebuilding after editing a shader updates the executable.

## Lighting studies

```powershell
.\out\Build\win-x64\Desktop\Release\CosmicSandbox.exe --lighting golden --fog 0.006 --wet 0.53 --puddles 0.85
.\out\Build\win-x64\Desktop\Release\CosmicSandbox.exe --tour --fps 30 --quality high --meter auto --fog 0.003
.\out\Build\win-x64\Desktop\Release\CosmicSandbox.exe --tour --benchmark --frames 900 --fps 30 --size 2560x1440
.\out\Build\win-x64\Desktop\Release\CosmicSandbox.exe --path-trace --spp 4 --frames 128 --size 512x288 --capture out/reference.exr
```

For the [balcony garden](Documentation/Transport.md#foliage-and-flowers), add `--garden both --at 26.5 --lighting golden --sky atmosphere --meter auto`. Add [`--breeze 3.8 2.3`](Documentation/Deformation.md#courtyard-wind) to animate the branches, leaves, flowers and fruit. The optional geometry leaves the imported FBX and its baked files unchanged.

The default deferred path enables filtered GI when supported. Use `--rays off --gi off` for the shadow-map and image-based lighting path. Use a fixed `--ev100` to compare different lighting algorithms.

For [path-traced animation](Documentation/Transport.md#animated-path-traced-exposures), combine `--path-trace --subframes 16 --spp 4` with `--fps 24 --shutter-angle 180 --tour --frames 24 --sequence-exr out/path-take`. Each image integrates 64 paths per pixel across 16 camera and scene evaluations. Add `--garden both --fabric both --breeze 3.8 2.3` for moving plants and cloth.

For a [focus pull](Documentation/Transport.md#photographic-camera) between the near column and rear arcade, use `--at 7.5 --focal-mm 45 --f-stop 1.4 --focus 2 --rack-focus 12 4 --blades 7`. Use `--tour --fps 30 --shutter-angle 180` for a 1/60 s [motion exposure](Documentation/Transport.md#shutter-and-exposure-time). Add `--frames 90 --sequence-exr out/take` to save three seconds of linear frames. The sandbox saves [driver pipelines](Documentation/Renderer.md#pipeline-startup-and-storage) beside the program for faster restarts.

## Validate and capture

```powershell
ctest --test-dir out/Build/win-x64/Desktop -C Release --output-on-failure
.\out\Build\win-x64\Desktop\Release\CosmicSandbox.exe --validation --capture out/preview.png
.\out\Build\win-x64\Desktop\Release\CosmicSandbox.exe --validation --profile --view 1 --capture out/culled.png
.\out\Build\win-x64\Desktop\Release\CosmicSandbox.exe --direct --view 1 --capture out/direct.png
.\out\Build\win-x64\Desktop\Release\CosmicSandbox.exe --profile --column --capture out/column.png
.\out\Build\win-x64\Desktop\Release\CosmicSandbox.exe --profile --luminance --capture out/luminance-preview.png
.\out\Build\win-x64\Desktop\Release\CosmicSandbox.exe --view 3 --capture out/arcade.png
.\out\Build\win-x64\Desktop\Release\CosmicSandbox.exe --frames 16 --tonemap aces --capture out/lighting-aces.png
.\out\Build\win-x64\Desktop\Release\CosmicSandbox.exe --frames 16 --tonemap agx --capture out/lighting-agx.png
.\out\Build\win-x64\Desktop\Release\CosmicSandbox.exe --view 3 --ev100 6 --sun-lux 0 --sky-lux 0 --capture out/lamps.png
.\out\Build\win-x64\Desktop\Release\CosmicSandbox.exe --debug photometry --capture out/meter.png
.\out\Build\win-x64\Desktop\Release\CosmicSandbox.exe --color-chart --tonemap agx --capture out/agx-chart.png
.\out\Build\win-x64\Desktop\Release\CosmicSandbox.exe --visibility --debug ids --capture out/triangles.png
.\out\Build\win-x64\Desktop\Release\CosmicSandbox.exe --debug normal --capture out/normals.png
.\out\Build\win-x64\Desktop\Release\CosmicSandbox.exe --gbuffer --capture out/gbuffer.png
.\out\Build\win-x64\Desktop\Release\CosmicSandbox.exe --debug ao --frames 16 --capture out/ambient.png
.\out\Build\win-x64\Desktop\Release\CosmicSandbox.exe --debug hiz --capture out/pyramid.png
.\out\Build\win-x64\Desktop\Release\CosmicSandbox.exe --ao spatial --ao-radius 0.6
.\out\Build\win-x64\Desktop\Release\CosmicSandbox.exe --ao off
.\out\Build\win-x64\Desktop\Release\CosmicSandbox.exe --forward
.\out\Build\win-x64\Desktop\Release\CosmicSandbox.exe --forward --no-msaa
.\out\Build\win-x64\Desktop\Release\CosmicSandbox.exe --orrery
```

The CPU tests cover 507 frame graph configurations, physical water layers, reversed depth, instance handles, material overrides, transformed bounds, motion history, frustum planes, batch limits and hardware fallbacks. Run them separately with `ctest --test-dir out/Build/win-x64/Desktop -C Release -L cpu`.

The GPU smoke tests cover the default deferred courtyard, forward rendering with 4× MSAA when available, the single-sample forward gallery, camera and instance velocity, the procedural orrery and a [custom display pass](Samples/Renderer/Luminance.slang). Each smoke test presents 24 frames, resizes from 640×360 to 960×600, moves the camera and checks capture size and colors. The display test changes pipelines with frames in flight and verifies recovery after rejected replacements. Tests use hidden windows, a desktop session, swapchain readback and the Khronos validation layer with `VK_LAYER_VALIDATE_SYNC=1`. Use `ctest --test-dir out/Build/win-x64/Desktop -C Release -V` to see device and sample counts.

Run `ctest --test-dir out/Build/win-x64/Desktop -C Release -R "renderer.(photometry|display_reference)" -V` to check point-light falloff, sky normalization, exposure and 512 OpenColorIO patches per display view.

The Sponza AO tests check the depth pyramid, isolate direct and emissive lighting and compare spatial and temporal GTAO against a CPU ray reference. The history test covers camera movement, cuts, resize and disocclusion. Use `ctest --test-dir out/Build/win-x64/Desktop -C Release -R renderer.ao -V` to see the results.

The Sponza build also runs `renderer.instances`. It duplicates a column, moves it, removes it and reuses the slot. The test compares five captures, including the shadow of a column outside the camera frustum. It checks shadow invalidation and verifies that steady frames upload zero scene records.

Sponza uses GPU frustum culling and indexed indirect drawing on supported devices. Use `--direct` for the unculled reference or `--fixed-indirect` to exercise the fallback without GPU draw counts. The three `renderer.visibility` tests compare captures from these paths, automatic selection and normal rendering without diagnostics on the same GPU. They also compare visibility resolve against conventional G-buffer rasterization and verify the courtyard triangle colors across submission modes when supported. Run them with `ctest --test-dir out/Build/win-x64/Desktop -C Release -R renderer.visibility -V`.

Run [MeasureRenderer.ps1](Tools/MeasureRenderer.ps1) for the repeatable 1080p and 1440p timing scenarios in the [progress report](Documentation/RendererProgress.md). Use `-Repeat 2` to repeat every workload. Both the sandbox and Lightwell accept `--benchmark-csv output.csv` to record frame times, pass times, first presentation work and mid-run camera cuts. Timelines are written after rendering finishes. Use [`--offscreen`](Documentation/UsingRenderer.md#rendering-without-a-window) for images, sequences or benchmarks without SDL video or a swapchain. The measurement script accepts `-Presentation immediate`, `fifo`, `mailbox` or `offscreen`. On a window, add [`-PresentTiming`](Documentation/UsingRenderer.md#measuring-presentation-timing) for driver feedback. Both applications expose `--present-timing` and `--present fifo`, `mailbox` or `immediate`.

Use `--profile` to print scene uploads, shadow updates, primitive counts, indirect calls, graph steps, barriers, resource lifetimes, [image storage and heap usage](Documentation/Renderer.md#image-storage-and-memory-reporting) and GPU timestamp intervals when available. The [renderer guide](Documentation/Renderer.md) describes the graph, [culling](Documentation/Renderer.md#gpu-frustum-culling) and the C++ display pass interface.

Use `--capture path.png` to save a single deterministic frame and exit. Add `--frames 16` to accumulate history before saving. Use `--smoke --capture path.png` to capture and verify the last frame of the resize test.

To test [texture streaming](Documentation/TextureStreaming.md#streaming-an-intermediate-mip) with the optional BC7 cooker enabled, add `--texture-format bc7 --texture-mib 96 --texture-half-mib 34 --upload-kib 2048` to the sandbox launch. This reserves 34 MiB of the 96 MiB detail budget for mip 1. The permanent low-resolution images are separate.

For longer memory and stability checks, use [session logging](Documentation/Stability.md) with `--soak-csv`. It keeps a bounded timing history and records allocator, process, camera and streaming counters.

## Package locally

For a complete local Release check, start with the configured Windows x64 build above and install the .NET 10 SDK. [VerifyWindows.ps1](Tools/VerifyWindows.ps1) builds the native and managed targets, verifies the extracted SDK, game and C# starter, then runs the full native suite in series. It keeps logs, hashes and a Markdown verification record in a fresh directory. The command below includes Studio, the C# player, Relay and Switchyard. Omit both switches for native checks only. Add `-ReferenceDirectory PATH` to compare with a preserved directory containing both native players and their matching `Assets` folder. Keep other GPU workloads idle during the comparison.

```powershell
.\Tools\VerifyWindows.ps1 -Studio -Switchyard
```

For just the Sponza sandbox, use the normal CMake install.

```powershell
cmake --install out/Build/win-x64/Desktop --config Release --prefix out/Staging/CosmicSandbox-Windows-x64
```

The default install includes the imported scene and lighting caches, display tables and supplied credits for local testing. Use a separate build directory with `-DCOSMIC_SPONZA=OFF` for an engine sample without those assets. The [renderer design](Documentation/Renderer.md) records the current limits, ECS recommendation and next milestones.
