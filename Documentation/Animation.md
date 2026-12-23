# Skeletal animation in C++

Use the character importer for a glTF or GLB with a skinned mesh and animation clips. It creates a standard model library paired with a file containing the rig, keyframes and vertex influences. The native SDK includes CPU sampling, material bindings and a renderer adapter. One view can present multiple actors at independent times. The C# and Studio kits include a separate CharacterGames.md guide to the same asset format.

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

Set `CharacterOptions::withScenery` when importing directly. The skinned mesh always gets asset ID `Character::skinMesh`. Rigid assets use subsequent IDs and their instances appear in the import result's `scenery()` document. The importer keeps their transform hierarchy and shares repeated mesh data. A scenery mesh must be independent of animated nodes and joints. An empty selection or a rigid placement of the selected skin mesh is an error.

New imports bake surface lighting charts at 16 texels per local metre by default. The atlas covers both the rigid scenery and the skin in its bind pose. Each independent animation slot needs its own relocated skin chart. The upload budget includes those bytes. The renderer uses the atlas automatically when it supports filtered surface lighting. Set `--density` or `CharacterOptions::chartDensity` to a value from 0.125 to 256 to change the resolution. Use zero to omit charts, for example for a small raster-only project. Existing packs without charts retain environment lighting.

`saveNew` publishes `Scenery.scene.json` alongside the cooked pair for this option. Load it using `scene::Document::load` and add the performer, camera, lights and other game objects to that document. Save edited scenes separately. `openPacked` opens the cooked model and motion data alone. It leaves `scenery()` empty. Motion version 2 identifies the skinned mesh in a mixed library. Single-mesh characters continue to use version 1.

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

`locals()` and `models()` follow the source node table. `palette()` follows skin joint order and already includes inverse bind. Use the character placement once, outside that palette. In line with the [glTF skinning model](https://registry.khronos.org/glTF/specs/2.0/glTF-2.0.html#skins), a separate transform on the skinned mesh node does not move the skin a second time. Pose spans are borrowed until the next successful pose change or object destruction. The supplied polymorphic memory resource must outlive the pose. Independent poses can sample a shared rig on different threads.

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

Use `CharacterView::required(*asset, count)` to estimate upload and solver payloads before creating the view. Construct `CharacterView crowd(*asset, count, limits)` with a `CharacterBudget`. Pass the slot index after the transform in `crowd.add(world, index)`. Every instance using a slot displays that slot's pose. Each slot has a private solver and a separate mesh range. Texture content is shared.

Supply one `CharacterPose` per slot to `crowd.sampleAll(poses, workers)`. Each request carries the two clip times and a blend weight. Use an empty request for rest. The renderer receives the changed sections together. If any sample fails the last complete presentation remains visible. The single-pose `sample` helper expects a one-slot view.

`CharacterScene` binds the slots to stable scene object IDs and animated script types. Its `requiredSlots` calculation counts one slot per controller and a shared slot for any remaining skinned instances, with a minimum of one. Rigid geometry is uploaded once ahead of the animated vertex ranges. Rigid instances consume no pose slots. Its `sample` method consumes the sorted animation cursors for the current tick. Simulation can advance or restore many times without uploading intermediate poses.

## Artist and memory constraints

- Select a scene or skinned mesh node by zero-based file index using `--scene N` or `--node N`. Without a node selector, the chosen scene needs exactly one skinned mesh node. Joints must belong to that scene and share a root. Additional rigid objects are excluded by default. Choose `--scenery` to import compatible rigid instances too.
- Provide triangle primitives with `JOINTS_0` and `WEIGHTS_0`. This importer accepts four influences per vertex. Joints use unsigned bytes or shorts. Weights use floats or normalized unsigned bytes or shorts. Nonzero influences need distinct joints and must sum to one. The renderer packs the weights into 16-bit integers that sum to 65,535.
- Use translation, rotation and scale channels. Step, linear and cubic spline keys are supported. Times must increase and stay finite and nonnegative. Use one channel per node property in a clip. Static matrix nodes are allowed. Animate TRS nodes only. Avoid singular scales, including scales that cross zero between keys.
- The [material rules](Content.md#supported-art) apply here too. This path excludes morph animation, extra weight sets and compressed geometry. The approximation flag only affects supported material compromises.
- `--motion-mib` sets an additional motion limit, 256 MiB by default. It counts node, joint, clip, track and key arrays, name bytes and final influences. It excludes allocator metadata, import scratch, source buffering, solver tables, CPU pose storage and graphics resources. Geometry, textures and source files retain their own content limits. Call `asset->motionBytes()` on the returned character for this accounting.
- The rig allows up to 65,536 nodes, 4,096 clips, 262,144 channels and 4,194,304 keys across the clips. A cubic key occupies three stored values. File and renderer limits can bind earlier. Check the actual target and workload when choosing an asset budget.
