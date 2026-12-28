# Using the renderer from a game

[Lightwell](../Samples/Lightwell) is a small standalone C++ game and a test of the public rendering path. It owns its rules, fixed simulation step, cameras and editable [level](../Samples/Lightwell/Gallery.level). It can build without the sandbox, Intel assets, FBX importer, panorama baker or internal Vulkan headers in the game code. Sponza remains the scene for visual and lighting comparisons.

![Lightwell board and gallery rendered by Cosmic](Lightwell.png)

## Build and play on Windows

Use the engine [build prerequisites](../README.md) including the C++23 toolchain, CMake, Vulkan SDK with Slang and a Vulkan 1.3 driver. Run from the engine root.

```powershell
cmake -S Samples/Lightwell -B out/Build/win-x64/Lightwell -A x64
cmake --build out/Build/win-x64/Lightwell --config Release --target CosmicLightwell --parallel 1
cmake --install out/Build/win-x64/Lightwell --config Release --prefix out/Staging/Lightwell-Windows-x64
.\out\Staging\Lightwell-Windows-x64\CosmicLightwell.exe
```

The normal engine build also produces `out/Build/win-x64/Desktop/GalleryDemo/Release/CosmicLightwell.exe`. The standalone install contains the executable, `Assets/Gallery.level`, `Assets/Display.clut` and third-party notices. Keep these together. A parent CMake project controls its own MSVC runtime selection.

**Click on the board** to steer the marble toward a point or use **WASD**. Roll through the glowing rings in order. Steer around posts and use WASD to interrupt a move. **C** changes cameras and controls follow the current camera. **Tab** opens a clickable overhead view. **Shift + Tab** changes its angle. **V** swaps the board, textures and meshes while keeping the score, camera and marble in place. Start directly on the red board with `--style carnelian`. **Space** pauses. **F6** runs one simulation tick while paused. **R** reloads the file and resets the marble. **Esc** exits. Edit the installed `Assets/Gallery.level` while playing, then press **R**. A malformed replacement leaves the current session active and puts the error in the title. All coordinates are meters. The level format is specific to this game.

## Edit a level

Run [EditBoard.cmd](../EditBoard.cmd) or use `CosmicLightwell.exe --edit --inset`. Press **F1** for controls. A board edit updates the same [render scene](SceneExtraction.md) in both views. Select a ring, post or marble in either camera and click an empty spot to move it. Right-click clears the selection or cancels placement.

| Action | Control |
| --- | --- |
| Enter the board editor | F2 |
| Place a ring or post | T or B, then click |
| Change ring order | Page Up or Page Down |
| Change post radius | − or + |
| Remove ring or post | Delete |
| Undo or redo | Ctrl+Z or Ctrl+Y |
| Save a copy next to the original | Ctrl+S |
| Load the latest saved copy | R |
| Play from the starting point or return to editing | Enter |

Each save creates a new file, such as `Assets/Gallery-edit-1.level`. The current filename appears in the window title after saving. Drop that file on EditBoard.cmd or run `CosmicLightwell.exe --edit --level "path/to/Gallery-edit-1.level"` to reopen it. The game asks before discarding unsaved edits on reload or exit.

**What persists.** The [level loader and writer](../Samples/Lightwell/Board.cpp) accept the original format and write version 2. A legacy level gets positive object IDs in file order. The marble owns ID zero. Each saved ring or post has its own ID, independent of order. The file includes the next unused ID, all camera poses and their up vectors. Saved field of view is in radians for exact float round trips. Hand-authored `camera` lines still accept degrees. The [game](../Samples/Lightwell/Editing.cpp) owns the undo stack and selection. Camera presets and gameplay state stay separate. Playing leaves the edited level intact, and stopping restores the active edit camera, selection and starting marble.

**How to verify it.** Run `CosmicLightwell.exe --edit-check 24` with the supplied board and Vulkan validation installed. The [test](../Samples/Lightwell/EditChecks.cpp) uses an offscreen camera pair. It moves the first ring with GPU picks, saves and reloads a copy, deletes and restores the ring with a pending pick, rejects the obsolete handle, and compares restored frames and active allocations over repeated previews. Add `--raster` or `--software` to change the tracing path. This exercises the game integration. Other games can use a different file format or registry.

## Precompiled Windows kit

The [local development kit](LocalSDK.md) supports a standalone game using `find_package(Cosmic CONFIG REQUIRED)`. From the engine root with an existing x64 MSVC build directory, run the following command.

```powershell
./Tools/PackageRenderer.ps1 -Build build -Cycles 24
```

[The packaging tool](../Tools/PackageRenderer.ps1) installs only the `CosmicSDK` component, creates a ZIP, extracts it into a new directory, [checks playback with four concurrent clients](../Tests/SDK/PlaybackStress.cpp), checks scene publication and delayed GPU hits, builds the example in a separate project and checks the installed game. The GPU check requires the validation layer. Use `-SkipGpu` to run only the build, installation, CPU scene, playback and game logic checks. The ZIP contains the Release libraries, public C++ headers, SDL and GLM headers, runtime transform, notices and Lightwell source. A game built from the ZIP still needs the Vulkan loader import library at link time. It does not need the engine source, Sponza or Slang.

## Connect a new application

The [Lightwell build](../Samples/Lightwell/CMakeLists.txt) consumes the renderer as a CMake subdirectory. A project with Cosmic checked out under `external/Cosmic` can use the same commands.

```cmake
cmake_minimum_required(VERSION 3.28)
project(MyGame LANGUAGES C CXX)
add_subdirectory(external/Cosmic cosmic EXCLUDE_FROM_ALL)
add_executable(MyGame Main.cpp)
cosmic_target_runtime(MyGame)
install(TARGETS MyGame RUNTIME DESTINATION .)
cosmic_install_runtime()
```

`cosmic_target_runtime` links `Cosmic::Application`, `Cosmic::Renderer` and SDL3 and stages the display transform next to the executable. Install your own levels and assets as part of your game. Call `cosmic_install_runtime` once for applications sharing an install directory.

For authored scenes, also link `Cosmic::SceneRenderer`. [The scene guide](Scenes.md) covers stable IDs, component updates and publication. [Orbit](Managed.md) uses this path with a C# project.

Both samples use the [engine-owned application loop](EngineCore.md) for startup, events and presentation retries. The following steps also work when integrating the renderer directly into an existing host.

1. Initialize SDL video and create a Vulkan window. Keep it alive until after renderer destruction.
2. Build [mesh sources and texture layers](../Engine/Renderer/StandardModel.hpp). Use local triangle indices. Multiple sections must partition the index list in order. Give every section a material binding. Layer dimensions must agree within each of the two arrays. Supply one square RGBA8 image per array per layer. Base color is sRGB. The linear surface image contains [normal XY](Renderer.md#normal-map-convention), roughness and metalness. Red above 0.5 tilts toward increasing U. Green above 0.5 tilts toward decreasing V. See the [material conventions](../Engine/Renderer/Standard.hpp) for foliage, cutouts, panes and decals.
3. Build a model once and call `createScene()` for each game world. Inputs are copied into the model. The geometry view borrows the model during construction or replacement. Keep the model if you intend to create more worlds from it. A null environment selects a uniform, unit-illuminance sky. GI chart density defaults to 16 texels per local meter. Pass zero to skip baking charts for a project that only uses environment lighting.
4. Give each game object its own identity and store its live render instance in the extraction layer. Use `setTransform`, `setMaterial` and `remove`. Handles carry the scene and generation. Never save them as asset or entity IDs.
5. Supply a camera and lighting state every frame. Advance the fixed-step simulation independently of presentation. Mark a discontinuity with `cut`, keep it set until `render` accepts the new view and call `resize` after a pixel-size change. Suspend presentation while minimized. The [game loop](../Samples/Lightwell/Main.cpp) shows how to retry a rebuilt swapchain.

The following excerpt assumes a live SDL window, one or more mesh sources with a single section on the first mesh, and at least one texture layer.

```cpp
#include <Renderer/StandardModel.hpp>
#include <array>

const std::array materials{cosmic::standard::opaque(0)};
cosmic::standard::Model model(meshes, layers, materials);
auto geometry = model.geometry();
cosmic::Renderer renderer(*window, geometry, cosmic::standard::shaders(geometry), {});
auto world = model.createScene();
auto player = world->add(0, glm::mat4(1), std::array{0u});

cosmic::View view{{0, 1, 4}, {0, 0, 0}, glm::radians(55.f), 0.f, true};
world->setTransform(player, playerTransform);
if (renderer.render(view, *world)) view.cut = false;
```

[Gallery.cpp](../Samples/Lightwell/Gallery.cpp) builds an entire scene this way, including a real emissive mesh. Use `Renderer::info()` to inspect the selected device, path, ray backend, GI, samples, limits, timestamps and presentation-independent features. `presentMode()` gives the actual presentation mode. `sceneStats()` gives the last submitted path and upload work. For a live overlay, `memorySummary()` returns the primary raster size, active allocation bytes and transient image bytes. `memoryStats()` adds per-heap active and reserved memory, driver budget information when available and named attachments.

## Connecting a scene module

Use [keyed instance extraction](SceneExtraction.md) to publish a complete snapshot of game objects. A stable key survives a reordered update. Deleting a part or replacing its mesh invalidates outstanding picks for the old generation. [Lightwell](../Samples/Lightwell/Gallery.cpp) uses extraction for the marble, target rings and active marker. It creates the static architecture through ordinary instance calls.

## Cameras, worlds and level changes

Pass a [CameraPose](../Engine/Renderer/Camera.hpp) to `view.setCamera(pose)`. The vertical field of view is in radians. A top-down camera can use `{0,0,-1}` for its up vector. Use `CameraFrame(pose, width/float(height))` with the displayed aspect for projection and rays. UV starts at the top left. The center of a pixel is at `(pixel + 0.5) / extent`. Screen depth is distance in meters along the camera axis. The result is independent of temporal jitter. Points beyond the lateral frustum may project to UV outside the image.

A render scene can start empty and remain valid when its last object is removed. Rebuild and bind the mesh light list after moving, adding or deleting emitting objects. Duplicate resize events preserve presentation and camera history. A switch between real time and the path reference replaces frame targets while retaining presentation. The surface and target revisions in `renderer.info()` track both changes. Each accepted submission advances `sceneStats().submissionId`. A successful camera cut restarts `viewPhase`. Invalid camera, material and stale emitter inputs leave both counters alone.

For a new level with the same meshes and textures, create another scene from the model. For different geometry, construct the new model and world first. The [game's style switch](../Samples/Lightwell/Main.cpp) stages a new session and exchanges it with the current one only after success.

```cpp
auto nextWorld = nextModel.createScene();
// Populate nextWorld, then call between frames on the render thread.
auto streams = nextModel.geometry();
renderer.replaceGeometry(streams, cosmic::standard::shaders(streams));
world.swap(nextWorld);
view.cut = true;
```

This synchronous operation waits for previous GPU work and keeps the old library alive while staging the replacement. Budget transient space for both. It retains the window and device, resets view history and advances `renderer.info().geometryRevision` on success. A rejected candidate keeps the old scene active. A typed scene from an unrelated model is rejected even when its mesh indices are in range. Raw geometry users can provide their own `GeometryKey` on both sides. The boundary covers a complete library. Fine-grained streaming, per-scene GPU work on the next submission and recovery after a device fault have different lifetimes.

The game has its own simple simulation. It does not depend on an ECS, a general physics library, C# or an editor.

## Window and surface recovery

Call `resize()` after the pixel size changes. The next frame checks the drawable extent. A minimized or zero-sized window suspends presentation. Keep the pending camera cut, pick request and capture filename when `render` or `renderViews` returns false. Pump window events and retry the same simulation state once the window is available. The GPU may have completed work on an unsuccessful presentation. The submission counter can advance. Camera groups publish their picks together on success.

The [presentation code](../Engine/Renderer/Vulkan/Presentation.cpp) accepts a suboptimal image and requests a new swapchain. An out-of-date image needs a retry. If [acquisition](https://docs.vulkan.org/refpages/latest/refpages/source/vkAcquireNextImageKHR.html), [presentation](https://docs.vulkan.org/refpages/latest/refpages/source/vkQueuePresentKHR.html) or a swapchain query reports a lost surface, the next window frame drains outstanding GPU work, removes the swapchain and reconnects to the same SDL window. The [replacement](../Engine/Renderer/Vulkan/Device.cpp) checks presentation support on the current graphics queue. Failure to create the SDL surface or reuse the queue raises an exception. A new window or another physical device requires a new renderer.

Use `recreateSurface()` to explicitly request the same recovery path. Multiple requests before a window frame count once. Inspect `info().surfaceReconnects` for native replacements, `surfaceRevision` for swapchains and `targetRevision` for primary working images. An unchanged extent and display format allow temporal history to continue. Test this in [Lightwell](../Samples/Lightwell/Main.cpp) with `--smoke`. Tests use real surface replacements and synthetic error codes. Loss of the physical device is a separate failure.

## Diagnosing Vulkan pipeline and gather costs

The Player and its `--authored` capture mode accept two independent diagnostic options.

- `--serial-pipelines` runs each pipeline compilation batch on a single worker. Use identical input, renderer settings and cache state to compare startup against the default parallel schedule.
- `--pipeline-statistics` asks the Vulkan driver for executable statistics when supported. The names, units and number of executables depend on the driver. This flag can change compilation cost and cache hits. Leave it off for ordinary startup and pacing comparisons.

On queues with timestamp support, `--pipeline-statistics` also reports `Gather intervals (ms)` for the first region of each grouped gather submission. This works independently of executable statistics. Match the submission number to the trace and check the printed region against the full raster extent. Large views can span multiple regions. Classification includes counter setup. Each subsequent interval includes the preceding synchronization. The [pass profiler](../Engine/Renderer/Vulkan/PassProfiler.cpp) reads the detail markers after the existing frame fence. The normal `cosmic.gather` time already includes this work. Keep the detail intervals separate from frame totals.

For the Lit deferred path, the flag also prints `Lighting intervals (ms)` per submission. The [lighting markers](../Engine/Renderer/Vulkan/LightingMarkers.hpp) split the existing `cosmic.lighting` duration into full-screen lighting and setup, unordered overlays, sorted alpha, RGB transmission, rough backdrop copies, dielectric panes and any unclassified tail. Consecutive draws of the same kind share one interval. The 32nd transition assigns the remaining time to `other`. Each interval includes neighboring setup and synchronization. Timestamp writes can affect overlap. Never add these intervals to the parent time.

The same flag prints `Gather counters` after the last stage of that region. In the [standard shader](../Engine/Renderer/Standard/GroupedGather.slang), `baseFront` and `layeredFront` count front-list entries. `baseBack` and `layeredBack` include any retries appended by the broad and sheet passes. `filmRetry` and `baseRetry` count narrow-pass retries sent to the full integrators. Packs without a sharp base pass use a five-word header and omit `baseRetry`. When the sharp pass runs and `baseBack` is nonzero, divide `baseRetry` by `baseBack` for its retry fraction. Paired sheets can appear in both lists. Adding all counts would overstate the pixel count. The fenced counter copy follows the last stage marker and adds work to the overall diagnostic frame.

With both options enabled on a device with heap-budget support, each startup job logs its label, job index, submitted shader bytes, and the local usage, budget and allocator reserve before and after the call. A driver can delay releasing memory. These estimates show when usage changed and do not identify an allocation's owner. Compare ordinary traces using the `beforePipelines` and `afterPipelines` samples. See the [1080p measurements](PerformanceArchitectureReport.md).

## Measuring presentation timing

In the game Player, use `--visible --frames 480 --trace Launch.json --benchmark-csv Pacing.csv --diagnostics` for interactive pacing. This mode consumes live input and elapsed time. The frame limit bounds the run. Closing the window or calling `RequestExit()` from game code can finish earlier. The CSV retains up to 65,536 frames. A trace can also run without a CSV. For live verification add `--record Input.creplay --verify`.

Use `--window-check --frames 480` instead for a hidden swapchain with a scripted pause and resume. Offscreen runs do not request presentation feedback. In either window mode `IntervalMs` measures CPU submissions. Inspect `QueueEndMs`, `DequeuedMs` and the pixel columns separately. A driver or occluded window may leave those observations blank. Compare elapsed intervals within a single reported clock domain and swapchain.

Use `--present-timing` on either sample to request driver feedback during a benchmark. These are elapsed times between presentation stages on the same swapchain. They complement the CPU frame interval and GPU pass timings. They cannot establish input latency or the time at which the whole image reaches a player.

```powershell
./out/Build/win-x64/Desktop/Release/CosmicSandbox.exe --benchmark-csv out/windows.csv --present-timing --present fifo --size 1920x1080 --frames 915 --tour --fps 30 --quality high --cut-sampling adaptive
./Tools/MeasureRenderer.ps1 -Presentation fifo -PresentTiming -AdaptiveCuts -Frames 915 -Profile Play,Detail -Repeat 2
```

The measurement script advances the camera and animation at 30 simulation steps per second by default. This sets the distance traveled between frames independently of how quickly the GPU renders them. For motion at 60 steps per second, double the frame count to cover the same tour. Keep the simulation rate fixed when comparing renderer changes.

```powershell
./Tools/MeasureRenderer.ps1 -SimulationFps 60 -Frames 1830 -Repeat 2 -AdaptiveCuts -Presentation offscreen -Profile Garden
```

To pool repeated runs, assign a new output directory to the measurement script. The [summary tool](../Tools/SummarizeRenderer.ps1) reads individual frame samples. It keeps directories separate and rejects duplicate rounds, missing rows and incompatible settings within a profile.

```powershell
./Tools/MeasureRenderer.ps1 -OutputDirectory out/Pacing -Presentation fifo -PresentTiming -AdaptiveCuts -Frames 915 -Profile Play,Detail -Repeat 2
$summary = ./Tools/SummarizeRenderer.ps1 out/Pacing -Pass cosmic.gather
$summary | Format-Table Profile,Steady,FrameP95Ms,GpuP95Ms,CutPeakMaxMs,FirstPixelOutCount,FirstPixelOutP95Ms
$summary | Export-Csv out/Pacing/Pooled.csv -NoTypeInformation
```

`Results.csv` records each run's arguments, adapter, driver, actual presentation mode and executable SHA-256. `Assets.csv` lists the cooked Sponza files found alongside the executable or one directory up, hashed after the runs. Compare these fingerprints when changing machines. Older logs can lack driver or hash fields.

The pooled report uses the same nearest-rank percentiles as the engine. `Steady` excludes warm-up and cut frames. `CutPeakMaxMs` is the maximum engine time across a change and the next two calls. The following calls also contribute to the steady distribution. Requests, reports and individual stage counts in this summary cover steady frames. The per-run log includes all frames in its raw timestamp counts. Use `-Pass` for additional columns from the timeline. Unavailable measurements stay empty.

The [benchmark](../Engine/Diagnostics/Benchmark.cpp) records four possible stages. `QueueEndNs` covers the presentation queue work, including waiting for the render semaphore. `DequeuedNs` records departure from the presentation request queue. `FirstPixelOutNs` records the first pixel leaving the presentation engine. Only `FirstPixelVisibleNs` refers to visibility on the display. Availability depends on the system and surface. The [Vulkan definitions](https://docs.vulkan.org/refpages/latest/refpages/source/VkPresentStageFlagBitsEXT.html) distinguish these events.

**Read the counts before the percentiles.** An implementation can complete a report with a missing timestamp. A hidden or occluded window can have especially low coverage. Each `Ms` column is the difference of consecutive valid timestamps for that stage, divided by one million. A missing value, clock change, renewed swapchain or backward timestamp leaves a blank. The summary counts available timestamps and usable intervals separately. Missing feedback alone cannot establish that the driver dropped a frame. Automated runs use hidden windows.

Set `view.skipPresentTiming = true` on window frames that should keep the swapchain active without requesting more reports. This can help retire measurements on a hidden window. Keep polling between frames. [Completed records](https://docs.vulkan.org/refpages/latest/refpages/source/vkGetPastPresentationTimingEXT.html) release queue slots. A bounded waiting period protects the application if the window system stops providing feedback. The benchmark itself does not append extra game frames.

```cpp
// Before constructing the window renderer
options.presentTiming = true;

// After submitting a window frame
std::array<cosmic::PresentTiming, 16> reports;
while (auto count = renderer.readPresentationTimings(reports)) {
    for (uint32_t i = 0; i < count; ++i) {
        const auto& sample = reports[i];
        // Join sample.submissionId to the window's SceneStats.
        // Store the raw 64-bit values before computing intervals.
    }
}
```

* `info().presentation.active` is available after swapchain creation. The [Vulkan implementation](../Engine/Renderer/Vulkan/PresentationClock.cpp) checks the instance, physical device, surface, commands and clock support. The feature is optional and disabled by default. It sets no target presentation time. Offscreen renderers and systems without [VK_EXT_present_timing](https://docs.vulkan.org/refpages/latest/refpages/source/VK_EXT_present_timing.html) continue to report ordinary pass timings.
* Poll between frames on the render thread. A 64-entry queue limits outstanding reports. When full, the renderer keeps presenting without requests until reads free slots. `SceneStats::presentationTimed` indicates that the frame requested feedback. Each camera has a submission ID, but only the window view requests a report. A geometry exchange that preserves the swapchain keeps its outstanding reports. A replacement swapchain retires them.
* [The driver may return results later](https://docs.vulkan.org/refpages/latest/refpages/source/vkGetPastPresentationTimingEXT.html) than `waitIdle()`. The samples spend at most 250 ms polling after the measured run. Subtract timestamps only within the same stage, time domain and surface revision of one renderer. Stage-local clocks can have unrelated origins. Zero means unavailable.
* `refreshDurationNs` and `refreshIntervalNs` are [driver estimates](https://docs.vulkan.org/refpages/latest/refpages/source/VkSwapchainTimingPropertiesEXT.html). Equal nonzero values describe fixed refresh. A maximum unsigned interval identifies variable refresh with a minimum cycle duration. Either can be unknown.

## Rendering without a window

For automated captures, image comparisons or GPU throughput tests, initialize SDL with `SDL_Init(0)` and construct the renderer with a pixel size. A Vulkan 1.3 graphics device, standard shaders and display transform remain required. This path skips SDL video initialization, the Vulkan presentation surface, swapchain extension, image acquisition and presentation. It still runs the display pass into a color texture. [Test coverage](../Tests/Viewports.cpp) includes an unavailable video driver, viewport groups, resize under memory pressure, scene replacement, picking and reference accumulation.

```cpp
cosmic::OffscreenTarget output{1920, 1080};
cosmic::Renderer renderer(output, geometry, cosmic::standard::shaders(geometry));
for (int i = 0; i < 32; ++i) {
    if (renderer.render(view, *world, i == 31 ? "converged.exr" : nullptr))
        view.cut = false;
}
renderer.resize({2560, 1440});
renderer.render(view, *world, "resized.png");
renderer.waitIdle();
```

The same `render`, `renderViews`, `sceneStats`, `memoryStats` and `onTimings` calls work for this primary target. A zero target means the primary image. `info().offscreen` stays true, `surfaceRevision` stays zero, and `targetRevision` tracks allocations. Use the resize overload with explicit dimensions. Calls to `presentMode()`, `recreateSurface()` and the window resize overload throw `std::logic_error`. A changed size restarts temporal history. The example's last PNG is the first frame at the new size.

```powershell
.\out\Build\win-x64\Desktop\Release\CosmicSandbox.exe --offscreen --size 1920x1080 --frames 45 --tour --sky atmosphere --fabric banners --breeze 3.8 2.3 --garden both --inset --capture out\two-views.png
.\Tools\MeasureRenderer.ps1 -Presentation offscreen -Profile Garden -Frames 300
```

`--offscreen` accepts a capture, frame sequence, benchmark or smoke test. Omit `--present` in this mode. A capture waits for its own submission and writes the image synchronously. An ordinary frame can return while the GPU is busy. Benchmark logs include the elapsed run through the final GPU wait. That average includes warmup and cuts. The per-frame GPU column uses pass timestamps. Offscreen numbers cannot predict display latency.

## Several cameras in one frame

Use one `Renderer` and one `RenderScene` per active game world in this example. Reserve an extra slot with `RendererOptions::viewportCapacity` when creating the renderer. The default is zero. Each slot reserves two frame contexts and descriptor storage. The large image allocations wait until the first render. The primary image can be a window or an offscreen target.

```cpp
cosmic::RendererOptions options;
options.viewportCapacity = 1;
cosmic::Renderer renderer(*window, geometry, cosmic::standard::shaders(geometry), options);
const auto monitor = renderer.createViewport(480, 270);

// For each game tick, after applying scene changes
auto secondary = view;
secondary.setCamera(otherPose);
secondary.cut = otherCut;
secondary.pick.reset();
secondary.shutter.previous.reset();
const cosmic::ViewportLayer layer{monitor, {.68f, .02f}, {.30f, .30f}, 1.f};
auto game = view;
game.layers = {&layer, 1};
const std::array<cosmic::CameraRender, 2> cameras{{
    {monitor, secondary},
    {{}, game}
}};
if (renderer.renderViews(*world, cameras)) {
    view.cut = false;
    otherCut = false;
}

// After the last use, between frames
renderer.destroyViewport(monitor);
```

The example assumes two pinhole views of a 16∶9 scene with no pending selection or explicit shutter samples. The layer rectangle is in normalized top-left coordinates. Set its aspect to the source aspect in output pixels. Borders are inside the layer, measured in output pixels, in linear display RGB. Layers draw in order after the display transform. A PNG contains the composite. An EXR of the parent contains only its linear color. Each request can also carry its own capture path.

* A target can occur once per group. Put producers before the views that sample them. The optional empty target is the primary image and must come last. Each request borrows its layers, lighting arrays and capture name until the call returns.
* Grouped cameras share geometry, scene lighting, fog and the transport reset flag. The first real-time camera updates the surface cache. The others reuse that solution. Previous transforms advance once. Camera poses, cuts, resolution, picks, exposure, temporal reconstruction and path accumulation are independent. Use `setPathTracing(monitor, true)` to trace a companion view when supported.
* Hardware and software ray cameras can reuse the same submitted instance hierarchy. Each frame slot retains it until that slot is safe to reuse, so cameras may be skipped or closed independently. `sceneStats().raySceneBuilt` tells you whether this submission built a hierarchy. Check the first camera’s statistics as well as the primary target’s when profiling a group.
* Call `resizeViewport` with the desired pixel extent. Read `viewportInfo(monitor).ready` before using a retained image. A change to size or rendering mode, or successful library replacement, can require rendering a new one. Handles survive library replacement. A destroyed handle expires. Destruction and allocation changes can wait for GPU work. Closing a viewport resolves pending picks and releases its images, per-scene buffers, staging memory and references to shared ray and lighting data. The reserved slot keeps its command pool, fixed bindings and synchronization objects for reuse. Other views can continue to use their snapshots.
* The batch validates targets, cameras, picks, lighting and layer rectangles before submission. A late resource, capture or presentation failure can happen after an earlier texture was submitted. Check `sceneStats(monitor).submissionId` and `sceneStats().submissionId` to distinguish them. Keep pending cuts until the corresponding view is accepted. A stand-alone `renderViewport` advances the world on its own. Use a group when two cameras must see the same motion.
* Route a pointer through the frontmost applicable layer with `layer.coordinates(windowUV)` before submitting a pick. The result carries the source viewport. The window uses the zero handle. [Inset.hpp](../Samples/Common/Inset.hpp) demonstrates layout, pointer routing and camera life cycles. In both applications press **Tab** to toggle, **Shift + Tab** to cycle cameras or launch with `--inset`.
* Subscribe to `onViewportTimings` for texture passes. With `--inset --benchmark-csv timeline.csv`, GPU totals include both cameras. The second view has columns starting with `inset.cosmic.`. Frame time covers the whole group. The detailed CPU columns cover the primary camera.

### Changing resolution while playing

Use **U** to cycle between native, 5/6, 2/3 and 1/2 linear input resolution. **Shift + U** changes the inset only. The output window, presentation surface and other cameras keep their size. This requires a lit deferred view with temporal AA. The reference integrator always renders at the full output size.

Call `renderer.setRenderScale(scale)` for the main camera or `renderer.setRenderScale(monitor, scale)` for another. Use values from 0.5 to 1. Read the chosen scale from `info()` or `viewportInfo(monitor)`. A new input extent triggers [target and history replacement](Transport.md#temporal-upscaling) on the next render. This can wait for GPU work, so avoid changing it every frame.

Call `renderer.trySetQuality(RayQuality::Balanced)` between frames on the render thread to change the indirect sampling budget. This applies to every camera sharing the renderer. It keeps uploaded geometry, allocations and pipelines. A budget change restarts surface lighting and camera history on the next draw. Repeating the current selection leaves history intact. Resolution is independent. A pending library exchange, a fixed fog, motion blur or depth of field configuration, or a cache built without local updates can require a rebuild. The method returns `false` in that case and retains the current preset. Studio reuses the device for compatible changes and recreates the view when necessary.

## Local lighting

Use the [spotlight and mesh light API](LocalLights.md) to add local sources in candela or lumens. The game and tool cameras must share the same sources.

## Streaming textures

Pass a [texture source](TextureStreaming.md#integrating-a-game) alongside coarse color and surface arrays to stream complete pairs under a byte budget. The renderer can prefetch from two cameras and keep cutouts pinned. Choose RGBA8 or [BC7 detail with original cutout alpha](TextureStreaming.md#compressed-detail). Whole-library replacement remains the boundary for new geometry. Use `View::waitForTextures` for captures that must wait for the requested selection to finish.

## Allocation limits and error recovery

`RendererOptions::allocationLimit` sets a byte ceiling during startup. Call `setAllocationLimit(bytes)` between frames to change it. Zero removes the ceiling. The [allocator](../Engine/Renderer/Vulkan/Device.cpp) checks the Vulkan memory requirement before creating a buffer, texture, target or shared image block. The limit covers currently allocated resources across heaps, including host staging, readback and both libraries during a level change. Use `memoryStats().allocatedBytes()` and `memoryStats().allocationLimit` to see the same scope. The allocator's reserved blocks, swapchain, driver state, hardware budgets and ordinary application memory have separate lifetimes. Lowering a limit leaves live resources in place.

```cpp
// Leave room for the allocations a live session needs after loading.
renderer.setAllocationLimit(gameBudgetBytes);
try {
    renderer.replaceGeometry(streams, cosmic::standard::shaders(streams));
    world.swap(nextWorld);
    view.cut = true;
} catch (const cosmic::AllocationLimitExceeded& e) {
    // The old library and scene still work. e.active + e.requested is
    // the cost at this point. Later allocations may raise the peak.
    reportLoadFailure(e.what());
}
```

A frame refused by the application limit has yet to acquire the next presentation image. Valid buffers that already grew can stay cached. A failed viewport rebuild releases partially staged targets. The next valid size or a higher limit can restore them with fresh view history. Retry using the same game state or switch to a smaller scene. Skip repeated attempts with an unchanged budget and workload.

`VulkanMemoryError` carries a `deviceMemory` flag for driver-reported failures. `DeviceLost` identifies loss of the Vulkan device. End that graphics session and recreate it from application-owned resources. A fatal failure after acquiring a presentation image also requires recreation. Further frames are rejected to avoid waiting on an unsignaled fence. The [pressure test](../Tests/Pressure.cpp) exercises the application ceiling with real resources. It leaves the driver's memory and device-loss paths untested.

`EmitterGeometry::build` constructs world-space mesh lights. For applications providing custom tables, `validateEmitter` checks each active triangle, source bounds, directional partition and area-weighted probabilities. The renderer caches this validation per fenced frame slot. Corrupt sampling data is rejected before the emitter buffer grows.

## Device diagnostics and restart

Keep simulation, stable entity identity and the asset sources in the application. When a render call throws `cosmic::DeviceLost`, log `what()`, stop issuing GPU work on that renderer and decide whether to restart. A lost logical device cannot be reset. Creation on the same physical adapter can also fail. See the Vulkan [device loss rules](https://docs.vulkan.org/spec/latest/chapters/devsandqueues.html#devsandqueues-lost-device).

**Diagnostics.** Set `RendererOptions::diagnostics` before construction or use `--diagnostics` in either sample. `info()` reports the driver string and numeric version, vendor and device IDs, enabled fault extension, checkpoint support and number of markers recorded. Optional extensions are off by default. Markers consume CPU storage and can change GPU timing. Measure performance with diagnostics disabled.

The [fault tracker](../Engine/Renderer/Vulkan/FaultTracker.cpp) handles device loss at queue submission, blocking uploads, fence and idle waits, picking, timestamp collection, acquisition and presentation. It records the failing operation, adapter and CPU submission numbers. The exception can include [KHR fault records](https://docs.vulkan.org/refpages/latest/refpages/source/vkGetDeviceFaultReportsKHR.html) or the [EXT description](https://docs.vulkan.org/refpages/latest/refpages/source/vkGetDeviceFaultInfoEXT.html), vendor codes and [NV queue checkpoints](https://docs.vulkan.org/refpages/latest/refpages/source/vkGetQueueCheckpointDataNV.html) when available. It requests no vendor dump, omits raw address fields and limits record counts. A checkpoint says the queue reached the beginning of a pass. It cannot prove which command failed. Failures on other calls, including early creation, may have only the Vulkan operation and result. The application should handle both forms.

**Restart.** The [restart plan](../Engine/Renderer/RendererRestart.hpp) copies settings from the host without waiting for or reading GPU memory. For a renderer held by `std::unique_ptr`, call this on the render thread between calls. The window and the original model must still exist.

```cpp
#include <Renderer/RendererRestart.hpp>

const cosmic::RendererRestartPlan plan(*renderer);
renderer.reset();
auto streams = model.geometry(); // Apply the original light and material choices.
auto next = plan.create(window, streams, cosmic::standard::shaders(streams));
monitor = next.remap(monitor);
renderer = std::move(next.renderer);
```

For a windowless renderer use `plan.create(streams, shaders)`. A plan preserves requested sizes, scale, path-tracing choices, a custom display shader, options, allocation ceiling and timing callbacks. Callback owners must remain valid. Supply the same geometry, deformation layout, shaders and texture source. A keyed library must match. A failed creation leaves the plan reusable. Use a fresh configuration if the original settings are no longer supported.

Remap every saved viewport and rebuild any layers that reference one. Discard pending picks and stale images. Submit the same CPU scene with a camera cut. Submission IDs, temporal buffers, streamed detail, path samples and GI start fresh. The [Lightwell example](../Samples/Lightwell/Main.cpp) preserves the board and its scene, cancels the cursor request and skips advancing the simulation on the retry.

- **F8** requests a planned restart in Lightwell. In Sponza start with `--recover-device` to enable F8 and retain the CPU source geometry, which uses additional host memory.
- Interactive `--recover-device` permits **one** restart after `DeviceLost` during frame submission. A second loss or any failure to create the replacement ends the session. Errors outside the frame submission path propagate to the host.
- With a fixed frame count use `--restart-every N` to recreate a healthy device every N frames. This test never asks the OS or driver to reset the GPU.

Run `ctest --test-dir out/Build/win-x64/Desktop -C Release -R "renderer.(graph|restart)" --output-on-failure`. [Simulated reports](../Tests/FaultTracker.cpp) exercise unavailable extensions, partial records, skipped markers and invalid driver data. [Restart tests](../Tests/CompareRestarts.cmake) compare clean and restored images. A [three-camera test](../Tests/Viewports.cpp) checks handles, histories, timing, selection and failed attempts with SDL video disabled. Only an actual driver fault can establish recovery under those conditions.

## Picking on the GPU

The [one-pixel pass](../Engine/Renderer/Vulkan/Picking.cpp) uses the current scene vertices and instance transforms. It tests cutout coverage with the same base-level alpha rule as visibility. A small cropped projection rejects unrelated objects. A hit includes the live slot and generation at submission, the mesh primitive, a world position and metric depth. Only 16 bytes are copied from the GPU. The two small attachments and staging buffer per frame slot are allocated on first use.

For read-only inspection of a completed offscreen primary on the render thread, call `renderer.pickDisplay({uv, token}, *world)`. The call waits for the one-pixel result and returns a `PickResult` with the original submission ID. It leaves the bitmap, sampling history and queued picks intact. Use it immediately after a published render with the same scene. A later camera submission, changed geometry or visibility, an intermediate accumulation or a pending resize invalidates that opportunity. Redraw the current view before inspecting it again.

Check `renderer.info().pickingAvailable` for the current textured pipeline. Give the request a token chosen by the game. Keep it on retries. Clear the request on success and drain results between frames on the render thread.

```cpp
// On a click, uv is in [0,1) measured from the top left.
view.pick = cosmic::PickRequest{uv, ++lastClick, false};

// In the frame loop
if (renderer.render(view, *world)) {
    view.pick.reset();
    view.cut = false;
}
while (auto result = renderer.pollPick()) {
    if (result->id != lastClick || result->scene != world->id()) continue;
    if (result->hit && world->contains(result->hit->instance))
        select(result->hit->instance, result->hit->world);
}
```

An empty poll means the oldest request is pending or the queue is empty. A completed result with an empty `hit` means background. Compare `worldRevision` too if the exact pose matters. An earlier result may survive a geometry swap. The queue retains up to 64 requests in order and rejects further requests until the caller drains it. `waitIdle()` makes outstanding results available during teardown or deterministic tests.

The [pointer helper](../Samples/Common/Pointer.hpp) converts SDL window coordinates to normalized UV. Sampling uses the output pixel center with a pinhole camera at the submitted pose. Temporal jitter, raster scale, lens and shutter effects never move the selection ray. Decals and blended overlays are ignored. Opt into selecting glass with the third request field. Sponza uses **left click** to inspect and **Shift + click** to include glass. Try `--pick 0.5 0.5` or `--pick-glass 0.5 0.5` on a capture to log the final view's selection.

## Verify the boundary

```powershell
$game = ".\out\Staging\Lightwell-Windows-x64\CosmicLightwell.exe"
& $game --self-test
$env:VK_LAYER_VALIDATE_SYNC = "1"
& $game --cycles 24 --capture out/Lightwell-Restart.png
& $game --replace --frames 252 --size 480x270
& $game --click-test
& $game --raster --smoke
& $game --software --cache --smoke --size 320x180
& $game --benchmark --frames 360 --size 1920x1080
```

The CPU test checks the file, rolling motion, rail and post collisions and the ordered targets. The Vulkan smoke test needs the validation layer. The test attempts invalid input before the first submission. Each 36-frame cycle exercises empty and populated scenes, moves the player, changes the viewport twice, switches cameras, replaces markers, reloads the level, renews the window surface and holds the initial view for 12 frames. It also checks failed cuts and stale input during convergence. The allocation check samples the same point before the final screenshot in every cycle. The benchmark runs a repeatable motion script at 30 simulation samples per second with a camera cut every 120 frames and requests immediate presentation. It reports frame and pass percentiles without writing captures by default. Pass `--benchmark-csv timeline.csv` to retain each frame. The `Cpu` columns give consecutive millisecond intervals inside the renderer. `CpuWait` covers the frame fence, `CpuResults` covers completed queries and readback, `CpuPose` includes camera preparation and `CpuSurfaces` includes deferred bindings and GI. `CpuAcquire`, `CpuSubmit` and `CpuPresent` may include driver waits. The `cosmic.` columns measure GPU execution between timestamps. In a game enable `RendererOptions::onTimings` for the GPU passes and query `sceneStats().host` after submission for the CPU intervals.

The engine CTest suite includes `renderer.standard`, `simulation.lightwell` and [`renderer.lightwell`](../Tests/CompareLightwell.cmake). The last test compares a clean launch against two cycles, checks that the marble, light, table and warm surfaces are visible, and repeats the lifecycle with rays disabled. The [library test](../Tests/CompareLibraries.cmake) uses `--replace` to alternate between valid and malformed libraries. It checks both board styles against clean launches and verifies the swapchain stays alive. The [picking test](../Tests/Picking.cpp) checks occlusion, texture coverage, transparent layers, selection after deletion, resize and queue saturation. `renderer.click` uses that path to steer the marble into the first ring. Run `ctest --test-dir out/Build/win-x64/Desktop -C Release -R "lightwell|renderer.(standard|libraries|click|picking)" --output-on-failure` after building the full tree.
