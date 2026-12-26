# Skeletal animation in C++

The character importer accepts a glTF or GLB scene with multiple skinned meshes, rigid attachments and animation clips. It can preserve source art for editing or cook a model library paired with a file containing the rig, keyframes and vertex influences. The native SDK includes CPU sampling, material bindings and a renderer adapter. One view can present multiple actors at independent times. The C# and Studio kits include a separate CharacterGames.md guide to the same asset format.

[Model import and materials](Content.md) · [glTF 2.0 specification](https://registry.khronos.org/glTF/specs/2.0/glTF-2.0.html)

## Start with a working asset

The SDK includes an original clockwork courier called Mica. Use Python 3 to generate a binary glTF from the kit root. The script uses the standard library. The optional pedestal helps judge foot contact. Leave `--stage` off for a moving character.

```powershell
python .\examples\Mica\Mica.py Mica.glb --stage
.\bin\CosmicImport.exe character Mica.glb Courier --size 32 --workers 4 --details
.\bin\CosmicImport.exe check-character Courier --workers 1 --details
```

Choose a new file and a new destination directory. The import tool stages both files together and refuses to replace an existing directory. `Model.cpack` contains the mesh and materials. `Motion.crig` contains a digest of that exact pack and a checksum of the motion data. Keep the two files together. No source glTF, textures or Python runtime are needed during playback. A checksum detects accidental damage. Verify the origin of downloaded files separately.

Mica uses constant material colors, so a small texture size suffices for this sample. Its three clips are Idle (0, three seconds), Walk (1, one second at 1 m/s) and Wave (2, two seconds). The walk is in place. Move the character forward during the support phase if using it in a game. The sample faces local +Z, with +Y up, in metres.

### Import a character and rigid scenery

```powershell
python .\examples\Mica\Aster.py Aster.glb
.\bin\CosmicImport.exe character Aster.glb Station --size 32 --scenery --details
.\bin\CosmicImport.exe check-character Station --workers 1 --details
```

Set `CharacterOptions::withScenery` to include additional scenery. The default import includes all reachable skins. Meshes with common joints form an assembly, while unrelated skeletons retain separate roots. A rigid object on a hand or other joint follows the animated hierarchy. Scenery driven by animated ancestors also deforms. Stationary objects keep their scene hierarchy and share repeated mesh data in the `scenery()` document.

Inspect `parts()` for the mesh ID, suggested parent mesh, original source node, compact rig node and vertex range of each deforming placement. Choose the starting ID with `--mesh-id N` or `CharacterOptions::firstMesh`. Leave it at 1 for the default allocation. Treat IDs as stable references. Avoid arithmetic on them when binding poses or looking up materials.

New imports bake surface lighting charts at 16 texels per local metre by default. The atlas covers both the rigid scenery and the skin in its bind pose. Each independent animation slot needs its own relocated skin chart. The upload budget includes those bytes. The renderer uses the atlas automatically when it supports filtered surface lighting. Set `--density` or `CharacterOptions::chartDensity` to a value from 0.125 to 256 to change the resolution. Use zero to omit charts, for example for a small raster-only project. Existing packs without charts retain environment lighting.

`saveNew` publishes `Scenery.scene.json` alongside the cooked pair for this option. Load it using `scene::Document::load` and add the parts of each performer, camera, lights and other game objects. Save edited scenes separately. `openPacked` opens the cooked model and motion data alone. It leaves `scenery()` empty. Motion version 5 carries the assembly table and its asset IDs. Earlier single-mesh files remain readable.

For editable art, add `--editable` to both import and check commands. `Character::createProject` stages a library recipe and copies the glTF dependencies into a new directory. `Character::openEditable` reads that recipe and rebuilds the model and motion together. Ordinary model additions keep the accepted character bindings. Publish a cooked pair before distributing the game.

## Sample a pose without graphics

Link `Cosmic::Content`. Call `Character::openPacked` during loading. Hold on to the character or a copy of the immutable `Rig`. Each active playback needs its own `Pose`. For a procedural rig, link `Cosmic::Animation` directly.

```cpp
#include <Content/Character.hpp>
#include <stdexcept>

void sampleCourier() {
    namespace ca = cosmic::animation;
    auto asset = cosmic::content::Character::openPacked("Courier");
    const auto& rig = asset->rig();
    if (rig.clips().size() != 3) throw std::runtime_error("Expected Mica");
    ca::Pose pose(rig);
    auto walk = rig.atTick(1, 21, 120, ca::Wrap::Loop);
    auto wave = rig.atTick(2, 45, 120);
    pose.sample(walk, wave, .25f);
    const auto joints = pose.palette();
    if (joints.empty()) throw std::runtime_error("Empty palette");
}
```

Tick zero means the start of this clip. Subtract the clip's start tick from the simulation tick. A fractional final argument to `atTick` in [0, 1) advances presentation by that fraction of one fixed step. Use a confirmed tick for simulation. Looping reduces large tick values before conversion to seconds. A clamped clip holds its last sample. An empty `Time` selects the rest pose.

A crossfade samples the two clips independently, fills missing channels from the rest pose and blends local transforms. Rotation uses the shortest arc for linear interpolation and blending. Cubic splines use tangents scaled by the duration of the key interval. The results are normalized for rotations. Sampling validates the complete hierarchy and palette before publishing the new pose. An invalid sample leaves the previous pose and revision available. A successful sample with unchanged matrices returns `false`.

`locals()` and `models()` follow the compact rig table. `palette()` already includes inverse bind. Use the character placement once, outside that palette. In line with the [glTF skinning model](https://registry.khronos.org/glTF/specs/2.0/glTF-2.0.html#skins), a separate transform on the skinned mesh node does not move the skin a second time. Pose spans are borrowed until the next successful pose change or object destruction. The supplied polymorphic memory resource must outlive the pose. Independent poses can sample a shared rig on different threads.

Pass `PoseLayers` to apply sorted, unique `LocalEdit` entries after blending. Use TRS nodes for overrides. For an interruptible transition, use the `capture` and `captureWeights` arguments of `Pose::sample` to retain the outgoing local transforms and scalar samples. Allocate `rig.nodes().size()` local transforms and `rig.scalarCount()` floats. Supply them as `PoseLayers::outgoing` and `PoseLayers::outgoingWeights` on the next blend so morph weights and other animated properties continue from the same frame. Read a node's `models()[i]` matrix for an attachment point before applying the actor's world transform.

## Present an animated character

Link `Cosmic::ContentRenderer` and include `<Content/CharacterView.hpp>`. This example uses a small offscreen target. The SDK's runtime helper must stage the normal display assets for the executable. It needs a Vulkan device.

```cpp
#include <Content/CharacterView.hpp>
#include <stdexcept>

void drawCourier() {
    namespace ca = cosmic::animation;
    namespace cc = cosmic::content;
    auto asset = cc::Character::openPacked("Courier");
    cc::CharacterView actor(*asset);
    actor.add();
    const auto geometry = actor.geometry();
    cosmic::RendererOptions options;
    options.rays = cosmic::RayMode::Off;
    cosmic::Renderer renderer(cosmic::OffscreenTarget{896,960}, geometry,
                              cosmic::standard::shaders(geometry), options);
    actor.releaseUpload();
    asset.reset();
    cosmic::View view{{1.89f,1.58f,4.81f},{0,1.00f,0},.49f};
    view.lighting.daylight.direction = glm::normalize(glm::vec3(-.44f,.83f,1));
    view.lighting.sunLux = 3000;
    view.lighting.skyLux = 1050;
    view.lighting.ev100 = 9;
    view.cut = true;
    actor.sample(actor.rig().atTick(2, 78, 120, ca::Wrap::Loop));
    if (!renderer.render(view, actor.target(), "Wave.png"))
        throw std::runtime_error("Frame was not submitted");
    renderer.waitIdle();
}
```

Keep the geometry alive until the renderer has consumed it. Do not reuse the borrowed geometry after `releaseUpload`. The view retains the rig, bind vertices, materials and reusable pose buffers. It compacts the palette for each primitive and publishes changed sections as one transaction. Repeated `add` calls place the same pose at different transforms. Separate actions at different times require separate playback state.

Use `actor.sample` before submitting the scene. The renderer can consume the compact joint palettes without a CPU pass over every vertex. Requesting `actor.target().posedVertices()` computes the CPU results on demand. Call it again after changing the pose. Reading the old span cannot request a fresh evaluation. A caller updating several low-level sections can also retain a `cosmic::PoseWorkspace` and pass it to `RenderScene::setPose`. Each workspace has a single owner and grows when capacity is insufficient.

## Give each actor an independent pose

Use `CharacterView::required(*asset, count)` to estimate upload and solver payloads before creating the view. For the full geometry and remapped joint counts call `asset->estimate(count)`. Construct `CharacterView crowd(*asset, count, limits)` with a `CharacterBudget`. For one mesh, use `crowd.add(world, index)`. For each placement in a multi-part assembly, pass its actual ID to `crowd.addPart(part.mesh, world, index)` with the same world and pose slot. Each slot has a private solver and a separate mesh range. Texture content is shared.

Supply one `CharacterPose` per slot to `crowd.sampleAll(poses, workers)`. Each request carries the two clip times and a blend weight. Use an empty request for rest. The renderer receives the changed sections together. If any sample fails the last complete presentation remains visible. The single-pose `sample` helper expects a one-slot view.

`CharacterScene` binds slots to stable scene object IDs and animated script types. Pass the current document, controller script IDs, character parts and transform tracks to `Character::requiredSlots`. Each part inherits its nearest controlling ancestor, including itself. The current hierarchy needs one slot per independent controller plus a shared slot for any rest copies, with a minimum of one. If every placement has a controller and gameplay can detach a child, reserve one extra slot for all detached parts. The automatic player budget includes this allowance. An independent camera or lamp detached from its controller returns to its authored rest transform and visibility. Stationary geometry uploads once ahead of the animated vertex ranges. The scene's `sample` method consumes the sorted animation cursors for the current tick. Simulation can advance or restore many times without uploading intermediate poses.

## FBX material animation

Studio converts Blender and Phong FBX material curves alongside the geometry. A take can animate a material even when the mesh has no skeleton. The editable project and the exported game use the same curves.

- `DiffuseColor` and `DiffuseFactor` multiply to tint the surface. `SpecularColor` and `SpecularFactor` control reflectance independently of Blender roughness and metalness.
- An image linked to a Blender socket replaces the socket's unkeyed default. Explicit numeric keys modulate the image. A separate alpha map keeps its own UV animation. `TransparencyFactor` controls opacity as `1 − TransparencyFactor` and applies once.
- On the converted material, `COSMIC_material_maps.linearColorFactor` carries linear RGB when a tint exceeds the standard glTF range. The normalized base color still supplies opacity. Independent key times, held values and weighted control points retain their own curves.

## Artist and memory constraints

- Choose a scene with `--scene N` or isolate a skinned mesh with `--node N`. Both use zero-based file indices. Joints must belong to the chosen scene. Ancestors are retained during rig compaction.
- For a glTF skin, pair `JOINTS_0` with `WEIGHTS_0` and include consecutive pairs such as `JOINTS_1` and `WEIGHTS_1` when needed. Each pair supplies four lanes. Additional nonzero influences are preserved in an extended stream. Use unsigned bytes or shorts for joints and distinct joints for nonzero influences on a vertex. Integer weights must sum to one after normalization across all sets. Floating-point weights must be finite and in [0, 1] with a positive total. The importer normalizes them proportionally and reports drift beyond tolerance.
- Translation, rotation, scale and morph weights support step, linear and cubic spline keys. Times must increase and stay finite and nonnegative. Use one channel per node property in a clip. Matrix-authored transforms retain their basis and can animate translation through `KHR_animation_pointer`. Quaternion keys must be unit length. The importer normalizes small rounding errors. Cubic tangents remain derivatives.
- `Pose::weights()` exposes the current morph target weights in rig order. The character view applies morph deltas before skinning. A mesh can combine morph animation with extended joint weights.
- `Rig::validateMotion` checks continuous local scale and cubic ranges, potential zero quaternions and a bounded sample of composed poses at keys and interval midpoints. Imports and motion loads run these checks and identify the offending clip, node and interval on failure. Deep hierarchies, procedural edits and arbitrary blends still require runtime validation.
- The [material and compression rules](Content.md#supported-art) apply here too, including supported Draco and meshopt geometry. For tightly packed animation or bind data in an untyped buffer view, the importer reports a redundant `byteStride` matching the element size and reads the original bytes.
- `--motion-mib` sets an additional motion limit, 256 MiB by default. It counts node, joint, clip, track and key arrays, name bytes and final influences. It excludes allocator metadata, import scratch, source buffering, solver tables, CPU pose storage and graphics resources. Geometry, textures and source files retain their own content limits. Call `asset->motionBytes()` on the returned character for this accounting.
- The rig allows up to 65,536 nodes, 4,096 clips, 262,144 channels and 4,194,304 keys across the clips. A cubic key occupies three stored values. File and renderer limits can bind earlier. Check the actual target and workload when choosing an asset budget.
