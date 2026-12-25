# Wind and cloth on a placed mesh

Select a mesh in an editable library project. Open **Inspector → Wind and cloth → Configure**. The settings belong to that placement. A different placement of the same model can remain rigid, use a different direction, or simulate a separate sheet. Apply commits one undoable edit. Save the scene and press Play. For older gallery catalogs, create an editable copy first.

## Choosing anchors and forces

- The local axis points from the pinned edge to the free edge. A tree with its roots at the lowest local Y uses (0, 1, 0). A curtain hanging from the highest Y uses (0, −1, 0). A flag fixed along its left edge can use (1, 0, 0). The fixed fraction covers part of that span. Zero selects the minimum. Enter −1 and a list of vertex numbers for explicit pins alone.
- Pins are zero-based vertex IDs in the **imported mesh**. Replacing the mesh ID removes settings for the old topology. Verify pins after an art change that reorders vertices. Cloth joins coincident positions by default to close UV and material seams. Disable welding when sheets meet but are separate. Split nonmanifold edges and remove duplicate or degenerate triangles before simulation.
- Wind is a world velocity in meters per second. The scene wind option adds the environment's X and Z velocities. Gust fraction modulates amplitude, frequency sets cycles per second and wavelength sets spacing in meters. Object rotation and nonuniform scale do not rotate the wind. There is no implicit wall or shelter.
- **Wind** bends vertices along the air velocity. Flexibility sets displacement per unit of wind speed. The exponent controls how much the effect grows toward the tip. Use cloth for a physical membrane.
- **Cloth** integrates a triangular surface at 240 Hz. It uses mass per area, tensile stiffness, signed rest folds, damping, gravity and two-sided aerodynamic pressure. A contact plane keeps particles on the side where the dot product of position and unit normal is at least the offset. Sphere contacts keep particles outside the radius. Contacts are explicit world geometry. They do not generate rigid-body impulses or self-collision.

## Authoring from C#

```csharp
var flag = new MeshMotion
{
    Kind = MeshMotionKind.Cloth,
    Axis = Vector3.UnitX,
    Wind = new Vector3(2, 0, 3),
    Gust = .2f,
    SceneWind = true,
    Contacts = [FabricContact.Plane(Vector3.UnitY, .05f)]
};
project.SetMeshMotion(project.State.Revision, objectId, flag);
```

Use `Project.ReadMeshMotion` to inspect the saved component. Pass `null` to remove it. Attach motion to a rigid mesh, including a separate prop in a character scene. Skin and direct vertex streams cannot own the same primitive. Visual motion follows the local play clock. The authored pose stays at rest and does not change rigid collision or saved transforms. A new play session or a restored level begins with a fresh cloth simulation.

Scenes and prefabs with these settings use at least formats 6 and 3. Export derives private vertex reservations from each scene and its script pool capacities. A game with motion records the maximum concurrent demand per mesh in build format 8. Separate levels reuse slots. Each pose has its own bounds and render history. Section splits keep the original triangle, material and UV ordering. GPU and contiguous upload budgets still apply.

## Courtyard example

The same indexed mesh drives the visible surface, depth, shadow casters, ray intersections, global illumination and motion vectors. Try the close view first. The sun catches the raised folds and passes through the cutouts onto the masonry.

```powershell
$sample = ".\out\Build\win-x64\Desktop\Release\CosmicSandbox.exe"
& $sample --fabric both --breeze 3.8 2.3 --quality high --meter auto --fog .003 --eye 5.2 4.12 -.53 --target 3.92 4.49 -2.37 --fov 64
& $sample --fabric both --breeze 3.8 2.3 --fps 30 --frames 53 --meter auto --fog .003 --eye 1.94 2.4 -.5 --target 2.16 7.5 0 --fov 55 --capture out/canopy.png
& $sample --fabric both --breeze 3.8 2.3 --fps 30 --frames 180 --shutter-angle 180 --meter auto --tour --sequence out/brocade
```

`--breeze X Z` gives the horizontal courtyard wind in world meters per second. The accepted magnitude is at most 12 m/s. A zero breeze keeps the original meshes and instancing. `--wind X Z` independently sets cloud advection at altitude. Press Space to pause. `--scene-time 1.5` holds the scene at 1.5 seconds while moving the camera or accumulating a reference image. The first automated frame is at zero seconds unless `--at` sets the starting time. The 31st frame at 30 Hz is at one second.

## Supplying a pose

1. Build a [DeformationLayout](../Engine/Renderer/Deformation.hpp) from the renderer's vertices, absolute indices, primitive table and selected primitive numbers. A selected primitive needs its own contiguous span of vertices. A mesh can contain both deforming and rigid primitives. Instances of the same mesh share a pose. Give independent actors their own deforming streams.
2. Keep the same `shared_ptr<const DeformationLayout>` in `Geometry::deformation` and the last argument to the [RenderScene](../Engine/Renderer/RenderScene.hpp) constructor. The renderer verifies the original streams at creation. The scene verifies the ranges and initial bounds.
3. For direct deformation, supply a local position and nonzero shading normal for every vertex in the selected span. The order matches `layout->rest(primitive)`. Index values, triangle IDs, topology and both UV sets stay fixed. `resetDeformation` restores the bind pose.

```cpp
auto bind = layout->rest(primitive);
std::vector<cosmic::DeformedVertex> pose(bind.size());
for (size_t i = 0; i < bind.size(); ++i)
    pose[i] = {positions[i], normals[i]};
scene.setDeformation(primitive, pose);
renderer.render(view, scene);
```

Several sections can share one [pose update](../Engine/Renderer/Pose.cpp). Each entry names a distinct primitive and borrows its data for the duration of the call. A primitive with no data returns to its bind pose. Streams can include overlapping spans of the current joint palette. The update reads all of them from the same starting pose.

```cpp
cosmic::WorkBatch workers(6);  // Reuse across frames.
const cosmic::PoseUpdate edits[]{
    {cloth, std::span<const cosmic::DeformedVertex>(vertices)},
    {skeleton, std::span<const cosmic::SkinTransform>(joints)},
    {resetPrimitive}
};
scene.setPose(edits, &workers);
```

Omit the worker argument for a serial update. Both paths validate every stream and the resulting world bounds before publishing anything. One changed batch advances the pose revision once. All changed primitives share it. A duplicate primitive, an invalid transform or an overflowing world bound rejects the entire edit.

The scene accepts the same checks for individual submissions. It recomputes the primitive, mesh and every live instance bound in world space. Stationary submissions leave the pose revision alone. The light-source revision advances when an emitting surface changes. [EmitterGeometry](../Engine/Renderer/Emitters.cpp) then rebuilds the affected world-space triangles and flux distribution from the live positions.

### Skeletal animation

A [skin binding](../Engine/Renderer/Skinning.hpp) associates a selected primitive with a joint count and one to four influences per vertex. Order influences by local vertex index, including any holes inside the span between the smallest and largest referenced index. The layout copies the bindings. A selected primitive without a binding still accepts direct vertex updates, which lets a cloth solver and a skeleton share a frame.

```cpp
std::vector<cosmic::SkinWeights> weights;
for (const auto& v : boundVertices)
    weights.push_back(cosmic::SkinWeights::blend(v.joints, v.weights));
const uint32_t selected[]{primitive};
const cosmic::SkinBinding skins[]{{primitive, jointCount, weights}};
auto layout = std::make_shared<cosmic::DeformationLayout>(
    vertices, indices, primitives, selected, skins);
// Share layout between the scene and renderer as above.
std::vector<cosmic::SkinTransform> joints;
for (uint32_t j = 0; j < jointCount; ++j)
    joints.emplace_back(meshFromWorld * animatedWorld[j] * inverseBind[j]);
scene.setSkin(primitive, joints);
```

Here `inverseBind[j]` maps mesh bind coordinates into the joint's bind frame and `meshFromWorld` cancels the instance transform. The resulting matrices are identity at rest. See [Khronos on skinning and inverse binds](https://github.com/KhronosGroup/glTF-Tutorials/blob/main/gltfTutorial/gltfTutorial_020_Skins.md) for the matrix convention. The caller evaluates the animation hierarchy. This interface accepts affine matrices and does not require a particular animation file format.

- `SkinWeights::rigid(j)` attaches a vertex to one joint. `blend` normalizes nonnegative finite weights, quantizes their cumulative sum and drops zero contributions. Four 16-bit indices and four unsigned weights totaling 65,535 occupy 16 bytes. Each primitive can address 65,536 joints.
- Each joint stores three FP32 affine rows. The [compute shader](../Engine/Renderer/Skinning.slang) blends them before transforming the position. It applies the inverse transpose of the blended linear part to the normal, including the sign of a mirrored transform. A singular blend falls back to a finite normal. Linear blending can still pinch a surface at extreme twists.
- [Support bounds](../Engine/Renderer/Skinning.cpp) contain the rest positions influenced by each joint. Transforming each box and taking their union encloses every convex blend. The same calculation on the difference of two joint transforms bounds travel. An additional term accounts for a rotating shading frame. This makes CPU culling independent of vertex count. All submitted joints are validated and retained in `jointTransforms()`. Editing only joints with no nonzero weights advances the scene revision while leaving vertex, pose and lighting revisions unchanged.
- The GPU processes adjacent changed sections together. Each workgroup handles up to 64 vertices. It saves the previous position before replacing the current position and normal. A section that just stopped moving gets one history copy at the next changed pose. It needs no new palette. A fully animated layout uses one dispatch. Above 32 runs, the renderer can send a compact work list in one dispatch. A slot allocates the list on first use and releases it when the viewport closes. A renderer with an allocation limit uses the full dispatch if no work list is available. The UV channels and index stream are immutable. Each fenced frame uploads 48 bytes per required palette entry plus changed direct vertex spans. A compact work list adds 16 bytes per active group, including history copies. It can cost more to upload than a small palette. Layouts with at least 32 sections retain the CPU task descriptions for that case. Bind data and packed influences stay on the GPU.
- Supply the complete local joint palette in binding order, including joints with no weight in this mesh section. At setup, the renderer builds a private GPU index for joints with nonzero quantized weights. It preserves all four weights and their evaluation order. A section with gaps needs a temporary copy of the influence stream during setup. Contiguous prefixes already have the correct indices. A fully dense pose retains the single-copy upload path. The CPU pose and public offsets stay in their original order.
- `--cpu-skinning` forces the scalar path for comparisons. Software ray tracing uses that path to refit the hierarchy. A renderer without compute support also evaluates the CPU pose. Asking for `RenderScene::posedVertices()` materializes the pending CPU pose. Use `posedSection(primitive)` for one section in local vertex order. Mesh light extraction reads only its emitting sections. A subsequent full CPU pose reuses those positions.
- Pose edits always update the transform palette, local and world bounds, and per-primitive revisions. A batch that only affects hidden or uninstantiated meshes leaves the visible world's ray structures, lighting and reference accumulation intact. Showing an instance publishes its latest pose. A mesh with a visible copy still affects transport.

### Courtyard wind

```powershell
& $sample --garden both --breeze 3.8 2.3 --quality high --meter auto --eye 2.71 1.64 .62 --target 4.25 1.42 1.84 --fov 66
& $sample --garden both --breeze 3.8 2.3 --quality high --meter auto --eye 1.63 5.7 1.08 --target 3.21 5.6 2.76 --fov 56
& $sample --garden both --fabric both --breeze 3.8 2.3 --scene-time 1 --frames 48 --meter auto --fog .003 --capture out/garden.png
```

The [plant generator](../Samples/Renderer/Garden.cpp) builds an ordered hierarchy along the authored growth curves. Two joints bend a shoot, and the same weights that shape its rings locate the next fork. A leaf turns at its stem and twists along the blade. Fruit, stalk and calyx move as one piece. The hanging vines inherit their balcony arch. Ceramics, trunks, roots and fallen pieces stay fixed. A still garden uses six shared mesh assets. With wind enabled each of the 15 placements has its own pose.

The [wind response](../Samples/Renderer/GardenMotion.cpp) uses an advected world-space gust field and oscillators for each branch, vine, blade and fruit. The idea of separating branch sway from high frequency detail follows [GPU Gems 3, chapter 6](https://developer.nvidia.com/gpugems/gpugems3/part-i-geometry/chapter-6-gpu-generated-procedural-wind-animations-trees). The response is procedural. It models shelter on the balcony using reduced motion toward the wall and has no collision detection between leaves. The breeze ramps from rest over 0.82 seconds. An arbitrary timestamp can be evaluated directly.

[Skin math tests](../Tests/Skinning.cpp) compare 96,000 affine blends against matrix calculations. [Plant tests](../Tests/PlantChecks.cpp) check every attachment, stationary roots, bounds, replay, software and hardware rays, CPU and GPU normals, previous-frame projection and indirect lighting with cloth moving in the same scene.

### GPU lifetime

[DeformationStream](../Engine/Renderer/Vulkan/DeformationStream.cpp) uses fenced host-visible uploads and one persistent vertex buffer. Keep dynamic sections close together. The history covers every vertex from the first to the last selected vertex, including any rigid gaps.

| Backend | Extra device storage over an envelope of *N* vertices |
| --- | --- |
| Standard GPU skinning | `36 × N` bytes for three arrays of three FP32 components |
| GPU skinning with packed history only | `40 × N` bytes for one bind stream with previous positions |
| CPU skinning, direct-only scenes or older shader packs | `80 × N` bytes for separate bind and previous streams |

These counts exclude joint palettes, weights, work lists, software hierarchy data and up to `40 × N` mapped bytes per frame slot. UVs remain on the live mesh in both compact layouts. The standard GPU path keeps the original positions, original normals and previous positions in separate contiguous arrays in the same allocation. Until the first pose change, the live array supplies the original data. The first dispatch saves it for the entire envelope, including rigid gaps and sections with no visible instances. Subsequent dispatches write only previous positions for the affected ranges.

A shader pack that sets both `ShaderPair::packedPoseHistory` and `ShaderPair::planarPoseHistory` must use `bindPosition` and `previousPosition` or equivalent reads. When the arrays are initialized, `pose.w == 3` indicates a held pose and `pose.w == 4` enables prior positions.

For a pack that sets only `packedPoseHistory`, the first 24 bytes of each bind vertex retain its original position and normal. Bytes 24–35 store the last position in full precision. Its motion shaders must support `pose.w == 2` in [Deferred.slang](../Engine/Renderer/Deferred.slang).

`cosmic.uploadPose` waits for earlier readers on the graphics queue. The skinning dispatch saves positions before replacing them. In the compact layout, copy-only groups save direct sections before the direct uploads. They also initialize rigid gaps on the first pose submission. In the separate layout, transfers save the old buffers before overwriting them. The final barrier publishes transfer and shader writes to all consumers. Only a successful submission advances the revision. An unchanged frame skips the copies and reads current positions for both poses. Each section remembers the last successfully uploaded revision, shared by all its instances. A mesh with no visible copies can retain a pending pose on the CPU while other meshes keep moving. Revealing any copy picks up the latest pose. A scene switch replaces all sections, including those still at bind pose. A visible object outside the camera can still cast a shadow, so ordinary frustum culling does not qualify. The [pressure test](../Tests/Pressure.cpp) compares motion on all three GPU layouts and the CPU path, through visibility resolve and the G-buffer.

- [Hardware rays](../Engine/Renderer/Vulkan/RayScene.cpp) opt selected bottom levels into updates at size query and initial build. Later refits preserve the index values, triangle count, format, flags and primitive identity required by the [Vulkan acceleration structure update rules](https://docs.vulkan.org/spec/latest/chapters/accelstructures.html). The source and destination are the same structure. A dependency protects it from the preceding queries. Separate scratch intervals and build barriers follow the [Vulkan build command requirements](https://docs.vulkan.org/refpages/latest/refpages/source/vkCmdBuildAccelerationStructuresKHR.html). A mesh with several instances needs one refit. Each submitted frame slot retains its instance records and the set of visible deforming meshes. When just the pose changes, the renderer checks those meshes, refits the changed ones and rebuilds the top level with the same records. A scene switch or instance edit invalidates reuse. `SceneStats::rayInstanceUploads` is the number of hardware instance records written in this submission. Zero is compatible with a changed pose and a rebuilt hierarchy.
- [Software rays](../Engine/Renderer/Deformation.cpp) keep a postorder work list over the selected subtrees. Only changed sections materialize their vertices and refit their subtrees. Each leaf reads the current triangle positions. Parents union their two children, preserving all node addresses. Contiguous regions go through the same transfer. Rigid gaps keep their original data. `SceneStats::poseUploadBytes` counts vertex data, joint data and any compact work list. It excludes acceleration structure data and device-local history copies. Top-level bounds use the current primitive.
- [Indirect draw culling](../Engine/Renderer/Vulkan/Indirect.cpp) refreshes changed primitive bounds in every fenced candidate table, including instances that were offscreen on the last submission. Validation checks GPU decisions against the live scene's eight-corner frustum test. The regression swings a banner through the left border and compares forward playback with a late start in direct, fixed indirect and counted indirect modes.
- [Visibility resolve](../Engine/Renderer/Deferred.slang) transports the hit's perspective-correct barycentric weights to the previous triangle. The [G-buffer vertex shader](../Engine/Renderer/Standard/StandardDeferred.slang) uses the Vulkan vertex index for the same lookup. Previous object transforms are applied after deformation. A newly added or revealed instance starts with its current local vertices as history, even if a visible copy of the same mesh moved in this submission. The copy keeps its motion. Instance transforms still produce velocity after the reveal. The standard shaders use the spare `InstanceData::upper.w` field for this choice until the next pose of that mesh, without duplicating the shared vertex stream. Temporal reconstruction receives motion in UV space, prior view distance and world-space travel. Ordinary progressive rendering holds the geometry fixed. Use [animated path-traced exposures](Transport.md#animated-path-traced-exposures) to sample the geometry and its lighting throughout the shutter interval.

### Lighting attached to the surface

[Chart lookup](../Engine/Renderer/SurfaceCache.slang) interpolates a bind-pose point at each deformed ray hit. This retrieves the original deep cell. The plane and distance tests use the current world positions. [Cutout refinement](../Engine/Renderer/Standard/SurfaceUpdate.slang) stays in the original cell while hit shading, visibility and transmission use the current pose. Extreme stretching or folding can exceed a cell's acceptance radius. Such hits take the explicit shading fallback. Use `--debug coverage` to see these in magenta.

An instance whose every primitive is deformable can move by its root transform while retaining the same stationary visibility proofs. Its acceleration structures already mark each primitive as a variable blocker. Both world-space bounds participate in shadow selection, including a teleport or a held local pose. A mesh with even one rigid section takes the ordinary rigid movement path.

A resting character can finish its direct lighting while another instance of the same mesh keeps walking. During a pure pose update the local selector tests the resting actor's live world bounds against the old and new shadow volumes of every moving actor. If all miss, it resolves any remaining sampled lamp estimate once, then leaves that actor out of subsequent direct captures. Changes to the lights, textures or pose require a fresh check. Indirect transport continues to visit the actor's charts. A tight memory budget can force the complete capture list, which produces the same direct result.

During edits confined to deformable sections the cache remembers which direct sources could still illuminate each stationary texel. A bit can clear only if no sampled connection can contribute. A clear path, pane, unknown packet or moving blocker keeps the source eligible. The 32-bit mask reserves a bit for sunlight and shares the remaining bits conservatively if there are more than 31 local lights. The GPU clips finite source cones against at most 32 blocker bounds at the stationary receiver position. Larger sets split along the widest axis of their centers, enclosing nearby bounds together. A wider bound can add work but it still contains every original caster. Motion history and bounce scheduling keep the individual endpoints. If all eligible sources miss, the old illumination stays valid. If there is no room for the projection table, the mask alone selects source tests. Fixed receivers replay the original sample sequence. Deforming receivers re-evaluate their material and sunlight. They can reuse [local emitter lighting](Transport.md#local-emitters-on-moving-charts) in the same four-byte slot. Transform edits, lighting changes and topology changes refresh the relevant records. See [local recapture](Transport.md#local-recapture).

The base tail takes four extra bytes per available surface record on scenes with a deformation layout. Both local updates and moving lamp sampling use this allocation. If the tail would displace a receiver or exceed the storage range, the renderer uses dense capture. A linked capture in the profiler reports the number of submitted texels. The shader may reject many of them before tracing. Compare `--cache-update local` with `--cache-update full` at a fixed camera and frame. Both use the same lamp sequence on moving receivers. Use `--quality ultra` for exhaustive direct light.

On hardware with inline queries and 256-thread selection, a second optional four-byte word supports [fixed mesh lights](Transport.md#mesh-lights-on-fixed-charts). It records which links can be checked against the new pose without resampling the material. The renderer allocates this word only alongside a new or growing cache when both memory limits allow it. It skips the allocation under an explicit application allocation limit. Light edits never grow the cache just to add this word.

## Cloth model

[ClothPatch](../Engine/Simulation/Cloth.cpp) is a standalone regular-grid solver. Every triangle distributes its rest mass to the three corners. Forces include gravity, damping, pressure along the deformed normal and tangential drag. The aerodynamic term uses triangle area and air velocity relative to the moving centroid, following the [UCSD cloth notes](https://cseweb.ucsd.edu/classes/sp16/cse169-a/slides/CSE169_11.pdf#page=20). The sample adds spatially correlated gusts.

The solver projects warp, weft and shear constraints with separate stiffnesses. Co-rotating second differences preserve the authored rest curvature. Each fixed 1/240-second step uses one sweep, alternating the order. The compliance term follows [XPBD](https://matthias-research.github.io/pages/publications/XPBD.pdf) and the substep strategy follows [Small Steps in Physics Simulation](https://diglib.eg.org/bitstream/handle/10.1145/3309486-3340247/02-14-macklin.pdf). Long attachments bound accumulated tensile drift. A contact plane behind each banner represents the near face of the stone arcade. This sample has no cloth self-collision, general triangle collision or tearing.

[TextileMotion](../Samples/Renderer/TextileMotion.cpp) uses six independent 25 × 21 banner grids with one pinned edge and a 23 × 26 canopy grid with two pinned edges. Cubic reconstruction lifts the result to the original 73 × 61 and 89 × 101 render grids. The fine displacement and normals rotate with local tangent frames. [WindMotion](../Samples/Renderer/WindMotion.cpp) schedules the canopy, banners and individual plant rigs in one [reusable CPU batch](../Engine/Core/WorkBatch.cpp). It measures each section on the same workers, then commits the batch on the calling thread. At a fixed time it can reapply the sampled streams after a scene edit without advancing the simulation.

Between physics ticks the sample interpolates the last two solved poses. Normal playback advances continuously. A seek more than 32 seconds ahead starts with four seconds of wind history to bound startup time. A long jump can therefore differ from uninterrupted playback. Pressing reset restores the configured starting time.

## Verification

```powershell
ctest --test-dir out/Build/win-x64/Desktop -C Release --output-on-failure -R "simulation.cloth|renderer.(graph|deformation|fabric|refresh|tracking)"
& $sample --validation --profile --fabric both --breeze 3.8 2.3 --frames 12 --quality high
& $sample --benchmark --tour --present immediate --fabric both --breeze 3.8 2.3 --quality high --fps 30 --frames 300 --size 2560x1440 --meter auto --fog .003
```

[Solver tests](../Tests/Cloth.cpp) check pressure from both sides, wall contact, pinning and deterministic replay. [Scene tests](../Tests/Deformation.cpp) exercise shared poses, validation, light sources and software refits. [Textile comparisons](../Tests/TextileChecks.cpp) transport the rendered samples back to the prior frame with a separate CPU projection, check both ray backends against raster depth, verify card attachment and compare local against full indirect radiance. The benchmark reports scene preparation, render call and total time through presentation separately. GPU timestamps measure pass execution and exclude CPU simulation.
