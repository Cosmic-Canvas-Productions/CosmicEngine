# Renderer design

Start with [Rendering a game](GameRendering.md) for camera outputs, Studio settings, imported panoramas, C# frame passes and level budgets. The [Sponza lighting study](Transport.md) covers the sample's benchmark controls, water, fog and camera settings.

For editing levels, start with [Studio lighting](Studio.md#light-a-scene). The [renderer worklog](RendererWorklog.md) records measured performance, image comparisons and validation results.

This page describes the running renderer. The [rendering architecture draft](RenderingArchitecture.md) records approved directions, proposed technical designs and open decisions.

**Sample scenes** — The Windows x64 sandbox opens the Y-up Sponza courtyard by default. Press 1, 2 or 3 for reproducible courtyard, gallery and arcade views. The procedural orrery remains a regression case for animated draws.

## Design direction

Cosmic owns the frame loop, resource lifetimes, renderer API, scene semantics and editor. SDL3 supplies the window, events and Vulkan surface. GLM supplies the math and VMA allocates GPU resources. Slang compiles to SPIR-V at build time. For now the Vulkan implementation is concrete. A second backend would give us evidence for which operations belong in a shared graphics interface.

The application decides **what to draw**. The renderer decides **how to submit it**. Each frame has a camera and a time value. The textured Sponza sample uses a persistent [RenderScene](../Engine/Renderer/RenderScene.hpp). The procedural orrery supplies a draw span each frame. [Game-driven instance extraction](SceneExtraction.md) connects simulation objects to the same persistent scene.

```text
Sponza FBX → RenderScene
        |
        +------------------ Renderer API
                                  |
                           CosmicRenderer
                                  |
                   Raster sun depth (when invalidated)
                                  |
                Camera frustum and indirect commands
                                  |
               Visibility IDs → Material resolve
                                  |
                 Depth pyramid and filtered GTAO
                                  |
                   Deferred lighting and decals
                                  |
                       Linear HDR color texture
                                  |
                       Bloom and tone mapping
                                  |
                         SDR swapchain image
                                  |
                        Optional PNG readback
                                  |
                               Present
```

## Current contracts

| Area | Decision |
| --- | --- |
| Host | An SDL window outlives its renderer. The host forwards pixel-size changes and skips rendering while minimized. |
| Geometry | One device-local vertex buffer and index buffer per renderer. Mesh primitives reference absolute 32-bit indices. A single staging submission copies both buffers at startup. [Optional deformation streams](Deformation.md) add bind and previous positions for the affected range. [GPU skinning](Deformation.md#skeletal-animation) accepts four influences per vertex. |
| Coordinates | Right-handed, Y up, view down negative Z, zero-to-one depth. Cameras support perspective and orthographic projection with authored near and far distances. The default clip range is 0.05–150 world units. The projection flips Y once. |
| Frame data | Edit instances between render calls on the render thread. The renderer owns the GPU copies and consumes CPU draw spans during the call. |
| GPU | Vulkan 1.3, dynamic rendering, synchronization2, a graphics queue with presentation support, a sampled RGBA16F color attachment and D32 or D16 depth. The backend currently targets an opaque SDR surface. |
| Quality | Both deferred paths use one sample. Forward supports 4× MSAA when color and depth allow it. All paths share the display interface. |
| Shader boundary | The application supplies forward vertex and fragment shaders, an optional sun vertex shader and optional deferred material and lighting entry points. The renderer owns GPU resources and offers a replaceable fullscreen display pass. |

## Live weather and camera effects

Set `RendererOptions::liveEffects` for a textured, lit viewport that can change weather or camera effects between frames. Supply initial flags with `RendererOptions::setEffects`. Later, `Renderer::setEffects` returns immediately when the flags match. Animate continuous values such as cloud position, fog extinction, focus distance and compensation through `View`.

A change drains pending frames, stages the new sky or camera resources, then invalidates the affected frame plans. The next draw allocates camera targets at the current resolution. The geometry, material textures, swapchain and camera handles survive. Failed staging leaves the previous frame available. A target allocation failure on draw can be retried at a smaller resolution or with fewer active effects. Switching during a speculative level load discards the prepared GPU binding, which can be prepared again from the staged upload.

The sky, cloud, fog, exposure, lens, shutter and defocus pipelines share the renderer's pipeline worker budget during startup and live changes. On a live change, the entire batch finishes before any frame binds the new resources. The `renderer.pressure` check reports construction and switch times separately from drawing the accumulated image. Driver cache state, GPU load and first use all affect these timings.

The original panorama stays resident for a switch back from atmosphere. At the standard 512-pixel cube size this costs about 16 MiB per distinct panorama. Fog also needs medium probes for charted indirect lighting. [The pressure test](../Tests/Pressure.cpp) covers two cameras, allocation refusal, switching quality with fog and repeated changes in both directions.

## Compare a saved scene

The central Player can render the authored camera without starting gameplay or stepping the simulation. In a Release checkout run the following from the repository root, using an existing destination directory and a new filename.

```powershell
$assets = "Samples/Games/Meridian/Assets"
& .\out\Managed\bin\Cosmic.Player\release\Cosmic.Player.exe --authored `
    --scene "$assets/Game.scene.json" --library "$assets/Game.library.json" `
    --size 1280x720 --frames 128 --path-trace --capture "$env:TEMP/Meridian-reference.exr"
```

`--path-trace` uses the full output resolution and accumulates one path per pixel per frame. The default sequence uses six scattering events. It requires the device's reference pipeline. An unavailable pipeline or an interrupted accumulation fails the capture. To compare the real-time renderer, omit that option and select a [lighting preset](Studio.md#navigate-and-preview). Use `--raster` to disable rays in a real-time capture. Use `--gi volume` to select Studio's **Prefer voxel lighting** setting in real time, including in gameplay. It keeps traced direct shadows when available. `--gi auto` restores automatic selection. Player treats volume lighting as a preference so hardware without grid support can fall back. The Sandbox's explicit `--gi volume` still requires a compatible device.

Player accepts `--gi cache` to require surface lighting on a charted scene. Pair it with `--rays software` to exercise the surface cache without hardware ray queries. This requires a compatible compute device and a scene with surface charts. It can take significantly longer than automatic lighting. The option is incompatible with `--raster`, `--rays off` and `--path-trace`. Use `Tools/TestModelRoundTrip.ps1 -Raster -CheckSoftwareCache` with the usual project and model arguments to verify both the raster export and three software-traced frames from that same export.

PNG stores the display result. A filename ending in `.exr` selects linear, untonemapped RGB before the display lens. The [OpenEXR writer](../Engine/Renderer/OpenEXR.cpp) records `cosmicCameraGain` and `cosmicPathSamples`. A count of zero identifies a real-time capture. Reference captures also carry the seed and first sample. The exported game and normal gameplay capture commands retain their existing formats.

[Studio's linear export](Studio.md#render-a-still) calls `Renderer::saveReferenceEXR` on its graphics worker. The offscreen primary viewport must have a published path-traced frame. A one-time copy reads that FP32 accumulation and restores its sampled image layout before continuing. This preserves the sample count and avoids allocating readback storage during interactive rendering. The native pressure test checks byte equality with a direct capture, continued convergence and release of the temporary buffer.

`Renderer::accumulate` submits one intermediate sample of an offscreen primary camera. Studio uses it for the first seven frames of an eight-sample lighting preview. The renderer advances the scene, exposure adaptation, temporal histories, streaming and any path-traced sample. It keeps the same target layouts and timing boundaries while skipping the local exposure grid, optical passes and display draw. The sample has no published display or exportable reference. Use a regular render for the last sample, including picks, overlays and UI. A regular `render` without a capture path still publishes its image.

`Renderer::renderDisplay` copies into caller-owned storage. For an immediate reader, `renderMappedDisplay` returns the same BGRA rows after the frame fence and host invalidation. An RGBA target uses a conversion buffer. Consume the span before another render, target change, export or shutdown. Studio's queue uses a generation per native display, including when a display moves between tabs. The worker withdraws access before reuse. Only the UI bitmap copy, histogram samples and explicit snapshots read the buffer, and old tokens cannot read a newer submission.

## Render graph

The [native compiler](../Engine/Renderer/RenderGraph.cpp) takes named passes and versioned resources. A write discards the old contents and returns a new version. A read names the version it needs. Presentation, host readback and explicit side effects keep their producers alive. After removing unused work, the compiler orders surviving reads before any overwrite, breaks ties by declaration order and records first use, last use and the final resource state. The [CPU tests](../Tests/RenderGraph.cpp) exercise the same compiler and Vulkan frame plans used in the sample.

The [Vulkan frame graph](../Engine/Renderer/Vulkan/FrameGraph.cpp) maps the plan to synchronization2 barriers and allocates the live transient targets for each frame slot. Compiled plans hold no image handles. The renderer reuses plans across resizes and binds the acquired image and current slot at recording time.

| Pass | Runs when | Output |
| --- | --- | --- |
| `cosmic.sun` | First textured frame or caster revision change | Persistent shadow depth, sampled by the scene |
| `cosmic.cull` | Indirect camera path | Stable command ranges and a visible count for each batch |
| `cosmic.visibility` | Visibility path | Original draw packet and local triangle IDs with reversed depth |
| `cosmic.resolve` | Visibility path | Base color, encoded shading normal, surface parameters and velocity |
| `cosmic.gbuffer` | Conventional deferred path | The same four targets and reversed depth from interpolated vertex attributes |
| `cosmic.depthPyramid` | GTAO enabled | Reversed far depth and filtered linear depth through 1 × 1 |
| `cosmic.gtao` | GTAO enabled | Full-resolution diffuse visibility and edge confidence |
| `cosmic.gtaoSpatial` | GTAO enabled | Spatially filtered visibility and edge confidence |
| `cosmic.gtaoTemporal` | Temporal GTAO | Reprojected visibility, linear depth and octahedral world normal |
| `cosmic.rayScene` | Ray queries | Build or reuse scene acceleration structures |
| `cosmic.surfaceCapture`, `cosmic.surfaceTransport` | Surface GI | Update material and lighting data and propagate indirect radiance |
| `cosmic.mediumTransport` | Fog with surface GI | Update scattering probes in world space |
| `cosmic.gather`, `cosmic.directLight`, reprojection and four light filters | Filtered GI | Separate diffuse, reflection, local and directional light estimates |
| `cosmic.lighting` | Both deferred paths | Linear HDR, with blended overlays tested against read-only camera depth |
| `cosmic.forward` | Forward path or procedural scene | Linear HDR with optional MSAA resolve and transient depth |
| `cosmic.visibilityReadback` | Indirect path with profiling or validation | Per-batch counts for profiling, complete command data for validation |
| Fog injection, integration and composite | Active medium | Integrate scattered radiance along camera rays |
| `cosmic.temporalAA` | Native temporal AA | Reconstruct the jittered frame |
| `cosmic.temporalScale` | [Temporal upscaling](Transport.md#temporal-upscaling) | Reconstruct display-resolution color, depth and confidence from scaled deferred inputs |
| Reference tracing | Progressive camera | Accumulate FP32 scene-linear radiance |
| `cosmic.defocusBounds`, near, far and resolve | Finite aperture | Bound and integrate the signed circle of confusion at output size |
| `cosmic.motionTiles`, `cosmic.motionNeighborhood`, `cosmic.motionBlur` | Open raster shutter | Integrate motion at output size |
| Meter and lens | Enabled camera stages | Compute adaptation, reconstruct glare and apply optics |
| `cosmic.display` | Every frame | Display color in the acquired swapchain image |
| `cosmic.capture` | PNG requested | Mapped readback buffer |
| `cosmic.present` | Every frame | Final image transition and optional host visibility barrier |

The current compiler targets one queue, whole buffers and whole single-layer images. The depth pyramid pass manages the transitions between its mip levels internally. The graph transitions the final level for sampling. It supports discard writes and shares transient image storage across disjoint lifetimes. Static geometry and material uploads remain outside the frame graph. C# and native tools can add a [per-camera frame pass](GameRendering.md#write-a-c-frame-pass) with depth and private history. Native callers can replace the display pass. The built-in frame sequence is assembled in C++ inside the renderer.

Use `--profile` to print the schedule and lifetimes. On queues with timestamp support each frame slot has a query pool. Readings are differences between successive GPU timestamps, including the synchronization before each pass. The present interval covers the final barriers only. It excludes the presentation engine and display refresh. Timing results become available after the slot fence or an existing idle wait. Validation builds also emit pass labels when run with `--validation`.

## Visibility and deferred shading

Sponza selects the visibility path when the mesh streams fit the device's storage buffer range, fragment primitive IDs are available and the device supports the required storage bindings and sampled formats. The [path selection code](../Engine/Renderer/Vulkan/Deferred.cpp) falls back to conventional G-buffer rasterization, then forward rendering. Explicit path requests report missing capabilities. The orrery uses the forward path.

| Sandbox option | Behavior |
| --- | --- |
| `--visibility` | Rasterize opaque IDs and depth, resolve visible materials, light and blend |
| `--gbuffer` | Rasterize attributes directly into the same G-buffer and use the same lighting |
| `--forward` | Run the forward reference with optional 4× MSAA. Add `--no-msaa` for one sample |
| `--debug ids` | Hash each visible packet and triangle pair to a color. Requires visibility rendering |
| `--debug base`, `normal`, `surface` | Inspect base color, world-space shading normals or roughness, metallic and reserved scalar in RGB |
| `--debug velocity`, `depth` | Inspect motion centered on half gray with an 8× scale, or logarithmic view distance |

G-buffer inspection bypasses blended overlays, occlusion, bloom and tone mapping. A one-frame velocity capture is neutral because it has no prior frame. Move the camera interactively or run `--smoke --column --debug velocity --capture velocity.png` for a repeatable motion sequence.

### Data flow

The [visibility rasterizer](../Engine/Renderer/VisibilityRaster.slang) writes two unsigned 32-bit words. The first is the unculled packet index, passed through `firstInstance` even after GPU compaction. The second is the primitive ID within that indexed triangle list. An all-ones clear marks the background. Packet indices are local to the current draw list. Scene edits can reorder them.

The [resolve helpers](../Engine/Renderer/Deferred.slang) read the original vertex and index streams. For each vertex, subtract the pixel NDC position multiplied by clip W from clip XY. The three pairwise 2D cross products, normalized by their sum, are perspective-correct weights. This avoids dividing by a vertex W at the camera plane. The shader evaluates the same triangle at the horizontal and vertical helper locations of the pixel quad. Those differences drive explicit texture gradients and tangent construction even at a silhouette or UV seam.

| Image | Format | Contents |
| --- | --- | --- |
| Visibility | `R32G32_UINT` | Source packet, triangle |
| Camera depth | `D32_SFLOAT` | Near 1, far 0, clear 0, greater comparison |
| Base | `R8G8B8A8_SRGB` | Base color and a linear channel carrying an unlit texture mode, mesh emitter ID or 1 |
| Normal | `R16G16B16A16_SNORM` | Octahedral world-space shading and face normals |
| Surface | `R8G8B8A8_UNORM` | Roughness, metal content, water coverage or sheet transmission, material class byte |
| Velocity | `R16G16B16A16_SFLOAT` | Previous UV minus current UV, the same material point’s previous view depth, and distance traveled in world space |
| Emission and occlusion | `R16G16B16A16_SFLOAT` | Linear emissive radiance and material ambient visibility |
| Specular reflectance | `R8G8B8A8_SRGB` | Independent RGB reflectance at normal incidence and a linear presence flag |
| Clearcoat, when used | `R16G16B16A16_SFLOAT` | Octahedral coating normal, amount and filtered roughness |

The camera matrix and instance transforms advance together after queue submission. The first frame, a camera cut, a new scene, a swapchain rebuild or a previous position behind the eye suppresses motion. Newly created instances start with their current transform as history. The visibility path uses 48 bytes per pixel before alignment, transient reuse, HDR or swapchain storage. The direct G-buffer path omits the 8-byte ID image. A material library with active clearcoat adds 8 bytes per pixel on either path. Both [shader variants](../Engine/Renderer/Standard/StandardDeferred.slang) carry RGB reflectance independently of metallic weight.

[Deferred lighting](../Engine/Renderer/Standard/StandardDeferred.slang) reconstructs world position from hardware depth and the inverse camera matrix. It shares the forward sun, clustered lamps, environment lighting and emissive response. Shadow bias uses the decoded geometric normal on the deferred path. The sun map keeps its original depth convention. [Dirt decals](Transport.md#weathering-overlays) blend in a forward overlay, leave the G-buffer unchanged and participate in the path-traced camera. Temporal AA consumes the jittered velocity. Masked coverage is supported on all three paths.

### Transparent materials

The renderer sorts glass, alpha blends and thin transmission after opaque geometry. Standard geometry that needs only opaque, masked or transmissive materials skips compilation of the ordinary blend pipeline. A later scene with a conventional blend can build it once from the retained shader stages.

[Thin transmission](../Engine/Renderer/Standard/Standard.slang) applies an independent destination multiplier to each RGB channel and preserves alpha for scene depth. On devices with dual-source blending and dynamic color write masks, the built-in shader supplies reflection and the three destination multipliers in one pass per scissored region when the refraction direction is shared. Animated materials, dispersion and custom shaders retain separate channel writes. The renderer checks each binding against the animated suffix of the scene material table. Static panes remain eligible when another material is animated, even if a streamed image changes physical slots. With dynamic masks alone, the standard shader can combine the channels only when it can prove that all multipliers are equal. Devices without dynamic masks use a pipeline per fixed mask.

Rough transmission samples a snapshot of the resolved HDR image behind the surface. Its blur grows with distance to the visible receiver. The real-time estimate uses the nearest screen edge for offscreen samples and the center pixel when foreground geometry hides a sample. The [reference camera](../Engine/Renderer/Standard/Reference.slang) traces through the scene instead. The [material checks](../Tests/FilmRenderer.cpp) compare smooth, frosted, cutout and blended samples and check coating normals, roughness, refractive index and RGB reflectance.

### Image checks

The [capture tests](../Tests/CompareVisibility.cmake) compare the two deferred paths with matched cameras. Measurements below use the Windows Release build at 1280 × 720 on the RTX 5070 Ti. Errors measure 8-bit RGB output after the shared display pass. The [image check](../Tests/DeferredImages.cpp) caps mean absolute channel error at 0.25 and the fraction of pixels exceeding eight levels in any channel at 0.1%.

| Camera | Mean absolute channel error out of 255 | Pixels over 8 out of 921,600 | Peak channel difference |
| --- | ---: | ---: | ---: |
| Courtyard | 0.0191 | 12 | 99 |
| Upper gallery | 0.0196 | 7 | 125 |
| Arcade | 0.0150 | 5 | 39 |

The camera and column motion tests check motion direction, history after resize, slot reuse and the return to zero velocity after movement. Direct, compact and fixed submission also compare the courtyard triangle-color captures byte for byte.

## Hierarchical depth and GTAO

Sponza uses full-resolution Ground Truth Ambient Occlusion on both deferred paths. The implementation follows the cosine-weighted horizon integral from [Jimenez et al.](https://research.activision.com/publications/archives/practical-real-time-strategies-for-accurate-indirect-occlusion) and draws on [Intel's XeGTAO experiments](https://github.com/GameTechDev/XeGTAO) for depth filtering, quadratic sample spacing and Hilbert ordering. The Slang passes and Vulkan integration live in the engine. The sample material shader consumes the resulting visibility during deferred lighting.

| Option | Result |
| --- | --- |
| `--ao temporal` | Default. Use spatial filtering and motion-compensated history |
| `--ao spatial` | Use a fixed sample pattern and spatial filtering only |
| `--ao off` | Skip all four deferred AO passes. Also disables the legacy contact filter on the forward path |
| `--ao-radius 0.6` | Set the near-field radius in meters. The default is 0.6 |
| `--debug ao` | Show filtered visibility. White means fully open |
| `--debug ao-raw`, `edges` | Inspect unfiltered visibility or edge confidence with the spatial pattern |
| `--debug hiz` | Show logarithmic distance to the farthest surface at level 5. White includes clear depth |
| `--debug history` | Show temporal blend weight. Dark pixels use little or no history |
| `--debug glass` | Measure slab reflection, transmission and absorption |
| `--debug pane-hit` | Inspect pane reflection and transmitted light on the FBX windows |
| `--debug emitters` | Measure 288 receiver orientations around the emitting triangles |
| `--debug direct` | Isolate direct light and lamp emission for the on/off comparison |
| `--frames 16 --capture file.png` | Render 16 frames at a fixed camera and save the last one. A single-frame capture has no prior history |

### Filtering and lighting

1. [Depth reduction](../Engine/Renderer/DepthPyramid.slang) writes a full `R32G32_SFLOAT` pyramid. Red holds the minimum reversed depth over all overlapping source texels, including clear depth. Green holds positive view distance in meters, averaging only valid depths weighted toward the farthest surface within the AO radius. These channels serve different queries. The camera culler still tests frustum planes only.
2. [Horizon integration](../Engine/Renderer/GTAO.slang) rotates three slices around the eye direction. Each slice searches three locations on each side, selecting coarser depth levels for longer steps. The solver integrates over the visible arc using the normal projected into each slice. It normalizes against the same three open slices. Samples fade out between 55% and 100% of the radius.
3. Two `R16G16_SFLOAT` targets store raw and spatially filtered visibility plus confidence. The 5 × 5 filter weights neighbors by pixel distance, normal agreement, separation from the local tangent plane and edge confidence. It projects the tangent plane once per output pixel and compares normals in world space. On adaptive High and Balanced with temporal AA and filtered surface lighting, occlusion guides the spatial filter. After twelve frames this path uses two horizon slices and a 3 × 3 neighborhood. Raster lighting, voxel GI, Ultra and the AO diagnostics keep the full estimate.
4. [Temporal accumulation](../Engine/Renderer/Vulkan/AmbientOcclusion.cpp) alternates two `RGBA16F` history images, one per frame slot. A previous frame can still be reading a slot's history when the slot fence signals. The graph orders that read before the next overwrite. Each of four reprojection taps must agree with the predicted depth and world normal. The motion buffer supplies previous depth for a moving point. History decays with distance traveled relative to the AO radius, so a moving object can keep stable shading while crossing a changing neighborhood. The current 3 × 3 neighborhood bounds the old visibility and the blend weight never exceeds 0.85. Set `View::cut` for discontinuous camera changes. Scene switches and resize also discard history.
5. With surface GI, GTAO guides the reconstruction filter while rays provide visibility. In the environment path, the [lighting shader](../Engine/Renderer/Standard/StandardDeferred.slang) applies the smaller of material visibility and GTAO to the diffuse sky term. The sun, specular term, lamp emission, glass and blended overlays retain their lighting. The deferred composite skips the old full-image contact filter. The forward reference retains it by default.

Temporal GTAO adds approximately 23.4 MiB per slot at 1280 × 720 before allocation padding. Screen depth omits hidden surfaces and off-screen occluders. Thin objects and silhouettes remain challenging. AO history stabilizes this effect only. Full-scene temporal antialiasing and bent normals remain future work.

### Validation and cost

The [reference test](../Tests/AmbientReference.cpp) builds an independent CPU triangle hierarchy from the imported scene, excluding blended overlays. It traces camera rays through selected pixel centers, then 256 cosine-weighted rays per hit over the geometric hemisphere with a 0.6 m cutoff. The GPU uses shading normals and distance falloff. The table reports root mean squared error in linear visibility after decoding the 8-bit diagnostic captures. Lower is better. These are sampled regions of three fixed cameras.

| Region | Pixels | AO disabled | Spatial | Temporal at frame 16 |
| --- | ---: | ---: | ---: | ---: |
| Courtyard column bases | 1,680 | 0.1173 | 0.0676 | 0.0665 |
| Gallery railing | 1,978 | 0.1406 | 0.0778 | 0.0758 |
| Arcade lantern brackets | 1,600 | 0.1457 | 0.0937 | 0.0924 |
| Combined | 5,258 | 0.1353 | 0.0801 | 0.0786 |

The [GPU comparisons](../Tests/CompareAmbient.cmake) check that the direct and emissive captures are byte-identical with GTAO on and off. Level 5 of the conservative pyramid matched all 880 CPU tile distances in the encoded depth view, including the 45-to-22 row reduction. The history test checks reprojection during a camera strafe, resets after a camera cut and resize, and rejection after column motion and removal.

For the courtyard on the RTX 5070 Ti, the median sum of GPU timestamps for the depth pyramid and active GTAO passes was **0.227 ms spatial** and **0.249 ms temporal**. The 95th percentiles were 0.228 and 0.250 ms. Measurements used the Windows Release build at 1280 × 720 with `--profile --frames 48`, excluding eight warm-up frames. These are pass timings on one GPU.

## Lighting and display

The [shared lighting shader](../Engine/Renderer/Lighting.slang) runs in forward and deferred rendering. Scene colors use linear Rec.709 with D65 white. The Sponza sample assumes the Radiance panorama uses the same primaries. Its light levels, sun direction and warm lamp tint are authored choices for comparison. They have no measured correspondence to the site.

| Control | Default | Meaning |
| --- | ---: | --- |
| `--sun-lux` | 85000 | Incident light on a surface facing the sun |
| `--sky-lux` | 9000 | Illuminance of an unobstructed horizontal plane |
| `--lamps` | mesh | Select [mesh light sampling](Transport.md#mesh-lights) or the sphere approximation |
| `--lamp-scale` | 1 | Multiplies the local intensity and visible lamp emission together |
| `--ev100` | 9.35 with surface GI, 11 with IBL at noon | Fixed Sponza camera exposure. Higher values darken the image |
| `--exposure` | 0 | Exposure compensation in stops. Press **[** and **]** to adjust by half a stop |
| `--tonemap` | aces | Press **T** to cycle ACES 2.0, AgX, the old filmic fit and neutral clipping |

### Photometry and materials

The camera multiplies luminance in cd/m² by `exp2(compensation - EV100) / 1.2`, following the [Filament exposure convention](https://github.com/google/filament/blob/main/filament/src/Exposure.cpp). Sponza pre-exposes color using [full-range camera targets](Transport.md#solar-disk-and-camera-range) when supported, with RGBA16F as a fallback. Linear blending, bloom and the vignette operate on this image. The orrery shader uses relative light units and its built-in composite applies compensation only.

The [material response](Transport.md#material-energy) uses height-correlated Smith GGX, Schlick Fresnel, multiple-scattering compensation and a diffuse substrate weighted by transmission at entry and exit. Perceptual roughness ranges from 0.08 to 1. The microfacet slope parameter is its square. Metallic surfaces use base color as normal-incidence reflectance. Dielectrics use 0.04. See [Filament's shading equations](https://github.com/google/filament/blob/main/docs/Filament.md.html). [Window glass](Transport.md#window-glass) combines mirror reflections with transmission through both interfaces of a pane.

[Sponza](../Samples/Renderer/Sponza.cpp) groups 44 lamp primitives by instance. The 22 lamp groups are [mesh emitters](Transport.md#mesh-lights) with the flux of 450 cd spherical sources. Use `--lamps sphere` for the older unshadowed-shell approximation with a 9 cm source radius. A smooth fade over the last 20% reaches zero at 18 m. The [light grid](../Engine/Renderer/Lighting.cpp) conservatively bins view-aligned light bounds on the CPU into 32 × 18 tiles with 16 logarithmic depth slices. Each cell has a 64-bit mask per page of lights. Each frame slot grows its own buffer as needed. The device storage buffer range sets the limit reported by `RendererInfo::maxLightSources`.

The deferred ray path tests visibility to the solar disk and local lights. The [surface cache](Transport.md#surface-cache) supports distant sky occlusion, indirect bounces and reflections. With `--rays off` or the forward path, a shadow map covers the sun. The voxel field supplies sky occlusion, reflected light and [coarse local shadows](LocalLights.md). Disabling GI leaves the sky and lamps unoccluded. Use `--view 3 --sun-lux 0 --sky-lux 0 --ev100 6` to isolate the lamps. Add `--lamp-scale 0` to check blackout.

### Image-based lighting

[BakeEnvironment](../Tools/BakeEnvironment.cpp) uses the HDR reader in the pinned SDL3 copy of stb_image. It integrates Kloppenheim at build time and writes a versioned [environment cache](../Engine/Assets/Environment.hpp). The coordinate system is Y up with +X at the panorama center. A luminance cap of 20 times the solid-angle weighted spherical mean limits small solar highlights because the sun also has a directional light. The remaining dome is normalized to one horizontal lux. The sky texture, reflections and diffuse lighting share that scale.

- Nine real spherical harmonic coefficients store the first three bands of diffuse response, including cosine convolution and division by π.
- A 512² RGBA16F cube stores ten roughness levels. The baker filters the panorama using deterministic GGX importance sampling and selects input resolution from sample solid angle.
- A 128 × 256 RGBA16F texture holds two 128² tables. The first integrates loss and Fresnel bias with 8,192 visible-normal samples per texel. The second integrates [fiber sheen](Transport.md#textile-reflection-and-transmission). Both include hemispherical averages.

### Display reference

The [table generator](../Tools/BakeDisplay.py) pins Blender 5.2's configuration and AgX LUT by SHA-256. It runs OpenColorIO 2.5.0 with input `Linear Rec.709`, display `sRGB` and no extra look. The ACES view uses the [ACES 2.0](https://docs.acescentral.com/system-components/output-transforms/technical-details/rendering-overview/) 100-nit Rec.709 output. AgX uses [Blender's AgX Base Rec.1886](https://github.com/blender/blender/blob/main/release/datafiles/colormanagement/config.ocio). At the same exposure ACES gives deeper shaded stone in camera 1. It is the sandbox default. Neutral clamps to the SDR range without a shoulder.

The two baked 97³ tables store 10 bits per sRGB channel. The [composite](../Engine/Renderer/Composite.slang) clamps negative input to zero, maps each channel with `log2(1 + 64 x) / 22`, clamps to the grid and uses tetrahedral interpolation. For an sRGB attachment it decodes the interpolated result before the hardware encodes it on write. For UNORM it writes the codes directly. The display is SDR. [Automatic exposure](Transport.md#exposure-and-optics) is optional. HDR10 output remains future work.

To regenerate the tables and independent 8-bit reference patches on the pinned setup, run

```powershell
& "C:\Program Files\Blender Foundation\Blender 5.2\5.2\python\bin\python.exe" Tools/BakeDisplay.py
cmake -S . -B out/Build/win-x64/Desktop -A x64
ctest --test-dir out/Build/win-x64/Desktop -C Release -R "renderer.(photometry|display_reference)" -V
```

The chart tests bypass lens effects. The following errors are absolute differences from the OCIO processor in 8-bit channel values. GPU figures come from the captured swapchain on the RTX 5070 Ti. The larger offline suite includes randomized saturated and HDR probes.

| View | GPU mean / peak on 512 patches | Offline mean / 99th percentile / peak on 200,512 samples |
| --- | ---: | ---: |
| ACES 2.0 | 0.046 / 2 | 0.039 / 0.249 / 9.94 |
| AgX | 0.096 / 2 | 0.082 / 0.753 / 5.38 |

`--debug photometry` uses a 16,000 cd source at the eye and the same GPU light grid, BRDF and exposure as Sponza. Four matte 18% cards face the light at 1, 2, 4 and 6 m. The fifth measures the dome using an upward-facing card. The [test](../Tests/Display.cpp) decodes the captured samples to linear values and compares them with the analytic expectation. The sky tolerance accounts for truncating to three bands.

| Exposure | 1 m | 2 m | 4 m | 6 m cutoff | Sky |
| --- | ---: | ---: | ---: | ---: | ---: |
| EV100 11 | 0.3712 | 0.0931 | 0.0232 | 0 | 0.2122 |
| EV100 11, +1 stop | 0.7454 | 0.1878 | 0.0467 | 0 | 0.4287 |

### GPU cost

The table below records the earlier environment-lighting baseline. Use [the camera tour](Transport.md#reproduce-an-image) to measure the current paths.

Windows Release on an RTX 5070 Ti at 1280 × 720, visibility path, temporal GTAO and ACES. Each preset used `--profile --frames 48`. Discarding eight warm-up frames left 40 timestamp intervals per pass. The lighting interval includes blended overlays. These measurements exclude CPU grid construction, the rest of the graph and presentation.

| Camera | Lighting median / p95 in ms | Display median / p95 in ms |
| --- | ---: | ---: |
| Courtyard | 0.0572 / 0.0578 | 0.0211 / 0.0212 |
| Upper gallery | 0.0632 / 0.0637 | 0.0213 / 0.0215 |
| Arcade | 0.0512 / 0.0518 | 0.0208 / 0.0209 |

## Replace the display pass from C++

The sample uses [Luminance.slang](../Samples/Renderer/Luminance.slang) to inspect scene brightness before the standard composite. Press **L** to switch in either scene. Call the [renderer API](../Engine/Renderer/Renderer.hpp) between frames on the render thread.

```cpp
renderer.setDisplayPass({"sandbox.luminance", luminancePS});
// Render one or more frames with this implementation.
renderer.resetDisplayPass();
```

Version 1 takes a compiled SPIR-V fragment shader with a single entry point named `main`, an optional UV input at location 0 (`float2`), a combined 2D HDR sampler at set 0 binding 0, and a `float4` output at location 0. If used, the 16-byte push constant block contains inverse viewport size (`float2`, byte 0), manual sRGB encoding flag (`uint`, byte 8) and tangent of half the vertical field of view (`float`, byte 12, zero for the orrery). The renderer supplies the fullscreen vertex shader.

The renderer copies the supplied code and checks the interface with SPIRV-Reflect before creating a candidate pipeline. An invalid contract throws `std::invalid_argument`. A failed replacement leaves the active pipeline intact. Each submitted frame retains its pipeline until the slot can be reused. Use trusted, compiler-generated shaders. Reflection checks interface compatibility and does not validate arbitrary SPIR-V programs.

## GPU scene and Sponza workflow

[ImportSponza](../Tools/ImportSponza.cpp) reads the original Y-up FBX through ufbx and excludes the material swatches. The version 2 cache stores mesh-local vertices, primitive bounds, source mesh and node indices, node names, geometry-to-world matrices and material assignments. It flattens the parent hierarchy into those matrices. Instances referencing the same FBX mesh share its vertex and index ranges. Import deduplicates complete corners across both UV channels and flips the vertical UV convention.

| Imported data | Count |
| --- | ---: |
| Meshes and initial instances | 114 each |
| Instances with two UV channels | 113 |
| Vertices | 2,035,144 |
| Triangles | 3,746,962 |
| Drawable primitives | 377 |
| Materials | 28 |

The [binary cache](../Engine/Assets/SceneCache.hpp) contains a versioned header, draw ranges, vertices, indices and two RGBA8 texture arrays. Base color uses 2048² sRGB layers. A second 1024² linear array stores tangent-space normal X and Y, roughness and metallic. The [Vulkan material code](../Engine/Renderer/Vulkan/Materials.cpp) creates mipmaps and enables anisotropic filtering when supported. It waits during startup uploads. The CPU texture and geometry copies are then released.

### Normal map convention

The standard raster material also estimates how much the interpolated mesh normal turns across a pixel. Forward and G-buffer draws use helper lanes. Visibility shading uses the same triangle's barycentric gradients, even on a silhouette. This broadens very sharp GGX reflections in slope space on curved geometry. Flat geometry retains its authored roughness. The `surface` view shows the filtered value. With jittered history, a moving view uses the texture footprint and a stationary surface on a locked camera needs only a quarter of a pixel at native resolution. The [normal and reflection test](../Tests/NormalFrames.cpp) compares 64 curved highlights to a linear 16 × 16 supersampled image. High-frequency variation within a normal texture is a separate source of aliasing.

The standard surface texture stores two unsigned linear channels. Decode them with `2 × RG − 1`. Increasing red tilts toward increasing U. Increasing green tilts toward decreasing V. Reconstruct the positive third component on the unit hemisphere. A neutral byte pair is (128, 128).

The [shared shader](../Engine/Renderer/Standard/Standard.slang) inverts the local UV derivative matrix, projects the increasing-U tangent onto the interpolated tangent plane and constructs the orthogonal bitangent with the original handedness. A degenerate UV mapping uses the interpolated normal. At grazing angles, the shader adjusts the normal toward the facing triangle and then toward the viewer until it points into both visible hemispheres. This preserves the tilt of steep normal maps as the camera moves or the last quantization step takes the encoded point outside the unit disk. [Normal frame tests](../Tests/NormalFrames.cpp) cover mirrored and back-facing surfaces on both deferred paths. This derivative basis works for the raster and ray footprints. It does not import author-supplied per-vertex tangent frames.

The 23 distinct normal textures used by the supplied FBX have their green component oriented along increasing image V. The [Sponza importer](../Tools/ImportSponza.cpp) reverses green once while packing the 24 textured layers. The original PNGs are unchanged. Rebuild the scene and mip tail together when upgrading to scene version 3 and tail version 2. The optional BC7 cache keys include the updated packed texture bytes.

The [normal test](../Tests/NormalFrames.cpp) compares 28 combinations of texture, mapping and transform on each of the visibility and G-buffer paths. The [measured images](../build/oriented112.log) had a maximum vector error of 0.00111 or less over 57,344 samples. [Tilted mirrors](../Tests/NearEmitters.cpp) check the reflection direction on both ray backends.

The [scene shader](../Engine/Renderer/Standard/Standard.slang) uses GGX highlights and a 4096² shadow map in its raster fallback. Both the forward and shadow passes transform the same local vertices by instance slot. A change to sun direction, the caster set or any caster transform refreshes the entire map. The graph orders this overwrite after previous shader reads. Moving the camera leaves the map valid. The [lighting model](#lighting-and-display) uses the HDR environment for diffuse and specular response. Dirt decals blend after opaque draws. The forward contact filter reads view distance from HDR alpha. Deferred GTAO samples D32 camera depth directly.

In the standard deferred renderer, hardware and software rays test the sun directly. With environment lighting or a surface cache both paths omit the raster shadow map, including when fog is enabled. The [voxel field](Transport.md#indirect-lighting-without-surface-charts) uses a 1024² sun map to compute diffuse bounce on a traced camera. `RendererInfo::sunShadowMap` reports the allocation. `SceneStats::shadowRendered` reports an actual depth pass on the current submission. A custom shader pack defaults to the full map. Only set `RayShaders::tracedSun` if none of its active ray stages read set 0 binding 2. The [standard shader tests](../Tests/Standard.cpp) verify the compiled programs with SPIR-V reflection. The [map replacement test](../Tests/Pressure.cpp) also checks switching back and forth during level changes.

### Instance updates

The sample looks up an existing column by its source name. Press **C** three times in the courtyard to exercise [duplication, movement and removal](../Samples/Renderer/ColumnDemo.cpp). The same public operations can be used from a project.

```cpp
auto copy = scene.duplicate(source, placement);
renderer.render(view, scene);
scene.setTransform(copy, nextPlacement);
renderer.render(view, scene);
scene.remove(copy);
renderer.render(view, scene);
```

A handle combines a scene ID, slot and generation. A deleted handle cannot edit another object after the slot is reused. Each instance has a mesh reference and one material binding per primitive. Use `setMaterial(handle, primitiveIndex, materialIndex)` to change one binding. The renderer rebuilds the sorted draw list on structural or material edits. A transform edit changes the affected record and bounds, advances the applicable caster and emitter revisions, and triggers [surface updates](Transport.md#local-recapture). A moving non-emitter leaves the alias tables of mesh lights intact.

Each frame slot owns [mapped storage buffers](../Engine/Renderer/Vulkan/SceneBuffers.cpp). After the slot fence signals, the renderer copies consecutive ranges of changed records. Each slot tracks its own revision. New instances start with zero motion. A successful queue submission advances previous transforms for moved objects. A stationary frame can therefore upload one final history change. Once both slots catch up, instance uploads stop until the next edit. The view-dependent light grid updates on each frame.

### GPU frustum culling

The [camera helper](../Engine/Renderer/Visibility.cpp) supplies the same view-projection matrix to culling and rasterization. It extracts six normalized planes using Vulkan's zero-to-one depth convention and expands each plane outward by one millimeter. The [compute shader](../Engine/Renderer/Visibility.slang) pulls those planes into each primitive's local space. It rejects a box only when the corner farthest along a plane normal is still outside that plane. A primitive that crosses the near plane remains eligible. Occlusion inside the frustum is left to depth testing.

Each frame slot owns the [indirect buffers](../Engine/Renderer/Vulkan/Indirect.cpp). Changes to scene membership or material assignment rebuild the candidate and batch tables for that slot. Camera movement only changes the planes. Object motion uses the existing instance table. The shader checks the slot generation and live flag before emitting a command.

For visibility draws the shader looks up the material by packet ID. The CPU can therefore group adjacent opaque draws across materials, with separate groups for solid and alpha-tested coverage. Blended draws, forward shading and the G-buffer still group by material. Pane boundaries remain separate. A group has at most 64 candidates, capped by the device's indirect draw limit. Each compute workgroup has its own output range large enough for every candidate. A parallel prefix sum preserves the order of surviving draws, including decals. The graph synchronizes compute writes with indirect command reads. The sun pass retains every caster regardless of camera visibility.

| Camera path | Selection | Submission |
| --- | --- | --- |
| Compact | Automatic with indirect count support | One `vkCmdDrawIndexedIndirectCount` per group. Only the surviving commands are consumed. |
| Fixed | Count support absent or `--fixed-indirect` | One `vkCmdDrawIndexedIndirect` per group. Rejected slots carry zero instances. |
| Direct | `--direct`, missing compute or multi-draw support, missing indirect first-instance support, or oversized input | One indexed draw per candidate. The procedural orrery always uses this path. |

With `--profile`, the renderer copies counts to a mapped buffer and prints them after the frame fence signals. With `--validation`, it additionally checks every consumed command against an independent CPU test of the eight transformed corners. Normal rendering skips both the copy and the CPU test.

The [capture comparisons](../Tests/CompareVisibility.cmake) produced the following results at 1280 × 720 with the single-sample visibility path on the development RTX 5070 Ti. The camera call count excludes the separate sun pass. Counts measure frustum acceptance, including primitives hidden by other geometry.

| Sponza view | Accepted out of 377 | Rejected | Indirect calls | Image vs. direct |
| --- | ---: | ---: | ---: | --- |
| Courtyard | 242 | 135 | 28 | Identical |
| Upper gallery | 205 | 172 | 28 | Identical |
| Arcade | 213 | 164 | 28 | Identical |

### Vertex and shader interface

Vertex locations 0 and 1 supply position and normal. Textured draws also use UV0 at location 2. UV1 is available in the 40-byte vertex stream. Slang uses column-major matrices to match GLM.

| Sponza input | Layout |
| --- | --- |
| Push constants | View-projection matrix at byte 0, camera XYZ and time at 64, unsigned material index at 80. The camera is pushed per pass. The visibility resolve obtains its material from the packet. |
| Set 0, bindings 0–4 | Base color array, surface array, sun depth, sky cube and specular response table |
| Set 1, binding 0 | Instance records indexed by slot. Visibility draws recover the slot from the source packet. Other indexed draws use `firstInstance` directly. The 240-byte record contains world, previous and normal matrices, world bounds and identity. |
| Set 1, binding 1 | One float4 per material, with texture layer and surface type in XY |
| Set 1, binding 2 | Light levels, exposure, grid parameters, diffuse sky coefficients, points and cluster masks |
| Set 2, bindings 0–2 | Visibility packet table (first index, instance slot, material index, index count), packed vertices and 32-bit indices |
| Set 2, binding 3 | Inverse current and previous view-projection matrices, texel size, history flag, debug view and AO enable flag |
| Set 2, bindings 4–9 | Visibility IDs, depth, base, normal, surface and velocity. The conventional writer omits bindings 0–2 and 4 |
| Set 2, bindings 10–14 | Final diffuse visibility, depth pyramid, raw GTAO, spatial GTAO and previous history |

The [orrery shader](../Samples/Renderer/Studio.slang) retains the 128-byte procedural push constant layout for camera, rotation, translation, scale, time and material parameters.

### Pipeline startup and storage

The [standard program selector](../Engine/Renderer/Standard.cpp) can use compact modules for built-in grouped gathers and ordered overlays. It checks the complete program and material feature masks. Unsupported inputs, additional coordinate streams and unfamiliar modules keep their original programs. A restricted transport profile also checks the active material and light tables. Only compatible built-in visibility Depth views without alpha tests can use the native image directory alone. The sampled paths keep the full texture data.

[Surface lighting](../Engine/Renderer/Vulkan/SurfaceCache.cpp) uses separate trace and resolve stages when the allocation can hold temporary path rows. It retains the combined update when space is tight. The 3, 6 and 8 MiB surface-bounce comparisons passed on both traversal backends. A [separate 1 MiB reflection test](PerformanceArchitectureReport.md#stationary-light-failure-and-follow-up) lost the Vulkan device on the reference PC. That issue remains open.

On devices with pipeline creation cache control, an eligible parallel ray batch with an existing archive first tries to load the triangle overlay without allowing compilation. This ordering reduced the growth in driver-reported local memory during startup on the reference PC. If compilation is required, the job stays on the ordinary parallel schedule. Other errors still fail the batch. The [local measurements](PerformanceArchitectureReport.md#experiment-h) separate driver estimates from renderer allocations. For diagnostic controls and the first grouped region's timestamps and counters, see [Using the renderer](UsingRenderer.md).

With `--profile`, the sample reports elapsed and cumulative CPU time for window setup, scene assembly, renderer initialization, frame preparation and first successful presentation. Timing begins after SDL initialization. Driver feedback is reported separately.

The renderer collects independent scene, surface-cache, reference, volumetric and lighting-filter pipelines in a [startup batch](../Engine/Renderer/Vulkan/PipelineBatch.cpp). It orders jobs by the original shader family's size so that a smaller specialized module keeps its place. The calling thread counts toward the worker budget. The default uses half the reported CPU threads, limited to six workers. Set `RendererOptions::pipelineWorkers` or `--pipeline-workers 1..16` to override the count. One worker builds serially. Worker creation failure reduces concurrency. A build error stops new work, joins all threads and propagates the exception before the renderer tears down any owner. Each worker writes its own output handle. The [Vulkan cache](https://docs.vulkan.org/spec/latest/chapters/pipelines.html#pipelines-cache) uses default internal synchronization. A host mutex protects the feedback counters. With `--profile`, compare elapsed batch time with cumulative driver calls, which can overlap.

The [pipeline cache](../Engine/Renderer/Vulkan/PipelineCache.cpp) lives on the renderer device. Graphics, compute and replacement display pipelines all share it. The library keeps it in memory by default. To reuse driver data across sessions, pass a trusted, application-owned folder as `RendererOptions::pipelineCacheDirectory`. The sandbox uses `PipelineCache` beside its executable. Use `--pipeline-cache directory` to choose another folder or `--no-pipeline-cache` to disable disk storage. Read-only installations can run without persistence.

The renderer checks each module's [specialization constants](../Engine/Renderer/Vulkan/ShaderFeatures.hpp) before building the pipeline. Only settings declared by that module enter the Vulkan specialization data. Changing raster mesh-light samples, for example, leaves unrelated shaders eligible for cache hits. Unknown feedback counts as a miss. Studio attempts to save new entries after the first successful readback and after a later miss, such as a new material variant. Steady frames without misses skip the disk operation. Before replacing a snapshot, viewports in one process serialize writes and merge any changed, validated snapshot through the Vulkan driver.

The [Vulkan binary](https://docs.vulkan.org/refpages/latest/refpages/source/VkPipelineCacheHeaderVersionOne.html) carries its device, vendor and cache UUID. Cosmic also checks the driver version, pointer size, length, format and accidental-corruption checksums. A single [versioned archive](../Engine/Renderer/Vulkan/PipelineBlob.hpp) holds at most 64 driver payloads in 128 MiB including metadata. Material specialization identifiers route lookups to groups. The driver validates the full pipeline key. Only requested groups enter the live device. Validated older snapshots can seed the common group. A partial driver snapshot cannot retain guessed aliases to absent material variants.

On a cache hit the archive can update a small recency record. A changed snapshot gives recently used groups priority, validates retained payloads and writes a temporary sibling before replacing the file. The driver may [serialize a subset](https://docs.vulkan.org/refpages/latest/refpages/source/vkGetPipelineCacheData.html) of an oversized group. The disk budget is separate from the driver's runtime memory usage. Concurrent processes may lose new entries from one execution. The checksum does not authenticate data. Never ship cached pipelines, use a shared writable folder or accept cache bytes from downloads. See the [serialization considerations](https://zeux.io/2019/07/17/serializing-pipeline-cache/).

Use `--profile` or `--benchmark` for driver-reported pipeline creation times and [application cache hits](https://docs.vulkan.org/refpages/latest/refpages/source/VkPipelineCreationFeedback.html). Drivers may omit feedback or expose no reusable data. Creation time excludes asset uploads and the rest of startup. The [restart test](../Tests/ComparePipelines.cmake) checks output hashes, truncated files, stale data and replacement on the local driver.

### Presentation

Choose `--present fifo|mailbox|immediate` or set `RendererOptions::present`. The [Vulkan presentation modes](https://docs.vulkan.org/refpages/latest/refpages/source/VkPresentModeKHR.html) affect queueing and the CPU time spent waiting for the display. FIFO is the default and displays submitted images in order at refresh boundaries. Mailbox keeps only the newest pending image. Immediate can tear and is useful for throughput experiments. Each rebuild selects FIFO if the requested mode is unavailable. The launch log and `Renderer::presentMode()` report the active choice. Keep the mode and window size fixed for A/B timing runs.

### Image storage and memory reporting

The [storage planner](../Engine/Renderer/ImageStorage.cpp) places temporary images largest first. Images used in the same step occupy disjoint bytes. Images used at different times can borrow the same bytes. Each block keeps a common set of compatible memory types and satisfies every alignment requirement. It can hold several smaller images in parallel during the lifetime gap of one larger image.

The [Vulkan allocator](../Engine/Renderer/Vulkan/TargetBatch.cpp) queries each optimal image's requirements, creates [aliasing images with VMA](https://gpuopen-librariesandsdks.github.io/VulkanMemoryAllocator/html/resource_aliasing.html) and gives dedicated-only targets individual allocations. Each viewport owns the blocks for both slots. By default the slots have separate storage. Histories, published view images, readbacks, the swapchain, the shadow map and scene buffers stay outside this pool. A change to the compiled schedule rechecks the overlaps. Every reused range gets a [memory dependency](https://docs.vulkan.org/spec/latest/chapters/resources.html#resources-memory-aliasing) and the next image begins with a discard transition. Contents never transfer between aliases.

Studio sets `RendererOptions::shareFrameScratch` for the primary offscreen display. This option packs two consecutive sets of temporary images in the same blocks. A queue barrier before each frame protects them even when a settling sequence submits several draws before the final readback. It can reduce overlap between consecutive frames. Use it for synchronous offscreen displays when memory matters. Windowed rendering, additional cameras and configurations with `reuseTargets = false` keep independent slots.

Call `Renderer::memorySummary()` on the render thread between frames for a live overlay. Studio reads the primary raster extent, current active allocation bytes across all heaps and physical transient bytes across all viewports. Each viewport caches its transient byte count until the target plan changes or the targets are released. Scene and staging allocations always contribute their live values.

Use `Renderer::memoryStats()` for the full heap and attachment breakdown. Both queries run without waiting for the GPU. Both `--benchmark` and `--profile` print MiB. The profile includes each named image and its frame-slot count.

| Field | Interpretation |
| --- | --- |
| Allocated and reserved | Live VMA allocations and backing blocks respectively, including scene resources. A block can retain free space. |
| Process and budget | Optional per-heap [driver estimates](https://docs.vulkan.org/refpages/latest/refpages/source/VK_EXT_memory_budget.html). They can include other allocations and change during a run. |
| Targets | Physical image storage for all frame slots. This is a subset of allocated memory. |
| History | Persistent cross-frame images, counted once per allocation. |
| Transient | Physical storage after reuse, also available as `MemoryStats::transientBytes`. |
| Reused | Sum of temporary image requirements minus physical temporary storage. Individual shared rows can overlap. |

Use `--no-target-reuse` or `RendererOptions::reuseTargets = false` for a comparison. [The GPU test](../Tests/CompareMemory.cmake) checks the linear capture hash at native resolution and through a moving, scaled photographic camera.

| Sponza Release on RTX 5070 Ti | Separate targets | Reused targets | Saved |
| --- | ---: | ---: | ---: |
| 2560 × 1440 High | 1,659 MiB | 925 MiB | 734 MiB |
| Same display with 1708 × 960 input | 977 MiB | 582 MiB | 395 MiB |
| 3840 × 2160 High with f/1.8 at 4 m and 180° shutter | 4,201 MiB | 1,970 MiB | 2,231 MiB |

These runs used the default FBX, FP32 camera, `--tour --frames 3 --fog .003 --meter auto --profile --validation` and PNG capture. Resolution, enabled passes, image alignment and driver allocation requirements affect the numbers.

## Frame lifetime

Studio retains the full editable CPU library and derives a dense GPU binding from the active document. The selection includes hidden or inactive objects, projection materials and switchable material variants. Aliases can own a local slot without the original logical asset appearing in the document. Recompute the selection when the library, world or component bindings change. During Play, repeated swaps can reuse dependencies already uploaded for the same world and library. A finite upload, GPU or detail budget disables that retention. A solver budget permits it only when the mesh set is unchanged. Adaptive streaming must have room to transfer at least one texture row.

Studio restores the saved viewport layout before asking the graphics worker for its first display. An obsolete interactive edit can yield its queue position. Exact picks and captures keep their revision checks. A borrowed display resets camera and lighting history on its next actual draw. Dry cameras can defer wet-surface pipelines, and an inactive fog volume can defer its transport pipeline. First use still incurs any outstanding driver compilation.

The standard deferred path has [specialized shaders](../Engine/Renderer/Standard/Background.slang) for empty backgrounds and Depth inspection. The visibility pass keeps the original coverage and cutout tests. Depth reads the depth buffer directly. A custom lighting or resolve shader retains the programmable path.

The [native texture upload](../Engine/Renderer/Vulkan/NativeTextures.hpp) groups independent imported images in page order. At most eight jobs per group share a 64 MiB output window and 96 MiB of codec scratch. The available hardware threads limit concurrency. Concurrent banks share workers. A larger chain runs alone. If a batch cannot allocate its scratch space, the upload retries serially. Both paths use the same source resolution, sampler, transfer function and mip filters. Ordinary application callbacks remain serial. A failed page never returns partial pixels.

A complete page inside one decode group can borrow that group's storage until the uploader advances. Split and final pages keep a stable copy for repeated reads. [Native atlas transfers](../Engine/Renderer/Vulkan/Materials.cpp) can start and finish inside a row. The uploader transfers only used cells and initializes padding on the device.

1. Wait for the next of two frame slots. Each owns a command pool, command buffer, acquire semaphore, fence, depth texture, HDR texture, path-specific attachments and descriptors.
2. Acquire the next swapchain image. Keep the fence signaled if acquisition reports an outdated surface. Each swapchain image owns its own present semaphore because presentation can still be using it after the graphics fence signals. See the [Khronos semaphore reuse guide](https://docs.vulkan.org/guide/latest/swapchain_semaphore_reuse.html).
3. Record the scene into the frame's attachments using [dynamic rendering and synchronization2](https://docs.vulkan.org/guide/latest/versions.html). Resolve multisampled color when enabled. Transition the resulting image from color writes to fragment sampling.
4. Sample the linear image, filter bright highlights and tone map. Let an sRGB surface encode the output, or apply the transfer function in the shader for UNORM.
5. For a requested capture, copy the output to mapped memory before presenting. Wait for that submission before reading it on the CPU. Normal frames avoid this readback wait.
6. Rebuild size-dependent targets on resize or an outdated swapchain. The first implementation waits for device idle during rebuild and shutdown. It retains geometry and reuses pipelines when the formats stay unchanged.

## Scene storage and C#

[Cosmic scenes](Scenes.md) own persistent IDs, validated hierarchy edits, selection, undo and play isolation. The [C# runtime](Managed.md) dispatches attached behaviours against a scoped batch. [Publication](../Engine/Scene/Publication.hpp) emits plain instance keys, material slots and world transforms. The renderer holds no ECS registry or managed object.

The [scene study](CoreEvidence.md#scene-storage) exercises both [Flecs hierarchy representations](https://www.flecs.dev/flecs/HierarchiesManual.html) alongside Cosmic's compiled transform graph. Keep the compiled graph for the current transform workload. The general component storage decision remains open. Next compare actual prefab overrides, gameplay queries and structural churn before adding a shipping ECS dependency.

## Next milestones

See [renderer progress and handoff](RendererProgress.md) for the playable scene test and delivery priorities.

1. **Dynamic geometry.** Sample object motion during a reference exposure using [skeletal and direct poses](Deformation.md).
2. **Materials.** Extend the [water-over-stone model](Transport.md#water-over-stone) to typed authoring and explicit material diagnostics. Exercise transmission, emissive geometry and additional material classes.
3. **Views and editor integration.** [Camera groups](UsingRenderer.md#several-cameras-in-one-frame) now render game and tool cameras into independently sized targets. [Delayed picks](Scenes.md#simulation-and-rendering) now resolve to durable scene IDs. The editor still needs its own view and interaction model.
4. **Scalability and extension points.** Use the [memory and timing reports](RendererProgress.md#evidence-and-budget) to reduce frame-time spikes. Establish budgets on integrated and discrete GPUs. Extend the display replacement interface as new passes acquire stable contracts.

The renderer uses one graphics queue. Camera culling operates on primitive bounds. Conservative occlusion culling remains future work. GPU measurements cover one discrete Windows GPU. Performance on lower-end hardware and portability to other platforms remain unverified.
