# Cosmic Engine rendering architecture

Working draft 0.8 · 12 December 2026 · Windows x64 first

**Purpose.** This document records what we intend to build, the decisions that still need discussion and the evidence we will use to judge the result. [Renderer design](Renderer.md) describes the running code. [Build and controls](../README.md) explains how to reproduce the current image.

![Earlier Cosmic lighting baseline, Sponza courtyard, camera 1](Sponza-Lighting.png)

*Baseline before world-space visibility, with temporal GTAO, Kloppenheim lighting, EV100 11 and ACES 2.0. Sponza 2022 by Frank Meinl and Anton Kaplanyan, Intel Sample Library. [Scene credits and terms](../ArtExamples/main_sponza/credits_license.txt).*

**Running implementation.** [Lighting and cameras](Transport.md) describes the selectable tracing backends, surface transport, wet paving, cutouts, atmosphere, moving clouds, participating media and reproducible comparisons. [GPU tests](../Tests) exercise the renderer with synchronization validation.

**Reading the draft.** Approved decisions establish the product direction. The technical design below is proposed unless explicitly identified as approved or current. Measurements refer to the current build only. A research citation identifies prior work and does not imply a feature is implemented in Cosmic.

## 01 — Product decisions

Cosmic is a general-purpose 3D engine for games, a custom editor and developer extensions. It targets photorealistic and stylized rendering. C++23 owns the engine, Slang expresses shader programs and C# supports the planned gameplay and rendering APIs.

| Approved decision | Consequence for the design |
| --- | --- |
| A selectable runtime path tracer alongside raster rendering | Games must be able to switch modes on supported devices. The path tracer also provides a reference for lighting tests. |
| Vulkan 1.3 baseline with optional hardware ray tracing | A usable raster path must run without ray tracing. Report support for individual features to games and the editor. |
| Software path tracing on non-RT hardware | Support progressive reference and offline rendering even when interactive frame rates are impractical. See chapters 14 and 20. |
| GPU-driven rendering as the primary architecture | Upload scene changes and view data. Let GPU work determine visibility, detail and draw lists. |
| Visibility buffer as the long-term primary opaque path | Determine visible triangles first, then resolve their materials into the shared deferred lighting inputs. See chapters 06 and 08. |
| Original virtualized geometry system | Preserve source mesh structure, build cluster hierarchies, manage residency and measure screen-space error. |
| Visual material editor and fully programmable shading models | Developers can define how surfaces interact with lights, including custom scattering and indirect responses. See chapter 09. |
| Physically layered materials | Support vertical layers, horizontal mixtures, custom scattering, anisotropy, subsurface transport, transmission, thin-film interference and spectral effects. Conserve energy across physical layers. See chapter 09. |
| Hybrid deferred renderer with dynamic surface-cache GI | Use the same scene for camera-visible geometry and off-screen light transport. Budget both separately. |
| Developer-defined render pipelines | Projects can add or replace individual passes and supply an entire pipeline through the engine's public rendering interfaces. See chapters 04 and 23. |
| Three ways to author render pipelines | Developers can write native C++ extensions, script complete pipelines in C# and construct pipelines in a visual render graph editor. See chapter 23. |
| Sponza Y-up FBX as the development scene | Keep reproducible camera presets and use the orrery for animated regression tests. |

Requested features include GTAO, ACES and AgX. Algorithm variants, default settings, budgets and timing of delivery remain open.

### Decisions for the next design review

| Topic | Recommendation | Main tradeoff |
| --- | --- | --- |
| Render graph | Pass declarations with versioned resources, explicit imports and per-view histories | More validation and scheduling code in return for traceable synchronization and memory use |
| GPU scene | Separate persistent mesh assets, instances, materials and lights | Import and update logic must preserve stable identities through streaming and deletion |
| Opaque shading | Benchmark a direct G-buffer writer as a compatibility path against the primary visibility resolve | Maintaining both routes costs testing time and shader variants |
| Material authoring | Require an explicit response or declared substitute for every supported rendering mode | Projects need a policy for raster-only effects and missing transport functions |
| Material standards | Use OpenPBR for the standard surface and MaterialX for graph exchange | Validate the supported features against pinned versions and report unsupported custom nodes |
| Pass compatibility | Give each reusable pass a stable identifier and a versioned description of its inputs, outputs and settings | Pass authors must provide migration rules or diagnostics when a saved graph becomes incompatible |

## 02 — Render modes, hardware and scalability

Expose **real-time raster** and **path tracing** as rendering modes. Offer **cinematic** as a quality preset usable with either. This proposal keeps camera, world, materials and exposure consistent when switching modes. Keep the last working renderer active until replacement resources and shaders are ready. Reset incompatible histories on the switch.

| Capability | Portable path | Accelerated path |
| --- | --- | --- |
| Visibility | Compute culling and indexed indirect draws into visibility IDs, split by supported limits | Compacted multi-draw lists, optional mesh and task shaders feeding the same resolve |
| Material access | Bounded descriptor sets and material batches | Indexed descriptor tables where supported |
| Diffuse GI | Software traversal backend, scalable cache and gather | Vulkan ray queries against acceleration structures |
| Path tracing | Progressive software traversal for reference images and offline rendering | Hardware traversal for interactive gameplay and reference rendering |

Software path tracing is required on supported non-RT hardware. Report backend availability separately from measured interactive performance. Keep raster gameplay available during long reference renders. Validate lower-end budgets on real devices before publishing minimum specifications.

**Suggested development target.** Test native 2560 × 1440 at 60 Hz on the RTX 5070 Ti, a 16.67 ms frame interval. Report native and reconstructed output separately. Establish separate targets for interactive path tracing and converged reference images. These are goals and must be measured.

## 03 — Vulkan backend

**Current.** The renderer uses dynamic rendering, synchronization2, VMA, two frame slots and a shared graphics/present queue. The local RTX 5070 Ti reports indirect draw count, non-uniform sampled-image indexing, mesh and task shaders, buffer device address, acceleration structures, ray queries and ray-tracing pipelines. Device support and enabled renderer features are tracked separately.

**Proposal.** Build a startup capability report covering feature bits, queue families, formats, depth resolves, descriptor limits, sample counts, available device memory and timestamps. Validate the specific combination needed by each path. Select compatible shaders and pipelines before loading a scene. Add automated overrides to run fallback paths on the development machine.

The Vulkan backend owns handles, descriptor writes, pipeline caches, queue submissions, retirement and debug labels. Higher-level passes declare reads, writes and pipeline requirements. Use Vulkan validation and synchronization validation during development. See the [Vulkan feature model](https://docs.vulkan.org/spec/latest/chapters/features.html), [format queries](https://docs.vulkan.org/refpages/latest/refpages/source/vkGetPhysicalDeviceFormatProperties2.html) and [ray tracing guide](https://docs.vulkan.org/guide/latest/extensions/ray_tracing.html).

## 04 — Render graph

**Current implementation.** [C# frame passes](GameRendering.md#write-a-c-frame-pass) compile bounded expressions that sample the linear scene, depth and a per-camera history. Studio imports the program as a scene resource and exports it to Player. The general pipeline and visual-graph features below remain design goals.

**Approved scope.** Developers can supply an entire pipeline or modify the built-in one using native C++, C# scripting or visual graphs.

**Proposed execution model.** All three authoring methods produce the same pass declarations. The pipeline chooses which passes to declare. A single native graph compiler derives dependencies, synchronization and resource lifetimes. A persistent scene and its resources outlive graph compilation. Views may share the same world data while tracking separate visibility, jitter, exposure and history.

```text
World changes → GPU scene updates → geometry and texture residency
                     │
                     ├── shadow pages, acceleration structures, surface lighting
                     │
                     ├── visibility IDs + depth → material resolve + velocity
                     │                            │
                     │                            ├── GTAO, light clusters
                     │                            └── diffuse gather, reflections
                     │                                      │
                     │                     deferred lighting and forward passes
                     │                                      │
                     │                           temporal reconstruction
                     │                                      │
                     └── path tracing → accumulation ───────┤
                                                            ↓
                                    HDR post, display transform, UI, presentation
```

This diagram shows the proposed built-in pipeline. Dependencies determine execution order. A raster-only frame does not schedule path tracing. The GI gather reads both visible surfaces and current world lighting. A reference render can bypass temporal reconstruction, artistic filters and UI. A project-defined pipeline may supply its own pass sequence and declare which outputs it provides to the engine.

**Pass contract.** Each pass names its outputs, access type, relevant subresources, load policy, queue eligibility and any external effect. A write produces a logical resource version. A read identifies the version it expects. Declare previous-frame feedback explicitly to keep same-frame dependencies acyclic.

| Lifetime | Examples | Ownership |
| --- | --- | --- |
| Imported | Swapchain image, GPU scene buffers, resident texture pages | External owner provides initial state and receives final state |
| Persistent across frames | Shadow pages, surface lighting, exposure, temporal histories | World or view owns allocation, validity and retirement |
| Transient | Raw AO, temporary filter buffers, intermediate lighting | Graph allocates and may alias compatible, non-overlapping lifetimes |

**Compilation.** Validate use before initialization, invalid subresource ranges, incompatible formats and cycles. Work backward from presentation, capture, history exports, cache updates and explicit side effects to remove unused passes. Determine lifetimes, choose compatible allocations, then derive barriers, queue ownership and semaphore waits. Prevent aliasing across overlapping queue execution. Keep a single-queue schedule as the correctness reference. Enable async compute only when measured overlap helps the critical path.

**First migration test.** Reproduce the existing Sponza and orrery frames under the graph with identical draw data. Resize, minimize, restore and capture. Verify that cached shadows survive window changes and that an unused diagnostic pass disappears. Inspect the compute-write to indirect-read barrier before enabling GPU-generated commands. References include [Epic's Render Dependency Graph](https://dev.epicgames.com/documentation/en-us/unreal-engine/render-dependency-graph-in-unreal-engine) and [Khronos synchronization examples](https://docs.vulkan.org/guide/latest/synchronization_examples.html).

## 05 — GPU scene and resource ownership

**Current implementation.** [ImportSponza](../Tools/ImportSponza.cpp) writes mesh-local geometry, primitive ranges and bounds, node transforms and per-instance material assignments to the version 2 cache. The [GPU scene](Renderer.md#gpu-scene-and-sponza-workflow) uses device-local geometry, generation-checked instance handles and two fenced copies of mutable GPU data. The 114 instances and 28 materials supply 377 candidate draws to the visibility pass.

**Proposed persistent data.**

| Record | Essential fields | Changes when |
| --- | --- | --- |
| Mesh asset | Local bounds, streams, primitives, cluster roots, coarse representation | Asset version changes |
| Primitive | Mesh range, local material slot, bounds, capture metadata | Mesh changes |
| Instance | Generation, mesh reference, current and previous transform, world bounds, overrides, visibility masks | Object moves, changes or is removed |
| Material instance | Stable model ID, compiled graph version, per-pass variants, parameter and texture references | Parameters, shaders or residency change |
| Light | Type, physical intensity, color, shape, transform, influence bounds and revision | Lighting changes |
| View | Matrices, jitter, viewport, output target, history validity, exposure | Camera or target changes |

Keep stable asset IDs for serialization and generation-checked handles for live resources. Let the scene module extract a consistent snapshot of changes from C++ or C# gameplay. The renderer must be usable without an ECS registry. Batch uploads through staging memory, transfer static data to device-local buffers and retire old allocations only after all consuming submissions finish.

**Import test.** Version the cache and preserve local transforms, shared mesh references, material ranges, UV channels and the data needed to build tangents. Compare world-space bounds and material assignments against the current 3,746,962-triangle palace. Edit one column, remove it and reuse its slot. Check shadow, GI and ray-tracing updates for both the old and new bounds. Preserve the existing source FBX.

## 06 — Visibility and GPU-generated work

**Current implementation.** [GPU frustum culling](Renderer.md#gpu-frustum-culling) tests each primitive against the camera. The compute shader generates indexed indirect commands in stable material order. The sun pass submits all casters separately. The direct camera path remains available for compatibility and reference captures.

**Proposed extensions.** Traverse visible cluster hierarchies, select resident detail, apply conservative occlusion tests, then compact commands by pipeline and material class. Shadow views and GI captures require their own visibility sets. A camera-hidden wall can still block a ray or illuminate an arch.

Use previous-frame hierarchical depth for early rejection where valid. Re-test uncertain or previously occluded candidates against current depth before final rejection. Camera cuts bypass stale occlusion. Preserve masked silhouettes and handle near-plane intersections conservatively. Bound every output queue, report overflow and provide a conservative recovery path.

Use indexed indirect drawing as the common submission interface. Evaluate mesh shaders for cluster processing. Validate indirect counts, first-instance support and resource limits individually. References include [GPU-driven indirect rendering](https://docs.vulkan.org/samples/latest/samples/performance/multi_draw_indirect/README.html), [descriptor indexing](https://docs.vulkan.org/samples/latest/samples/extensions/descriptor_indexing/README.html) and [Vulkan mesh shaders](https://docs.vulkan.org/refpages/latest/refpages/source/VK_EXT_mesh_shader.html).

**Visibility identity.** Each visible sample must identify the instance and triangle that won the depth test. Conventional draws and streamed clusters can use a frame-local record index plus a triangle index. Reserve an explicit background value. Keep the referenced transforms, geometry pages and material bindings valid until all consumers of that frame finish. Resolve persistent editor selection through the instance handle, since compacted draw indices can change every frame.

## 07 — Virtualized geometry

At import, partition geometry into bounded clusters and build a hierarchy with measured approximation error. Coordinate simplification across adjacent clusters so neighboring detail levels meet without cracks. Preserve material boundaries, UV seams, hard normals and deformation requirements. Pack compressed pages with dependencies and a guaranteed resident coarse representation.

At runtime, select detail by projected error per view. Request missing descendants, draw a complete resident ancestor cover and avoid rendering overlapping levels twice. Compare hardware rasterization with a compute rasterizer for small triangles using timing and image tests. Account separately for geometry used in rasterization, shadows and ray tracing. A coarse ray proxy must be checked for contact gaps, missing silhouettes and light leaks.

**Validation.** Fly from the upper gallery to a carved capital with a constrained streaming pool. Record projected error, visible triangles, page faults and missing coverage. Repeat with a camera cut and reflective surfaces. Research basis includes [Karis et al., virtualized geometry](https://advances.realtimerendering.com/s2021/Karis_Nanite_SIGGRAPH_Advances_2021_final.pdf).

## 08 — Hybrid deferred shading

**Approved direction.** Cosmic's built-in renderer will use a visibility buffer as its primary path for opaque geometry, including conventional meshes and virtualized clusters. The visibility pass identifies the surface at each pixel. Material resolution supplies the inputs to deferred lighting.

**Current implementation.** [Visibility and deferred shading](Renderer.md#visibility-and-deferred-shading) runs on the Sponza FBX by default on supported hardware. The renderer writes a packet ID and a triangle ID, recovers perspective-correct attributes and gradients, and writes the four proposed surface attachments below with reversed D32 camera depth. A conventional G-buffer writer and the forward renderer provide independent comparisons. Motion vectors include camera and instance motion. The [FBX dirt layers](Transport.md#weathering-overlays) blend over the lit raster image and use stochastic coverage on path-traced camera segments. Masked materials and temporal reconstruction are available. General deformation and decals that change the receiving material remain open.

**Proposed pass sequence.**

1. Rasterize depth and visibility IDs. Evaluate deformation and masked coverage before accepting a hit.
2. Resolve the visible triangle, recover barycentric coordinates, interpolate attributes and reconstruct texture gradients within that triangle. Never derive gradients from unrelated primitives across an edge.
3. Evaluate the material graph, write the shared G-buffer and derive velocity from current and previous geometry. Apply decals that affect material properties before lighting.
4. Run deferred lighting and then clustered forward shading for transmission, transparency and specialized models. Share lights, shadow visibility and environment illumination.

**Proposed G-buffer for opaque surfaces.** The initial layout targets single-sample rendering with temporal reconstruction. Query format support and measure bandwidth before freezing the layout.

| Resource | Candidate Vulkan format | Bytes per pixel | Data |
| --- | --- | ---: | --- |
| Depth | `D32_SFLOAT` | 4 | Sampled reversed-Z depth |
| Base | `R8G8B8A8_SRGB` | 4 | Base color in RGB and linear material occlusion in alpha |
| Normal | `R16G16_SNORM` | 4 | Octahedrally encoded world-space shading normal |
| Surface | `R8G8B8A8_UNORM` | 4 | Perceptual roughness, metallic, model-specific scalar, exact byte-sized shading class |
| Velocity | `R16G16_SFLOAT` | 4 | Current-to-previous unjittered UV displacement |

Write the shading class as a normalized byte and recover it using a rounded, unfiltered texel load. Keep material and object IDs in a separate visibility or picking resource. Reconstruct geometric normals from geometry or depth where needed. Accumulate emissive radiance into the HDR lighting buffer using the material resolve or a separate emissive pass. Evaluate additional attachments for special material classes only where the frame needs them.

**Memory estimate.** At 2560 × 1440 the five resources above require 70.31 MiB per live single-sample set, or 281.25 MiB at 4× MSAA before resolves. Two independent single-sample sets require 140.63 MiB. These estimates exclude HDR, visibility IDs, histories, mip chains, padding and compression. Keep 4× MSAA on the current forward path for comparison. For deferred MSAA, evaluate sample-aware handling at material and depth boundaries before adopting it.

**Compatibility and validation.** A candidate two-word visibility ID adds 8 bytes per pixel, or 28.125 MiB at 2560 × 1440. If the IDs and all five resources above are live together, the single-sample subtotal is 98.44 MiB before allocator overhead. Compare against conventional direct G-buffer writes on identical Sponza cameras. Measure material cost, bandwidth, silhouette stability and overdraw. Inspect thin grilles, masked edges, mirrored UVs, moving instances and streamed cluster transitions. Use the results to decide where to retain a direct writer. See [Burns and Hunt, The Visibility Buffer](https://jcgt.org/published/0002/02/04/).

**Depth convention.** Propose floating-point reversed Z with near at 1, distant depth approaching 0, clear at 0 and a greater comparison. Use minimum reduction for the farthest occluder in a conservative reversed-Z pyramid. Define separate depth conventions for light projections and effect-specific depth filters. See [Visualizing Depth Precision](https://developer.nvidia.com/blog/visualizing-depth-precision/).

## 09 — Visual materials and programmable shading

**Approved scope.** Artists can stack physical layers and mix different surfaces across a mesh. Developers can supply their own scattering functions and light interactions without editing engine source. Physical models must conserve energy across layers. The scope includes anisotropy, subsurface scattering, transmission, thin-film interference and spectral effects.

### Proposed roles for the three references

| Reference | What Cosmic would use it for |
| --- | --- |
| [Epic's Substrate](https://dev.epicgames.com/documentation/en-us/unreal-engine/overview-of-substrate-materials-in-unreal-engine) | Study how artists compose scattering models and how the renderer budgets the number of scattering responses and bytes per pixel. Expose both costs in the editor. |
| [OpenPBR Surface](https://academysoftwarefoundation.github.io/OpenPBR/) | Offer a standard surface node with a metal or dielectric base, transmission, subsurface controls, coat and fuzz. Compare supported combinations against a pinned [reference implementation](https://github.com/adobe/openpbr-bsdf). |
| [MaterialX](https://materialx.org/Specification.html) | Exchange typed graphs with content tools. Publish a supported node list and version, including the mapping of [mix and layer operations](https://github.com/AcademySoftwareFoundation/MaterialX/blob/main/documents/Specification/MaterialX.PBRSpec.md). |

Keep the editable graph in a versioned Cosmic asset. Preserve texture references, color spaces, units and parameter connections through import and export. Identify unsupported nodes by name and location. A custom Slang module needs an explicit mapping before it can be exported as a portable MaterialX graph. Track compatibility per feature and version.

**Running material example.** [The water film](../Engine/Renderer/Film.slang) covers an adjustable fraction of the paving, with its own refractive index, absorption, microsurface and roughness. The path integrator samples both dry and wet responses. The [optional woven panels](../Samples/Renderer/Fabric.cpp) exercise binary opacity in geometry, transport and shadow passes. These are native shader implementations. A material graph compiler and visual editor remain proposals.

### How an artist builds wet stone

Use an optional material override on the existing Sponza FBX. Keep the original courtyard and arcade presets available for comparison. Start with the current base color, normal, roughness and metalness textures.

```text
dry     = StandardSurface(stone)
damp    = StandardSurface(dampStone)
wet     = Layer(top = waterFilm, base = damp)
surface = Mix(a = dry, b = wet, weight = wetCoverage)
```

**Layer** describes what light encounters in depth. Give the film its own normal, roughness, refractive index, thickness and absorption. Account for reflection at the interface, transmission to and from the stone, and internal reflections. At grazing angles a bright water reflection can obscure the underlying stone. The coated floor remains opaque. A freestanding pane of glass needs a transmitted ray and medium boundaries.

**Mix** describes how much area each surface covers. Zero selects dry stone, one selects the wet stack and intermediate weights combine their complete scattering responses. A smooth water highlight and broad stone reflection can coexist in one pixel. Keep this coverage independent of the opacity mask used for holes in geometry.

### Compilation and pass contracts

An artist edits a typed graph or changes values on an instance. A surface node produces a scattering description, often called a closure. Its bidirectional scattering distribution function (BSDF) describes reflection and transmission for a pair of directions. Slang modules can supply new models. Keep separate nodes for emission, participating media and subsurface transport between distinct surface points.

Compile the graph to one intermediate representation. Generate only the entry points and inputs needed by each pass. Use [Slang reflection](https://docs.shader-slang.org/en/latest/external/slang/docs/user-guide/09-reflection.html) for parameter layouts, hash dependencies, cache pipelines and retain the last valid graph during edits. Changing a value such as wet coverage updates instance data. Changing a static feature can trigger recompilation.

| Pass | Material contract |
| --- | --- |
| Depth, visibility and shadow | Consistent deformation, sidedness, opacity mask and cutoff |
| G-buffer or forward | Shading class, surface properties and any additional layer normals, anisotropy tangents and optical parameters |
| Direct lighting | Custom response to light direction, radiance, visibility and view direction, with a declared policy for applying attenuation and shadows exactly once |
| Surface capture | Effective diffuse reflectance through the coat, emission, normals and opacity. Exclude camera-dependent highlights and flag unsupported transport |
| Path tracing | Scattering evaluation, sampling, probability density, emission, medium boundaries and spatial scattering as applicable |
| Editor | Parameter types, ranges, previews, per-pass support, cost estimates and diagnostics linked to nodes |

**Real-time storage.** Keep the compact chapter 08 layout for ordinary metallic-roughness surfaces. The proposed byte-sized shading class selects a dispatch group independently of the persistent model ID. Classify tiles and allocate additional records only for pixels that need them. Benchmark this against a dedicated pass for complex stacks. Report peak bytes, allocation failures and GPU time. If a target cannot represent a graph, use a declared alternate route or issue a build diagnostic. Never silently merge layers to meet a budget.

**Transport policy for review.** Support skin, hair, cloth, water, unlit, toon and custom models alongside the standard surface. A toon material can control color bands and shadows directly and declare a separate physical response for indirect light. Require an explicit artist selection for any substitute. Record substitutions in captures and offer a strict reference mode that rejects them.

**Path integration.** For a continuous mixture, weight each component's scattering by its coverage and each probability density by its actual sampling probability. Handle discrete mirror and refraction events separately. Verify sampling against independent numerical integration. Compare coated fixtures against a reference that follows internal bounces. See PBRT on [BSDFs](https://www.pbr-book.org/4ed/Reflection_Models/BSDF_Representation) and [layered transport](https://www.pbr-book.org/4ed/Light_Transport_II_Volume_Rendering/Scattering_from_Layered_Materials).

**Spectral proposal.** Evaluate thin-film interference from film thickness, angle and wavelength-dependent refractive indices. Benchmark a precomputed RGB response in real time against [sampled wavelengths](https://www.pbr-book.org/4ed/Radiometry%2C_Spectra%2C_and_Color/Representing_Spectral_Distributions) in the reference path tracer. Record the illuminant, spectral input data, RGB reconstruction assumptions and conversion to chapter 18's working space. The scope of interactive spectral transport remains open.

### Acceptance tests

1. Capture Sponza cameras 1 and 3 at fixed exposure with wet coverage of 0, 0.5 and 1. Check both endpoints against separate materials. Freeze incident lighting and disable temporal filtering. At 0.5 the scene-linear surface radiance should equal the arithmetic mean of the endpoints within numerical uncertainty. Move the camera and verify that no moving highlight appears in the diffuse card data.
2. In a white furnace, a lossless opaque reflector under uniform unit radiance should return unit radiance at every view angle. Separately, illuminate a passive stack from one direction and integrate reflected and transmitted power over both hemispheres. Test normal and grazing incidence. Reject power above the incident amount beyond numerical uncertainty and check absorbing fixtures for expected attenuation.
3. Test a masked arch, coated metal, brushed metal with rotated tangents, skin, tinted glass of varying thickness, an iridescent film and a toon shader. Inspect camera, shadow, cache and path-traced results, including the reported limitations of each pass.
4. Round-trip a supported MaterialX graph and compare parameters, connections and rendered output. Export an unmapped custom node and verify the diagnostic. Break and repair a live graph with frames in flight.

## 10 — Lighting and scene units

**Current.** The [lighting implementation](Transport.md#scene-visibility) shares a solar disk, 22 local lamps and Kloppenheim image lighting across forward and deferred rendering. The deferred paths can trace area visibility in the full scene. The surface cache and path tracer account for sky occlusion, including meshes outside the camera frustum. The raster fallback uses an orthographic shadow map for the sun and unshadowed local sources.

**Proposed conventions.** Keep one meter per world unit, right-handed Y-up coordinates and cameras facing local negative Z. Define sun illuminance in lux, punctual luminous intensity in candela, total luminous flux in lumens and emitting-surface luminance in cd/m². Convert flux using the light's actual angular distribution. Store a consistent linear representation, document the photometric-to-renderer calibration and treat color temperature as an optional input alongside linear RGB.

Share light lists between deferred and forward passes. Assign local lights to view-space clusters, handle directional lights separately and expose cluster overflow. Use the HDR sky for both surface illumination and ray misses with a consistent orientation and intensity. Give the lamps bounded physical sources and prevent duplicate emission when sampling lights and emissive geometry.

**Test.** The [GPU photometry check](../Tests/CompareLighting.cmake) measures quarter irradiance on facing gray cards at successive doublings of distance, a finite cutoff, sky normalization and a one-stop exposure change. Move the entire palace and its lights together. Lighting should remain consistent. See [Olsson et al., clustered shading](https://highperformancegraphics.org/previous/www_2012/media/Papers/HPG2012_Papers_Olsson.pdf).

## 11 — Shadow rendering

**Current.** The sun and casters both invalidate the fitted shadow map. Optional ray visibility supports soft area shadows on the sun and local lights. The shadow map, hardware traversal and software traversal use the same material cutoff. [Moving shadows](Transport.md#moving-shadows) allocate additional disk rays using prior visibility. Visibility filtering and both temporal reconstruction paths account for solar travel and animated casters.

**Proposal.** Target virtual shadow maps with directional clipmaps, local-light projections, feedback, physical page pools, page reuse and bounded redraw work. Mark pages touched by old and new caster bounds. Include animated deformation and masked material edits. Use optional ray-traced visibility for contact detail and area light penumbrae.

Move a blocker outside the camera frustum. Its shadow must move on the visible paving. Display missing pages, page age and redraw counts alongside timing. See [virtual shadow map caching and invalidation](https://dev.epicgames.com/documentation/en-us/unreal-engine/virtual-shadow-maps-in-unreal-engine).

## 12 — Ground Truth Ambient Occlusion

**Current implementation.** [Full-resolution GTAO](Renderer.md#hierarchical-depth-and-gtao) runs on the visibility and conventional G-buffer paths. Both use a two-channel depth pyramid, 18 horizon samples per pixel, an edge-aware spatial filter and optional temporal reprojection. Visibility modulates the diffuse term in the environment fallback and guides edge filtering in the GI denoiser. The forward reference retains its previous contact filter. The [reference test](../Tests/AmbientReference.cpp) measures three Sponza regions against a CPU triangle hierarchy. Bent normals and multi-bounce compensation in the fallback remain open.

**Proposed sequence.**

1. Preserve sampleable depth and normals. Reconstruct linear view depth and build an edge-aware mip chain for the AO radius. Use an explicit policy for multisample surface selection.
2. Search both horizons of each angular slice, project the normal into the slice and integrate cosine-weighted visibility. Express radius and falloff in meters. Evaluate thin-geometry heuristics against a ray reference.
3. Output scalar visibility, edge confidence and optional bent normals. Use a depth- and normal-aware spatial filter. Test full-resolution three-slice, six-sample-per-slice evaluation as an initial experiment.
4. Reproject using motion, depth and normals. Reject disoccluded and invalid history. Compare dedicated temporal accumulation against reconstruction-only filtering to avoid an excessively slow response.
5. Apply visibility to unresolved near-field diffuse illumination. Account for overlap with material AO and GI. Evaluate albedo-aware multi-bounce compensation only for missing transport. Handle specular occlusion separately. Preserve direct illumination and emission.

**Test.** Compare AO-only output at the column bases, railings and lantern brackets against cosine-weighted ray-traced visibility at the same radius. Report error and frame time by preset. Check silhouettes in motion. Screen-space GTAO remains limited to available depth. See the [original GTAO paper](https://research.activision.com/publications/archives/practical-real-time-strategies-for-accurate-indirect-occlusion) and [Intel XeGTAO](https://github.com/GameTechDev/XeGTAO).

## 13 — Surface-cache global illumination

**Current.** [Sparse, layered orthographic cards](../Engine/Assets/SurfaceAtlas.cpp) address the FBX by primitive, projection axis, page and sample. The GPU captures the material and direct light in world space, then updates indirect outgoing radiance from the previous iteration. Diffuse and glossy final gather evaluates ray hits at full resolution and filters them with history, moments and edge-aware wavelets. [Local recapture](Transport.md#local-recapture) tracks rigid and deformable edits. The [solar clock](Transport.md#solar-clock) can refresh directional visibility while retaining stationary receivers and their lamp data. [Storage](Transport.md#instance-storage) has a bounded resident set. Demand paging is still open.

**Approved direction.** Dynamic diffuse light transport should support moving illumination and off-screen contributors. **Proposed representation.** Automatically generate oriented surface captures, called cards, with a paged atlas. A card provides shading data at a surface hit. The tracing backend determines what a ray actually hits.

### Import and coverage

Sample each mesh surface, cluster samples using orientation, planarity and visibility, then fit capture bounds. Split concave clusters until they meet a measured coverage and error target. Preserve per-instance attribution for materials, transforms and lighting. The current FBX inspection found a second UV set on 113 of 114 rendered mesh nodes. Validate overlap and distortion for diagnostic use. Automatic coverage must work with a single texture UV set.

### Runtime data and updates

| Data | Ownership and update policy |
| --- | --- |
| Card bounds, projection, mesh and instance references | Reuse mesh-local descriptions and transform for each instance |
| Surface properties | Capture depth, normals, diffuse reflectance, opacity and emission with material revisions |
| Direct lighting | Re-evaluate pages affected by light, sky, visibility or caster changes |
| Indirect irradiance | Gather incident diffuse light from previous lighting state, track confidence, filter compatible samples |
| Outgoing diffuse radiance | Combine emission and reflected direct and indirect diffuse energy for subsequent hits |
| Residency and validity | Track physical page, generation, footprint, age, confidence and pending updates |

Prioritize newly visible surfaces, high lighting changes and frequently sampled off-screen contributors. Retain a coarse representation while finer pages stream. Validate hit position, depth and orientation before interpolating cards. Fall back to direct hit evaluation or a lower-confidence coarser estimate when data is missing. Count and visualize every fallback.

### Transport and final gather

Use separate read and write versions for iterative diffuse transport. Combine emission, directly reflected light and the previous iteration's reflected indirect contribution. Apply reflectance at each bounce exactly once. Use explicit light sampling for small, bright sources. Bound history and invalidate changed lighting to prevent runaway energy and stale shadows.

Distribute adaptive screen probes using depth, normals and material discontinuities. Trace short paths for local detail and consult a cascaded world-space radiance field for more distant illumination. Interpolate using visibility and confidence. Recover full-resolution indirect lighting with edge-aware reconstruction and temporal rejection. Keep the world-space probe field, per-view gather and surface data independently inspectable.

**Test.** Turn the sun off, change a wall's color, move a door and rotate the camera until the lit paving leaves the frame. Measure where light changes, how long it takes to settle and whether occluded rooms leak. Compare diffuse-only output against a path-traced image at fixed exposure. Inspect coverage, page churn, trace misses and lighting age.

[The Lumen engineering presentation](https://advances.realtimerendering.com/s2022/SIGGRAPH2022-Advances-Lumen-Wright%20et%20al.pdf) and [Epic's coverage documentation](https://dev.epicgames.com/documentation/en-us/unreal-engine/lumen-technical-details-in-unreal-engine) motivate the card approach. [EA's surfel work](https://advances.realtimerendering.com/s2021/) and [visibility-aware irradiance probes](https://research.nvidia.com/publication/2019-05_dynamic-diffuse-global-illumination-ray-traced-irradiance-fields) provide comparison points.

## 14 — Hardware and software tracing

**Current.** Hardware inline queries and a [software triangle hierarchy](Transport.md#software-traversal) share the scene, ray hit record, visibility masks and integrators. The independent CPU reference and forced software runs on an RT-capable GPU cover the first half of the backend test below. A physical non-RT device remains untested.

**Approved scope.** Both hardware and software traversal must support path tracing. The proposed interface returns instance, primitive, barycentrics, distance, orientation, material and confidence where applicable. Keep approximate hits explicitly marked. Support distinct visibility, diffuse and glossy queries.

- **Hardware.** Build bottom-level acceleration structures for compatible geometry and top-level instances for the world. Track geometry changes separately from transform updates. Compare inline ray queries and ray-tracing pipelines using actual scene workloads.
- **Software path tracing.** Build a bounding volume hierarchy over triangles and a second hierarchy over instances. Traverse both in Vulkan compute shaders without hardware ray-tracing features. Support closest-hit and shadow queries, masked surfaces, instance transforms and material lookup. Refit or rebuild changed geometry and report traversal overflow explicitly.
- **Approximate GI queries.** Evaluate mesh distance fields plus cascaded world distance fields for scalable diffuse GI. Test thin walls, nonuniform transforms, open meshes and moving objects. Distance-field hits may lack triangle attributes and need a surface lookup. Reference paths always use triangle intersections.
- **Screen traces.** Use optional short-range screen traces to capture detail. Continue uncertain hits and misses in world space. Keep a world-only mode for checking camera dependence.

**Backend test.** On the development GPU, create a device with hardware RT features disabled and render the same deterministic ray set through software traversal. Compare both backends with a CPU triangle reference for hits, distances, orientations and masked coverage. Define tolerance for shared edges and floating-point differences. Repeat on a physical non-RT device. Record memory, build and update time, traversal cost and image error. See [Vulkan ray queries](https://docs.vulkan.org/refpages/latest/refpages/source/VK_KHR_ray_query.html).

## 15 — Reflections and transparency

**Current.** The gather traces rough specular paths through the world. [Water films](Transport.md#water-over-stone) add a sharp coat and matching virtual-image reprojection. [Window glass](Transport.md#window-glass) supports stacked interfaces, absorption and reflection. Visibility and transport share the [foliage](Transport.md#foliage-and-flowers) and [textile](Transport.md#textile-reflection-and-transmission) cutouts.

Route rough reflection energy through filtered environment lighting and appropriate radiance caches. Trace sharper reflections with screen-space and world-space rays. Evaluate direction-dependent glossy response at the hit when required. Provide reflection probes for lower budgets.

Use clustered forward rendering for glass, water and translucent effects. Define layer ordering, thickness, refraction, absorption, motion and how the material behaves in shadows and traced paths. Test a moving object reflected in a window after it leaves the camera view. Use a separate fixture for stacked glass and a roughness sweep.

## 16 — Atmosphere and volumetrics

**Current.** [Physical daylight](Transport.md#atmospheric-daylight) includes transmittance, approximate multiple scattering, a dynamic sky view, diffuse harmonics and filtered reflections. The imported panorama remains the default. [Cloud transport](Transport.md#moving-sunlight-and-clouds) supports simultaneous solar motion and advection. A full integration path checks the temporal approximation. [Camera-aligned fog](../Engine/Renderer/Volumetric.slang) integrates a bounded height medium, direct visibility and sky lighting. A world-space probe volume supplies scattering on secondary paths. A separate stochastic reference integrates free flights. The grid and histories reset on incompatible changes.

Use a shared sun and sky model with transmittance and scattering lookup tables. Support an authored environment alternative. Integrate fog in a camera-aligned 3D grid using local density, light visibility and phase functions. Carry both accumulated scattering and transmittance into composition. Place volumetric clouds and their shadowing under the same lighting controls. Invalidate histories on fast light changes.

Test shafts in the arcade, silhouettes against the sky and transitions between clear and dense air. Inspect temporal trails after a lamp switches off. References include [Hillaire's atmosphere model](https://diglib.eg.org/items/8a3e5350-18b3-46bd-9274-3add5af88c75) and [volumetric fog](https://dev.epicgames.com/documentation/en-us/unreal-engine/volumetric-fog-in-unreal-engine?lang=en-US).

## 17 — Temporal reconstruction

**Current.** [Temporal AA](../Engine/Renderer/TemporalAA.slang) uses centered jitter, reprojection, depth checks and bounded history. A stationary camera and unchanged scene can integrate linear subpixel radiance directly. The [lighting filter](../Engine/Renderer/LightFilter.slang) tracks moments and rejects invalid geometry, with dedicated reprojection for glossy paths. [Temporal upscaling](Transport.md#temporal-upscaling) supports 50–100% input dimensions with a full-size history, adaptive sample weights and jitter-aware velocity. The tests compare moving and stationary views to supersampled images and check camera cuts, odd extents and recovered solar energy. [Skinned plants and cloth](Deformation.md) use the previous pose for reprojection. The temporal filters respond to moving penumbras. When a streamed decal changes resolution, a depth-tested age mask can shorten color history locally. Other reactive transparency, including independent blended motion, remains open.

Track current and previous unjittered transforms, camera jitter, image extent, exposure and history generation per view. Define velocity as previous UV minus current UV. Apply jitter offsets exactly once. Include skinned motion, procedural deformation, newly spawned objects and reactive transparency.

Reject stale samples on depth and normal disagreement. Clamp history against a local color distribution, account for exposure changes, reset on cuts and handle resolution changes deliberately. Keep separate confidence for AO, GI, reflection and color histories. Compare native TAA and temporal upscaling. Investigate DLSS, FSR and XeSS behind a common input contract.

**Test.** Record a repeatable camera path crossing pillar edges, fine grilles and emissive lamps. Check flicker, ghosting, thin geometry, cuts, split views and resizing. Inspect raw motion vectors and rejection masks. See [Epic's temporal reconstruction discussion](https://dev.epicgames.com/documentation/en-us/unreal-engine/temporal-super-resolution-in-unreal-engine).

## 18 — Color science, ACES and AgX

**Current.** The SDR swapchain offers [ACES 2.0, AgX, filmic and neutral](Renderer.md#display-reference). ACES 2.0 is the sandbox default after a fixed-exposure comparison of the courtyard. AgX lifts the shaded stone at the same camera setting. Both use tetrahedrally interpolated tables baked with Blender 5.2 and OCIO 2.5.0. The [GPU chart test](../Tests/CompareDisplay.cmake) compares 512 captured patches per view with independent OCIO outputs. The [fitted filmic curve](https://knarkowicz.wordpress.com/2016/01/06/aces-filmic-tone-mapping-curve/) remains available for comparisons.

**Working space.** Use scene-linear Rec.709 primaries with D65 white. Decode color inputs correctly and preserve linear data for normals, roughness and masks. Convert primaries and white points at defined boundaries. Keep exposure, optics and grading independent of the output view.

| Display choice | Reference and acceptance |
| --- | --- |
| ACES 2.0 | Match the Academy/OCIO output transform for a named display and peak luminance, including tone scale, chroma and gamut processing |
| AgX | Pin a Blender OCIO configuration, LUTs, display and contrast look. Compare neutral and saturated ramps against that exact view |
| Neutral and diagnostics | Include neutral presentation, raw scene-linear export, clipping and false-color exposure views |

Use OpenColorIO as the numerical reference. Assess generated GPU code or shaper and 3D LUT evaluation against reference pixel values across the HDR range. Document interpolation and out-of-domain handling. Apply the display transfer function once, including when a swapchain encodes sRGB automatically. Validate SDR first and add HDR10 with display metadata, peak luminance and UI paper white on a suitable display.

See [ACES 2 rendering](https://docs.acescentral.com/system-components/output-transforms/technical-details/rendering-overview/), [Blender's color configuration](https://github.com/blender/blender/blob/main/release/datafiles/colormanagement/config.ocio) and [OpenColorIO ACES support](https://opencolorio.readthedocs.io/en/latest/releases/ocio_2_5.html).

## 19 — Camera and post-processing

**Current.** The renderer pre-exposes linear radiance with EV100 and manual compensation. An optional [bilateral exposure grid](Transport.md#local-exposure) preserves local detail across large light ratios. Optional [histogram metering](../Engine/Renderer/Metering.slang) supports trimmed percentiles, a center weight, exposure limits, asymmetric adaptation and camera cuts. [Optics](../Engine/Renderer/Optics.slang) performs multiscale bloom, white balance, vignette and detail recovery before the output transform. The [photographic camera](Transport.md#photographic-camera) shares iris shape, aperture, focal length, focus distance and exposure controls across raster and path tracing. The [shutter](Transport.md#shutter-and-exposure-time) integrates a centered exposure from jitter-corrected camera and instance velocities in deferred rendering. The path tracer samples camera time against static geometry. Raw EXR includes depth of field and shutter motion before metering and post-processing.

**Proposal.** Add moving geometry to the time-sampled path reference. Lock exposure for regression captures.

Evaluate depth of field, motion blur, multiscale bloom, lens effects, white balance and creative grading in explicitly defined spaces. Preserve unclipped scene-linear capture before display conversion. Composite the UI in an appropriate display-referred space. Confirm that editor text stays stable as camera exposure changes.

## 20 — Runtime path tracing

**Current.** [The progressive integrator](../Engine/Renderer/Standard/Reference.slang) runs on either ray backend, switches at runtime, samples the sun, local sources and sky, and exports floating-point linear RGB. [The implementation guide](Transport.md) lists the current approximations. The two profiles below describe additional targets.

**Approved scope.** Path tracing is a game-facing mode with software support on non-RT hardware. Select the traversal backend independently of the operating profile. Both backends must support progressive reference rendering. The interactive profile has a separate performance target.

| Profile | Behavior |
| --- | --- |
| Interactive | Respect a configurable frame budget. Reuse valid history, denoise with auxiliary geometry data and handle moving geometry, lights and cameras. Expose sample count, bounce settings and timing. |
| Reference | Accumulate independent samples for a fixed scene. Export linear HDR and separate direct, indirect, diffuse, specular and emission contributions. Save the raw estimate before any optional denoising. |

**Proposed offline workflow.** Freeze a scene snapshot, choose resolution, sample target and seed, and dispatch bounded batches of work. Allow cancellation between batches and show progress. Preserve accumulation across pauses only when scene, material, camera and integrator revisions match. Include backend, sample count, seed and any material substitutions in the capture metadata.

Use shared geometry, lighting, environment and material evaluation. Implement direct light sampling, BSDF sampling, multiple importance sampling, emissive geometry, transmission and Russian roulette with documented probability weights. Reference transport traces the geometry independently of screen traces, GTAO and the real-time GI cache. Supply deterministic seeds and a convergence estimate from independent sample batches. Track biases from sample clamping, path truncation and filtering.

**Test.** Check diffuse energy conservation under uniform illumination, direct light falloff, glass transport, emissive-panel sampling and a colored diffuse box. Compare the Sponza views using matching cameras, geometry, material responses, lights and exposure. Switch modes during a running scene and verify that the game continues and histories reset. See [PBRT's path integration treatment](https://www.pbr-book.org/4ed/Light_Transport_I_Surface_Reflection/A_Better_Path_Tracer).

## 21 — Virtual texturing and streaming

**Current implementation.** [Material streaming](TextureStreaming.md) keeps a permanent low-resolution pair, an optional pool beginning at mip 1 and a full pool. It combines GPU visibility feedback with game priorities across cameras. Pinned cutouts preserve exact coverage. BC7 can publish an early preview and reuse its mip chain when the full pair arrives. Changes invalidate individual receivers and their temporal history. The unit of allocation is still the array layer.

**Page-based target.** Build tiled mip chains with filter borders, per-format page pools, compact page tables and guaranteed low-resolution residency. Combine camera feedback with requests from shadow masks, surface captures, reflected views and path tracing. Account for residency changes in temporal confidence. Define budgets for source textures, geometry, surfaces, shadows and tracing structures separately, with a global memory limit.

Test a fast transition from the courtyard to a close-up stone carving. Record time to sharp detail, pending upload bytes, fallback level, eviction rate and frame spikes. Verify that missing pages do not become black samples or invalid descriptors. See [streaming virtual texturing](https://dev.epicgames.com/documentation/unreal-engine/streaming-virtual-texturing-in-unreal-engine?lang=en-US).

## 22 — Performance, image quality and debugging

**Current baseline.** The Windows test suite includes GPU comparisons against independent CPU intersections, ambient visibility, source photometry, reference integration, free-flight attenuation, water film quadrature, mask projection, meter statistics and lens response. The camera track reports GPU pass timings and separates cuts from steady frames. Results on one RTX 5070 Ti do not establish the performance of other hardware tiers.

| Fixture | What to inspect | Evidence to collect |
| --- | --- | --- |
| Sponza 1, courtyard | Sun, bright sky, off-screen bounce and contact detail | Direct, indirect and AO captures, fixed exposure, linear error against a converged reference |
| Sponza 2, upper gallery | Cluster selection, shadow pages and disocclusion | Page residency, indirect counts, depth pyramid and a moving-camera recording |
| Sponza 3, arcade | Emissive lamps, reflected light and shadowed stone | Emission isolation, temporal rejection and light-switch convergence |
| Orrery | Animated transforms, fine edges and specular response | Velocity vectors, jittered sequence and comparison with forward MSAA |
| Same Sponza scene through both tracing backends | Triangle hit agreement and converged light transport | Fixed ray set, linear HDR comparison, variance, render time and peak memory on RT and non-RT devices |
| Developer-authored pipeline and shading model | Custom light response, pass replacement and independent view state | Equivalent Sponza captures from C++, C# and visual graphs, validation errors and recovery after a failed edit |
| Layered Sponza material override | Wet coverage, film highlights, diffuse card response and storage cost | Chapter 09 endpoint and midpoint comparisons, bytes per pixel and GPU time |
| Controlled test fixtures | Color chart, diffuse box, moving blocker, glass, thin cards, roughness ramp, white furnace | Numerical checks with known inputs and repeatable expected behavior |

Attach GPU timestamps and debug markers to graph passes. Track CPU extraction, submission, device memory, transient peak, streaming stalls, shader compilation, ray counts and cache hit rates. Report frame-time median, 95th and 99th percentiles over a fixed recorded path. Track cold start separately from steady state. Record device and driver, build revision, content hash, resolution, settings, seed and warm-up duration.

Compare raw linear images for energy error and display-referred images for appearance. Use video sequences to catch temporal problems. Set regression tolerances from repeated runs on each test platform. An improvement to a screenshot alone cannot establish motion quality or performance.

## 23 — Custom render pipelines and editor integration

**Approved scope.** Developers can add passes, replace built-in passes or supply an entire render pipeline without changing engine source. Cosmic will support three authoring methods.

| Authoring method | What developers can do |
| --- | --- |
| Native C++ | Register pass implementations, extend rendering features and assemble complete pipelines through public interfaces. |
| C# scripting | Select a pipeline per view, declare passes and dependencies, configure resources and choose features based on camera or quality settings. |
| Visual render graph editor | Build and save pipelines by connecting typed pass nodes, adjust settings and preview intermediate outputs. |

The visual material editor in chapter 09 defines how a surface responds to light. The visual render graph editor defines how passes produce a frame. For example, a material graph defines a toon lighting ramp. A render graph places an outline pass after lighting and before the display transform.

**Proposed division of responsibility.**

| Layer | Responsibilities |
| --- | --- |
| Shared pass registry | Publish stable pass IDs, typed resource inputs and outputs, parameter defaults, capability requirements and version information to all three authoring methods |
| Native C++ render graph and Vulkan backend | Validate declarations, allocate resources, schedule work, record and submit commands, synchronize queues and retire resources |
| Slang shaders and material modules | Implement GPU work, declare bindings and provide per-pass shading functions |
| Editor | Save graph assets, expose pass settings, map diagnostics back to nodes or source locations and inspect the compiled frame |

**Mixed workflow.** A C++ extension registers an outline pass implemented in Slang. An artist connects scene color, depth and normals to that pass in a visual graph. A C# script selects the graph for the game camera and adjusts outline width. The scene editor can continue to use the built-in pipeline. Export the graph with its pass and shader dependencies so the game can run without the editor.

The project receives a view, a scene snapshot and an output target. It declares the outputs it supports, including color space, depth convention and any motion or picking data. The graph validates the dependencies of enabled features. A replacement pass must satisfy its downstream consumers or replace those consumers too. Allow pipelines to omit unused features. Keep the last valid pipeline active if compilation fails.

**Acceptance tests**

1. Assemble the same Sponza outline pipeline in C++, C# and the visual editor using public interfaces. Lock camera, exposure, jitter and pass settings. Compare declared dependencies, intermediate buffers and final captures within documented tolerances.
2. Save, reopen and export the mixed workflow above. Verify that the standalone game runs the saved pipeline and that the C# parameter changes affect only the intended view.
3. Disconnect the normal input and verify that the diagnostic identifies the pass, input and source node. Keep the last valid pipeline running. Restore the connection and verify that unrelated view histories remain valid.

Expose a frame graph inspector, pass timings, shader diagnostics, geometry residency, surface coverage, ray hits, invalidated lighting, temporal confidence and color-space previews. Store camera bookmarks and comparison settings with the project. Test two editor viewports at different resolutions, switching one to path tracing while the other continues in real time.

## 24 — Proposed delivery sequence

Pass each checkpoint using reproducible evidence. The sequence expresses dependencies and does not commit to release dates.

| Stage | Work | Exit evidence |
| --- | --- | --- |
| 1 | Native graph, shared pass descriptions, C++ extension API, profiling, lifetimes and capture | Existing scenes survive resize and capture. A C++ project replaces a pass with clean validation and recovers from a failed replacement |
| 2 | Versioned mesh cache, instances, materials and GPU scene | Move, duplicate and delete one object. No stale GPU references or unnecessary world rebuild |
| 3 | Primary visibility-buffer path, material graph compiler, layered resolve, shared G-buffer and forward transparency | Verify hit identity and gradients, inspect wet stone storage and benchmark against direct G-buffer writes |
| 4 | Physical lights, visual material editor, material interchange, custom light interaction, C# pipeline scripting, visual render graph editor, sky, dynamic shadows, exposure and display transforms | Material round-trip and diagnostics, equivalent toon captures from all three authoring methods, standalone graph export, calibrated patch and matched ACES and AgX outputs |
| 5 | Motion, temporal infrastructure and GTAO | AO reference comparison, stable moving camera and unaffected direct and emissive channels |
| 6 | Selectable runtime path tracing, layered transport, hardware acceleration and software triangle traversal | White furnace and coated material comparisons, converged images from both backends, offline rendering on non-RT hardware, runtime mode switch and capability reporting |
| 7 | Automatic cards, paged surface data and diffuse transport | Coverage visualization, off-screen color bleed, dynamic invalidation and multi-bounce convergence |
| 8 | Adaptive gather, software GI acceleration, reflections and transparency | Cross-backend comparisons, fallback tests, off-screen reflection and glass fixtures |
| 9 | Virtualized geometry, texture streaming and shadow pages | Bounded memory during camera cuts, stable silhouettes and no missing coverage |
| 10 | Atmosphere, optics, reconstruction and scalability | Full camera-path performance and image comparisons on multiple GPU tiers |

Prototype the cluster asset format and visibility-buffer resolve during stages 2 and 3. Begin material previews and diagnostics with the first shader contract. Build the reference path tracer before tuning GI against it. Include a realistic production-scale scene in streaming tests beyond Sponza.

## 25 — Research index and open decisions

The relevant sources are linked beside the designs they inform. Use this index for the next review.

| Research question | Starting points |
| --- | --- |
| How should passes and GPU commands synchronize? | [Khronos synchronization](https://docs.vulkan.org/guide/latest/synchronization_examples.html) and [Epic render graphs](https://dev.epicgames.com/documentation/en-us/unreal-engine/render-dependency-graph-in-unreal-engine) |
| How should virtualized triangles reach materials? | [Visibility buffers](https://jcgt.org/published/0002/02/04/) and [cluster hierarchies](https://advances.realtimerendering.com/s2021/Karis_Nanite_SIGGRAPH_Advances_2021_final.pdf) |
| How should materials compose and travel between tools? | [Substrate](https://dev.epicgames.com/documentation/en-us/unreal-engine/overview-of-substrate-materials-in-unreal-engine), [OpenPBR](https://academysoftwarefoundation.github.io/OpenPBR/) and [MaterialX](https://materialx.org/Specification.html) |
| Which visibility belongs in GTAO and GI? | [GTAO](https://research.activision.com/publications/archives/practical-real-time-strategies-for-accurate-indirect-occlusion), [XeGTAO](https://github.com/GameTechDev/XeGTAO) and [Lumen](https://advances.realtimerendering.com/s2022/SIGGRAPH2022-Advances-Lumen-Wright%20et%20al.pdf) |
| How should we validate lighting and color? | [PBRT](https://www.pbr-book.org/4ed/Light_Transport_I_Surface_Reflection/A_Better_Path_Tracer), [Academy output rendering](https://docs.acescentral.com/system-components/output-transforms/technical-details/rendering-overview/) and [Blender OCIO](https://github.com/blender/blender/blob/main/release/datafiles/colormanagement/config.ocio) |

**Open decisions, in review order**

1. Should a path-traceable project accept an explicit fallback for a raster-only material, or require a dedicated transport implementation for each model?
2. Which OpenPBR features and MaterialX nodes should the first interoperability tests cover?
3. Which effects justify sampled wavelengths in interactive rendering after comparison with the spectral reference?
4. Where does a direct G-buffer compatibility path justify its maintenance cost? Use the chapter 08 benchmark to decide.
5. Which physical non-RT device should set our portable raster target and offline path-tracing test budget?
6. Should the sandbox's ACES 2.0 default also apply to new game projects?
