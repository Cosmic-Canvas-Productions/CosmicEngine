# Cosmic renderer measurements

[Native High results](RendererWorklog.md) · [Repeat the native runs](RendererWorklog.md#repeat-the-native-runs) · [Running the tests](../README.md) · [Session recording](Stability.md)

These are historical Windows x64 Release measurements on one Ryzen 7 5700X and NVIDIA RTX 5070 Ti. Each section describes its scene, options and renderer version. The tests span several builds. See the [earlier handoff](RendererProgress.md#evidence-and-budget) for the corresponding targets and open issues.

## Rendering tests

The 35-second walkthrough contains 1,050 captured frames at 1920 × 1080. Its 30 Hz playback is the export rate. Interactive cost must be measured separately with capture off.

The [93-test Release run](../build/release118.log) passed **92 of 93** cases in 51 minutes 47 seconds. The failure was a hidden-window presentation test. Waiting without more submissions could leave requests unresolved. The revised test keeps presenting while making no further timing requests, then checks the original IDs. [Twenty runs](../build/clock119c/results.csv) accounted for all 1,280 reports. Some reports lacked a first-pixel timestamp. The [five focused tests](../build/focus121.log) passed, including presentation, streaming and the benchmark summary.

The [83-test run](../build/release112.log) passed 82 cases. The visibility comparison found 68 brighter pixels next to light fixtures when enabling shadows. The diagnostic views were using different estimators near those fixtures. The unoccluded view now samples the same directions as the shadowed view. The [comparison](../build/paired114.log) then counted 790,380 darker pixels, zero brighter pixels and 597 retained highlights. The [11-test follow-up](../build/focused116.log) also passed. The thresholds are unchanged.

The CPU suite currently exercises 618 frame graph configurations. The [full Release run with streaming](../build/release99.log) passed **70 of 70 tests** in 39 minutes 50 seconds, including independent cameras, windowless rendering, matched hardware and software traversal, a path reference, AO, temporal history, shadow invalidation, frame memory and display transforms. [GPU comparisons](../Tests) include moving geometry and cameras. After moving the standard shaders into the engine, six HDR captures and all five cooked data files matched exactly. The later [build with Sponza and BC7 cooking disabled](../build/nosuite108.log) passed 26 of 26 tests in 5 minutes 54 seconds, including the independent game, spotlights and multiple cameras.

The [surface index](Transport.md#surface-cache) narrowed searches through densely overlapping geometry. With the index enabled, three HDR comparisons matched the full search byte for byte, including moving fabric, wet stone, fog and software rays. The [window recovery tests](UsingRenderer.md#window-and-surface-recovery) exercised real native surface replacement on Windows, including during a level exchange and a camera group. This full run includes recovery, dynamic render scale and [texture streaming](TextureStreaming.md). The subsequent device restart tests and [session logging check](../build/quickSoak103.log) passed separately.

## Streaming quality and memory

**Selective mip loading.** At 96 MiB of BC7 detail, spending up to 34 MiB on [intermediate pairs](TextureStreaming.md#image-quality-under-a-fixed-budget) lowered mean lit HDR error from 0.902% to 0.498% over six 1080p views after loading. The comparison uses the full BC7 pool. On the [moving test](../build/flow123-errors.csv) an isolated decal update no longer discards lighting and temporal color across the entire camera. The [two-card test](../build/ageCheck122.log) measured zero changed pixels over the hidden card in both native and upscaled images. Visibility, G-buffer and forward previews matched freshly loaded images using the same mip.

**Rendering at a smaller budget.** Use **U** or **Shift + U** to change [render scale](UsingRenderer.md#changing-resolution-while-playing) independently for the main camera or inset. [Texture streaming](TextureStreaming.md) is optional. At 1280 × 720, a full garden with seven fabric panels used [2,179.5 MiB](../build/botany96fixed.log) in active renderer allocations. With a 256 MiB detail budget and visibility feedback it used [1,619.8 MiB](../build/botany96feedback.log), about 560 MiB less. The memory difference includes the permanent low-resolution versions of all 32 texture pairs. Eight high-detail pairs fit at a time. This is a trade in detail, especially on camera cuts and reflections.

In a separate 1280 × 720 tour frame with a 128 MiB detail budget, 12.99% of pixels with [bounds-based priority](../build/turn96bounds.png) differed from the [full-detail reference](../build/turn96fixed.png) by more than four code values in at least one 8-bit RGB channel. [Visibility feedback](../build/turn96feedback.png) lowered that fraction to 0.18%. These comparisons waited for the selected textures before drawing. They measure quality after loading. The feedback version transferred more data over the 66 frames, 180 MiB versus 80 MiB. Rapid movement still needs testing with slower disks.

[Material publication tests](../Tests/TextureStreaming.cpp) covered two cameras, partial transfers, cancellation, read failure, allocation refusal, retries and occluded layers. With enough memory, four captures matched the fully resident originals byte for byte, including the path-traced shutter. On a tour cut, local lighting capture refreshed [160,199 texels](../build/lit95local.log) out of [1,970,816](../build/lit95full.log). Direct, moving fabric and lit HDR comparisons matched the full recapture exactly.

**Compressed materials.** The [optional BC7 path](TextureStreaming.md#compressed-detail) uses 213.34 MiB for all 32 high-detail mip chains, 8 MiB for uncompressed cutout alpha and 53.33 MiB for permanent coarse maps. This totals 274.67 MiB of image data. The default uncompressed version uses 853.33 MiB with no coarse pool. Four lit comparisons at 960 × 540 showed a 1.79–3.22% relative RGB error and an average brightness shift of at most 0.54%. The camera waited for detail in these comparisons. The [codec tests](../Tests/BlockEncoder.cpp) cover independent gradients, color encoding, repeated builds and corrupted data.

In [two complete moving runs per format](TextureStreaming.md#streaming-while-the-camera-moves), BC7 reduced uploads from 1,472 to 387 MiB under the same 256 MiB budget. The share of measured texture demand served at high detail rose from 80.4% to 98.4%. The percentage comes from weighted feedback. Steady frame p95 was 29.24 ms in both cases. In a separate [validation run](../build/focus106.log), both raster and software-ray IDs matched the original coverage. The complete BC7 image was identical with small and large transfer chunks. The 64 MiB pool exercised replacement with seven visible slots.

**Texture stability.** In a fixed 640 × 360 view the first streaming implementation discarded the entire camera history on every promotion. On the six affected frames, an average 46.87% of pixels changed by over four 8-bit RGB levels against the preceding frame. Restricting the reset to the affected surfaces reduced this to 6.59%. A short blend for a stationary camera brought it to 1.17%. The upscaled view went from 44.69% to 0.92%. A separate [two-panel test](../Tests/TextureStreaming.cpp) kept every pixel of the untouched panel identical while the other loaded at native and 75% scale. These figures measure frame-to-frame change. The full-detail comparison above measures accuracy.

**Moving while detail loads.** Over two 360-frame 1080p runs, the [animated garden](../build/streamGarden256run1v99.csv) used 1,944 MiB with streaming and 2,500 MiB without it. Steady GPU p95 rose from 23.40 to 23.66 ms. The [palace](../build/streamPalace256run1v99.csv) used 1,471 MiB versus 1,925 MiB and p95 rose from 10.25 to 10.60 ms. Neither exceeded the requested 2 MiB of uploads per frame. The tests ran [offscreen without waiting for detail](TextureStreaming.md#moving-camera-measurements). These timings exclude presentation. The garden's slowest GPU cut still took 32.61 ms.

## Frame time and camera cuts

The Release table pools **two runs per profile** on this PC's RTX 5070 Ti. Each covers the first 300 frames of the same tour, with the simulation advancing at 30 Hz, immediate presentation, automatic metering and fog 0.003. All cases use High unless marked Balanced. There are 582 steady frames per row after excluding the first eight frames and a camera cut at frame 181 from each run. P95 is the time that 95% of the steady frames met or beat. The cut column gives the slower of the two in-flight camera changes.

| Scene | Internal → display | GPU median | Frame median / p95 | Cut frame | Allocated |
| --- | --- | ---: | ---: | ---: | ---: |
| Palace, HDR panorama | 1080p native | 9.32 ms | 10.95 / 11.91 ms | 18.89 ms | 1,905 MiB |
| Palace, HDR panorama | 1440p native | 14.91 ms | 17.10 / 18.10 ms | 30.82 ms | 2,324 MiB |
| Animated cloth and garden, physical sky | 1080p native | 22.88 ms | 27.84 / 29.21 ms | 38.06 ms | 2,479 MiB |
| Same, Balanced | 810p → 1080p | 16.35 ms | 21.42 / 22.70 ms | 26.48 ms | 2,298 MiB |
| Same, High | 960p → 1440p | 21.31 ms | 26.92 / 28.04 ms | 34.37 ms | 2,531 MiB |
| Same, High | 1440p native | 30.87 ms | 36.35 / 39.17 ms | 54.29 ms | 2,898 MiB |
| Palace, ray tracing disabled | 1080p native | 8.75 ms | 10.09 / 10.94 ms | 9.98 ms | 1,309 MiB |

Frame time covers scene and animation preparation through the end of the render call including presentation. GPU time sums timestamped passes. The memory column counts active renderer allocations across heaps. First presentation is separate. With the pipeline cache enabled and assets already cooked, the base palace at 1080p took 1.53–1.55 seconds from sample startup to first presentation. The native 1440p garden took 3.99–4.55 seconds.

For a side-by-side comparison of the [Studio lighting presets](Studio.md#navigate-and-preview), run the same animated tour with 2560 × 1440 output. `Garden` and `BalancedNative` use the output resolution. `Scaled` and `Performance` reconstruct from 1707 × 960 at High and Balanced respectively. `Volume` requests voxel indirect lighting with automatic direct visibility. `RasterGarden` disables rays. Check the actual visibility and indirect paths in `Results.csv`. Open **Pooled.csv** for one row per profile across all repetitions. The summary calculates means and nearest-rank percentiles from the individual frames. `GpuOver60Hz` and `GpuOver30Hz` count steady GPU budget misses. Compare them with the host frame counts `Over60Hz` and `Over30Hz`. Check `CutGpuMaxMs` separately. Empty counters indicate missing timestamps. The original 1080p `Balanced` case uses 0.75 scale. The four additional profiles run only when requested.

`LongestOver60Hz` and `GpuLongestOver60Hz` count consecutive steady frames over 16.67 ms on each clock. A cut or new run ends a streak. An absent GPU reading also ends the GPU streak.

Use `./Tools/SummarizeRenderer.ps1 <directory> -ByShot` to pool matching camera visits by position between cuts. Each row starts at `FirstFrame` in each run, including the cut that begins that visit. `Shot` is one-based. A repeat visit after a loop has its own row. The summary rejects different cut positions across rounds in this mode.

```powershell
./Tools/MeasureRenderer.ps1 -Frames 365 -Repeat 2 -AdaptiveCuts -Presentation offscreen `
    -Profile Garden,Scaled,BalancedNative,Performance,Volume,RasterGarden
```

Run `./Tools/MeasureRenderer.ps1 -Frames 300 -Repeat 2` from the root to reproduce the measurements. The [script](../Tools/MeasureRenderer.ps1) saves a summary and a per-frame timeline for each run. The first frame includes scene construction on the GPU. Earlier versions counted it as a camera cut. The current cut figures describe switching shots during play. Intervals between present calls include event handling. They do not measure screen latency. The timeline separates CPU work and waits, including frame setup, fence waits, pose and scene uploads, recording, submission and presentation. A CPU interval may overlap an earlier GPU frame. Adding GPU time to frame time would double count work.

A separate [Lightwell benchmark](UsingRenderer.md#verify-the-boundary) ran 360 frames at native 1080p with scripted movement, 120 Hz physics and three camera cuts. At High with hardware tracing, 350 steady frames measured **6.63 ms median and 7.40 ms p95** from simulation through present, 4.90 ms GPU median, a 7.61 ms worst GPU cut and 748 MiB allocated. With rays off it measured 2.60 ms median and 3.73 ms p95, 1.45 ms GPU median and 447 MiB allocated. These are measurements of a small game on the same development GPU.

**Interpretation of these shorter runs.** For the base palace at 1080p, every steady frame stayed under the proposed 16.7 ms budget. The cut exceeded it. For the garden, native 1080p High and upscaled 1440p High both stayed under 33.3 ms in every steady frame but exceeded it at the cut. Native 1440p High missed 33.3 ms on all 582 garden frames. The largest extra GPU cost during a camera change is the initial indirect lighting gather. An earlier 1440p base-palace test had a 49.97 ms p95 spike. It did not repeat in either of these runs. Longer tests and additional devices are still needed.

**Cuts over a full camera loop.** A later 1080p High test used the [longer tour settings](TextureStreaming.md#streaming-while-the-camera-moves), once in each order, with all original textures resident. Each setting covered 1,804 steady frames and ten in-flight cuts. Each peak includes the cut and two subsequent calls.

| Scene | Steady p95, uniform → adaptive | Median cut peak | Worst cut peak |
| --- | ---: | ---: | ---: |
| Palace, [uniform](../build/tx106PalaceFixed1.csv) → [adaptive](../build/tx106PalaceAdaptive1.csv) | 11.31 → 11.35 ms | 17.37 → 15.21 ms | 18.77 → 16.34 ms |
| Animated garden, [uniform](../build/tx106GardenFixed1.csv) → [adaptive](../build/tx106GardenAdaptive1.csv) | 28.71 → 28.60 ms | 37.14 → 33.94 ms | 39.62 → 36.03 ms |

The palace stayed inside 16.7 ms at all ten measured adaptive cuts. The animated garden still missed 33.3 ms. [Adaptive cuts](Transport.md) trace fewer broad indirect rays in smooth regions of the new camera view. Against seven 384-sample path-traced images at 769 × 433, mean absolute log₂ luminance error on the first new frame rose from 0.2399 to 0.2436 with a 0.002 offset. The fraction of pixels over one stop away rose from 2.28% to 2.31%. Use `--cut-sampling adaptive` to opt in. Uniform remains the reference setting. [Twelve targeted tests](../build/focus105.log) passed with both modes covered.

**Where the time goes.** The same animated 1440p scene ran for 198 frames per mode in a separate diagnostic. Median GPU time ranged from 31.28 to 31.82 ms. The entire loop including startup frames, the cut and a final GPU wait averaged 37.32 ms per frame in immediate mode, 33.97 ms in FIFO and 32.18 ms [offscreen](UsingRenderer.md#rendering-without-a-window). Immediate presentation blocked this CPU for a median 32.59 ms. In FIFO and offscreen runs, waits moved to the frame fence and scene preparation overlapped GPU execution. With both frame slots busy, a camera cut on frame 181 took 49.52 ms of GPU work offscreen. The CPU stall appeared on frame 183. The timing tool now reports the largest frame cost from the cut through the next two calls. The later [display measurements](#presentation-feedback) use driver feedback to separate that wait from image output.

## Presentation feedback

**Testing an idle window.** The [first test](../build/clock118repeat/results.csv) stopped presenting before polling its outstanding requests. Ten of 14 launches failed to return all 64 records within three seconds. In an instrumented version, [queue-only runs](../build/clockB119/summary.log) returned all requests. Some requests that also asked for pixel output remained pending. [Vulkan returns timing information asynchronously](https://docs.vulkan.org/refpages/latest/refpages/source/vkGetPastPresentationTimingEXT.html). A GPU fence cannot force those reports to arrive.

The [updated test](../Tests/Viewports.cpp) keeps the window moving with unmeasured presentations. It verifies the original submission IDs individually, the queue occupancy after each read, resumed timing and the new surface after replacement. All [20 repeats](../build/clock119c/results.csv) recovered the original 1,280 records. Some records lack a pixel-out time. This test checks request accounting. A hidden or paused window can still yield incomplete data.


**Sponza with driver timing enabled.** The measurements below use automatic metering and 0.003 fog, adaptive first-frame lighting, a fixed 30 Hz simulation step and High quality. Each row pools two 915-frame tours, with 1,804 steady samples and ten cuts. Each peak includes the two subsequent submissions. A wait can land on one of those calls while the GPU finishes the camera change. Those calls remain in the steady percentiles.

| Immediate mode | GPU median / p95 | Frame median / p95 | Worst cut peak | Output intervals | Output p95 |
| --- | ---: | ---: | ---: | ---: | ---: |
| [Palace, 1080p](../build/FT117i/Play.csv) | 10.04 / 11.41 ms | 10.00 / 11.52 ms | 18.62 ms | 338 | 16.67 ms |
| [Garden, 1080p](../build/FT117i/Detail.csv) | 24.21 / 26.37 ms | 24.21 / 26.41 ms | 35.07 ms | 429 | 33.33 ms |
| [Garden, 960p → 1440p](../build/FT117i/Scaled.csv) | 22.47 / 24.19 ms | 22.42 / 24.23 ms | 31.68 ms | 627 | 33.33 ms |
| [Garden, 1440p native](../build/FT117i/Garden.csv) | 33.60 / 37.75 ms | 33.57 / 37.80 ms | 55.67 ms | 1,356 | 50.00 ms |

[All runs and settings](../build/FT117i/Results.csv). In these tests the CPU waited mainly on a frame fence. In the earlier immediate-mode measurements it spent more time inside the presentation call. Several renderer changes separate the builds. Each output interval requires two consecutive first-pixel timestamps in the same clock domain and presentation surface. Missing samples break the sequence. A queue report alone cannot establish that an image appeared on screen. The subset of observed intervals can favor some frame rates. Physical display latency and input-to-display latency are unknown.

The [FIFO](../build/FT117f/Results.csv) and [mailbox](../build/FT117m/Results.csv) comparisons use the same tours. The [pooled data](../build/fits117.csv) include steady counts and individual pass costs. Across the 20 single-camera runs, the driver returned 18,298 complete reports for 18,300 presentations. The driver supplied no physical visibility timestamps.

| Presentation and scene | Steady GPU p95 | Engine p95 | First pixel times | Consecutive pairs | Interval p95 / max |
| --- | ---: | ---: | ---: | ---: | ---: |
| FIFO, palace 1080p | 11.50 ms | 30.65 ms | 1,456 | 1,115 | 16.67 / 16.67 ms |
| Mailbox, palace 1080p | 11.28 ms | 11.33 ms | 957 | 290 | 16.67 / 33.33 ms |
| FIFO, garden 1080p | 26.63 ms | 26.67 ms | 1,572 | 1,377 | 33.33 / 33.33 ms |
| Mailbox, garden 1080p | 26.85 ms | 26.85 ms | 1,111 | 473 | 33.33 / 50.00 ms |
| FIFO, garden 960p → 1440p | 24.47 ms | 24.49 ms | 1,687 | 1,579 | 33.33 / 50.00 ms |
| FIFO, garden 1440p native | 37.36 ms | 37.39 ms | 1,569 | 1,373 | 33.33 / 50.00 ms |

With FIFO in the palace, the engine could wait for more than a refresh period while the reported first-pixel intervals stayed close to one refresh. At 960p → 1440p the garden's worst engine cut peak was 32.40 ms in FIFO. Three of the 1,579 steady output intervals were about 50 ms. The two budgets measure different events. Automated runs hide the window. Repeat [these measurements](UsingRenderer.md#measuring-presentation-timing) with real input and a visible game before drawing conclusions about play.

**Initial timing checks.** The [optional Vulkan timing extension](UsingRenderer.md#measuring-presentation-timing) returned [128 reports for 128 pairs of cameras](../build/feedback115.log). In a [separate FIFO run](../build/orrery115.log) all 126 frames had queue-end timestamps. Only 111 had a first-pixel output time. After warm-up and gap filtering, 92 consecutive output intervals remained. Their median was 16.666 ms and p95 was 16.667 ms. The driver did not report physical visibility. A missing timestamp leaves a gap in the [data](../build/orrery115.csv). These small test scenes check the measurement path. They do not establish Sponza frame rate or input latency.

## Lighting

**Traced sunlight.** The standard deferred path now skips the raster sun depth map when tracing. The [hardware and software tests](../build/sun116.log) each returned **64 MiB** of active GPU memory when changing from a shader pack requesting the map to one using only ray visibility. Replacing the pack again restored the same allocation size and both sun poses matched. Six Sponza EXRs also matched their original files byte for byte. They cover a [two-camera animated garden](../build/newSun116Ready.log) after the [texture set settled](../build/oldSun116Ready.log), a solar visibility inspection, G-buffer lighting, a small software surface cache, raster shadows and path tracing. Raster still needs the map. The performance tables above predate this change.

**Moving local lights.** The 48-frame flashlight move used to restart GI every frame. The revised transport retained 48 successive iterations. Before the tangent correction, mean log error on ten night views fell from 0.232 to 0.155 stops. Small bright sources can still lose energy. See [the light and highlight comparisons](LocalLights.md#bright-sources-in-motion) and [the separate performance measurements](LocalLights.md#cost-of-a-moving-light).

**Raster lighting improved.** With rays off, the previous 1080p median was 35.37 ms. The current [adaptive mesh-light integration](Transport.md#mesh-lights) took 10.09 ms per frame including 5.89 ms for lighting. The previous projection-only optimization was faster at 8.04–9.60 ms but produced a bright outlier at the edge of a nearby lamp. Direct spherical integration fixed it. Normalized RGB error against a 512-sample reference fell from 5.30% to 1.36% near that lamp and from 3.29% to 0.58% in the arcade. A separate [near-field test](../Tests/EmitterChecks.cpp) measured less than 0.1% peak error against the double-precision solid angle and irradiance integrals at 288 receivers. The comparison isolates unoccluded lamp lighting. Scene occlusion from local lights still needs a tracing backend.

## Using the renderer from a game

**Driver-only Windows package.** The [player](../build/DeveloperKit118/Lightwell-Windows-x64.zip) was built from the extracted [development kit](../build/DeveloperKit118/Cosmic-Windows-x64-Release.zip). The 13.87 MiB player contains Lightwell, a level, display data, credits and instructions. The executable's [direct DLL imports](../build/DeveloperKit118/Dependency.log) are Windows libraries and the Vulkan loader. No shader compiler or validation layer was requested in either 12-cycle launch.

| Extracted player check | Editing cycles | Presented frames | Result |
| --- | ---: | ---: | --- |
| [Automatic hardware tracing](../build/DeveloperKit118/PlayerAutomatic.log) | 12 | 432 | Passed |
| [Raster fallback](../build/DeveloperKit118/PlayerRaster.log) | 12 | 432 | Passed |
| [Software tracing with cache GI](../build/recheck118software.log) | 6 | 216 | Passed |
| [Hardware with validation](../build/recheck118validation.log) | 6 | 216 | Passed, zero validation errors |

Each run included five GPU selections and compared restored edit images. These are local results with a discrete GPU. The [runtime check](LocalSDK.md) is intended for a second PC without a development environment.


**Build a game without the engine checkout.** The [local Windows x64 Release kit](../build/DeveloperKit117/Cosmic-Windows-x64-Release.zip) includes [keyed scene extraction](SceneExtraction.md) in a 20.69 MiB snapshot with [build instructions](LocalSDK.md). The [packaging check](../Tools/PackageRenderer.ps1) installed the libraries and public headers, extracted the ZIP and built Lightwell separately with CMake. The game used precompiled libraries and shaders from the kit, the MSVC toolchain and the Vulkan loader import library. Its installed copy passed [7,200 simulation steps](../build/DeveloperKit117.log), [24 editing previews](../build/DeveloperKit117/Editing.log), then [864 presented frames](../build/DeveloperKit117/Validation.log) with two cameras and 24 reloads. Every reload returned to 198,165,248 active bytes with zero validation errors. The [last frame](../build/DeveloperKit117/Lightwell.png) matched the [independently built source version](../build/local117.png) byte for byte after the same 24 reloads. [Both runs](../build/local117.log) reported the same active memory at every checkpoint. This is a local integration check on the development PC. A clean machine, additional drivers, binary compatibility and distribution terms still need review.

## Long runs

**One hour of simulation.** The [longer test](Stability.md#measured-run) used a smaller 96 MiB BC7 detail budget, 1280 × 720, the animated garden, seven cloth panels and two cameras. Across 108,000 offscreen frames, 216,000 camera submissions and 599 cuts, all 120 checkpoints reported **1,513.14 MiB active** in 590 renderer allocations. The renderer uploaded 46,635.68 MiB, promoted 6,670 texture pairs and evicted 6,660. The [run log](../build/long106.log) recorded zero Vulkan validation or texture failures. From checkpoint two to the end, Windows private commit grew by 5.52 MiB. Other builds and GPU tests shared the PC during the run, which took 37 minutes 4 seconds after initialization. This establishes memory behavior in that scenario. Real presentation over long sessions and other devices still need testing.

**Ten-minute comparison.** The [18,000-frame log](../build/long104.csv) covers 20 complete 30-second loops with the full animated garden, physical sky, fog, two cameras and a 256 MiB detail budget. It rendered 10 simulated minutes in 344.83 seconds offscreen at 1280 × 720, with 36,000 camera submissions, 99 cuts and zero [Vulkan validation or texture read failures](../build/long104.log). Across all 20 checkpoints, active renderer allocations held at 1,658.45 MiB in 589 allocations and 38 blocks. Reserved memory stayed at 1,882.71 MiB. The session uploaded 13,090 MiB, promoted 600 pairs and evicted 594. After the first interval, Windows private commit ranged from 2,727.73 to 2,734.84 MiB, ending 0.23 MiB above the second checkpoint.

The [session recorder](Stability.md) drains the queue at each checkpoint. Validation was enabled and compilation overlapped the first part of this test. The worst frame was 138.29 ms. These measurements check memory and error handling. Use the dedicated timing runs for frame budgets. Longer interactive sessions, repeated editor play and other drivers remain open.

## Play, reload and selection

**A saved board can be edited and played.** The [Lightwell integration test](../Samples/Lightwell/EditChecks.cpp) ran with a 480 × 270 game camera and a 336 × 224 editing view. The [24-cycle check](../build/firstEdit117.log) used five GPU picks, moved and saved a real ring, and rejected clicks from an old scene and a deleted generation after undo. All restored PNGs matched and active allocations returned to 211,760,608 bytes at every checkpoint. The [raster run](../build/light117all.log) repeated six cycles at 193,629,952 bytes. The sample also rejects corrupt level files, duplicate IDs and attempts to overwrite an existing board.

**The playable scene now exists.** [Lightwell](../Samples/Lightwell) runs with a fixed 120 Hz step. Its separately installed executable completed 120 scripted cycles and 4,320 presented frames outside the checkout with zero Vulkan validation errors. The test resized twice per cycle, switched cameras and rendering modes, replaced objects, changed materials and loaded fresh levels. It created 241 swapchains, one initially and one per actual size change. That run also covered empty scenes, invalid camera cuts and stale lights. Active renderer allocations returned to 258,539,264 bytes (246.6 MiB) at every checkpoint at 480 × 270. A fresh launch and the final reload produced byte-identical PNGs. This checks resource reuse across repeated level loads. Hours of real play and other drivers remain open.

**Selection across edits.** All 110 [GPU picks](../Tests/Picking.cpp) passed. There were 80 cases with visibility shading, 15 with a 2/3 scale G-buffer and 15 with 4× MSAA forward rendering. They cover cutouts, panes, queue pressure, resize, a library switch, undo and mesh replacement during a pending pick.

**The renderer accepts game-owned IDs.** [The extraction API](SceneExtraction.md) accepts mesh parts keyed by object and part number. It retains history while an object moves and invalidates old picks when its mesh is replaced. Lightwell publishes its player and interactive targets this way. The game still owns persistence, hierarchy and undo. The renderer has no dependency on an ECS. On this Ryzen 7 5700X the [CPU benchmark](SceneExtraction.md#verification) for publishing 65,536 ordered parts with four workers took a median 0.55 ms unchanged, 0.63 ms moving 656 parts and 2.84 ms moving all of them. These figures exclude simulation, scene traversal, GPU uploads and drawing.

**Game and tool cameras can share one scene.** The [viewport tests](../Tests/Viewports.cpp) exercised 78 texture and 52 window submissions across raster, hardware tracing and software tracing. In separate grouped runs, two companion views kept the same game pixels as a single camera across ten moving frames on each tracing backend. One companion resized and switched to path tracing. GPU timestamps showed one GI transport pass per world update. In the animated Sponza scene the primary 1280 × 720 linear image matched exactly after 45 frames with or without the inset.

The installed game repeated the 120-cycle run with a clickable overhead view. At all 120 checkpoints both cameras together used 265,265,344 active bytes (253.0 MiB). The 4,320 presentations involved 8,640 camera submissions and no Vulkan validation errors. The last image matched a fresh 12-frame run at the same size, pose and history length. Try **Tab** to show the second view and **Shift + Tab** to cycle cameras.

![Two simultaneous cameras in the same animated Sponza scene](Sponza-Cameras.png)

## Startup and shutdown

The [79-test run](../build/release109.log) reported a Windows access violation in the offscreen spotlight test. The event record showed execution at address zero without an identified module. No stack was available. Three launches of that same executable, six launches with a fresh application pipeline cache and six seeded with the partial cache from the failed run passed. A [diagnostic executable](../build/spotStress110/output.log) linked to the corresponding SDK completed 32 more cycles. Each cycle created and destroyed renderers for forward, G-buffer, hardware visibility and software visibility. [Sixty additional launches](../build/spotRound111/passes.csv) exercised fresh, partially populated and warm caches. All 240 renderer lifetimes completed. This did not reproduce or explain the crash. The Windows test executable now records the module and instruction offset on an unhandled exception when available.

The [C++ memory-checking build](Stability.md#checking-cpu-memory-errors-on-windows) completed all four spotlight renderer lifetimes. The [first run](../build/asan121Smoke.log) passed six tests. The test invocation disabled the video driver for two cases that needed a window. With normal SDL video selection [both tests passed](../build/asan121window.log), including 57 controlled allocation refusals and the corresponding image checks. No AddressSanitizer report appeared in those eight tests. This was the first three-tier build. It predates the decal history pass. The original access violation remains unexplained.

## Software ray tracing

Three runs of the moving flashlight in Sponza ended in `VK_ERROR_DEVICE_LOST` on this Windows PC with the NVIDIA 616.64 driver. A [diagnostic run](../build/slice112-4.log) reached the surface capture and transport markers on submission two. It reported fault flags and no actionable shader location. Restricting dispatch sizes and reducing traversal storage alone did not prevent the error. GPU-assisted validation also changed execution enough that a previously failing case completed. This is separate from the [Windows startup failure](#startup-and-shutdown).

The current [receiver selection pass](../Engine/Renderer/Standard/SelectReceivers.slang) appends work before the software traversal kernel. Each entry retains its original group and lane so that samples use the same seeds. The software capture kernel also uses a different compiler optimization level. The exact cause of the earlier fault remains unknown. These results establish a working configuration on the test PC.

* [Local](../build/matched112local.log) and [full](../build/matched112full.log) capture produced byte-identical linear EXR files in all nine frames with 1,970,816 active surface texels, zero validation errors and queue diagnostics on. The flashlight followed frames 33–41 of the night tour at 30 Hz. With the initial fill excluded, median GPU time for surface capture fell from **432 ms** to **167 ms**. This measures the software traversal stress case with validation enabled.
* The [next build](../build/matched113local.log) retained 22 fixed sources in a 30.08 MiB optional array. All nine frames matched the [new full solve](../build/matched113full.log) and the earlier full solve byte for byte. Across the eight moving frames, capture took a median **4.74 ms** and the separate indirect update took about **21 ms**. The first capture still took **372 ms**. These short validation runs were taken during development with other jobs on this PC and cannot predict sustained frame rate.
* [A separate test](../build/prefix113stationary.log) changed the first moving source in a list of 64, modified fixed light intensity and sunlight, and cut the camera. All 44 direct-light images matched dense rebuilds on hardware and software traversal, including under an allocation ceiling that refused the optional array. The [small budget and cut check](../build/handoff112swB.log) also matched all 16 frames across 4 and 21 MiB surface budgets.
* A [4 MiB run](../build/trial112E.log) matched the [full refresh](../build/dense112E.log) for all five frames. A [separate instrumented run](../build/bounds112D.log) also completed five frames at that budget. It was checked for validation errors independently of the uninstrumented comparison.
* The [overlap test](../Tests/SoftwareTraversal.cpp) traces 1,024 rays through 257 overlapping instances. Three transforms, including a mirror, gave 3,072 expected hits. Removing the target gave all 1,024 expected misses. This tests the software hierarchy independently of scene lighting.

The [900-frame software diagnostic](../build/relay116.csv) covered five cuts. A [fully shaded second run](../build/litRelay116.csv) rendered 1,800 frames and 3,600 camera views with ten cuts, a moving flashlight and 1,970,816 surface texels. All ten checkpoints reported 1,230.48 MiB active, 1,396.30 MiB reserved, and [zero validation errors](../build/litRelay116.log). The primary view measured 385 × 217 on the same RTX card. The runs used no hardware ray queries. These are stability checks in the original failure scenario. They do not predict frame rate on a non-RT graphics card.

## Recovery

**Memory ceiling.** The [pressure test](../Tests/Pressure.cpp) forced 57 allocation refusals on this GPU across raster, hardware rays with and without surface-cache GI, and software rays. The test switched between one and 1,033 objects, retried target changes, rejected candidate libraries and interrupted picking. Every recovery capture matched its baseline. The [allocation limit](UsingRenderer.md#allocation-limits-and-error-recovery) measures active resources. Recovery from driver memory exhaustion or an actual driver failure still needs validation.

**Window recovery has a defined limit.** The renderer can recreate the swapchain and reconnect to the same SDL window without dropping valid working images at the same size and format. Two requests in the same frame produced one replacement. The tests simulate driver status codes and explicitly replace a live surface. An operating system or driver failure, or a switch to an incompatible presentation queue, still needs testing.

**Device restart works under controlled conditions.** [The two samples](UsingRenderer.md#device-diagnostics-and-restart) can recreate a healthy logical device from application state. Lightwell restarted after frames 12 and 24 on the same window and [its final image](../build/restart101.png) matched a fresh 12-frame run byte for byte. A [windowless Sponza restart](../build/renew101.png) also matched its eight-frame original with texture streaming, a custom luminance shader, a second camera and 75% render scale. After a restart during motion the [full garden](../build/renewGarden101.png) matched an independent run starting at the same tour frame with the same eight-frame history. The [three-camera test](../build/headless101.log) retained the scene and camera settings, rejected expired handles and discarded an old pick. Diagnostics recorded queue markers on this GPU. The fault records were tested with simulated responses. No physical driver reset was induced.

**Level changes also work.** Press **V** to swap between the green and red boards. In [replacement tests](../Tests/CompareLibraries.cmake) both matched their clean launches pixel for pixel. A separate 252-frame run exchanged the geometry and texture arrays 20 times on one swapchain. Malformed candidates left the previous session usable. Active allocations returned to 240.4 MiB and 242.8 MiB respectively. This separate test holds the window size fixed. During replacement both libraries coexist temporarily.

![Lightwell, a separately built application using Cosmic](Lightwell.png)
