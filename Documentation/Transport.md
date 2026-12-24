# Sponza lighting, cameras and image quality

The renderer shares the Y-up Sponza FBX between rasterization, world-space ray queries and a progressive reference camera. These are the implemented paths. The [architecture](RenderingArchitecture.md) also contains longer-term proposals.

## Reproduce an image

Run these commands from the repository root in PowerShell. Use different output paths for comparisons.

```powershell
$sample = ".\out\Build\win-x64\Desktop\Release\CosmicSandbox.exe"
& $sample --quality high --frames 64 --size 1920x1080 --fog 0.003 --capture out/courtyard.png
& $sample --lighting golden --fog 0.006 --wet 0.53 --puddles 0.85 --frames 64 --capture out/evening.png
& $sample --view 3 --lighting night --lamps mesh --meter auto --frames 64 --capture out/lamps.png
& $sample --gi cache --taa on --ev100 11 --size 512x288 --frames 64 --capture out/realtime.exr
& $sample --path-trace --spp 4 --ev100 11 --size 512x288 --frames 128 --capture out/reference.exr
```

For linear comparisons specify the same EV100, exposure compensation, camera, lighting and dimensions. Presets choose different exposures for sky IBL and the darker occluded courtyard. Allow several dozen frames for the image and world caches to settle. The first frame deliberately spends more rays. Use `--validation` for correctness runs, then repeat without it for performance measurements.

| Control | Effect |
| --- | --- |
| `--rays auto`, `hardware`, `software`, `off` | Prefer Vulkan ray queries, require them, force software traversal or disable tracing |
| `--garden off`, `citrus`, `ivy`, `both` | Add citrus trees, flowering vines or both. Defaults to off |
| `--leaf-thickness 0.1..8` | Multiply the garden's optical thickness. Defaults to 1 |
| `--fabric off`, `banners`, `shade`, `both` | Add hanging brocade, a pierced sunshade or both to the original FBX. Defaults to off |
| `--breeze X Z` | [Simulate the textiles](Deformation.md) in a horizontal courtyard wind up to 12 m/s |
| `--lamps mesh`, `sphere` | Use the FBX diffuser and bulb surfaces (default) or spherical sources |
| `--rays off --raster-light-samples 0` | Choose automatic mesh-light projection. Use 1 to 512 for fixed triangle integration on small comparison images |
| `--gi auto`, `cache`, `volume`, `off` | Choose automatic lighting, require surface GI, require a voxel field, or use the open environment and BRDF lookup |
| `--quality balanced`, `high`, `ultra` | Use 1, [1–2](#adaptive-indirect-sampling) or 4 steady-state indirect samples and 1, 1–2 or 4 solar visibility samples away from [penumbras](#moving-shadows). Smooth reflection and local-light budgets are separate |
| `--no-denoise` | Inspect unfiltered surface GI with its own fixed sampling budget |
| `--render-scale .6666667` | [Temporal upscaling](#temporal-upscaling) from two thirds of the output width and height |
| `--taa auto`, `on`, `off` | Choose jittered temporal reconstruction or the center sample. AO and lighting have independent histories |
| `--path-trace`, **P** | Use or toggle progressive integration when provisioned. `--spp` selects 1–8 camera samples per frame, `--bounces` allows 0–16 continuations, `--seed` selects the stream |
| `--aperture-mm`, `--focus` | Set the shared camera's physical aperture **radius** in millimeters and focus plane in meters. Zero aperture gives a pinhole |
| `--eye X Y Z --target X Y Z --fov 67` | Place the camera in world meters with a vertical field of view in degrees |
| `--tour --fps 30`, `--at 8` | Run five six-second camera shots at a fixed timestep, start at a time in seconds, or use `--at` alone for a still |
| `--frames 900 --sequence out/tour` | Write one numbered PNG per rendered frame. Supply an empty destination or a new directory |
| `--benchmark`, `--profile` | Report GPU timestamp distributions or inspect individual passes. The benchmark separates cuts, warm-up and steady frames |
| `--capture name.png` | Save the final SDR image including the active display transform |
| `--capture name.exr` | Save exposed linear RGB including focus blur, before bloom and metering, using the [camera precision](#solar-disk-and-camera-range) or progressive FP32 |
| `--capture-lens --capture name.exr` | Save the optical pass in the selected camera precision before the display transform, including the meter multiplier |

The [EXR writer](../Engine/Renderer/OpenEXR.cpp) emits uncompressed RGB scanlines with `cosmicCameraGain` and `cosmicPathSamples` metadata. Divide by the recorded gain to recover the input scale from a raw scene capture. Pixel clipping, bloom, grading and lens falloff cannot be reversed by a scalar. The tests read the scanlines directly. The format follows the [OpenEXR file layout](https://openexr.com/en/latest/OpenEXRFileLayout.html).

## Indirect lighting without surface charts

Studio and Player choose the same [voxel field](../Engine/Renderer/Vulkan/VoxelLighting.cpp) for older models without surface charts. A capable device retains hardware ray queries for direct lighting, camera reflections in glass and fog. A charted scene still uses the surface cache when available. `--rays off --gi auto` selects the raster path in the showcase. Standard materials in forward, G-buffer and visibility rendering all support this volume. Use `--gi volume` to test it on a charted model or `--gi off` for the open environment. The showcase uses the existing indirect-light exposure presets when the field is active. Set `--ev100` explicitly to compare lighting at the same camera gain.

The [capture pass](../Engine/Renderer/Standard/VoxelLighting.slang) fits a 128 × 128 × 128 grid around all visible shadow casters, including those outside the camera frustum. It rasterizes triangles along their dominant axis. A cell stores a plane, a diffuse color and a priority favoring samples near the center. Streamed materials use the permanent color mip chain and the pinned opacity test. A 32 × 32 × 32 grid of probes traces 64 directions through the cells. The first pass finds open sky and sunlit surfaces. Two more passes propagate diffuse light from those surfaces. Each probe stores directional coefficients for RGB skylight and reflected sunlight. Intensities, tints, exposure and display settings can change without rewriting that data.

During pose-only motion, one pass recomputes open sky, direct solar visibility and the first surface hit. Higher bounces read the previous field. This can delay indirect response by a frame per bounce. The two sets of coefficients exchange roles on each successful update. A change to the grid, sun direction or static scene, an explicit `View::resetTransport`, or accumulated motion beyond one probe spacing forces a fresh solve. Once motion stops, one final solve reuses the shadow map and occupancy grid, then the field stays cached. Check `SceneStats::voxelLightingPropagated` to distinguish a motion update from a full solve.

[Reconstruction](../Engine/Renderer/Standard/IrradianceVolume.slang) skips probes inside geometry, offsets surface lookups toward the receiving side and weights nearby probes by direction. On the raster path, fog uses the same coefficients with its own phase response, and the 4096² sun map supplies both direct and reflected light. Traced fog samples its own phase direction and visibility. With a traced camera, only the indirect pass uses a depth map, at 1024². GTAO provides fine-scale contact shading on deferred paths.

[Point, spot and mesh lights](../Engine/Renderer/Standard/VoxelSources.slang) contribute a separate reflected irradiance field. At a surface hit the renderer selects one lamp by estimated incident illuminance and checks the segment through the occupied cells. The estimate uses the light center, a minimum footprint and projected mesh area. For continuous small pose changes one quarter of the lamp probes refresh each frame. Newly exposed sites update immediately. An edited lamp list triggers a fresh solve using the existing geometry and sun map. The estimates use the high 16 bits of each floating point coefficient, without requiring native half precision.

The field takes 12.75 MiB plus a 32-byte header, including 256 KiB for [raster lamp visibility](LocalLights.md). Deforming libraries can spend another 8 MiB to restore fixed geometry on pose-only updates while the world bounds stay stable. All views share the field. Check `RendererInfo::voxelLighting` and `SceneStats::voxelLightingUpdated` for availability and refresh. The profiler separates `cosmic.voxelize` from `cosmic.voxelLighting`. Unsupported layouts, unavailable compute resources or an allocation limit that rejects the base field retain the environment path.

Resolution is shared across the scene. Thin partitions can leak light, very small rooms can have too few valid probes, and wind can move leaves between cells. The field approximates diffuse interreflection from sun and sky. At the receiver, [glossy materials](../Engine/Renderer/Standard/Standard.slang) get directional occlusion of the sky and a reflection of the low-frequency bounced sunlight. Smooth metals and water use the integrated specular response in the reflection direction. Roughness broadens that estimate toward the surface normal. This cannot resolve the shape of an object in a mirror. Local lamps use the raster direct-light model or [sampled visibility](../Engine/Renderer/Standard/VolumeDirect.slang) according to the active tracing backend. Use a matched path-traced capture for reference.

## Scene visibility

The Vulkan backend builds a bottom-level acceleration structure (BLAS) for each index range used by hardware tracing. [Deformable primitives](Deformation.md#gpu-lifetime) support in-place updates. Each top-level instance carries the stable draw packet ID. Cameras can share a submitted top-level structure for the same world revision. Each frame slot keeps a reference until its fence signals. Edits operate on a fenced slot and invalidate affected histories. The geometry mask distinguishes a camera-visible surface from a shadow caster. A single mesh may participate in both queries. Shadow rays can therefore hit an arch outside the camera frustum. The raster sun map fits the bounds of all casters when sun direction or the caster set changes.

A rigid primitive can contain pieces separated by a large empty gap. The [partition planner](../Engine/Renderer/Vulkan/RayPartitions.cpp) can give those pieces tighter bounds in the top-level structure. It minimizes total bounding box surface area plus a cost per new instance, using contiguous index ranges. Up to 2,048 triangles it considers every boundary. For larger primitives it tests 384 blocks, keeping every other boundary fixed and moving the one between them to the widest gap between consecutive triangle boxes. It keeps equal spacing within a pair if the boxes overlap throughout. A higher cost per new instance on detailed meshes limits top-level traversal cost. Raster draws, material slots, vertex buffers and triangle order stay intact. The optional search runs once per library binding, with limits on triangles, candidate cuts and extra structures. The normal single-range path handles deformable geometry, missing hints, an application memory cap at setup, and highly repeated meshes that would exceed the instance allowance.

The selection counts every copy, including hidden ones. It is cached by scene and topology so transforms and pose updates do not repeat the search. Splitting can reserve at most 4,096 slots beyond ordinary capacity in a top-level hierarchy. When a project crosses that threshold, a rigid primitive can have both its whole and split structures resident until library release. Repeated crossings reuse them. The 4,096-slot bound applies only to instance capacity. Mesh storage is device dependent.

Standard models supply primitive bounds through `Geometry::rayPrimitives` at renderer creation. Custom packs keep the original layout by default. Enable `RayShaders::partitionedTriangles` only if all hardware ray stages read bit zero of the instance contribution for panes and add the upper 23 bits to the local triangle number for both candidate and committed hits. [Coverage and identity checks](../Tests/Pressure.cpp) compare both layouts through material, visibility and transform changes.

The [trace helpers](../Engine/Renderer/Trace.slang) handle closest-hit and any-hit queries and offset the ray origin to the outgoing side of the geometric surface. [Vulkan ray tracing](https://docs.vulkan.org/guide/latest/extensions/ray_tracing.html) and [NVIDIA's self-intersection analysis](https://developer.nvidia.com/blog/solving-self-intersection-artifacts-in-directx-raytracing/) explain the extension and precision constraints. `--debug ray-depth` and `ray-normal` show primary hits. [Ray checks](../Tests/RayChecks.cpp) compare depth with rasterization and exercise moving and off-screen occluders.

[Secondary rays](../Engine/Renderer/Sampling.slang) use a 0.6 mm offset along the geometric normal. Each component of that offset grows independently to allow for rounding at large coordinates. Translating an axis-aligned wall along its plane leaves the offset unchanged. [Finite lamps](../Engine/Renderer/Emitters.slang) aim the visibility ray from that offset back to the sampled endpoint. The original lighting direction and distance still determine the material response and fog. [Regression checks](../Tests/Pressure.cpp) cover a 6 mm gap at ±4,096 m, including tilted and mirrored instances. The [lamp check](../Tests/Spotlights.cpp) places a screen just above the source. The margin is an estimate. Very thin gaps, highly distorted transforms and large world coordinates can still cause self-intersection or light leaks.

The [daylight controls](../Samples/Renderer/Daylight.hpp) use `--lighting noon|morning|golden|blue|night`. Press **H** to cycle them. Each specifies a directional disk and a graded, rotated Kloppenheim panorama. `--sun-angle A E` sets azimuth from +X toward +Z and elevation above the horizon in degrees. `--sun-diameter` is the full angular diameter. `--sky-rotation` rotates the panorama, diffuse harmonics and sky sampling together. `--sun-kelvin` and `--sky-kelvin` use the [Kang et al. chromaticity fit](https://colour.readthedocs.io/en/latest/_modules/colour/temperature/kang2002.html) over 1667–25000 K. A fixed sky illuminance remains fixed when tint changes.

The filtered path [samples a candidate light](../Engine/Renderer/LightSampling.slang) in each of one or two disjoint groups, according to approximate illumination at the receiver. It evaluates the full material and visibility for the chosen light and divides by its selection probability. The proposal keeps positive support for sharp reflections and transmission. This uses the candidate resampling idea from [Bitterli et al.](https://research.nvidia.com/sites/default/files/pubs/2020-07_Spatiotemporal-reservoir-resampling/ReSTIR.pdf). For two groups the replacement draws use 32 distinct strata in each 8×4 camera tile. A separate permutation and shift per source and sample spreads the choices while preserving the probability at each pixel. The point on the source still uses the pixel's own sequence. A tile does not share visibility, material evaluation or the resulting light. Frames reuse radiance after visibility testing. The fog volume uses one separate selection per cell. Use `--debug sun`, `filtered-sun`, `lamps` or `direct` to isolate illumination.

## Mesh lights

The standard renderer can mix these sources with [analytic spotlights](LocalLights.md). The spot profile applies to direct illumination, cached surface light, the fog grid, secondary rays and reference transport.

The 22 lanterns in the FBX each contain eight diffuser triangles and 368 bulb triangles. By default, `--lamps mesh` treats the 8,272 triangles as one-sided [diffuse area lights](https://www.pbr-book.org/4ed/Light_Sources/Area_Lights). Each lantern has the same rated flux as a 450 cd isotropic source with a warm tint. For area A and equivalent intensity I, radiance is 4I/A. Geometry can intercept this output, including the frame, the cap, and the diffuser around the small bulb. A diffuse emitting face is opaque. This model does not simulate light transport through frosted glass. The authored falloff window begins at 14.4 m and ends at 18 m.

[EmitterGeometry](../Engine/Renderer/Emitters.cpp) groups emitting draws by instance. It transforms the vertices and recomputes area, facing and discrete probabilities when geometry changes. An instance can use several emitting primitives with the same radiance. Up to four groups of similarly oriented triangles provide a low-cost estimate of projected area. Small curved surfaces have a separate residual group. [The sampler](../Engine/Renderer/Emitters.slang) chooses a group, selects an area-weighted triangle within it by alias table and maps the residual uniform variates to a [triangle point](https://pbr-book.org/4ed/Shapes/Triangle_Meshes). The estimator uses the actual probability of each choice, including the positive weight on edge-on planes. The lamp visibility diagnostic uses the same fixed 24 samples on both sides of the comparison.

When tracing is off, the [CPU projection](../Engine/Renderer/EmitterProjection.cpp) computes area centroids for flat groups. For curved details it projects the clamped cosine onto Legendre terms through degree two and checks the fit against the original triangle normals in 26 directions. Unsupported shapes stay on triangle integration. [The shader](../Engine/Renderer/EmitterProjection.slang) estimates the solid angle of each group at the receiver and evaluates the material and participating medium along the flux-weighted direction. It blends into 48 actual triangle samples near the light, near the tangent plane and for narrow specular responses, including the water coating. At close range a small physical patch can occupy much of the hemisphere. For sources with up to 512 triangles the shader transitions to direct integration of the spherical image. It bisects long great-circle edges up to four times, weights each directional sample by the solid angle of its spherical triangle and computes the medium path length from the emitting plane. This estimates unoccluded direct illumination. Hardware and software rays continue to test visibility at sampled emitter points.

Broad, dry reflections tolerate the projected approximation longer than smooth and wet reflections. The transition depends continuously on roughness and the light's angular size relative to the specular peak. Large sources crossing the horizon retain triangle samples. Small sources can lose some diffuse light at grazing angles. The projection remains independent of camera exposure and daylight.

[The raster-light test](../Tests/CompareRasterLights.cmake) isolates the arcade, a nearby lamp, wet paving and textiles without daylight. It compares linear HDR output against both the previous 24-sample rule and a 512-sample reference. Reproduce the latter at a small extent with `--rays off --view 3 --sky-lux 0 --sun-lux 0 --ev100 6 --taa off --no-optics --size 480x270 --raster-light-samples 512 --frames 1 --capture out/lamps-dense.exr`.

The path tracer chooses triangles uniformly by area over the entire emitter. It converts the area density to solid angle using distance squared divided by A times the emitting cosine. An explicit connection and a continuation that reaches the lamp use [complementary MIS weights](https://www.pbr-book.org/4ed/Light_Transport_I_Surface_Reflection/A_Better_Path_Tracer). This also applies at scattering events in fog. For interactive GI, the direct-light estimator accounts for lamp hits. Glossy and diffuse rays stop on emitters and receive the medium contribution up to that point. Each filtered result therefore contains a single estimate of direct lamp emission.

`--lamps sphere` uses the 9 cm radius spherical approximation. Decorative shells emit about 13,000 cd/m² on primary rays and are excluded from shadow and secondary rays in this mode. The sandbox specializes shaders to its chosen shape. The engine's default `LocalLights::Mixed` accepts both shapes in the same view. Member spans in `Lighting` must stay valid through submission.

[The emitter test](../Tests/EmitterChecks.cpp) uses `--debug emitters` at 384 × 192 to measure unoccluded irradiance and solid angle from 288 receivers. Each receiver integrates 8,192 samples at three bounding radii. A second chart, `--debug emitters-near`, evaluates the close-range spherical rule at 1.1 radii using the same directions. An independent double-precision calculation sums projected spherical triangle edges and vertex solid angles. Additional captures check primary emission across visibility, G-buffer and forward shading, then compare the lamp-only arcade with the path tracer.

## Window glass

The original 29 window and door instances with glass use [thin dielectric sheets](../Engine/Renderer/Pane.hpp). These triangles model two parallel interfaces with air on both sides. A transmitted ray emerges parallel to the incoming ray. Thickness affects absorption. The model omits the small lateral displacement inside the pane. This assumption fits a single sheet as discussed in [Mitsuba's thin dielectric model](https://mitsuba.readthedocs.io/en/stable/src/generated/plugins_bsdfs.html#thin-dielectric-material-thindielectric) and [PBRT's dielectric BSDF](https://www.pbr-book.org/4ed/Reflection_Models/Dielectric_BSDF).

Use `--glass-layers 2` or `--glass-layers 3` for double or triple glazing. The sandbox splits the window geometry into planes and adds separate sheets at 12 mm air gaps. Off-axis views then show multiple reflections with real parallax. The original single panes remain the default.

The material stores a refractive index and neutral optical depth. Defaults are `--glass-ior 1.52 --glass-mm 6 --glass-absorption 3`, with absorption in inverse metres. The [shader](../Engine/Renderer/Pane.slang) averages the two Fresnel polarizations to obtain single-interface reflectance F and computes the one-way Beer factor B along the refracted leg. Summing all internal round trips gives

```text
T = (1 - F)^2 B / (1 - (F B)^2)
R = F + F B T
absorption = 1 - R - T
```

[Transparent draws](../Engine/Renderer/Visibility.cpp) run after decals in descending camera depth. The blend preserves the opaque background's depth and motion, adding reflected radiance weighted by R and multiplying the lit background by T. The cached path traces a mirror direction, re-evaluates detailed lighting on the reflected receiver and filters indirect irradiance across compatible texels of the same surface. It rejects different depth layers and back faces before normalizing by local albedo. The direct ray path evaluates reflected geometry with image-based ambient lighting. With `--rays off`, panes reflect the sky. Solar shadow maps omit glass attenuation. Sorting uses primitive centres and assumes separate sheets without intersecting geometry. Fog and temporal reconstruction use the rear surface depth, which can misplace haze and reflection history at a window.

[Ray queries](../Engine/Renderer/Trace.slang) keep panes on a separate mask. Explicit connections multiply transmission at each crossing. Camera reflections on the direct and cached paths split transmission and reflection at up to two additional panes. The renderer visits those branches in depth-first order with a two-bit mask, so a mirror ray that misses glass still traces once. For the shared prefix, the two weights divide the integrated fog so that the sum counts it only once. Deeper crossings, indirect rays and the path tracer sample reflection or transmission proportional to their energy. A straight transmission preserves the previous directional sampling density and light vertex. A mirror turn has no competing direct light sample. A path is limited to 16 pane events, separate from the reference bounce budget.

```powershell
& $sample --eye -1.7 2.4 -4.5 --target -1.7 2.4 -6.2 --fov 40 --ev100 8.6 --frames 64 --capture out/window.png
& $sample --eye 2.5 2.2 4.93 --target 2.19 2.9 6.18 --fov 43 --ev100 8.5 --frames 64 --capture out/arch.png
```

A [single-frame regression](../Tests/NearEmitters.cpp) places a mirrored luminous panel behind the camera and looks through two parallel sheets at a black background. Near normal incidence, each sheet has reflectance R and transmission T. The expected radiance relative to the source is R + T²R / (1 − R²), including all round trips. Comparing every pixel with this sum detects sparse reflections and missed rays at the panel’s shared triangle edge.

The [glass test](../Tests/PaneChecks.cpp) compares `--debug glass` at 320 × 128 with explicit ray splitting and internal absorption. `--debug pane-hit` encodes first-surface reflection, transmission and the combined shadow connection through all panes up to the receiver in RGB. The stack test checks the number of layers at every visible pixel and compares reflections with the path tracer. To see the unattenuated receiver use `--glass-ior 1 --glass-absorption 0`.

## Atmospheric daylight

The default `--sky panorama` preserves the imported Kloppenheim lighting. Choose `--sky atmosphere` to couple daylight to a spherical Earth model. The same source drives surface illumination, shadow rays, sky appearance, reflections and scattering in local fog. These commands exercise the physical sky from inside and above the courtyard.

```powershell
& $sample --sky atmosphere --fog 0.003 --frames 64 --capture out/sky.png
& $sample --sky atmosphere --lighting morning --meter auto --frames 64 --capture out/arcades.png
& $sample --sky atmosphere --eye 0 25 0 --target 1 25.25 0 --sun-angle 3 2 --ev100 11 --capture out/horizon.png
```

| Physical control | Interpretation |
| --- | --- |
| `--source-lux 130000`, `--sun-kelvin 5778` | Normal illuminance and chromaticity before atmospheric attenuation. The default intensity is a round sample setting |
| `--sun-angle 22 67` | Source azimuth and elevation, including below the horizon. Sky and harmonics rotate with the source |
| `--sky-altitude 2` | Altitude of the local world in meters. Movement through a building leaves distant illumination stable |
| `--aerosol 1`, `--aerosol-g 0.8` | Aerosol density multiplier and Cornette–Shanks asymmetry parameter |
| `--ozone 300`, `--ground-albedo 0.16 0.15 0.14` | Ozone column in Dobson units and diffuse ground response in linear RGB |
| `--single-scatter` | Disable the atmospheric multiple-scattering term for comparison |
| `--sun-lux`, `--sky-lux` | Override the attenuated direct normal or diffuse horizontal illuminance independently |
| `--sky-kelvin` | Grade the sky chromaticity while retaining its integrated horizontal illuminance |

The five lighting presets also set exposure. Morning and golden hour use 32° and 8° source elevations here. The blue preset puts the sun 3.5° below the horizon. Night uses a dim, cooler source to approximate moonlight. Lunar ephemerides, stars and refraction are outside this model.

[Atmosphere](../Engine/Renderer/Atmosphere.slang) integrates molecular scattering, aerosol extinction and a triangular ozone profile between 10 and 40 km. The wavelengths, scale heights and ozone coefficients follow [Bruneton's reference atmosphere](https://ebruneton.github.io/precomputed_atmospheric_scattering/atmosphere/demo/demo.cc.html). The implementation uses three representative wavelengths in a linear RGB approximation. The CPU independently integrates the incoming beam by Simpson quadrature, including the fraction of the source above the horizon.

The GPU computes a 320 × 96 transmittance table and a 64 × 48 table of isotropic multiple scattering. The latter integrates 64 paired directions with ground reflection, then sums successive orders as a geometric series following [Hillaire, 2020](https://diglib.eg.org/items/8a3e5350-18b3-46bd-9274-3add5af88c75). A horizon-weighted 256 × 192 view table feeds diffuse harmonics and ten levels of GGX-filtered cubemap lighting. The solar disk stays separate. Only changed inputs trigger a new [sky bake](../Engine/Renderer/Vulkan/Sky.cpp). The path camera mixes full-sphere, upper-hemisphere and solar-forward sampling with the corresponding mixture density in the MIS weights.

Use `--debug sky`, `sky-diffuse` and `sky-reflection` for equal-solid-angle charts of the disk-free sky, outgoing light from white Lambertian material, and the fifth reflection mip. Chart values in linear EXR correspond to 10,000 cd/m² per unit. [The numerical comparison](../Tests/AtmosphereChecks.cpp) uses direct double-precision quadrature, rotation, integrated illuminance, filtered energy and twilight checks. Multiple scattering is an approximation. The path tracer samples the same distant environment, so comparisons against that integrator alone cannot validate the sky model.

### Solar clock

Use `--sun-time` to position the sun from UTC and enable the atmosphere. This example starts at 11:24 UTC and advances eight minutes of daylight per second of simulation time. Press **Space** to hold the scene or **H** to skip one hour.

```powershell
& $sample --sun-time 2026-06-21T11:24:00Z --day-rate 480 --site 42.641 18.109 --north 180 --meter auto --local-exposure 0.9 --fog 0.003 --garden both --fabric banners
```

| Argument | Meaning |
| --- | --- |
| `--sun-time` | `YYYY-MM-DDTHH:MM:SSZ`, optionally with one to nine fractional digits before Z |
| `--site` | Latitude north, longitude east in degrees. South and west are negative. The example uses 42.641, 18.109 as the default location for the lighting study |
| `--north` | World heading of true north from +X toward +Z in degrees. The default 180 places south along +X and east along −Z |
| `--day-rate` | Solar seconds per simulation second. The default is 0 for a still. Negative values reverse the clock |

The clock uses the scene timeline, independently of wall time, OS locale and time zone. `--at` sets the starting timeline position. `--scene-time` fixes simulation time independently of a camera tour. Ordinary progressive path tracing holds the sun while converging. [Shutter subframes](#animated-path-traced-exposures) evaluate the celestial position at each integration time. Keep `--meter auto` for adaptation through the day or choose `--ev100` for a fixed photographic exposure.

The [position solver](../Engine/Renderer/Solar.cpp) uses the US Naval Observatory's [solar coordinates and angular radius](https://aa.usno.navy.mil/faq/sun_approx), [sidereal time](https://aa.usno.navy.mil/faq/GAST) and [conversion to the local horizon](https://aa.usno.navy.mil/faq/alt_az). It uses UTC as an approximation for UT1. Elevation is geometric. The model omits atmospheric refraction and is intended for modern dates. [CPU tests](../Tests/SunClock.cpp) include the Golden, Colorado [SPA reference case](https://github.com/pvlib/pvlib-python/blob/main/tests/test_spa.py), leap days, site orientation and the poles.

Unless overridden, distance in AU scales the 130,000 lux incident illuminance by the inverse square law and the disk radius inversely with distance. Independent `--source-lux`, `--sun-lux` and `--sun-diameter` controls still work. Avoid the panorama, `--sun-angle` and lighting presets while using a solar clock. This is a solar model. After twilight the FBX lamps remain on and the sun drops below the horizon. For the art-directed moonlit scene use `--lighting night` on its own.

On a continuous path the cache keeps lamp irradiance separate from directional visibility. A step of up to a quarter degree with compatible lighting can reuse the previous surfaces. The GPU recomputes four disk connections at each receiver and replaces only the solar visibility byte. Direct lighting uses the new direction, intensity and cloud attenuation immediately. The indirect estimate keeps between four and 24 samples according to angular travel. Larger jumps or material and emitter edits invalidate incompatible lighting. Moving vegetation and cloth can still update their own geometry, lamp links and shadows in the same frame.

[The daylight test](../Tests/CompareDaylight.cmake) checks an animated frame against a full recapture, a clock held at the same moment and a moving garden. The direct cache images must match exactly. `--profile` reports `sun visibility` on a visibility-only update. Use `--cache-update full` to measure the cost of rebuilding the entire field.

### Moving shadows

Shadow rays sample a disk of radius `sin(angularRadius)` in the plane perpendicular to the sun. A sample at radial distance `r` has axial component `sqrt(1 - r²)`. This preserves the requested cone angle, including wide sources. The [area check](../Tests/Pressure.cpp) integrates the projection of all four edges of a square blocker and compares its shadow and an opening of the same size.

A receiver can see part of the disk even after the center drops below its horizon. For diffuse light on a flat receiver, let `r = sin(angularRadius)`, `c = cos(angularRadius)`, `t = dot(normal, sunDirection)` and `L = sqrt(r² − t²)`. Inside the crossing interval `−r < t < r`, project the visible arc and its horizon onto the receiver. The irradiance relative to normal incidence is

```text
alpha = acos(−t c / (r sqrt(1 − t²)))
F = (t r² alpha + atan2(L,c) − c L) / (π r²)
```

[The shader](../Engine/Renderer/Lighting.slang) expands the small difference between the angle and its tangent to retain precision for a physical sun. Card shadows exclude samples below either the geometric or shading horizon. For dry opaque camera surfaces, only the geometric horizon affects the visibility passed through the shadow filter. The composite evaluates the shading normal separately. Each path compensates for the portion counted by visibility, so tangent sunlight does not fade twice.

The two horizons coincide on a flat panel. With a normal map, the camera approximates the overlap of two clipped disks by the smaller visible area. The projected mean direction also approximates the specular response. Thin sheets and wet coats keep their existing camera response. Partial blockers can correlate with the cosine across the disk. Use the path tracer for a sample-by-sample comparison.

Compare `--debug filtered-sun` and `--debug sun-reference` at the same timestamp. The reference traces 256 directions on the solar disk per receiver. It bypasses spatial and temporal visibility filtering. Both views include the instantaneous cloud transmission. Use EXR to compare them linearly.

```powershell
$motion = '--sun-time', '2026-06-21T11:24:00Z', '--day-rate', '960', '--fps', '30', '--frames', '26', '--size', '451x257'
& $sample @motion --debug filtered-sun --capture out/shadow.exr
& $sample @motion --debug sun-reference --capture out/shadow-reference.exr
```

[Direct lighting](../Engine/Renderer/Standard/CacheGather.slang) predicts penumbras with a cross of five samples from the previous visibility field. A moving receiver follows its own velocity. For predicted edges or points outside the prior frame during motion, the disk budget rises to 4, 8 or 16 rays for Balanced, High or Ultra. At solar travel of 0.05 radii per frame or more, High and Ultra use 12 and 24. All budgets are decided before tracing the first ray.

On High with `--sampling adaptive`, a stationary sun allows one sample in reliably lit or blocked interiors after the first seven frames. Four diagonal taps must agree with the cross. The previous depth must match within 5%, the receiver must have at least two frames of history and travel at most 4 mm per step. A moving occluder can still cross between predictions. A fixed camera and static scene spend four rays at predicted edges. A solar step of 0.002 disk radii or more, or `--sampling fixed`, keeps the original shadow budget.

The [disk sampler](../Engine/Renderer/Trace.slang) rotates the entire pattern per pixel and frame. When Balanced or adaptive High uses one shadow ray, [direct lighting](../Engine/Renderer/Standard/CacheGather.slang) varies its radius independently of angle to cover the entire disk over time. The [solar area test](../Tests/Pressure.cpp) checks a central blocker and its complementary opening against their projected areas and a 256-ray reference at two distances. Short patterns keep the same equal-area radial strata and spread the angles to reduce visibility error across straight edges. Opposite directions work well with two rays. For four and eight rays the angular offsets were selected using the mean and upper tail of the error over edge orientations and the variation between successive rotations.

[Light reconstruction](../Engine/Renderer/LightFilter.slang) limits the retained solar weight to `0.92 / (1 + 16 d)`, where `d` is the frame-to-frame displacement of the sun in apparent disk radii, capped at one. Animated occluders further limit retention. Diffuse and glossy histories remain independent. Native [temporal AA](../Engine/Renderer/TemporalAA.slang) and [upscaling](../Engine/Renderer/TemporalScale.slang) read the two existing visibility histories to find changing or partially lit pixels. They reconstruct a fresh pixel footprint at these edges. A stationary surface can therefore follow a moving shadow without resetting antialiasing everywhere.

The [penumbra regression](../Tests/ComparePenumbra.cmake) checks static shadows, fast and slow solar motion and a moving fabric canopy. It measures visibility and temporal error around the boundary using paired EXR sequences. It also checks native and upscaled final lighting against a 256-sample path trace at the same instant.

## Clouds and wind

`--clouds` enables the atmospheric sky and controls the density threshold. The number is a shaping control, so 0.6 does not imply exactly 60% sky coverage. The distribution is deterministic. The FBX scene stays in world meters.

```powershell
& $sample --clouds 0.60 --wind 14 -5 --fog 0.003 --meter auto --tour
& $sample --clouds 0.84 --debug cloud-shadow --size 256x256 --capture out/beam.exr
& $sample --clouds 0.50 --eye 0 25 0 --target 1 25.72 0 --fov 66 --sun-angle 16 24 --ev100 13.25
```

| Setting | Meaning |
| --- | --- |
| `--sky-update auto`, `full` | Reuse cloud data during continuous motion or integrate every changed dome from scratch |
| `--clouds 0` | Coverage control in [0, 1]. Zero is clear air. Omit weather controls to avoid the extra allocations |
| `--cloud-base 1400 --cloud-depth 1700` | Spherical layer base above the observer and layer thickness, both in meters |
| `--cloud-extinction 0.024` | Extinction per meter at peak density |
| `--cloud-offset 0 0` | Initial X and Z offsets of the density coordinates in meters |
| `--wind 0 0` | World X and Z velocity in meters per second. Positive wind subtracts from the field offset |

Press **Space** to freeze weather and the tour. **R** restores the starting instant. **P** freezes the field during progressive integration. An automated run uses the starting time from `--at` plus the zero-based frame number divided by `--fps`. A path-traced still uses the starting instant. For example, 61 frames at 30 Hz with `--wind 21 -10` end at the same density offset as `--cloud-offset -42 20`. Very long runs wrap at ±1,000 km with a full refresh.

[The cloud integrator](../Engine/Renderer/Clouds.slang) builds a periodic 128³ gradient and cellular noise texture. Broad weather patterns modulate the layer, with smaller scales for billows and erosion. Density shaping draws on [Guerrilla's cloud work](https://www.guerrilla-games.com/read/synthesizing-realistic-clouds-for-video-games). Each ray integrates the spherical shell with Beer attenuation, sunward self-shadowing and a two-lobe phase function. Four increasingly isotropic scattering orders approximate multiple scattering, informed by [Frostbite's sky and cloud model](https://media.contentapi.ea.com/content/dam/eacom/frostbite/files/s2016-pbs-frostbite-sky-clouds-new.pdf). A separate atmospheric integral runs to the opacity-weighted distance. The camera reads the full 2048 × 640 dome. The same field feeds the reflection pyramid and diffuse coefficients.

The 256² solar transmission map covers a 512 m square perpendicular to the sun, centered on the scene origin. `--debug cloud-shadow` displays this map directly. Geometry visibility, medium extinction and cloud transmission multiply. On moving frames the direct contribution in the surface cache is corrected using the change in beam transmission. The indirect estimate adapts over 24 iterations. The denoiser filters geometric visibility before the current beam is applied.

At fixed sun direction each small wind step reprojects the sky from the scattering distance and integrates a different sixteenth of the dome. The beam map is always complete. A wind step over 3 m, a solar step over 0.25 degrees or a change to the cloud profile forces a new integration. The path tracer and `--sky-update full` always integrate a changed sky from scratch. An explicit `View::resetTransport` also rebuilds a reprojected sky, even when the clock is already at the requested tick. Studio can then accumulate a paused view from the same cloud field as a fresh Player restore. A camera cut alone preserves the ongoing cloud simulation. [Weather tests](../Tests/WeatherChecks.cpp) measure Beer attenuation, project the map onto depth-reconstructed surfaces and compare motion against fresh integrations. This is a distant environment for observers below the layer. The map clamps at the edge, cloud parallax inside the courtyard is neglected and the local fog grid models a separate volume. The reference renderer uses this same distant sky.

### Moving sunlight and clouds

```powershell
$weather = '--sun-time', '2026-06-21T11:24:00Z', '--day-rate', '480', '--clouds', '.55', '--wind', '3.8', '2.3'
& $sample @weather --garden both --fabric banners --breeze 3.8 2.3 --fog .003 --tour --meter auto --local-exposure .9
& $sample @weather --debug sky --size 768x384 --frames 33 --fps 30 --capture out/sky-motion.exr
& $sample @weather --debug sky --size 768x384 --frames 33 --fps 30 --sky-update full --capture out/sky-full.exr
```

When solar direction changes, reusing the previous sky color would drag a bright halo behind the sun. [Sky](../Engine/Renderer/Vulkan/Sky.cpp) instead stores the opacity, distance and height moments, ambient weight and four integrals of self-shadowing for each direction. These fields use two pairs of RGBA16F textures, 40 MiB in total, allocated on the first animated solar sky with clouds. Their horizontal orientation stays fixed until the next complete integration. Wind advects the fields with bicubic filtering. With no wind the stored columns stay in place.

Each refresh integrates one, two, four or eight of the 16 interleaved sets of rays, depending on the sun's elevation, angular speed and wind displacement relative to cloud height. The self-shadow estimate uses the expected middle of its reuse interval. The renderer evaluates the phase function, atmospheric illumination and foreground extinction with the actual light of the current frame. Near a low sun a softly bounded sector receives a full ray march every frame to retain thin illuminated rims. Rapid changes in direction or low, deep cloud layers can still expose errors in the single scattering depth approximation. Compare with `--sky-update full` when diagnosing those cases.

The [sky motion test](../Tests/CompareSkyMotion.cmake) checks linear radiance, temporal error and lighting energy against full integration. It covers dawn, dusk, azimuth changes near the zenith, wind, diffuse light, rough reflections and cuts. The [solar transmission map](../Engine/Renderer/Clouds.slang) must also agree independently of the visible dome update rate.

On an RTX 5070 Ti at 2560 × 1440, the sky pass took 3.35 ms with automatic updates and 21.07 ms with full integration. Total GPU frame times were 23.12 ms and 40.89 ms respectively. These are medians after eight warm-up frames from the first six seconds of the tour. This comparison uses the unmodified FBX, High quality, a 30 Hz clock and immediate presentation. The cost of the automatic path rises at grazing solar angles.

```powershell
foreach ($update in 'auto', 'full') {
    & $sample @weather --sky-update $update --tour --benchmark --present immediate --fps 30 --frames 180 --size 2560x1440 --quality high --meter auto --local-exposure 1 --fog .003
}
```

## Material energy

A visible GGX microfacet can reflect light toward another facet. Dropping every such path darkens rough conductors. [The dry material model](../Engine/Renderer/Microfacet.slang) separates single reflection from a broad return lobe, using the reciprocal approximation from [Kulla and Conty](https://fpsunflower.github.io/ckulla/data/s2017_pbs_imageworks_slides_v2.pdf) and the [Fresnel correction summarized by Tokuyoshi and Eto](https://gpuopen.com/download/Bounded_VNDF_Sampling_for_the_Smith-GGX_BRDF_%28Supplementary_Document%29.pdf).

[The environment baker](../Tools/BakeEnvironment.cpp) integrates 8,192 visible normals per texel with the [Smith GGX visible-normal construction](https://jcgt.org/published/0007/04/01/). A 128² RGBA16F table stores the single-scatter loss at unit reflectance, Schlick's angular bias, and a projected-solid-angle average for each. The horizontal axis is the square root of the view cosine. The vertical axis is perceptual roughness. Storing loss directly retains precision on smooth materials. The lighting cache has version 3 and is rebuilt by the Sponza asset target.

Let `L(v)` denote the loss and `Lavg` its average. For a Schlick interface with `Favg = F0 + (1 - F0)/21`, the multiply scattered fraction is `M = Favg² (1 - Lavg) / (1 - Favg Lavg)`. All colors are linear. The extra lobe is `M L(v) L(l) / (π Lavg)`. If `T(v)` is the remaining energy after both specular terms, the substrate contributes `rho T(v) T(l) / (π Tavg)`. Exchanging light and view therefore leaves the response unchanged. A white substrate reflects the entire input under a uniform field. The directional response is an approximation to scattering between microfacets.

Direct lights and the path tracer evaluate both lobes. The real-time gather uses its glossy channel for single reflection, and its broad channel for recycled energy plus the substrate. The surface cache retains the hemispherical mean for view-independent propagation. Over wet stone this model applies to the exposed fraction. The covered fraction uses the separate dielectric film.

```powershell
& $sample --debug furnace --size 384x192 --capture out/furnace.exr
& $sample --debug reciprocity --size 384x192 --capture out/swap.exr
ctest --test-dir out/Build/win-x64/Desktop -C Release -R renderer.furnace -V
```

[The GPU charts](../Engine/Renderer/Standard/MaterialChart.slang) use 24 × 12 tiles. Each 16 × 16 furnace tile integrates 8,192 pairs of cosine and visible-normal directions across one view cosine and roughness. Red is a perfect conductor, green is a white dielectric and blue is a conductor with F0 of 0.72. The [comparison](../Tests/FurnaceChecks.cpp) uses an independent double-precision [spherical cap integral](https://diglib.eg.org/items/987213c5-5430-482a-80e5-a488327e3829). In the second chart, transposing a tile exchanges light and view at fixed relative azimuth and roughness. Compare linear EXRs to preserve values above one.

## Weathering overlays

Sponza has three separate meshes for wall stains. Use `--decal-opacity 0` for clean stone or `--decal-opacity 1` for the full painted masks. The default 0.55 preserves the original sample's look. Opacity multiplies one minus the texture alpha. The material uses the same normal and roughness maps as its raster and reference counterparts. It cannot gain a water coating from the opacity parameter.

The [raster overlay](../Engine/Renderer/Standard/CacheOverlay.slang) reuses the filtered light of the visible receiver. The [path camera](../Engine/Renderer/Standard/Reference.slang) tests the actual triangles, samples their filtered opacity using its ray cone and chooses a layer by cumulative coverage. It uses a separate scrambled sequence so changing coverage leaves camera, aperture and lighting samples comparable. Rejected hits advance the minimum distance by one floating-point step. The medium still spans the original ray segment. The selection follows the principle of [stochastic transparency](https://research.nvidia.com/publication/2011-08_stochastic-transparency).

`SceneMaterial::decal` places blended geometry on an independent ray mask. In both paths these are camera overlays. They leave the shadow mask, surface cache and opaque G-buffer unchanged. The path tracer can see them through panes and follows the selected surface's own material. It examines up to 32 decal intersections per camera segment. Very tight overlaps can differ from raster submission order. A layer that needs to change bounce lighting belongs in the receiver material.

Filtered decals reuse incident light from the underlying opaque surface. With `--no-denoise` they evaluate their own rays against the same surface cache as the stone. The diagnostic has a separate ray budget, so it can also change the noise pattern.

[Decal checks](../Tests/CompareDecals.cmake) include a sky-only test for unfiltered light in shade. They isolate direct sunlight, compare how much light the layers remove in both renderers at two opacity levels and repeat the stochastic test with hardware and software traversal.

## Cutout materials

`SceneMaterial::alphaCutoff` in (0, 1] selects masked opacity, separate from blended decals and water coverage. [The sample textiles](../Samples/Renderer/Fabric.cpp) are generated in memory from pleated panel surfaces, turned metal supports, a repeated woven border and pierced rosettes. They use the regular material arrays and draw packets. Their additional card ranges and mesh hierarchies append to the baked FBX data without editing the asset files.

[Coverage](../Engine/Renderer/Coverage.slang) tests alpha at mip zero with bilinear filtering. Color, normal and roughness retain their own footprints. Forward, G-buffer, visibility and shadow pipelines discard rejected samples. [Ray queries](https://docs.vulkan.org/spec/latest/chapters/raytraversal.html) use a [non-opaque instance override](https://docs.vulkan.org/refpages/latest/refpages/source/VkGeometryInstanceFlagBitsKHR.html) for these draws and reconstruct UVs before committing a triangle. Software traversal and card capture use the same test. For thin masked surfaces the cache keeps front and back radiance separately. If a representative point lands inside an opening, capture tests a 5 by 5 grid within its projected cell and original triangle. A fully empty cell stays invalid. A hit with no cache sample uses explicit shading. Coverage changes invalidate the shadow map and lighting history. Very thin cutouts can still shimmer in an unjittered view.

The standard shader ABI reserves [SPIR-V specialization ID](https://docs.shader-slang.org/en/stable/external/slang/docs/user-guide/a2-01-spirv-target-specific.html#specialization-constants) 2701. Geometry can opt into opaque-only ray queries at pipeline creation. Submitting masked draws to those pipelines fails explicitly. [The coverage test](../Tests/FabricChecks.cpp) projects the canopy on the CPU, checks openings and covered texels, then compares filtered sunlight across the raster shadow map and traversal backends.

## Textile reflection and transmission

```powershell
& $sample --fabric both --sky atmosphere --fog 0.003 --at 8.6 --frames 48 --capture out/brocade.png
& $sample --fabric shade --eye 1.94 2.4 -0.5 --target 2.16 7.5 0 --fov 55 --ev100 11
```

`--fabric-transmission` sets the fraction of light reaching the weave that can scatter into the opposite hemisphere. The default is 0.11 for the banners and 0.19 for the overhead shade. Zero makes the dyed threads opaque. The openings still admit unscattered light at every setting. This model describes a thin scattering sheet. It has no internal spatial diffusion or resolved fiber geometry.

[Sheen](../Engine/Renderer/Sheen.slang) combines a [Charlie distribution](https://fpsunflower.github.io/ckulla/data/s2017_pbs_imageworks_sheen.pdf) with the GGX response of the thread and metal detail. A [numerical bake](../Engine/Renderer/Sheen.hpp) evaluates the area of visible microfacets and the integral of the resulting lobe. It integrates clipped azimuths analytically and uses the height-correlated Smith visibility function. A second 128² band of the material lookup texture carries these quantities. The broad fiber lobe has a tint derived from the dye. Gold thread reduces its weight and the transmitted fraction.

The substrate uses the same entry and escape normalization on both sides. If the diffuse dye reflectance is `rho` and the transmission control is `t`, the reflecting coefficient is `(1 - t) rho` and the transmitting coefficient is `t sqrt(rho)`. This artistic absorption model lightens transmitted color while bounding the total. The reference samples the reverse hemisphere explicitly, including its probability in both direct-light and continuation weights. Reverse rays originate on the opposite side of the geometric normal.

In a `SceneMaterial`, the standard textile kind is 4. Set `thinSheet` and put the transmission weight in `parameters.z`. The two card records of a thin material store incident direct illumination from their respective hemispheres, mean reflectance and transmittance. The typed surface channel in the G-buffer carries transmission in place of water coverage. Specialization ID 2702 lets assets without thin sheets remove this branch independently of cutout support.

The two [incident light paths](../Engine/Renderer/Standard/SurfaceUpdate.slang) at a sheet are shared across its front and back receivers. On each geometric side the sampler selects equally between the cosine lobes of the front shading normal and the reversed back normal. A path with clamped cosines *a* and *b* contributes with weights `2a/(a+b)` and `2b/(a+b)` to reflection and opposite-side transmission respectively. A shared-memory exchange pairs the two results, including the last partial workgroup. Each weight is bounded by two even when normal maps differ across sides. [Quadrature checks](../Tests/SurfaceRefresh.cpp) exercise both lobe integrals against uniform and cosine incident light.

Use `--debug sheet-furnace` and `--debug sheet-reciprocity` at 384 × 192. RGB channels show combined, reflected and transmitted response for a white weave. [The test](../Tests/FurnaceChecks.cpp) compares against a separate integration over fiber normals and light directions, then checks the opaque, half and full transmission endpoints on the actual canopy.

## Foliage and flowers

```powershell
& $sample --garden both --at 26.5 --lighting golden --sky atmosphere --meter auto --frames 48 --capture out/balcony.png
& $sample --garden citrus --eye 2.71 1.64 0.62 --target 4.25 1.42 1.84 --fov 66 --meter auto
& $sample --garden ivy --eye 1.63 5.7 1.08 --target 3.21 5.6 2.76 --fov 56 --meter auto
```

[Garden.cpp](../Samples/Renderer/Garden.cpp) builds an optional, deterministic scene layer after loading the original Sponza FBX cache. Five potted citrus trees and ten flowering vines share six seeded meshes. The sample generates ceramic profiles, branches, fruit and folded blades, plus two sets of color and surface textures. Every leaf and bract has a geometric outline and a two-sided material. No transparency sorting or cutout test is required. The geometry enters the same instance table, visibility buffer, shadow maps, BLAS, software hierarchy and surface atlas as the building. A garden can coexist with the masked textiles.

The [leaf response](../Engine/Renderer/Leaf.slang) combines a rough wax interface with a symmetric, absorbing layer. [Wang et al.](https://www.microsoft.com/en-us/research/wp-content/uploads/2016/02/leaf.pdf) motivate separate surface and interior transport. Here the interior is an RGB [finite Kubelka–Munk slab](https://lspwww.epfl.ch/publications/colour/fooarfcr_15.pdf#page=46) with a diffuse exit distribution. Its controls are authored approximations. No measured botanical spectra are required.

For each linear color channel the base texture supplies the reflectance `r` of an optically thick layer. The surface texture's metalness channel stores `q = 1/(1+S d)`, with scattering coefficient `S` and thickness `d`. Use `--leaf-thickness` to scale the optical path before quantization. Smaller values let light pass through the leaf more easily. With `h = (1-q)/q`, `b = (1-r²)/(2r)` and `z = exp(-b h)`, the diffuse coefficients are

```text
R = r (1 - z²) / (1 - r² z²)
T = z (1 - r²) / (1 - r² z²)
```

The lossless limit is `R = 1-q`, `T = q`. The two escape factors account for the GGX surface. The material uses kind 6, `thinSheet = true`, `parameters.z = 1` and zero metal content. The G-buffer carries `q` through the layer channel. The cache stores separate front and back responses as it does for cloth. Direct shadow rays see opaque leaf silhouettes. Light transmitted through a leaf reaches the viewer through its reverse response and other surfaces through indirect transport. The model omits lateral scattering within a leaf.

Use `--debug leaf-optics` at 384 × 192 for RGB reflection, transmission and absorption over reflectance and thickness. The `leaf-furnace` and `leaf-reciprocity` charts include the interface. [Numerical tests](../Tests/FurnaceChecks.cpp) compare the slab to the independent hyperbolic solution. [Scene checks](../Tests/GardenChecks.cpp) project individual triangles on the CPU, compare two raster and two tracing paths, inspect coverage, vary thickness under direct sun and compare the filtered image with 256-sample path tracing.

## Software traversal

Use `--rays software` to create the device without hardware ray-tracing features, including on an RT-capable GPU. The reference then runs as 8×8 Vulkan compute groups with a 32-bit RGBA storage image. Lighting and fog use the same triangle traversal. Software tracing defaults to direct visibility plus the voxel field where supported. Add `--gi cache` to run surface transport. In automatic mode, a device without ray queries normally selects the raster fallback. An explicit reference, surface GI or ray geometry request can select software traversal.

```powershell
& $sample --rays software --path-trace --spp 1 --frames 32 --size 384x216 --capture out/software.exr
& $sample --rays hardware --path-trace --spp 1 --frames 32 --size 384x216 --capture out/hardware.exr
& $sample --rays software --debug ray-hit --size 320x180 --capture out/hits.exr
```

[TriangleHierarchy](../Engine/Assets/TriangleHierarchy.cpp) partitions mesh-local triangles by a binned surface-area heuristic on all three axes. [BakeSurfaces](../Tools/BakeSurfaces.cpp) also produces `Sponza.cbvh`. The loader checks mesh identity, ranges, child containment, reachability, primitive coverage and stack limits before upload. The two-level structure follows the [PBRT BVH discussion](https://pbr-book.org/4ed/Primitives_and_Intersection_Acceleration/Bounding_Volume_Hierarchies). Mesh nodes share one static buffer. The [instance tree](../Engine/Renderer/Vulkan/SoftwareWorld.cpp) is built once on an edit and shared by cameras reading that world revision. [RayScene](../Engine/Renderer/Vulkan/RayScene.cpp) publishes the tree only after submission, with the same per-camera lifetime rules used for the hardware top-level acceleration structure. The inverse affine ray transform leaves direction length intact so the world-space ray parameter stays comparable across instances.

[SoftwareTrace.slang](../Engine/Renderer/SoftwareTrace.slang) visits the nearer child first, retaining at most one sibling per level. Stack capacities are 32 for mesh trees and 24 for the instance tree. A build forces balanced splits near the limit and rejects an unrepresentable structure. The triangle test uses the dominant-axis shear from [Woop, Benthin and Wald](https://jcgt.org/published/0002/01/05/paper.pdf) with separate edge products. Computation stays in single precision. Exact geometric ties can select different adjoining triangles.

[Backend checks](../Tests/CompareSoftware.cmake) compare two ray masks against an independent world-space CPU hierarchy, then compare transport between the two GPU paths. Raw EXR views `ray-hit` and `caster-hit` contain distance and two barycentrics. `ray-ids` stores a signed one-based packet number followed by low and high 11-bit pieces of triangle identity. This diagnostic can represent 2,048 packets and 4,194,304 triangles per packet. It emits negative G and B for overflow.

The first Windows validation used an RTX 5070 Ti with the RT extensions alternately disabled and enabled. A physical non-RT device remains untested. At 384×216, three allowed continuations and one sample per frame the median path pass took 55.97 ms in software and 1.33 ms with ray queries over 37 steady frames. Software traversal is a compatibility and correctness path. Start at small resolutions for interactive inspection.

## Surface cache

[BakeSurfaces](../Tools/BakeSurfaces.cpp) reads the imported geometry and generates `Sponza.ccards` beside the scene. The [atlas builder](../Engine/Assets/SurfaceAtlas.cpp) projects triangles onto dominant local axes. An 8×8 page exists only where a triangle needs storage. Overlapping depth layers retain separate texels. A sample contains triangle identity and barycentrics, so the GPU reconstructs a point on real geometry even on a clipped edge. Runtime instance mappings let copies share immutable page data and receive different illumination. The design draws on the [surface cache in Lumen](https://dev.epicgames.com/documentation/en-us/unreal-engine/lumen-technical-details-in-unreal-engine) and the [SIGGRAPH technical presentation](https://advances.realtimerendering.com/s2022/SIGGRAPH2022-Advances-Lumen-Wright%20et%20al.pdf).

Each chart texel covers one cell in the original projection. [Material sampling](../Engine/Renderer/Standard/RayMaterial.slang) transforms that cell into UV space for texture filtering and into the current triangle for the tangent frame. Stretching a wall along an axis perpendicular to its plane leaves the captured color unchanged. A deformed mesh uses the same bind positions as its baked chart. [Surface tests](../Tests/NormalFrames.cpp) cover rigid instances, shear and a pose whose compression is canceled by instance scaling.

A projection through a dense mesh can cross hundreds of layers. During upload the [layer index](../Engine/Renderer/SurfaceLayers.cpp) builds conservative depth intervals for suitable cells with at least four receivers. A four-texel bin includes the two-texel lookup radius and an extra texel of margin. Each interval describes a contiguous slice of the existing samples.

When layers from different depths interleave in triangle order, the slice can still cover most of a cell. In cells with at least 16 layers, compare estimated scan lengths at the receiver depths. If the average exceeds eight and a mask removes at least one fifth of the work, append bit masks for two-texel bins. A leading empty interval marks this extension. Older shaders see the complete four-texel intervals. The new lookup visits mask bits in ascending order to preserve tie breaking. Both forms share the same storage cap and fall back to the original cell if the complete table does not fit.

The shader applies the original orientation, distance and plane tests in order. The full list remains available to filtering, paired and deformed surfaces, and rigid transforms with high estimated round-trip error. Index storage is capped at eight extra MiB and the device's buffer limit. The baked file stays unchanged.

Standard shaders opt into the tagged projection addresses in [SurfaceCache.slang](../Engine/Renderer/SurfaceCache.slang). A custom shader family must support that layout in every cache reader before setting `RayShaders::indexedLayers`. Compare `--card-layers full` with `--card-layers indexed` to check the optimization. [GPU tests](../Tests/CompareLayers.cmake) compare the complete HDR files with both traversal backends and separate [CPU tests](../Tests/SurfaceRefresh.cpp) exercise the old and new decoders, all three axes, partial mask words, the 255-layer limit and parallel packing.

1. [Capture](../Engine/Renderer/Standard/SurfaceUpdate.slang) resolves texture gradients, RGB diffuse reflectance, roughness, normal incidence reflectance, geometric and shading normals, direct diffuse lighting and solar visibility. Camera motion leaves the atlas in place. Small rigid edits use [local recapture](#local-recapture). Structural, light, water and fog edits still refresh the full active atlas.
2. [Transport](../Engine/Renderer/Standard/SurfaceLighting.slang) traces a cosine-weighted hemisphere ray per active texel per update. A miss samples the sky. A hit checks the local layer and orientation, combines the current direct lighting with the previous indirect estimate and includes the solar reflection. Unmapped hits shade directly and test a sky direction. The result is accumulated into a separate field. The history weight bottoms out at 1/128. High updates every group for the first 32 frames after invalidation and a quarter per frame thereafter. Balanced uses 12 frames followed by eighths. Ultra, moving cloud cover and tracked motion keep full updates. Each texel advances its sample sequence only when refreshed. The other groups copy their previous result through the ping-pong buffers.
3. [Gather](../Engine/Renderer/Standard/CacheGather.slang) estimates incoming diffuse and glossy radiance at the internal raster resolution. Rough surfaces share cosine and visible GGX samples through a mixture density. Narrow lobes trace dedicated directions. Smooth hits resolve high-frequency textures, lamp visibility and direct sunlight again. Cards supply the lower-frequency indirect field. When a smooth reflection sees a leaf or cloth with no resident chart, the fallback chooses which side to sample with its single sky ray. The chance of transmission follows the ratio of transmitted to total energy. The front includes the specular response. The ray starts on the selected side of the geometric surface, and the result is weighted by the inverse selection probability. A coating uses a separate shader draw for eligible pixels.
4. [Reconstruction](../Engine/Renderer/LightFilter.slang) validates four previous taps independently by depth, face direction and motion. Under a fixed projection it can test the same pixel for stationary geometry. Moving surfaces use the previous depth of the corresponding material point. This accumulates jitter without repeatedly spreading radiance into neighboring pixels. The wider spatial filters reduce their weight between 8 and 24 valid samples. Moving weather keeps the four-tap path active. It rescales compatible histories for exposure changes, tracks luminance moments and accounts for reflection distance. A virtual point behind planar wet stone estimates the motion of reflected detail. Four edge-aware à trous passes use plane distance, normals, roughness, variance, hit distance and local occlusion. [SVGF](https://research.nvidia.com/publication/2017-07_spatiotemporal-variance-guided-filtering-real-time-reconstruction-path-traced) and [NRD](https://github.com/NVIDIA-RTX/NRD) informed these choices.
5. [Composition](../Engine/Renderer/Standard/CacheComposite.slang) reapplies the material response to the filtered illumination. GTAO guides the filter where geometry already determines visibility. Multiplying the resolved GI by AO again would over-darken corners. Decal overlays sample the filtered lighting on their host.
6. [Temporal AA](../Engine/Renderer/TemporalAA.slang) uses a centered 16-phase camera sequence, motion reprojection, cubic history sampling and local YCoCg clipping. Cuts and disocclusions reject old information. When the unjittered projection, world and illumination match exactly, the native path can instead integrate linear subpixel radiance directly for up to 64 frames of effective history. A moving cloud layer keeps the responsive filter active. See the [temporal antialiasing survey](https://onlinelibrary.wiley.com/doi/full/10.1111/cgf.14018).

| `--debug` | Inspect |
| --- | --- |
| `coverage` | Turquoise mapped, magenta fallback, blue excluded shell, black sky. The receiver is visible through window glass |
| `cache-albedo`, `cache-direct`, `cache-indirect`, `cache` | Effective diffuse reflectance, captured direct light, additional bounce radiance and total field |
| `diffuse`, `reflections` | Separate filtered contributions |
| `ray-budget` | [Current broad ray count](#adaptive-indirect-sampling) before denoising |
| `light-history`, `variance` | Temporal age and estimated diffuse spread |
| `fog`, `transmittance` | Camera-path scattering and surviving incident light |

### Instance storage

At the first raster submission the [cache allocator](../Engine/Renderer/Vulkan/SurfaceCache.cpp) counts the live draw packets. A shared mesh needs a separate lighting record per instance. Thin and cutout materials need a front and back record, even on an opaque triangle. Path-only rendering skips the allocation of these per-instance buffers.

The [reservation policy](../Engine/Renderer/SurfaceRefresh.cpp) rounds the first allocation to blocks of 1,024 records. The next expansion reserves 12.5% extra or 4,096 records, whichever is larger. Scene edits can grow the cache without waiting for the queue to drain. Each frame slot retains the allocation it submitted until its fence signals and the slot rebinds. Shrinking a scene leaves its capacity available for later additions.

Use `--cache-mib 64` to exercise a tight budget. The default `RendererOptions::surfaceBudgetMiB` is 512 MiB. This ceiling applies to the current allocation of 32-byte material and direct-light records, two 16-byte indirect histories and optional four-byte occluder masks. It excludes shared chart data, work lists, fog probes and older allocations still in flight. The renderer tracks the last submission that used each allocation, including cameras that only read shared lighting. A completed fence on the graphics queue can release all older allocations through that submission, even if a camera is paused or has switched to the path tracer. If a mask would displace receivers, dense capture takes precedence. The device's storage range also limits each buffer.

The profiler reports resident and requested counts followed by capacity. If the limit prevents a whole chart from fitting, that draw uses explicit hit shading and other charts can still claim the space. The [miss shader](../Engine/Renderer/Standard/SurfaceLighting.slang) reuses the visible sun sample for the directional specular lobe. It applies the wet surface normal and Fresnel response to the same broad sky estimate as a resident chart. Lamp visibility and sheet transmission use the existing hemisphere samples. This one-hit approximation can be noisier and lacks the stored multi-bounce history of a resident chart. With all 15 garden placements and the seven textiles active, Sponza requests 3,099,975 surface records. The [garden test](../Tests/CompareGarden.cmake) checks full coverage and a 64 MiB limit.

### Local recapture

With `--cache-update local` (the default), a transform edit recaptures the moved surfaces and the receivers that might lose **or regain** light. The [CPU selector](../Engine/Renderer/SurfaceRefresh.cpp) compares instance transforms with a private copy from the last successful GI submission. Frames spent in the reference renderer do not advance that copy. The atlas layout stays fixed until a topology or material change. Only an instance with a shadow caster or a transmitting pane contributes to this test. Camera-only surfaces and decals still follow their current poses. When their motion is the only change, the direct lighting cache and bounce history stay intact. Hiding or revealing a pane still changes the lighting. [Deformable sections](Deformation.md#lighting-attached-to-the-surface) have a separate projection list. Moving the root of a fully deformable actor also uses that list. A rigid attachment moving with an actor contributes to the rigid set. When both kinds of movement occur together, fixed receivers in the rigid shadow beams rebuild all visibility links, including ones previously ruled out by a solid blocker. Other fixed receivers can reuse their proofs and check the animated casters. Small movements combine the two positions into one conservative bound if no dimension grows by more than 30% plus 1 mm. A longer move keeps two separate bounds.

Moving or hiding a group of objects preserves each object's motion and lighting history limits. Only the occupied endpoint of a visibility change can cast a shadow. For many simultaneous changes the selector merges nearby bounds for shadow tests, splitting along the widest spread of centers. It tests at most 16 rigid regions and 32 deforming regions per source. A merged box can select extra receivers. It still covers every original endpoint, and the number of moving objects alone never resets the scene's lighting.

During a mixed edit the standard hardware path can pass up to 32 rigid shadow beams to the GPU. The CPU visits groups of up to 16 tasks and the shader checks the exact receiver position. A moving receiver always rebuilds its own visibility. For animated receivers test both the old and new positions before reusing local lamp lighting. If either can lie in the changed rigid shadow, resolve the lights immediately. Larger beam sets and unavailable scratch space keep the conservative CPU decision. This optimization does not apply to a moving sun or a texture replacement during compaction.

Each mesh has a binary tree over blocks of 32 atlas samples. An ordinary 64-thread workgroup spans two blocks. A paired sheet workgroup covers one block on both sides. Bounds include displacement inside a masked cell, affine rounding and the shadow origin bias. For each old and new blocker box, the selector tests finite beams toward the solar disk, spherical sources or the actual emitting triangles. At ray parameter *t*, linear interpolation between the receiver and endpoint bounds encloses the beam. The six blocker planes clip one interval in *t*. An empty interval rules out the entire subtree for that beam.

The [Vulkan cache](../Engine/Renderer/Vulkan/SurfaceCache.cpp) appends the affected groups to the fenced frame's work list. The original packet IDs, addresses, light sequences and transport dispatch stay intact. `--cache-update full` recaptures all resident samples for comparison. In `--profile`, check the capture count against the total and inspect `cosmic.surfaceCapture`. The [GPU regression](../Tests/CompareRefresh.cmake) compares every linear frame by SHA-256, including a moving shadow, shutter integration and spherical lamps.

```powershell
& $sample --animate-column --fps 30 --frames 120 --gi cache --profile --benchmark
& $sample --animate-column --scene-time 0.75 --frames 64 --capture out/held.exr
& $sample --animate-column --scene-time 0.75 --path-trace --spp 4 --frames 128 --capture out/held-ref.exr
```

The duplicate column follows a four-second loop through the courtyard. A mesh can also [change shape](Deformation.md) with its transform held fixed. Space pauses the animation. `--scene-time` holds the simulation at a specified second independently of the camera timeline. The default progressive renderer freezes the scene while it accumulates samples. For an animated shutter, use [explicit subframes](#animated-path-traced-exposures).

### Transport during motion

After 32 High or 12 Balanced updates, a vertex-only animation can stagger indirect transport. The [surface selector](../Engine/Renderer/SurfaceRefresh.cpp) puts the old and new bounds, padded by a metre, into a 32 × 32 × 32 bit grid. Each column occupies one word. Fixed receivers in marked cells and fixed paired sheets keep a new bounce every frame. A group hash assigns distant receivers one of four phases. During shape-only animation, fixed geometry keeps up to 32 samples, so distant indirect changes may take longer to converge. A skipped sample copies the last estimate without advancing the sequence.

On a deforming mesh, a single fast joint can otherwise discard history even at a nearly stationary point. The [capture pass](../Engine/Renderer/Standard/SurfaceUpdate.slang) measures each receiver's travel and normal change. At less than 13.5 mm per step with good normal agreement, it marks a spare bit above the packed reflectance. Two independent sample sequences alternate on stable receivers. After ten valid samples and the quality preset's warmup, adaptive transport can follow just the first sequence at half rate. Both sides of a transmitting sheet must agree. Fast or newly covered receivers still update each frame. Stable history counts up to 24 at full rate or 12 at half rate, corresponding to less than 33 cm of travel at the threshold. Nearby moving blockers can change indirect light between refreshes.

Direct shadows follow the current pose every frame. The direct estimator can adapt independently after 16 High or 12 Balanced updates. On slowly moving receivers with stochastic lamp lighting, adaptive capture tests the two outer solar samples first. If both confirm a previously open or fully occluded disk, they determine the result. Partial visibility or a disagreement traces the remaining two directions. A very small moving blocker can still miss those outer rays. A held pose returns to the complete disk with the lamp resolve.

Rigid edits, texture changes, animated sunlight or cloud shadows, moving lamps and Ultra keep full-rate transport during motion. If the mapping cannot hold the extra 4,128 bytes, fixed geometry keeps full-rate transport. Posed receivers need no grid.

Use `--bounce-sampling full` or `RendererOptions::adaptiveBounces = false` for full-rate motion comparisons. `--cache-update` controls direct capture independently. The [plant test](../Tests/ComparePlants.cmake) checks that local and full capture agree beyond warmup. The `fixed bounces 1/4` profile entry refers to workgroups on fixed geometry, so the exact number of rays varies. `Tools/MeasureRenderer.ps1 -FullBounces` runs the tour with these transport and lamp sampling optimizations disabled.

The GPU stores indirect radiance separately from captured direct illumination. Static receivers see changed shadows immediately. Moving charts can filter the local lamp estimate across frames. Stochastic bounces keep a 24-bit sample ordinal and an 8-bit effective count in the fourth word of the 16-byte history. Static convergence reaches 128 samples. During other tracked motion or moving cloud cover the history is limited to 24 samples. When the local test cannot certify slow movement, the maximum corner displacement plus an upper bound on the change in shape bounds the moving instance's history to at most 12 samples within roughly 35 cm of travel. A large jump replaces that object's estimate.

[Lighting reconstruction](../Engine/Renderer/LightFilter.slang), [GTAO](../Engine/Renderer/GTAO.slang) and both temporal color paths use the previous depth of a moving material point. An uncovered background can have zero motion, so the temporal resolve also tests foreground motion and the local depth range. The [tracking test](../Tests/CompareTracking.cmake) compares a one-second sweep against a path-traced pose at 512 samples per pixel in daylight, on wet ground and under lamps. A separate velocity mask measures error on the moving object.

### Local emitters on moving charts

After High has warmed up under vertex-only motion, a `moving lamps … x 4..8` profile entry means the shader chooses a budget per receiver. Four paths suffice when the total importance of the local emitters falls below 0.2% of unshadowed solar illuminance. This decision happens before visibility sampling. Every selected light still gets its full probability weight. Nearby mesh emitters, stronger lamp contributions and a zero solar term keep all eight. A dark interior in a bright daytime scene may have more noise in its weakest secondary lighting. Animated lights, changing weather and the full-rate comparison retain the full budget.

Balanced keeps its four-sample ceiling and starts using the same weak-light history test after 12 updates. High starts reducing work on direct lamp capture after 16 updates. Indirect transport still receives the full 32-update warmup. The shader still checks the current importance of every lamp each frame. On slowly deforming surfaces with valid coverage, a lamp history weight above 0.66 allows a weak estimate to refresh every second frame. Above 0.82 it can refresh every fourth frame. These thresholds limit travel to 23 mm and 5.3 mm per frame respectively, with less tolerance as the normal turns. Each rate has a separate sample sequence. Each refresh applies the travel and normal decay twice and caps retained history at 80%. The schedule depends on the receiver block's atlas address, so pruning unrelated objects cannot shift it. A moving blocker can change weak reflected lamp light up to three frames late and the filter can extend that lag. Sun, material and primary light visibility update independently. Use `--bounce-sampling full` for the continuous comparison.

### Mesh lights on fixed charts

In a scene with deformable meshes and a visibility mask, High and Balanced use fewer samples for distant, dim mesh lights. Estimate relative strength by dividing the brightest intensity channel by the squared distance to the nearest point of the bounding sphere. Compare that estimate to unoccluded solar illuminance. Below 0.015% trace two samples and below 0.0045% trace one. Strong and nearby lights, all analytical sources, night, an orbiting sun, Ultra and `--bounce-sampling full` keep four. The number of samples stays fixed for the lifetime of a visibility mask, starting on the first frame even if the pose is held. There is no change to how often direct shadows are updated or how direct light on the visible surface is sampled. A sunlit scene may have slightly noisier secondary reflections in deep shade.

A stationary chart keeps its visibility mask. The top bit belongs to the sun. Local lights share 31 bits cyclically. When enough bits are free, each additional four bits record the individual potentially visible samples of a linked area emitter in increasing source order. The four-bit slot stays the same size even for a single sample. Sponza's 22 lights leave room for two such emitters without growing the four-byte record. Replay walks the live bits and uses each source's rank among all eligible lights to reconstruct its original random pair, including across groups of 31. The same calculation seeds a newly posed chart. During continuous deformation, [surface emitter sampling](../Engine/Renderer/SurfaceEmitters.slang) budgets four shadow connections per receiver side on Balanced and eight on High. Ultra always integrates every lamp. The renderer also uses the full calculation if all emitters already fit that budget or the optional cache tail does not fit in memory.

With one to 30 stationary mesh lights and a fixed sun, the hardware [motion selector](../Engine/Renderer/Standard/SelectReceivers.slang) can recheck just the shadow segments that the projected bounds touched. On an opaque fixed receiver, it reconstructs the original sample directions and geometric offset. Previously clear samples only need a query against deforming casters. Even a cutout hole counts as a possible change. Previously blocked samples must still hit an opaque blocker after evaluating coverage. When classifying a light, only rays that can change with the pose need to agree. A fixed opaque hit contributes zero even if there is no spare bit to identify that sample. The selector still tests all unlabelled rays, which can conservatively trigger another capture. Mixed live samples, near emitters, glass transmission, sheets, sun overlap and uncertain states return to the ordinary capture path. The full and local updates share the same samples.

The paired capture and selection shaders declare `RayShaders::fixedEmitterReplay`. The optional [second word](Deformation.md) holds each light's eligibility or binary result, exception bits and the sun's sample offset. No new descriptors are required. The hardware acceleration structure uses mask bit 5 for deforming casters and panes. Lighting edits rebuild the words together with the original links. Camera cuts and other consumers of the same world cannot advance the cache independently.

A shader pack advertising `RayShaders::stationaryWithLinks` and `stationaryIrradiance` may also retain a [stationary light sum](LocalLights.md#moving-a-light) after the visibility links. This 16-byte record holds the unrounded RGB sum and the state of the sample sequence. Fixed receivers include sunlight in that sum. Posed receivers that store lamp history evaluate sunlight separately. Updating a moving analytic light changes only its own visibility bit. The other bits must survive for a later deformation, including the individual area samples. The mesh-only replay word and the saved sum can share storage because they apply to disjoint source lists.

The shader estimates the importance of each emitter from its intensity, projected cosine, angular extent, distance and range. It places equally spaced points with a scrambled offset in the cumulative distribution. A bright fixture can occupy several strata. For each selected fixture the shader samples a point on the actual emitter, tests visibility, evaluates extinction and divides by the selection probability and sample count. This uses [discrete distribution inversion](https://www.pbr-book.org/4ed/Monte_Carlo_Integration/Sampling_Using_the_Inversion_Method) independently of the conditional area PDF. Stratification controls the distribution of shadow rays across lights.

The chart stores lamp irradiance divided by π in a shared-exponent RGB word. Averaging this quantity before applying current materials avoids accumulating a second copy of the albedo on dark bark. Front and back faces keep separate histories. The previous estimate contributes at most 87.5%, decaying with displacement and changes to the shading normal. This filter can lag a changing lamp shadow. Sun visibility and the receiver's current material always update immediately. A pause resolves all posed receivers against every light once, even if a mobile light moves on that frame. Later light-only updates can use the settled world positions to test both ends of a moving beam. A rigid object entering or leaving a parked character’s shadow path refreshes the affected character immediately. Unrelated rigid edits can skip the character when its live bounds exclude every changed light and shadow. Lighting changes and topology edits rebuild the relevant data.

Use `--profile` to see the receiver count and ray budget under `moving lamps`. A `settled lamps` entry marks the first held frame. [Plant tests](../Tests/ComparePlants.cmake) compare the lit moving pixels against Ultra at night, verify matching local and full cache updates and exercise the pause and resume transitions. The [CPU tests](../Tests/SurfaceRefresh.cpp) integrate a distribution with empty intervals and occluded lights and bound the history packing error.

### Stable ray directions

The visibility resolve reconstructs gradients from triangle vertices. The G-buffer uses the rasterizer's interpolants. The tiny differences in the resulting material normals can displace an indirect ray from a dark wall to a sunlit arch. The ordinary opaque [gather](../Engine/Renderer/Standard/CacheGather.slang) addresses this sensitivity by changing its [sampling distribution](../Engine/Renderer/DirectionProposal.slang). All lighting evaluations still use the full material normal.

For unit shading normal `n`, take `q = normalize(round(64 n))`, `a = 0.985`, `r = n − a q` and `Z = a + |r|`. Sample a cosine hemisphere about `q` with probability `a / Z` and one about `r / |r|` otherwise. The density for direction `d` is

```text
p(d) = (a max(0, q·d) + max(0, r·d)) / (π Z)
```

Since `a q + r = n`, the numerator is at least `max(0, n·d)`. This preserves support near the terminator and bounds the cosine importance weight by `Z`. The shader divides by the mixture density for both kinds of sample, including when a broad GGX proposal also participates.

The broad reflection proposal uses `q` when `q·view > 0.04`. Rounding and renormalizing displace a unit vector by at most `sqrt(3)/64`, below that threshold. Every contributing half-vector remains in the proposal hemisphere. Grazing views and separate sharp reflections keep the original axis. Sheets and wet layers keep their own distributions. The CPU scene tests integrate the proposal and its first moment independently on a sphere and two disks.

### Spatial reconstruction

The [lighting filter](../Engine/Renderer/LightFilter.slang) reprojects history and filters local light, indirect diffuse and reflections with independent edge weights. Strides one and two start with a 5 × 5 cubic spline. With adaptive sampling and temporal AA, High switches to the thirteen nearest taps in a diamond after four frames and Balanced after twelve. Strides four and eight retain the 3 × 3 kernel. Fixed sampling, Ultra and views with temporal AA disabled keep the full footprint.

The diamond gives the center and each immediate axis neighbor a weight of 4/32, diagonals 2/32 and outer axis neighbors 1/32. Before geometric rejection its response to a one-pixel alternating row, column or checkerboard is zero. This helps suppress regular sample patterns while the GPU skips twelve neighbor reads per input per pass. The guide still checks surface orientation, plane distance, history and radiance. Very thin features can see fewer usable taps. After rejection the shader normalizes each lighting component by its actual sum of weights.

### Grouped indirect lighting

For filtered surface GI, `--gather auto` selects [compute queues](../Engine/Renderer/Standard/GroupedGather.slang) on devices with hardware ray queries, compute support, enough descriptor space and storage support for the HDR lighting targets. `--gather fragment` keeps the fullscreen graphics path. `--gather grouped` requires the compute path and reports an error if it is unavailable. The software tracer and existing shader sets without the queue programs retain the graphics path in automatic mode.

A 16 × 16 workgroup classifies visible material points. Two bits of each packed coordinate preserve the actual sampling budget independently of the sort order. Lane zero performs the shared variance test once per workgroup. Each nonempty list gets one contiguous reservation per group, keeping neighbors together in memory. Empty pixels and explicit emitters get zero indirect light.

The standard shader pack first traces broad highlights on ordinary and transmitting materials in separate passes. Narrow highlights, wet receivers and ordinary receivers needing extra rays start in a second pair of lists. On devices with sheet support, views with rain can split the layered list between two programs. Only the water program owns a wet non-sheet receiver. It evaluates a broad substrate and a separate water reflection together. Transmission on a leaf or cloth continues to belong to the sheet program. Without the optional water program, the sheet program forwards water to the general shader as before.

The hardware pack sets `RayShaders::pairedSheetGather` when its classifier and both sheet programs support bit 5 of the specialization mask. On a dry sheet with roughness below 0.48 the classifier queues the same coordinate and budget for both passes. The first computes diffuse reflection and transmission and publishes the result or a failure marker. After the existing barrier, the second computes only the narrow reflection. Its independent random sequence keeps the original directions and sample count. Each array still holds at most one entry per pixel because its opposite end contains only ordinary receivers.

A specialization can finish a pixel when all required paths are supported. A ray that needs unsupported shading, meets glass or misses a surface chart can cause a retry. The general shader restarts from the same sample index, including any rays before the miss. If either sheet program fails, the second queues one full retry that overwrites both outputs before filtering. Shader packs can omit specializations and keep the general paths.

Two arrays hold four lists. One pairs broad ordinary receivers with narrow layered shading. The other pairs the first sheet pass with narrow ordinary shading. Lists grow from opposite ends. Broad retries append to the opposite array. After a barrier, each narrow reader may append one retry per input to the vacated front of the opposite array. Each receiver has a single owner at each stage. The lists still fit if every pixel needs a retry. A barrier publishes the retry counts before general shading starts. Queue order does not affect the sample sequence.

Each [queue](../Engine/Renderer/Vulkan/RayQueue.cpp) uses one scratch buffer per viewport. Both frame slots submit to the same queue and reuse this buffer after a GPU barrier. The latest lighting history stays in the opposite frame's images. A 2560 × 1440 view fits one region in 28.125 MiB plus 24 bytes. A 3840 × 2160 view uses two full-width bands of 1088 and 1072 rows within a cap of 32 MiB plus 24 bytes. The layout falls back to horizontal tiling when the coordinate field or allocation cannot fit one full-width workgroup row. The benchmark reports this memory separately. Direct sun and lamp sampling remain separate graphics work.

To compare both backends, run the same camera with each `--gather` setting and keep the quality, seed, timestamp and number of frames identical. The `renderer.gather` test checks linear HDR differences within each region, including partially filled edges. Numerical rounding can differ between compute writes and color attachment outputs.

For a performance check on the RTX 5070 Ti, I measured the first six seconds of the tour at 2560×1440 High, with 8 warm-up frames out of 180. The command below uses the moving set. Remove the garden, fabric and breeze flags for the supplied architecture alone. Compare separate runs after the pipeline cache has warmed up.

```powershell
.\out\Build\win-x64\Desktop\Release\CosmicSandbox.exe --benchmark --present immediate --tour --fps 30 --frames 180 --size 2560x1440 --quality high --meter auto --fog .003 --garden both --fabric both --breeze 3.8 2.3 --gather grouped
```

| Scene | Median GPU, fragment | Median GPU, grouped | Grouped gather alone | Grouped, CPU prepare through present |
| --- | ---: | ---: | ---: | ---: |
| Sponza FBX | 17.50 ms | 15.93 ms | 4.95 ms | 18.08 ms |
| Sponza with moving cloth and plants | 39.92 ms | 32.59–33.13 ms | 9.42–9.50 ms | 38.05–38.28 ms |

The grouped range covers two runs. These are capture-free timings on this machine with a hidden window. Driver presentation can still wait for rendering. The `--fps` value sets the simulation clock during measurement.

### Adaptive indirect sampling

The High preset uses `--sampling adaptive` with filtered surface GI. The [gather shader](../Engine/Renderer/Standard/CacheGather.slang) gives each shaded pixel a fresh diffuse or mixed-lobe estimate. It decides when to spend a second ray using the previous diffuse moments and geometric history. The idea of using temporal variance to guide ray counts also appears in [FidelityFX's reflection denoiser](https://gpuopen.com/fidelityfx-denoiser/). Cosmic applies this to world-space indirect transport.

A 16×16 tile consults a different point each frame. The point is reprojected into the previous view. An invalid gain or high relative variance keeps both rays. A missing sample, a short history or a depth discontinuity also keeps both rays unless motion tracking is active and two probes in other quadrants both find stable history. An unstable primary sample always takes precedence. This predicts work for the tile. The per-pixel lighting filter still validates each history tap independently. A thin object that missed the tile sample can receive fewer rays for a frame. The first six frames after the initial view sample keep both rays. With tracked motion, each High pixel checks its previous depth, travel and individual history. A newly revealed pixel or a surface moving more than 25 mm in one frame gets four broad samples. Independent scrambled streams keep the first sample sequence continuous when the second ray is omitted. Wet reflections follow the same rule. After warm-up, High advances one reflection sequence each frame. At a disocclusion or a large motion it adds a separately scrambled second ray at the same ordinal. Skipping that second ray later cannot repeat the first sample of an earlier pair.

A one-ray pixel can share a fresh sample within its aligned 2×2 block after both camera and surface histories reach ten frames on High or twelve on Balanced. On Balanced the same motion and disocclusion tests keep an independent ray without requesting the four-ray burst. [One pixel](../Engine/Renderer/LightTargets.slang) in each block is selected to trace, rotating through all four positions. Missing partners at partial edges disable sharing. The receiver and source must both be ordinary opaque surfaces with roughness at least 0.48 and metalness at most 0.2. If either roughness is below 0.56 the shading normals must have a dot product above 0.97, compared with 0.9 on rougher surfaces. The shader also checks differences in roughness, metalness, depth and face normal. Moving light sources, a four-ray motion budget on the receiver, thin sheets, wet layers and sharp reflections disable borrowing. The [filter](../Engine/Renderer/LightFilter.slang) reads the partner's demodulated indirect light before temporal reprojection. Each pixel retains its own material, visibility for direct light, motion and history. Neighboring noise can be more correlated on broad surfaces.

By default the Sandbox starts a camera cut with 4, 6 or 14 broad rays at Balanced, High or Ultra. On the first two presets the sampler interleaves separate scrambled blocks for glossy, front and reverse transport across 4×4 tiles. Every pixel traces its own rays on the cut. Shaded neighbors contribute through the existing edge-aware wavelets. The first steady frame starts at the same sequence index across all three settings. At native resolution the [temporal pass](../Engine/Renderer/TemporalAA.slang) integrates a bilinear reconstruction across the centered pixel footprint on a cut. Pairwise exchanges conserve linear energy at the boundary, leaving the analytically integrated solar disk intact. The upscaler uses its own spatial reconstruction.

Studio and Player enable `RendererOptions::adaptiveCuts` for High and Balanced with filtered surface GI. Balanced retains four rays per pixel until the world has had 12 lighting updates. Match this in the Sandbox with `--cut-sampling adaptive`. The Sandbox and the base renderer options still default to uniform for comparisons. The grouped and fragment paths test four depth and geometric normal taps two pixels away. A tap must be on screen, have face normal dot product at least 0.945 and differ in reversed depth by less than 12 divided by the raster height, relative to the center depth.

| Matching taps | Mixed indirect rays per pixel |
| --- | --- |
| 0–2 | 6 on High, 4 on Balanced |
| 3 | 3 |
| 4 | 2 for an unlayered base with perceptual roughness ≥ 0.60, otherwise 3 |

Each budget has a separate scramble to prevent overlapping Sobol indices. At roughness 0.60 and above a cosine proposal covers both responses. Other mixed lobes use their actual integer split in the mixture density. Sharp reflections and direct lighting keep their own budgets. The decision uses geometry and material only, before seeing any random light samples. It approximates the filter's support, so narrow features can still show noise on a fresh frame.

`--sampling fixed` keeps every pixel independent with one steady-state broad sample on Balanced and two on High. Ultra always traces four after a cut. The motion budget can also raise the dedicated reflection count on coated surfaces. Direct lamp sampling, solar visibility and the path reference use independent budgets. Set `RendererOptions::adaptiveSampling` to select this behavior in C++.

Use `--debug ray-budget --frames 48` to see the actual last-frame allocation. Violet indicates a shared sample, turquoise one ray, orange two, cyan three, blue four, magenta six or fourteen on a cut and black a pixel without a gather. This diagnostic bypasses camera jitter like the other material views. [Sampling tests](../Tests/CompareSampling.cmake) check cut resets, the fixed Balanced preset, odd dimensions, the source of each shared sample, and linear captures of moving and stationary views against independent path-traced images.

## Temporal upscaling

For a 2560×1440 output with a 1707×960 deferred input, try

```powershell
.\out\Build\win-x64\Desktop\Release\CosmicSandbox.exe --size 2560x1440 --render-scale .6666667 --tour --fps 30 --shutter-angle 180 --fog .003 --meter auto
```

Set `RendererOptions::renderScale` from 0.5 to 1. [Change it while playing](UsingRenderer.md#changing-resolution-while-playing) using **U** or **Shift + U**. Each internal dimension rounds separately to the nearest pixel. The default 1 keeps native resolution. A smaller value requires a lit deferred view with temporal AA and filterable HDR color. Visibility, G-buffer, AO, camera lighting and the fog grid scale with the input. The projection preserves the output aspect ratio. The surface cache and shadow map keep their own resolutions. When switching to the reference integrator with **P**, it always runs at the full output size. Resize and path switches rebuild the targets and clear history.

[TemporalScale](../Engine/Renderer/TemporalScale.slang) writes full-resolution HDR color and depth plus an RGBA16F history of effective sample weight, log luminance and motion. The camera starts on a pixel center after a cut. A 32-step centered Sobol sequence then samples different locations in each input pixel. A spatial kernel reconstructs new surfaces in a bounded color space. Once history is valid, each new radiance sample contributes according to its distance from the desired pixel in output units. Stationary areas can accumulate fine detail across many frames.

The direct lamp estimate already includes the material color. A red stripe and green paint of equal luminance can share a plane, normal and exposure while carrying completely different reflected light. The temporal and first spatial filters reject lamp samples across large changes of tint, leaving the sun and indirect lighting weights independent. Three sign bits in the private FP16 local-light history distinguish near-black and channels within two stops of the peak. The first spatial pass restores nonnegative radiance. No tag is present in the final image. This is a coarse guide, so subtle color differences can still soften. Unlit emitters have no lighting estimate and leave the geometry guide empty. A negative ray count denoting a borrowed indirect sample remains valid.

For a moving material point, [lighting reprojection](../Engine/Renderer/LightFilter.slang) reduces history according to distance traveled in world space. Sun visibility changes over much shorter distances than diffuse illumination. The current half distances are about 8 mm and 83 mm, respectively, and the previous sun estimate also loses weight on a visibility conflict. The diffuse guide estimates [effective sample size](https://link.springer.com/article/10.1186/s13634-020-00675-6) from squared weights. If the previous count is N and its new weight is a, the estimate becomes 1 / ((1 − a)² + a² / N). The filter rounds and caps this count, which remains a confidence estimate because reprojected samples can be correlated.

Standard opaque geometry writes material motion and prior depth in both deferred paths. Direct lighting and volume GI can keep the camera history across rigid transforms and pose updates, including when surface GI is unavailable. The camera must have seen the last submitted transforms. Material bindings, topology, visibility changes and moving blended overlays still restart the color history on those paths. Shader packs can opt in with `ShaderPair::motionVectors` when their outputs follow the [standard motion convention](../Engine/Renderer/Standard/StandardDeferred.slang).

With surface GI, a moving pane or decal can cross a wall whose depth and velocity stay constant. The [scene](../Engine/Renderer/RenderScene.cpp) retains both endpoints of changed blended bounds until submission. It stores up to 16 bounds, merging any excess into the last one. Each camera projects the bounds through its current and previous views, removes off-screen regions and encloses the remainder in a rectangle with room for jitter and reconstruction. The [color resolve](../Engine/Renderer/TemporalAA.slang) ignores the old color where the current sample or its history lookup touches this rectangle. Lighting histories and unrelated image regions remain usable. Several distant moving overlays can enlarge this conservative rectangle, and one crossing the eye plane can cover the entire image.

When another object moves, the upscaler can retain a stationary pixel that is missed by the current jittered samples. This requires matching depth, negligible current and prior velocity, no texture edit and no independent motion. A color conflict with the local footprint restores neighborhood clipping. The [motion detail test](../Tests/NormalFrames.cpp) checks the foreground, the newly revealed surface and the contrast of a striped wall against stationary accumulation.

Surfaces moving independently of the camera use the same HDR reconstruction at native and reduced resolution. Subtract the projected camera velocity from the material trajectory and include the world displacement relative to view depth. The filter integrates a piecewise bilinear reconstruction across the output footprint in render texels, with a quarter of the weight on its center evaluation. This convex combination preserves bright threads that would darken if combined in the bounded clipping space. As independent motion increases, the current footprint carries more weight, particularly when its luminance disagrees with the reprojected color. The [cloth check](../Tests/TextileChecks.cpp) uses the moving pixels from the trajectory buffer and compares both resolutions with a 512-sample path trace at the same instant. For background on separating reconstruction and history validation, see the [survey of temporal antialiasing](https://onlinelibrary.wiley.com/doi/full/10.1111/cgf.14018).

During motion the filter compensates for jitter exactly once, reprojects color with a cubic kernel, limits detail recovery to fractional-pixel movement and tests depth, velocity and local color bounds. The sky interior uses area overlap so an isolated subpixel sun keeps its energy across fractional scale factors. Pupil blur, shutter integration, exposure metering, glare, display transform and capture remain at output size. Very thin geometry, reflections with motion that differs from the surface, and transparent edges can still shimmer or trail. The scale is fixed for the lifetime of the renderer.

The [temporal antialiasing survey](https://onlinelibrary.wiley.com/doi/full/10.1111/cgf.14018), [GPUOpen reconstruction guide](https://gpuopen.com/manuals/fidelityfx_sdk/techniques/super-resolution-temporal/) and [Epic's temporal super resolution overview](https://dev.epicgames.com/documentation/unreal-engine/temporal-super-resolution-in-unreal-engine) informed the design. The shader runs directly in Cosmic without a vendor upscaling SDK.

[Upscaling checks](../Tests/UpscaleChecks.cpp) measure moving and stationary reconstruction against a 4×4 spatial reference and bilinear interpolation at the same input resolution. Other checks compare the two deferred paths, a camera cut with a fresh start and a stationary shutter with a pinhole render. The [solar test](../Tests/SolarChecks.cpp) measures recovered illuminance for off-axis and subpixel sources at odd sizes.

## Progressive reference

[Reference.slang](../Engine/Renderer/Standard/Reference.slang) traces the original triangle buffers and [samples imported textures](../Engine/Renderer/Standard/RayMaterial.slang) through projected ray cones. It samples the sky by an equal-solid-angle alias table and the sun by its spherical cap. The [sampling library](../Engine/Renderer/Transport.slang) combines these with a BSDF continuation by the power heuristic. The last vertex uses direct light only. The integrator also samples lamp solid angles, participates in the bounded medium and uses Russian roulette after the first few events. The path integrator never looks up surface-cache radiance.

The implementation follows [PBRT's path tracer](https://pbr-book.org/4ed/Light_Transport_I_Surface_Reflection/A_Better_Path_Tracer), [Heitz's visible GGX normals](https://jcgt.org/published/0007/04/01/) and the [ray-cone filtering approach](https://colinbarrebrisebois.com/wp-content/uploads/2022/06/2019-ray-tracing-gems-chapter-20-akenine-moller-et-al.pdf). Gain changes rescale accumulated samples. Camera, lens, lighting, layer, geometry or medium changes restart them. The [weathering layers](#weathering-overlays) use stochastic coverage on camera segments. [Glass](#window-glass) uses a thin, plane-parallel model. Specular caustics converge slowly. A finite sample image is a measurement with noise.

## Water over stone

Press **J** to toggle the paving override. It preserves the FBX and selects upward-facing triangles of the stone bound to `floor_1stfloor_01`, including the gallery where that material recurs. `--debug surface` shows perceptual roughness, metalness and encoded coverage in RGB. The following camera looks along the reflections.

```powershell
& $sample --eye 7.5 0.62 -0.5 --target -6 1.32 0 --fov 67 --wet 0.61 --puddles 0.88 --film-roughness 0.085 --ev100 10 --frames 64 --capture out/water.png
```

| Parameter | Default | Meaning |
| --- | ---: | --- |
| `--wet` | 0 | Covered area from 0 to 1 |
| `--puddles` | 0 | Strength of the multiscale world-space waterline pattern from 0 to 1. Zero preserves uniform coverage |
| `--film-roughness` | 0.115 | Perceptual GGX roughness of the top interface from 0.05 to 1 |
| `--film-normal` | 0.08 | Fraction of the stone normal perturbation retained at the top from 0 to 1 |
| `--film-ior` | 1.333 | Relative refractive index from 1.01 to 2.5 |
| `--film-mm` | 1 | Film thickness along the interface normal from 0 to 100 mm |
| `--film-absorption R G B` | 0.35, 0.065, 0.015 | Per-channel absorption coefficients in inverse meters |

The [BRDF](../Engine/Renderer/Film.slang) mixes a dry metallic-roughness response and a dielectric interface over a diffuse porous substrate by area. The two surfaces have independent normals and roughness. The opaque layer follows the interfaced Lambertian derivation in the [OpenPBR course notes](https://blog.selfshadow.com/publications/s2025-shading-course/openpbr/s2025_pbs_openpbr_notes_v1.3.pdf#page=73) and the internal-reflection mechanism in [Lekner and Dorf](https://opg.optica.org/ao/abstract.cfm?uri=ao-27-7-1278). Pool distribution is an artistic mask. A physically simulated liquid height field and a general material graph remain separate work.

The [CPU integrator](../Engine/Renderer/Film.cpp) tabulates the GGX reflected fraction `E(μ)` using exact dielectric Fresnel and correlated masking. The transmissive complement uses a refracted path length for Beer attenuation. Let `η` denote the index, `τ` the RGB optical thickness, `ρ` the substrate reflectance and `K` the RGB fraction that returns to the substrate after one internal reflection.

```text
μt       = sqrt(1 - (1 - μ²) / η²)
T(μ)     = (1 - E(μ)) exp(-τ / μt)
f_base   = ρ T(μi) T(μo) / (π η² (1 - ρ K))
f_wet    = f_interface + f_base
f_total  = (1 - coverage) f_dry + coverage f_wet
```

`K` integrates total internal reflection and reflection inside the escape cone separately, with absorption on the round trip. The real-time diffuse cache averages the entry and exit factors over the cosine-weighted hemisphere. For local lamps the cache also includes the projected mean reflection of the top interface, `2 ∫₀¹ μ E(μ) dμ`. Absorption affects the light that enters the film. Light reflected at the top never enters it. A hit outside the resident surface charts uses the same lamp response. The directional sun term stays separate. [The spotlight test](../Tests/Spotlights.cpp) measures dry, half-covered and fully coated metal under two memory budgets.

The [surface cache](../Engine/Renderer/Standard/SurfaceLighting.slang) has space for one directional roughness per ordinary texel. At full coverage it uses the water roughness. At partial coverage it blends the two GGX slope parameters (squared perceptual roughness) in proportion to each lobe’s projected single-scatter luminance. This preserves the width of a bright metal reflection when a small amount of water covers it. The same approximation applies to a hit outside the resident charts. Direct solar reflections on secondary paths still use a minimum roughness of 0.35 to limit noise. Camera reflections retain their separate lobes.

The path tracer samples both dry and wet lobes with the full mixture PDF. This is a geometric-optics model with a diffuse closure for the saturated base, single-scatter GGX for the interface and a mean return factor for internal bounces. It excludes coherent thin-film interference and spatial redistribution through a thick substrate.

Glossy rays carry a cone based on pixel angle, camera distance and lobe roughness. The nearest four deep surface-cache cells smooth the indirect field on sharp reflected hits. Direct light and the material texture remain local to the hit. The cut and ongoing sampler reduce dry-specular proposals with the uncovered area of the film.

A narrow base reflection and a water reflection can see different objects. At partial coverage the [gather](../Engine/Renderer/Standard/CacheGather.slang) averages each lobe's hit distances separately, blends their compressed distances `d / (3 + d)` in proportion to integrated reflectance and converts back to meters for the filter. This keeps the distance estimate close to the dry one at the first coverage step. A bright outlier cannot change its own weight. A broad base shares the diffuse incident rays and needs only the water distance. Grouped traversal can use the dedicated coat shader on wet stone even if the scene has no transmitting sheets. Panes, missing charts and a narrow substrate can still require the full shader. On a stationary camera with temporal AA, a sharp coat gets a shorter inner history and a spatial kernel bounded by the projected roughness cone. The outer pixel average then integrates independent subpixel reflection estimates.

[CPU tests](../Tests/Film.cpp) integrate the GGX normal distribution independently, run a white furnace across view angles and compare tinted transport with an explicit bounce series. [GPU tests](../Tests/CompareWet.cmake) freeze the incident field for cameras 1 and 3, compare 0, 0.5 and 1 coverage in scene-linear RGB and check forward, direct G-buffer and visibility paths. A second fixture compares filtered lighting and the unfiltered estimate to a 2,048-sample reference with full scene transport. The filtered wet floor must stay within 10% of the reference energy, below 0.13 stops of mean absolute log error with a 0.01 floor, and at least 30% below the unfiltered error.

## Participating media

Use `--fog 0.003` for light haze. A zero extinction coefficient disables the medium. All rays use the same world-space clip sphere. `--fog-center X Y Z` and `--fog-range R` set its center and radius in meters. The default center is the origin and the radius is 36 m. Density is constant up to `--fog-base` and then decays exponentially with `--fog-falloff` in inverse meters. The default base is 0 m with a falloff of 0.1. `--fog-albedo R G B` sets single-scattering albedo. `--fog-g` sets Henyey–Greenstein anisotropy, with positive values favoring forward scattering.

[Segment transmittance](../Engine/Renderer/Medium.slang) integrates optical depth analytically across the clipped height layer. [Volumetric lighting](../Engine/Renderer/Volumetric.slang) uses camera-aligned cells with 16, 12 or 8 pixels per tile and 48, 64 or 96 radial slices. The grid samples shadowed incident light at jittered subcell locations, reprojects compatible history, integrates front to back and evaluates the final partial cell at the visible surface. Camera cuts clear the view history. [Wronski's volumetric lighting presentation](https://bartwronski.com/wp-content/uploads/2014/03/ac4_gdc_notes.pdf) describes the grid approach.

When the camera translates, the same fog cell sees each incoming direction from a different angle. Reusing the old radiance unchanged can leave shafts of light too dark or too bright. For each fresh ray, [the scattering shader](../Engine/Renderer/Scattering.slang) estimates the change by multiplying its contribution by `1 − HG(previous) / HG(current)`, where HG is the Henyey–Greenstein phase function for that ray. This also applies to the ray sampled from the phase function. Its sampling density is already accounted for. Voxel lighting evaluates both viewing directions from the same probe coefficients. The calculation reuses the current light samples and their visibility. It does not reconstruct past shadowing or remove spatial interpolation error.

The history weight is limited before selecting the rays. For a change between unit view directions with chord length `d`, let `z = abs(g) d / (1 − g²)`. The largest possible ratio of old to new phase is `(sqrt(1 + z²) + z)³`. Capping the history weight at the reciprocal keeps the net weight of a fresh phase sample nonnegative. At a fixed eye position or zero anisotropy the angular correction is zero.

Before injecting light, `cosmic.fogBounds` reduces the visible camera depths to the last slice used by each tile. It uses the lit image's depth, including the receiver behind a pane, and the same spherical clipping and radial mapping as the final lookup. Bounds temporarily occupy the first plane of the integral. The light pass covers adjacent tiles for interpolation plus two extra depth slices for movement. Hidden cells reject reprojected history when they next become visible.

In a moving view with adaptive surface GI, a block with at least twelve valid prior samples can reuse scattering for one frame in four. This is limited to light haze (extinction times radius below 0.25), stationary lighting, valid reprojection and less than 4% maximum change in the phase function. The three active samples each cover an extra third of the angular correction for the skipped sample. Static shots, newly visible cells, dense fog, moving lamps or sunlight, Ultra and `--sampling fixed` keep fresh samples. The approximation can briefly soften the shadow of a moving object. The fog regression isolates this effect from surface lighting on a camera sweep. It also compares the end of a camera descent with a held view under rasterized sunlight and under skylight on the voxel and ray paths.

With surface GI, [world-space probes](../Engine/Renderer/MediumProbes.slang) cache solar visibility, radiance and its first angular moment on a 64³, 96³ or 128³ grid. The update cycles through eighths after warm-up. Transport segments sample the medium by optical depth. Both camera cells and probes see the receiver's current direct illumination and its accumulated indirect radiance. They also include the same finite-width solar reflection used by secondary surface rays. This approximates secondary scattering, including illumination reflected by surfaces. The [reference integrator](../Engine/Renderer/Standard/ReferenceMedium.slang) instead samples free-flight events and continues scattered paths within its bounce budget. See PBRT on [beam transmittance](https://www.pbr-book.org/4ed/Volume_Scattering/Transmittance) and [phase functions](https://www.pbr-book.org/4ed/Volume_Scattering/Phase_Functions). [Fog tests](../Tests/FogChecks.cpp) include absorbing-only paths, clipped volumes, camera cuts, an unlit scene and an independent path comparison.

## Solar disk and camera range

Studio's **Lighting → Sun & sky → Radius °** controls the angular radius. The sandbox `--sun-diameter` argument uses the full diameter. On polished metal and water, increasing this angle widens the reflected disk and reduces its peak at fixed illuminance.

The [direct lighting shader](../Engine/Renderer/Microfacet.slang) averages the sharp GGX response over a finite disk. The angular footprint stretches at grazing angles. The calculation combines its two widths with the material slope distribution and uses a circular integral after an equal-area change of scale. Broad response, Fresnel, masking and shadow visibility are still approximated separately. Clipping of the disk at a surface's horizon and partial shadowing of a narrow highlight remain approximate. The path tracer retains its original sample-by-sample evaluation. The [reflection test](../Tests/NormalFrames.cpp) checks two cross sections through each highlight against independent numerical integration over 16,384 directions.

A uniform sun with angular radius `r` and direct normal illuminance `E` has radiance `E / (π sin² r)`. At 85,000 lux and 0.53° diameter, the illuminated disk exceeds 500,000 in exposed luminance at EV100 11. Clipping to 65,504 would lose most of its energy before bloom. The renderer selects filterable, blendable RGBA32F for the lit scene, camera history, medium composite and lens chain when the requested sample count is supported. Lighting moments, froxels and cache data keep their existing formats. Check the startup line for `camera FP32` or `camera FP16`. Devices limited to FP16 explicitly saturate to a finite value. Inspection views and the orrery keep their half-float targets.

[The raster sky](../Engine/Renderer/SolarDisk.slang) intersects the pinhole pixel with the solar cone. A linear change of basis turns the projected ellipse into a unit circle. Each edge of the transformed pixel contributes a triangle inside the disk and circular sectors outside it. This integrates the disk even at a fraction of a pixel. An open conic at extreme viewing angles uses a 16 × 16 quadrature. The open sky uses the unjittered projection. Near an opaque silhouette, deferred temporal AA tests the solar limb along the same jittered direction as the depth sample. This avoids multiplying two independently averaged coverages, which could light a pixel above a roof even when the sun lay entirely behind it. The correction fades in from 0.5 to 1.5 pixels of projected radius so a tiny disk stays visible between jitter positions. Partial coverage is still an estimate, especially for subpixel disks, during camera motion and just after a cut. The progressive integrator evaluates the disk separately on each sampled camera ray.

[The camera test](../Tests/SolarChecks.cpp) recovers direct normal illuminance from the area of the projected ellipse. It checks oblique views, a 0.02° disk on a four-pixel corner, de-exposed linear response across eight stops, pure absorption, temporal stability, forward rendering and highlight energy across the bloom pyramid.

## Photographic camera

The [camera model](../Engine/Renderer/Photography.hpp) describes a thin lens with a vertical film gate. Millimeters are used at the command line for optical lengths and meters for scene distances. The C++ helpers take meters. Both cameras default to a pinhole. Try a focus pull across the pillars and a six-blade lamp study.

```powershell
.\out\Build\win-x64\Desktop\Release\CosmicSandbox.exe --at 7.5 --focal-mm 45 --f-stop 1.4 --focus 2 --rack-focus 12 4 --blades 7
.\out\Build\win-x64\Desktop\Release\CosmicSandbox.exe --view 3 --lighting blue --focus 1.1 --aperture-mm 68 --blades 6 --blade-angle 17
.\out\Build\win-x64\Desktop\Release\CosmicSandbox.exe --at 9.4 --focal-mm 38 --f-stop 2 --shutter 0.008 --iso 100 --focus 5
```

| Input | Effect |
| --- | --- |
| `--sensor-mm 24` | Vertical sensor dimension. Width follows the viewport aspect |
| `--focal-mm 45` | Fixed focal length. Replaces angular framing and allows focus breathing. Select this or `--fov` |
| `--focus 5` | Distance to a plane perpendicular to the optical axis |
| `--rack-focus 12 4` | Focus at 12 m after four seconds. Interpolation uses a smooth curve in diopters, starting at frame zero |
| `--f-stop 1.4` | Physical entrance pupil with radius `f / (2 N)`. Without a specified focal length, solve for it from the view angle and focus |
| `--aperture-mm 16` | Explicit equivalent radius instead of an f-number. Useful for controlled comparisons |
| `--shutter 0.008 --iso 100` | With an f-number, either option selects photographic exposure. These are the defaults for an omitted partner. Omit both to keep the chosen EV100 or scene exposure |
| `--blades 7 --blade-angle 12` | Regular polygon of 3 to 16 blades. Zero selects a circle. Positive degrees turn the first vertex clockwise in screen coordinates |
| `--iris-aspect 0.8` | Width to height stretch between 0.5 and 2. Axis scales are reciprocal so the pupil area stays fixed |

The [exposure equation](https://google.github.io/filament/Filament.md.html) is `EV100 = log2(100 N² / (t ISO))` with shutter duration `t` in seconds. Use `--exposure` for compensation. An explicit `--ev100` and shutter-derived exposure are mutually exclusive. Leave the automatic meter off for a fixed exposure. This camera uses nominal f-numbers without a macro exposure correction.

Let `s` be focus distance and `v` the lens-to-sensor distance. The conjugate relation gives `1/v = 1/f - 1/s`. At vertical angle `θ`, image height `H`, aperture radius `a` and axial depth `z`, the signed blur radius in pixels is `a H (1/s - 1/z) / (2 tan(θ/2))`. The two sides of the focal plane form inverted images of the iris. The [path camera](../Engine/Renderer/Standard/Reference.slang) samples the actual pupil and aims at the pinhole ray's intersection with the focal plane. A polygon is sampled as equal-area triangles. Its circumradius compensates for blade count. Changing the iris, focus or opening restarts accumulation. See [PBRT on projective cameras](https://www.pbr-book.org/4ed/Cameras_and_Film/Projective_Camera_Models).

Enable `RendererOptions::depthOfField` to allocate [real-time reconstruction](../Engine/Renderer/Vulkan/Defocus.cpp) and vary `View::apertureRadius`, `focusDistance` and `iris` per frame. The sandbox enables it when a finite pupil is requested. The shader requires linear axial depth in HDR alpha and treats a sky depth of 150 m as infinity.

1. After temporal AA, [bound the signed radius](../Engine/Renderer/Defocus.slang) on each 16×16 tile. Cull groups that cannot contribute to the current layer and scale.
2. Spread source flux into front and back layers with additive rasterization. Adjacent scales overlap with complementary weights. Larger footprints combine more source pixels. The position and radius track the brightest samples, and the edge ramp accounts for the extent of the merged sources.
3. Restrict distant disks by the closer receiver's blur. Estimate missing background at a foreground silhouette from visible neighbors. Preserve the pinhole image near focus. [GPUOpen's occlusion discussion](https://gpuopen.com/manuals/fidelityfx_sdk/techniques/depth-of-field/) describes the limitation of a single visible layer.
4. Compose before EXR readback, metering, glare, vignette and the display transform. The path camera bypasses this reconstruction so a finite opening is applied once.

The raster filter caps the equivalent radius at 24, 48 or 64 pixels for Balanced, High or Ultra. It works at full resolution up to a longest dimension of 512, 960 or 1920 pixels respectively, then half resolution. Offscreen highlights and fully hidden surfaces cannot be recovered. Transparent overlays follow opaque depth. The path tracer can reveal detail through the aperture that is absent from a single raster view.

[Calibration](../Tests/CompareDefocus.cmake) uses a subpixel solar disk to check integrated energy, radius, centroid and blade orientation. It also checks exposure reciprocity, the end of a rack focus, forward rendering and comparisons with 256-sample path traces at three Sponza camera settings.

## Shutter and exposure time

For a 180° shutter in a 30 fps shot, run

```powershell
.\out\Build\win-x64\Desktop\Release\CosmicSandbox.exe --tour --fps 30 --shutter-angle 180 --fog 0.003
.\out\Build\win-x64\Desktop\Release\CosmicSandbox.exe --at 7.5 --fps 30 --shutter-angle 180 --frames 48 --capture out/arc.exr
.\out\Build\win-x64\Desktop\Release\CosmicSandbox.exe --at 7.5 --fps 30 --shutter-angle 180 --path-trace --spp 8 --frames 64 --capture out/arc-path.exr
```

- `--shutter-angle` accepts 0 to 360 degrees. It controls motion only. A 180° opening spans half a frame, or 1/60 s at 30 fps. The default is zero.
- For photographic exposure, use `--f-stop 2.8 --shutter 0.008 --iso 100`. The duration in seconds sets both EV100 and blur. Blur is limited to one frame even on a shorter frame interval. Choose duration or angle. With only ISO and aperture, exposure assumes 1/125 s and blur stays off.
- `--at` without `--tour` holds the scene still for accumulation. It also samples the preceding camera pose on that shot, so the resulting still includes motion. At a cut, no trajectory crosses into the preceding shot. Without a track or movement there is no blur.
- `--tour --fps 30 --frames 90 --sequence-exr out/take` writes 90 exposed linear files starting at `frame-000000.exr`. Choose an empty output range. The sandbox checks every destination before rendering and refuses to replace existing frames. Use `--capture-lens` to include optics and metering or `--sequence` for display PNGs.

Enable `RendererOptions::motionBlur` and supply a frame fraction in `View::shutter`. The [raster implementation](../Engine/Renderer/MotionBlur.slang) follows the tile and neighborhood velocity approach of [Guertin, McGuire and Nowrouzezahrai](https://research.nvidia.com/sites/default/files/pubs/2013-11_A-Fast-and/Guertin2013MotionBlur-small.pdf). Deferred motion includes rigid instances. Forward motion and fixed-time studies reproject the camera from axial depth. Distant sky rays respond to rotation. Subtract the projection jitter difference before integrating a centered, uniform shutter. Reject nearer taps with incompatible trajectories and test the dominant moving foreground separately. The maximum radius is 16, 32 or 48 pixels with up to 8, 16 or 32 pairs of local color samples on Balanced, High or Ultra.

The local filter integrates the center texel and both tails of the exposure separately. When a different foreground velocity dominates the neighborhood, the shader walks the pixels along that line. It clips each nearer sample’s actual velocity against the destination pixel to estimate the fraction of time it covers the receiver. This prevents a one-pixel highlight from skipping alternate pixels during a fast sweep. Only one dominant foreground direction is available per neighborhood, so crossings of several objects can still miss a trajectory. [Shutter checks](../Tests/ShutterChecks.cpp) measure motion along the axes, diagonal and oblique motion, three camera moves and a path-traced exposure.

The raster pass integrates the resolved image after defocus, before exposure adaptation and glare. Its motion is a linear estimate from two poses. Transparent layers inherit opaque velocity, missing backgrounds cannot be recovered, and individual reflections and moving shadows lack independent velocities. The [path camera](../Engine/Renderer/Standard/Reference.slang) samples [time on the primary ray](https://pbr-book.org/4ed/Cameras_and_Film/Camera_Interface) as well as lens position. In ordinary progressive mode this moves the camera through a static scene. Each acceleration structure represents a single instant.

[Shutter tests](../Tests/CompareShutter.cmake) compare three moving views against averages of 25 separately rendered poses, test a stationary jittered view and a hard cut, check the forward and deferred paths, compare a 256-sample path-traced exposure, and verify sequence overwrite protection.

### Animated path-traced exposures

Use this mode to check temporal reconstruction or render a take with moving objects, shadows and reflections. For a photograph centered at one second in the simulation, run

```powershell
$sample = ".\out\Build\win-x64\Desktop\Release\CosmicSandbox.exe"
& $sample --path-trace --spp 8 --subframes 32 --fps 30 --shutter-angle 180 --fabric both --breeze 3.8 2.3 --scene-time 1 --eye 5.2 4.12 -.53 --target 3.92 4.49 -2.37 --fov 64 --size 960x540 --capture out/banner.exr
```

For 24 successive pictures at 24 fps with 64 samples per pixel in each image, run

```powershell
& $sample --path-trace --spp 4 --subframes 16 --fps 24 --shutter-angle 180 --tour --at 24 --garden both --fabric both --breeze 3.8 2.3 --first-frame 0 --frames 24 --size 960x540 --sequence-exr out/descent
```

- `--subframes N` divides the open interval into 1–65,536 equal strata per output image. Each scene evaluation traces `--spp` paths per pixel. More strata help fast or curved movement. With zero duration all strata evaluate one instant. This lets a sequence integrate a high sample count at each successive animation pose.
- `--frames` counts delivered images in this mode. `--capture` saves the last one. `--sequence` and `--sequence-exr` write every image, including the first. Without `--subframes`, the progressive renderer still integrates a fixed scene over successive presentations.
- `--first-frame K` chooses the first output index and advances the playback, simulation and focus clocks by K/fps. For a range starting at index 24, use `--first-frame 24` with the original start time. It starts with fresh histories, including exposure adaptation. Long [cloth seeks](Deformation.md) have a bounded simulation warm-up. Use manual exposure and keep the starting state consistent when comparing segments.
- `--at` sets the center of the camera exposure, advanced each frame only with `--tour`. The simulation clock advances by default. `--scene-time` pins its center independently. The [shutter timeline](../Samples/Renderer/Shots.cpp) clips the interval at tour cuts and the beginning of the simulation, then redistributes all samples inside that interval.
- `--sample-offset K` starts the path sequence at K without adding K samples to the denominator. The 32-bit sequence must fit the entire exposure. The same indices restart for each image, which helps comparisons between adjacent frames. Path EXRs carry `cosmicPathSeed`, `cosmicFirstSample` and `cosmicSubframes`. The last is zero for ordinary progressive accumulation.

The renderer evaluates the camera, physical lens, skeletal pose, cloth, rigid transforms and weather at each stratum's midpoint. The traversal structures represent that instant for all bounces. This follows the principle of [stratifying the sample domain](https://www.pbr-book.org/4ed/Sampling_and_Reconstruction/Stratified_Sampler) and [sampling time within a cinematic exposure](https://dev.epicgames.com/documentation/en-us/unreal-engine/cinematic-rendering-image-quality-settings-in-unreal-engine). A finite number of midpoints can still show stepped motion. Increase `--subframes` for fast silhouettes and moving highlights.

For an engine integration supply a contiguous `View::exposure` with one image ID, a zero-based index and a constant count. Submit already evaluated views with `View::shutter` empty. The [path tracer](../Engine/Renderer/Vulkan/PathTracer.cpp) checks continuity, preserves the FP32 estimate across pose changes, and starts a fresh estimate at index zero. A resize requires restarting the current image. The meter advances once per completed image. [Exposure tests](../Tests/CompareExposure.cmake) compare the result to independently traced times with disjoint sample ranges, restart across a shot boundary and check software traversal.

## Exposure and optics

Manual exposure is the default. `--meter auto` provisions a GPU histogram and enables **M** to bypass it interactively. The [meter](../Engine/Renderer/Metering.slang) removes pre-exposure, builds a center-weighted 256-bin histogram across EV100 −16 to 32, trims percentiles and targets a middle gray. It uses a bounded change in stops per second with an exponential tail, and snaps after a cut. The approach draws on [photographic exposure adaptation](https://dev.epicgames.com/documentation/en-us/unreal-engine/auto-exposure-in-unreal-engine).

| Parameter | Default | Effect |
| --- | --- | --- |
| `--meter-key` | 0.18 | Target exposed luminance |
| `--meter-center` | 0.75 | Center weighting from 0 to 1 |
| `--meter-percentiles` | 0.15 0.90 | Retained weighted percentile interval |
| `--meter-range` | 1 16 | Minimum and maximum EV100 |
| `--meter-speeds` | 3 1.5 | Asymmetric adaptation rates in stops per second |
| `--bloom`, `--bloom-angle` | 0.055, 0.35 | Glare fraction and nominal angular half-energy radius in degrees |
| `--sharpness` | 0.32 | Contrast-limited restoration with temporal AA. The center and four neighbors set the contrast so a one-pixel highlight gets no extra boost against a dark background. |
| `--white-balance`, `--tint` | 6504, 0 | Illuminant kelvin and green–magenta adjustment |
| `--vignette` | 0.32 | Fraction of physical cosine-fourth-power falloff |
| `--no-optics` | Off | Bypass the optical stage |

The [lens pass](../Engine/Renderer/Optics.slang) redistributes HDR light across seven normalized image scales. Thirteen-tap reductions and tent reconstruction avoid a hard bloom threshold. [Optics.cpp](../Engine/Renderer/Vulkan/Optics.cpp) derives weights from an approximate [Moffat profile](https://docs.astropy.org/projects/photutils/en/stable/api/photutils.psf.MoffatPSF.html) and converts illuminant white to the working white with a [Bradford transform](https://colour.readthedocs.io/en/latest/generated/colour.adaptation.datasets.cat.CAT_BRADFORD.html). See also [Jimenez's post-processing course](https://www.iryoku.com/next-generation-post-processing-in-call-of-duty-advanced-warfare/). The [display transform](Renderer.md#lighting-and-display) runs after the lens. [Optical checks](../Tests/LensChecks.cpp) measure flux, linearity, white balance, vignette and neutral bypass at odd dimensions. [Meter checks](../Tests/MeterChecks.cpp) independently integrate the histogram.

### Local exposure

Try the noon courtyard with the sunlit paving and shaded arcade in the same frame. Press **B** to compare local exposure with global exposure. **M** independently bypasses the meter. Keep the shot still when comparing ACES and AgX with **T**.

```powershell
.\out\Build\win-x64\Desktop\Release\CosmicSandbox.exe --size 1600x900 --quality high --fabric banners --garden both --sky atmosphere --fog .003 --meter auto --local-exposure 1
```

| Parameter | Default | Effect |
| --- | ---: | --- |
| `--local-exposure` | 0 | Strength from 0 to 1. A nonzero value enables the extra GPU passes and **B** |
| `--local-contrast` | 0.68 0.42 | Retained base contrast for shadows then highlights. Set either to 1 to leave that side alone |

The camera separates broad illumination from local detail in log luminance, following [Durand and Dorsey](https://people.csail.mit.edu/fredo/PUBLI/Siggraph2002/). The [bilateral grid](https://groups.csail.mit.edu/graphics/bilagrid/bilagrid_web.pdf) lets this filter respect both spatial distance and luminance differences. The controls draw on [Epic's local exposure discussion](https://dev.epicgames.com/documentation/unreal-engine/auto-exposure-in-unreal-engine?lang=en-US).

1. The [grid builder](../Engine/Renderer/ExposureGrid.slang) sees the resolved image after focus and motion integration. Each workgroup splits the mass and first moment of every pixel between adjacent log-luminance layers. Integer sums make the result independent of workgroup scheduling. The 64 layers span −24 to +23.25 stops relative to 18% gray. The bounded coordinate only controls the lookup. It never clamps the source color.
2. Blur the moments along the luminance axis and across both spatial axes. The spatial Gaussian has a standard deviation of two cells, normally about 5.6% of image height. The last row and column retain their actual pixel counts. The three RGBA16F volumes participate in [transient storage reuse](../Engine/Renderer/Vulkan/FrameGraph.cpp).
3. At the lens, interpolate moments before dividing. [Local exposure](../Engine/Renderer/LocalExposure.slang) blends the edge-aware estimate with the broader mean according to local support. This protects isolated glints. Apply the current global gain in stops to the base, then compress it around gray with a soft knee and bounded corrections of up to three stops of lift or four stops of attenuation. A single RGB multiplier preserves chromaticity before white balance and the display transform.

The filter has no separate temporal history. The meter and path accumulation never see the local adjustment. Ordinary EXRs stay unchanged. `--capture-lens` includes the effect and records the global camera gain. A single gain cannot invert the local adjustment. Extreme settings can flatten material contrast or produce halos near sharp lighting changes. For radiometric comparisons use a raw EXR.

In C++, enable `RendererOptions::localExposure` at initialization. Set `View::lens.localExposure` per frame and optionally change `shadowContrast` and `highlightContrast`. The [regression test](../Tests/LocalExposureChecks.cpp) uses an independent double-precision grid, checks both sides of the curve and compares manual and metered captures at odd dimensions.
