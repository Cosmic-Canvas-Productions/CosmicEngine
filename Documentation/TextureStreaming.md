# Texture streaming

The renderer keeps a smaller version of every texture available and streams higher resolution color and surface maps together. This is opt-in. The default Sponza launch still loads all layers. Streaming trades detail on low-priority materials for a smaller GPU working set. Geometry, the coarse texture arrays, shadows and the surface cache have independent lifetimes.

## Native project materials

Imported materials with a complete native representation keep their authored mip chains. When a project uses streaming, the working pool ranks only layers that require it. Native layers keep their logical IDs, count as full and pinned, and never trigger a duplicate detail promotion. An entirely native upload needs one initialized working slice for descriptors and no demand feedback. Legacy raw layers retain their pin and replacement requirements. Voxel lighting reads the permanent raw slice even while a camera uses a promoted detail slot.

Changing the working budget still affects genuinely streamed layers. Runtime edits to a streamed project replace the immutable source as a unit. The noncompact streaming contract remains available to applications that supply their own working arrays. See [measurements and parity checks](PerformanceOptimizationReport.md).

## Try it in Sponza

From the repository root, after a [Release build](../README.md#build-on-windows), run

```powershell
$app = ".\out\Build\win-x64\Desktop\Release\CosmicSandbox.exe"
& $app --tour --sky atmosphere --fabric both --garden both --breeze 3.8 2.3 --texture-mib 256 --upload-kib 2048
& $app --view 1 --texture-mib 128 --wait-textures --offscreen --frames 45 --capture out/streamed.exr
```

* `--texture-mib` sets the byte budget for all streamed texture **texels**, including the mip chains and a replacement slot when necessary. Use `--benchmark` for actual [allocation statistics](UsingRenderer.md#allocation-limits-and-error-recovery). Driver alignment, frame resources, readback, staging and the permanent mips are additional.
* `--texture-half-mib` optionally reserves part of that budget for [mip 1](#streaming-an-intermediate-mip).
* `--upload-kib` limits asynchronous uploads per frame across the entire camera group. The default is 2 MiB. A chunk contains complete pixel or block rows from one material pair. The final row triggers GPU mip generation for raw RGBA8 data. Transfer time and the cost of the new lighting data can vary even at a fixed byte limit.
* `--texture-priority feedback` is the default. `bounds` forces the CPU prediction alone for comparison. The renderer combines visibility with optional game-supplied hints.
* `--wait-textures` finishes the selected loads before drawing the first camera in each group. This deliberately blocks and can issue many chunks. A failed read fails the capture. For explicit multi-sample shutter exposures the renderer waits on the first slice automatically, then holds the selection for the rest of the exposure. With a small budget the fully loaded *selection* can still omit detail. To reproduce a full Sponza capture, allow at least 854 MiB for all 32 RGBA8 pairs or 222 MiB with BC7 and use the wait flag.
* `--inset` adds a second camera. Both see the same mapping. Prefetch and visibility scores combine across cameras. A single `renderViewport` call is a separate submission.

The Sponza [cooker](../Tools/BakeTextureTail.cpp) adds `Sponza.ctail` next to `Sponza.cscene`. It filters base color in linear light and packed data channels linearly. For the 28 FBX materials the extra file is about 35 MiB. The [reader](../Engine/Assets/TextureTail.cpp) checks the header, lengths and fingerprints. Full 2048² color and 1024² surface maps remain in the original file. Each pair is read by offset when needed. The procedural plant and cloth additions currently keep their source pixels in host memory.

## RGBA8 budget example

In the garden with both fabric options the renderer can address 32 pairs.

| Resource | At 256 MiB detail budget |
| --- | ---: |
| Permanent 512² color and 256² surface mip chains | 53.33 MiB |
| Full 2048² color and 1024² surface mip chains | 9 slots × 26.67 MiB ≈ 240 MiB |
| Full pairs visible together | 8, including two pinned cutouts |
| Unpublished replacement space | 1 of the 9 slots |
| CPU worker scratch | One 20 MiB pair |
| Default upload staging | Up to 2 MiB per active frame slot per camera, allocated on demand |

Full resolution for all 32 pairs uses 853.33 MiB of image texels without streaming. The example uses 293.33 MiB for the two pools together. A 256 MiB **detail** budget thus saves about 560 MiB of texture data. It does not cap total graphics memory. Streaming all details without evictions costs more than the default by the size of the permanent mips.

## Compressed detail

On GPUs with [Vulkan BC texture compression](https://docs.vulkan.org/spec/latest/chapters/features.html), prepare the optional BC7 archive and select it at launch.

```powershell
cmake --preset reference
cmake --build out/Build/win-x64/Desktop --config Release --target CosmicSandbox --parallel 1
./out/Build/win-x64/Desktop/Release/CosmicSandbox.exe --tour --garden both --fabric both --breeze 3.8 2.3 --sky atmosphere --texture-format bc7 --texture-mib 256
```

The build option defaults to off. It fetches a [pinned encoder and decoder](https://github.com/richgel999/bc7enc_rdo/tree/b9438627eef73a1157e84201b6fa6eb2ffd6d9f0) with an archive checksum. The [cooker](../Tools/BakeTextureBlocks.cpp) writes `Assets/Sponza.cbc7`. The uncompressed scene and fallback data still ship with this sample. The compressed file **adds** 213.34 MiB on disk. A request on unsupported hardware or with a missing archive fails explicitly. Omit the format option or choose `--texture-format rgba8` for the portable path.

Color is BC7 sRGB. Packed tangent normal, roughness and material data use BC7 UNORM. The [encoder](../Tools/BlockEncoder.cpp) generates each mip from the preceding uncompressed level. On packed materials and the smaller color mips it evaluates [mode 5 channel rotations](https://learn.microsoft.com/en-us/windows/win32/direct3d11/bc7-format) by decoding candidate blocks and comparing them to the input. Independent scalar interpolation can preserve a second gradient in the same block. Each block covers 4 × 4 texels in 16 bytes, including incomplete blocks on the smallest mips.

| Garden with both fabric types | RGBA8, 256 MiB | BC7, 256 MiB | BC7, 64 MiB |
| --- | ---: | ---: | ---: |
| Active detail capacity, including two pins | 8 | 32 | 7 |
| Spare slots | 1 | 0 | 1 |
| Color and surface mip chains | 240.00 MiB | 213.34 MiB | 53.33 MiB |
| Exact cutout alpha | In the color map | 8.00 MiB | 8.00 MiB |
| Permanent low mips | 53.33 MiB | 53.33 MiB | 53.33 MiB |
| Total texture texels | 293.33 MiB | 274.67 MiB | 114.67 MiB |

The 256 MiB BC7 pool can fit every pair. Actual demand may leave some unused. A pinned layer keeps its original base-level alpha in a separate R8 image. [Coverage tests](../Engine/Renderer/Coverage.slang) sample that image for rasterization and ray hits. Its bytes count against the budget. This keeps fine lace, shadows and selection consistent under compression.

The [archive reader](../Engine/Assets/TextureBlocks.cpp) locates each pair by the two uncompressed source fingerprints. It checks dimensions, file length and index on open, and checks each encoded pair on demand. A custom leaf thickness can change the fingerprint. The sample can encode that procedural pair at load time when the optional cooker is built. The engine's runtime library and [development kit](LocalSDK.md) can consume cooked blocks without linking the encoder.

[Block transfers](../Engine/Assets/BlockLayout.hpp) use complete block rows. The last transfer may cover several mip levels. The original extent of a partial block at the edge follows the [Vulkan buffer-to-image copy rules](https://docs.vulkan.org/refpages/latest/refpages/source/vkCmdCopyBufferToImage.html). Every level is ready when the layer is published. There is no GPU mip generation on the BC7 path.

### Image comparison

Four 960 × 540 linear HDR comparisons used High, no camera optics, fixed EV100 10 and matching frames. The BC7 run used a 256 MiB pool with bounds prediction and waited for selected textures. The reference loaded all uncompressed maps. These results include subsequent lighting and temporal processing.

| Shot | Frames | RGB relative L1 | Mean luminance shift | Mean absolute log₂ luminance difference |
| --- | ---: | ---: | ---: | ---: |
| Wet stone | 32 | 3.09% | −0.54% | 0.0342 |
| Embroidered banner | 32 | 2.60% | −0.38% | 0.0430 |
| Garden foliage | 32 | 3.22% | −0.47% | 0.0538 |
| Moving tour with second camera | 64 | 1.79% | +0.18% | 0.0399 |

RGB relative L1 is the sum of absolute differences divided by summed reference RGB. The log metric uses an offset of 0.002 in linear luminance to limit the influence of near-black pixels. These averages allow larger local differences. Use the uncompressed source for reference renders.

### Streaming while the camera moves

Two runs of the 30 Hz tour at 1920 × 1080 used immediate presentation, High, adaptive cut sampling, a 2 MiB limit per frame and no waits for detail. Each run covered 915 frames starting at frame 17, including five camera cuts. Both runs included the full garden, seven cloth panels, moving air, physical sky and fog. Timing excludes startup, warm-up and cut rows. Transfers include all rows. The second run reversed the test order.

| Format and detail limit | Steady frame p95 | Renderer allocations | Transferred across both runs | Promotions / evictions | Mean observed weight at high detail |
| --- | ---: | ---: | ---: | ---: | ---: |
| [RGBA8, 256 MiB](../build/tx106GardenRaw1.csv) | 29.24 ms | 1,928 MiB | 1,472 MiB | 66 / 54 | 80.4% |
| [BC7, 256 MiB](../build/tx106GardenBC1.csv) | 29.24 ms | 1,909 MiB | 387 MiB | 58 / 0 | 98.4% |
| [BC7, 96 MiB](../build/tx106GardenTight1.csv) | 29.18 ms | 1,782 MiB | 773 MiB | 112 / 92 | 92.2% |

The full BC7 budget kept all demanded pairs after loading. The smaller budget used less memory and replaced 92 pairs. Steady frame times changed little on this PC. One steady frame with the 256 MiB BC7 pool took 35.04 ms and the slowest three-frame peak around a cut took 37.16 ms. These timings do not guarantee uninterrupted 30 Hz presentation.

```powershell
$scene = '--benchmark --present immediate --tour --fps 30 --meter auto --fog .003 --quality high --size 1920x1080 --frames 915 --first-frame 17 --garden both --fabric both --breeze 3.8 2.3 --sky atmosphere --cut-sampling adaptive --upload-kib 2048'.Split(' ')
./out/Build/win-x64/Desktop/Release/CosmicSandbox.exe @scene --texture-format bc7 --texture-mib 256 --benchmark-csv out/garden-bc7.csv
```

## Streaming an intermediate mip

Reserving space for mip 1 lets a small detail pool keep more material pairs above the permanent resolution. In Sponza this means **1024² color and 512² surface** between the permanent pair and the full 2048² and 1024² pair. Use the same command with and without `--texture-half-mib` to compare.

```powershell
./out/Build/win-x64/Desktop/Release/CosmicSandbox.exe --tour --garden both --fabric both --sky atmosphere --texture-format bc7 --texture-mib 96 --texture-half-mib 34 --upload-kib 2048
```

The intermediate share comes **out of** the total detail limit. It includes a replacement slot when necessary. Only complete pairs fit. Any remaining whole slots in the budget go to the full pool. A layer can have just one published address. Two cutout layers stay at full resolution throughout these examples.

| Garden with both fabric types | Total limit | Intermediate share | Active full | Active half | Detail memory including spares and opacity |
| --- | ---: | ---: | ---: | ---: | ---: |
| BC7 | 96 MiB | 0 | 12 | 0 | 94.67 MiB |
| BC7 | 96 MiB | 20 MiB | 9 | 10 | 93.00 MiB |
| BC7 | 96 MiB | 34 MiB | 7 | 19 | 94.67 MiB |
| BC7 | 64 MiB | 14 MiB | 5 | 7 | 61.33 MiB |
| RGBA8 | 256 MiB | 64 MiB | 6 | 8 | 246.67 MiB |

Allow another 53.33 MiB for the permanent arrays at 32 pairs. The half pool is omitted when every pair fits at full resolution. A request requires space for both maps between the full level and the resident tail. The default keeps the original allocation policy.

**Selection.** The renderer estimates which pairs most need detail, then ranks that set by how often a sample would use mip 0. A large distant surface can be completely served by its smaller mips. Each camera keeps a short running estimate from its visibility samples, with faster updates on motion and a reset on camera cuts or topology changes. Measured demand in the CSV is the current observation. Hints keep their full-resolution priority. The sampler uses normalized gradients with the active array dimensions in the visibility, G-buffer, forward and traced material paths.

**Movement between pools.** A full pair moving down can transfer its lower mips directly to a free half slot on the graphics queue. For a BC7 upgrade the GPU can reuse the smaller mips and the CPU supplies just mip 0. The v2 archive checks the two portions independently. Version 1 archives still support complete reads. Neither transfer changes the indices sampled by an earlier camera. Once both maps are submitted, the queue publishes one revision for every affected material, including any displaced intermediate pair. No partial layer is visible. An RGBA8 half read uses CPU filtering in linear light when the caller provides only the original full pair.

**Early detail.** For an asynchronous BC7 source with both indexed reads, the queue can show mip 1 and its smaller levels while mip 0 is still loading. This uses a vacant intermediate slot and avoids fetching those lower levels twice. It leaves the full request pending. The queue prefers direct reads for explicit prefetch, blocking captures, full intermediate pools and pairs that fit in a single upload. When the two arrays are active the last color rows and the first surface rows may share one staging allocation. Every chunk respects the host byte limit and the row size of each format.

**Decals.** The standard shader pack enables `ShaderPair::decalHistory`. For a deferred temporal camera with streamed materials and a blendable R8 target, a [depth-tested pass](../Engine/Renderer/Vulkan/DecalHistory.cpp) marks changed decal geometry. The minimum sample age wins where decals overlap. This protects the underlying lighting, velocity and depth. The mask covers the complete visible triangles, including areas that became transparent, so an old mark can disappear. It can also include unchanged transparent regions. When the camera is steady, the native and upscaled resolves give younger detail its own sample count. In motion, bounded color history can still contribute while the new texture arrives. The fallback for custom geometry or a missing format feature remains a camera-wide color reset.

**API.** Set `TextureSource::halfBudgetBytes` to the desired share. Both full sides must be at least four times the corresponding resident side. A custom shader pack must opt into `ShaderPair::halfTextures` and implement the [standard address encoding](../Engine/Renderer/Standard/Standard.slang). For a half pair the renderer sets bit 23 of the integer array slot before storing the exact value as a float. Bindings 11 and 12 hold the half arrays. Specialization constant 2706 is 2 in this mode. Full and permanent addresses keep their original interpretation.

* `readHalf` optionally reads a single reduced RGBA8 level or all BC7 levels starting with mip 1.
* `readBase` optionally reads just the largest BC7 level of each map. Both callbacks follow the ownership and exception rules of `read`. They must describe the same immutable texture pair. An upgrade can reuse a previous callback's data.
* `renderer.textureDetail(layer)` reports `Coarse`, `Half` or `Full`. `textureResident` returns true at full resolution. `halfResident` counts pairs in the intermediate pool separately.
* `detailBytes` already includes `halfBytes`. GPU-to-GPU copies are tracked separately in `bytesCopied`. The host transfer cap still applies across the whole camera group.


### Image quality under a fixed budget

The reference is the same BC7 content at 256 MiB with blocking reads. The metric is mean relative RGB L1 over individual linear frames. Smaller percentages indicate closer agreement. These measurements isolate the working set from the separate compression comparison above.

The 1080p test uses six cameras, including a wet close-up and a moving two-camera cut. It waits for the selected pairs. Diagnostic base color and normals use 12 frames. The lit image uses 32 frames with hardware ray queries. The averages give each view equal weight.

| Detail limit | Mip 1 share | Base color | Normals | Lit HDR |
| --- | ---: | ---: | ---: | ---: |
| 96 MiB | 0 | 0.0868% | 0.0920% | 0.9017% |
| 96 MiB | 20 MiB | 0.0268% | 0.0339% | 0.5681% |
| 96 MiB | 34 MiB | 0.0041% | 0.0150% | 0.4977% |
| 64 MiB | 0 | 0.2792% | 0.3131% | 1.4355% |
| 64 MiB | 14 MiB | 0.1255% | 0.1604% | 1.4331% |
| 64 MiB | 21 MiB | 0.1152% | 0.1948% | 1.1807% |

A separate moving test starts with cold streaming slots and a **2 MiB per frame** host limit. The tour crosses a cut at frame 180. The comparison covers all 80 primary-view images, including the first load. The second camera participates in selection. [Base-color results](../build/mip121-errors.csv) use the raster path. [Final-lighting results](../build/flow123-errors.csv) include temporal processing and hardware ray queries.

| 96 MiB budget | Mean base color | Mean lit HDR | Lit p95 | Lit maximum | Host uploads |
| --- | ---: | ---: | ---: | ---: | ---: |
| No intermediate pool | 0.3314% | 1.5303% | 3.1123% | 3.4821% | 82.67 MiB |
| 20 MiB for mip 1 | 0.1932% | 1.3093% | 3.0940% | 3.7576% | 75.67 MiB |
| 34 MiB for mip 1 | 0.1656% | 1.2300% | 3.0940% | 3.7576% | 65.00 MiB |

The 34 MiB split had the lowest average error at 96 MiB under this workload. The largest error still came from an early load. At 1080p the same split improved the moving cut from 2.0122% to 0.6533%, but the lace close-up went from 0.9444% to 1.1140% and the paving from 0.1520% to 0.2209%. Choose a pool size against representative views. The default does not reserve an intermediate pool.

The [original global reset](../build/flow121-errors.csv) produced two large errors when a decal changed resolution. With local history, the 20 MiB run at frame 179 went from 8.95% to 0.88% and the 34 MiB run at frame 195 went from 9.54% to 0.63%. The full reference and the unsplit run remained byte-identical across all 80 frames each. The 95th percentile uses nearest rank.

```powershell
$scene = '--offscreen --size 960x540 --frames 80 --first-frame 136 --fps 30 --tour --inset --garden both --fabric both --sky atmosphere --breeze 3.8 2.3 --ev100 10 --quality high --no-optics --rays hardware --texture-format bc7 --upload-kib 2048'.Split(' ')
./out/Build/win-x64/Desktop/Release/CosmicSandbox.exe @scene --texture-mib 256 --wait-textures --sequence-exr out/all-pairs
./out/Build/win-x64/Desktop/Release/CosmicSandbox.exe @scene --texture-mib 96 --sequence-exr out/full-and-coarse
./out/Build/win-x64/Desktop/Release/CosmicSandbox.exe @scene --texture-mib 96 --texture-half-mib 20 --sequence-exr out/half-20
./out/Build/win-x64/Desktop/Release/CosmicSandbox.exe @scene --texture-mib 96 --texture-half-mib 34 --sequence-exr out/half-34
```

These capture runs include readback. Use them to measure image error. Arrival times depend on the storage device and the CPU worker. Use `--benchmark-csv` without capture to investigate frame times.

## Integrating a game

Provide a valid `Geometry` with RGBA8 coarse arrays and a [TextureSource](../Engine/Renderer/TextureStreaming.hpp) that can fill the two spans. A library may include several materials using the same logical layer. This abbreviated example assumes `library` owns the backing files, `mesh` contains the scene's geometry and `coarseColor` and `coarseSurface` contain the fallback images in matching layer order.

```cpp
auto input = std::make_shared<cosmic::TextureSource>();
input->colorSide = 2048;
input->surfaceSide = 1024;
input->budgetBytes = 256ull << 20;
input->bytesPerFrame = 2u << 20;
input->pinned = {3}; // In this example only layer 3 has cutout coverage.
input->read = [library](uint32_t layer, std::span<uint8_t> color,
                        std::span<uint8_t> surface) {
    library->readPair(layer, color, surface); // Fill both spans or throw.
};
mesh.baseColor = {512, coarseColor};
mesh.surface = {256, coarseSurface};
mesh.textures = input;
cosmic::Renderer renderer(*window, mesh, cosmic::standard::shaders(mesh), options);

const std::array<cosmic::TextureHint, 1> preload{{{7, 2.f}}};
view.textures = preload;
renderer.render(view, *world);
view.textures = {};
auto stats = renderer.textureStats();
```

For cooked BC7, set `input->encoding = cosmic::TextureEncoding::BC7` before creating the renderer. Fill both spans in `read` with complete mip chains ordered from the largest to the smallest, with row-major blocks at each level. [`cosmic::bc7::chainBytes(side)`](../Engine/Assets/BlockLayout.hpp) gives the span size. If there are pinned layers, also set `readCoverage` to fill one uncompressed alpha byte per base color texel of each pin. The fallback arrays remain RGBA8. `RendererInfo::bcTextures` reports device support. See [the sample binding](../Samples/Renderer/Sponza.cpp) for the read callbacks.

* The high side of each image must equal the corresponding low side times a power of two. Both arrays have one logical layer per pair. Pin every cutout layer to preserve silhouettes, selection and occlusion through promotions. A too-small budget, invalid layer, duplicate pin or upload limit below one full row is rejected.
* The renderer copies the source. It reads pinned layers at library creation and calls the remaining reads from one worker per library. Capture owning references. Let reads complete or throw, including when a level is being replaced. The renderer joins its worker on destruction. The callback must not re-enter the renderer.
* Positive `TextureHint` priorities outrank the camera estimate. Keep the span alive through the submission. Repeat a hint while it matters. `textureResident(i)` reports whether the next submission can sample the full pair. Use `textureDetail(i)` to distinguish a half pair from the coarse tail. Check `textureStats().failed` and `lastError`. Fix the backing data before calling `retryTextures()`.
* The background worker never calls Vulkan. The render thread stages rows in a fenced slot and records [image transitions, transfer and mip generation](../Engine/Renderer/Vulkan/Materials.cpp). Normal publication occurs only after the final row of both maps has been submitted on the graphics queue. The retired layer becomes the next spare. Cancellation, rejected frame preparation and failed reads leave a complete coarse or previous image in place.
* A publication changes the mapping of each incoming, displaced or relocated layer. The [surface cache](Transport.md#surface-cache) uses per-layer revisions to refresh those receivers and discard their stale bounce history. Camera history belongs to each viewport. New opaque materials reject previous lighting, ambient occlusion and moving-view color only on the affected pixels. Locked shots blend the new detail into the stationary average over a few frames. `waitForTextures` uses the new detail immediately. The standard deferred path marks visible decal triangles for a separate local color update when supported. The path tracer restarts accumulation on mapping changes.

## Inspect a streaming run

Use `--benchmark-csv out/stream.csv` with `--tour --frames 360 --texture-mib 256`. The counters correspond to that frame's submission.

| CSV fields | Meaning |
| --- | --- |
| `TextureBytes`, `Promotions`, `Evictions` | Bytes submitted for detail, pairs made available, previous pairs retired. Initial pinned layers are separate. |
| `MissingLayers` | Selected pairs that have yet to reach their target tier. A temporary preview leaves the upgrade pending. |
| `ResidentWeight`, `HalfWeight`, `VisibleWeight` | Importance at full detail, importance at half detail and total observed demand before publication. Add the first two for coverage by mip 1 or better. A zero total means no usable observations. |
| `HalfLayers`, `TexturePreviews` | Intermediate pairs currently resident and temporary intermediate pairs newly published on this frame. |
| `TextureCopies`, `TextureUpgrades`, `TextureDowngrades` | GPU copy bytes and counts of half-to-full and full-to-half moves. The byte count excludes host uploads. |
| `CapturedTexels`, `SurfaceIteration` | Receivers refreshed and the iteration reached by surface-cache lighting. In a group these describe the camera that ran the transport update. |
| `cosmic.textureFeedback`, `cosmic.textureUpload` | GPU milliseconds for feedback and asynchronous texture transfer, when enabled and timestamped. Blocking preloads run separately before camera recording. |

A normal upload's new mapping appears on the following submission. For a play benchmark, leave off `--wait-textures`. Captures and synchronous loading affect timing.

## Moving camera measurements

This pair of runs starts 110 frames into the tour. Repeat in reverse order to reduce ordering bias. For the palace omit the garden, fabric, breeze and sky switches. Run in PowerShell from the checkout root.

```powershell
$scene = '--offscreen --tour --fps 30 --meter auto --fog .003 --quality high --size 1920x1080 --frames 360 --first-frame 110 --pipeline-cache out/bench/Streaming --garden both --fabric both --breeze 3.8 2.3 --sky atmosphere'.Split(' ')
./out/Build/win-x64/Desktop/Release/CosmicSandbox.exe @scene --benchmark-csv out/garden-resident.csv
./out/Build/win-x64/Desktop/Release/CosmicSandbox.exe @scene --texture-mib 256 --upload-kib 2048 --benchmark-csv out/garden-stream.csv
```

With the same 30 Hz simulation on an RTX 5070 Ti, the following results pool the steady rows of two runs per mode. Detail transfers and replacements count all 720 frames. The 256 MiB budget fits eight pairs and a staging slot. Initial pinned cutouts are excluded from transfers.

| Scene | GPU p95, resident → streaming | GPU p95, feedback / upload | Transferred | Promotions / evictions | Mean observed weight at high detail |
| --- | ---: | ---: | ---: | ---: | ---: |
| Palace | 10.25 → 10.60 ms | 0.037 / 0.183 ms | 510 MiB | 25 / 9 | 84.7% |
| Garden with fabric | 23.40 → 23.66 ms | 0.037 / 0.185 ms | 452 MiB | 20 / 8 | 83.6% |

Weight measures importance to the sampler. It does not measure image error or the fraction of screen pixels. Each steady frame with valid feedback contributes one ratio. The maximum transfer was 2 MiB in both scenes. No pacing, capture, validation or wait for texture reads was requested. The OS may have cached the source file. Run against slower storage as well before choosing shipping defaults.

## Priority and verification

The [CPU queue](../Engine/Renderer/TextureQueue.cpp) projects conservative draw bounds, preserves a low priority for secondary rays and applies hysteresis. On supported visibility-buffer devices a [compute pass](../Engine/Renderer/TextureFeedback.slang) samples one visible pixel in each 8 × 8 tile at ordinary resolutions. It reconstructs the triangle's UV derivatives, estimates the mip footprint with the material sampler's anisotropy limit and assigns greater weight where the coarse mip would blur. Oversized outputs use larger tiles to bound readback. The renderer resolves past samples only after the frame slot's normal fence. Topology changes, visibility toggles and camera cuts invalidate prior estimates. A hidden object keeps its packet ID, so a separate visibility revision also rejects older samples still in flight. All cameras use their new projected bounds until fresh observations arrive. A repeated layer can skip a projection only when the current total and finest-mip demand both reach the maximum that the viewport and material can contribute. During the first frames and on the G-buffer, forward and reference paths the CPU prediction controls selection. Prefetch is useful for fast travel and prominent reflected surfaces outside the main image.

Each publication covers both maps of a layer at one of three resolutions. Sparse physical pages, arbitrary mip ranges, multiple simultaneous disk requests and streamed mesh data remain future work. The sample estimates demand in a shader. It does not require hardware sampler feedback. For background see the [texture streamer overview](https://dev.epicgames.com/documentation/en-us/unreal-engine/texture-streaming-overview-for-unreal-engine), [Khronos texture sampling](https://docs.vulkan.org/spec/latest/chapters/textures.html) and [Vulkan synchronization examples](https://docs.vulkan.org/guide/latest/synchronization_examples.html).

Run `ctest --test-dir out/Build/win-x64/Desktop -C Release -R "renderer.(standard|streaming|blockEncoder)" --output-on-failure`. [Portable tests](../Tests/TextureStreaming.cpp) check cancellation, two-camera publication, pinning, failures, budgets, occlusion and resize. [Sponza comparisons](../Tests/CompareStreaming.cmake) check disk reads, animated materials and the shutter reference. [Tier comparisons](../Tests/CompareTiers.cmake) compare local lighting updates with a full rebuild after changes in both directions. When the cooker is enabled, [codec checks](../Tests/BlockEncoder.cpp) decode synthetic images, validate the disk format and inject corruption. [GPU tests](../Tests/CompareBlocks.cmake) check opacity, transfer chunking, replacement pressure and lit HDR error.
