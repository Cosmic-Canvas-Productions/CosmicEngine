# Authored scenes and runtime worlds

[Orbit](Managed.md) demonstrates the full path. The [Observatory document](../Samples/Games/Orbit/Observatory.scene.json) stores a model, lights, a camera and script attachments. The host resolves these against a specific asset library. Each play session starts from the same authored transforms. Scripts modify the play world. The [renderer adapter](../Engine/Scene/Publication.hpp) publishes the latest poses after simulation, once for all cameras.

## Native entry points

Link `Cosmic::Scene` for the data model. Link `Cosmic::SceneRenderer` when publishing to the renderer. The latter is optional for tools. The [CPU build](../README.md#engine-core) can load, validate, edit and save a scene without SDL, Vulkan, Slang or .NET.

Keep filenames in `std::filesystem::path` throughout a native tool. In a Windows console program, use `wmain(int argc, wchar_t** argv)` and pass the wide argument directly. Narrow command-line arguments can lose characters before reaching the engine. For UTF-8 bytes from SDL or a protocol, use [`cosmic::pathFromUtf8`](../Engine/Core/Paths.hpp).

```cpp
#include <Scene/Session.hpp>
#include <array>

void author(const std::filesystem::path& source, const std::filesystem::path& copy) {
    namespace sc = cosmic::scene;
    auto session = sc::Session::load(source);
    auto drive = session.world().find(1);
    if (!drive) return;

    session.select(session.revision(), drive);
    auto moon = session.create(session.revision(), {{0, 1}, "New moon"});
    auto object = session.world().find(moon);
    session.setComponents(session.revision(), object, sc::Mesh{202, {306}}, {}, {});
    session.setScripts(session.revision(), object, std::array<sc::AssetId, 1>{1002});
    glm::mat4 pose(1.0f);
    pose[3].x = 2.8f;
    pose[3].y = 1.6f;
    session.transform(session.revision(), std::array{sc::Transform{moon, 1, pose}});
    session.document().saveNew(copy);
}
```

IDs 202, 306 and 1002 refer to the Orbit sample's sphere, porcelain and bobbing script. Other projects supply their own [catalog and provider bindings](AssetCatalog.md). A native editor should retain the revision observed when an edit starts. The example uses the current revision directly because it has exclusive ownership.

| Value | Meaning | Lifetime |
| --- | --- | --- |
| `ObjectId` | Nonzero 64-bit ID within one document | Preserved by save, reload, undo and redo |
| `AssetId` | Mesh, material or script reference in its own asset namespace | Bound by the project when opening or publishing |
| `Entity` | Compiled world generation and slot | Valid only in the world that issued it |
| `Revision` | Active generation and monotonic edit sequence | A precondition for one command |
| `InstanceKey` | Persistent object ID and renderer part | Resolved in the current `RenderScene` |
| `InstanceHandle` | Current renderer instance and generation | Retired when an instance disappears or is replaced |

Zero means no parent or no selection. A parent link references a persistent ID. Document order is independent of hierarchy order. A successful creation or subtree duplication always consumes fresh IDs. Undoing that creation preserves the high water mark so a stale external reference cannot silently point to a later object. A new play world has its own generation. Leaving play restores the original editing graph and selection. Its older command revisions stay invalid.

## Editing contract

[Session](../Engine/Scene/Session.hpp) has a single owner. Submit an operation at a frame boundary or serialize commands when running a headless tool. Mutations with stale revisions or foreign handles fail before editing. The C# and MCP adapters also check the play tick. MCP adds a process-specific token so an old client cannot replay commands in another server session.

- `transform` takes complete local matrices and parents. One batch represents one undo action. The final hierarchy must be acyclic, even if an intermediate edit by itself would form a cycle. Duplicate targets, nonfinite elements, singular transforms and missing parents fail the whole transaction.
- `setComponents` replaces the mesh, camera and light together. Empty values remove those components. `setScripts` sets ordered script attachments independently. Component edits preserve runtime handles and invalidate the affected publication cache.
- `create`, `duplicate` and `erase` change membership. Duplication remaps all internal parent links and selects the copied root. Deletion covers the entire subtree. Successful membership changes replace the editing graph. Resolve handles again by ID.
- `undo` and `redo` restore the affected records, object order and selection. A new successful edit discards redo. Invalid operations preserve it. Selection alone has no history entry.
- `enterPlay` compiles a separate simulation world. During play the authoring commands are unavailable. `simulate` commits a validated transform batch into that world. `leavePlay` discards it. Keep application-specific external effects such as file I/O outside the rollback contract.
- `snapshot()` returns an owned document containing current local transforms and parent IDs from the active world. It keeps lights, cameras and mesh references and strips script attachments. This lets a separate host render a frozen copy without executing the gameplay a second time.

The default undo budget is 128 actions and 64 MiB of retained payload. The payload estimate includes vector and string capacities. It excludes allocator bookkeeping and the fixed history metadata. A single oversized edit fails. Committing a new action can evict older ones. Structural changes compile a replacement graph before publication, so they cost time and temporary memory proportional to scene size. Use fixed membership and transform updates for animation. Large-scale structural spawning and background loading need separate performance work.

### Choosing scene and undo limits

Open **Edit → Scene and undo limits** in Studio. **Measure saved size** encodes a private snapshot with the same checks as a save. The scene file limit is 64 MiB with at most 262,144 objects. Undo has a separate byte budget. Increasing it can make a large edit possible without changing the saved file limit.

Enter positive action and byte limits to preview how much undo and redo would remain. Studio asks for confirmation before removing entries. The retained range stays contiguous around the current state, taking the nearest undo first on a tie. Limits persist in your local workspace. Replacing the document clears the entries and invalidates prior entity handles, even if the new scene reuses an object ID.

In C#, read `Project.History` and call `PreviewHistory` with the current revision. Call `ConfigureHistory` with that same revision after reviewing the result. Pass `allowDiscard: true` only if you accept losing the displayed actions. Read the new revision before editing. The native equivalents are `Session::historyStatus`, `previewHistory` and `configureHistory`. Use `Project.MeasureAuthored` to check encoded size before saving. Grouping and transform batches can address the document's full object count. A group also needs a free slot for its new parent.

### Creating a hierarchy in one action

For a group of new objects, use `Session::createBatch`. Each [Creation](../Engine/Scene/Session.hpp) contains an `Object` with ID zero. A persistent `transform.parent` links to an existing object. A zero-based `parentIndex` instead links to a row in the same request, including a later one. Leave both unset for a root. Here the child is first and the pivot is second.

```cpp
#include <Scene/Session.hpp>
#include <utility>
#include <vector>

cosmic::scene::ObjectId addPair(cosmic::scene::Session& scene, cosmic::scene::Revision revision) {
    namespace sc = cosmic::scene;
    std::vector<sc::Creation> objects;
    objects.push_back({{{}, "Moon", sc::Mesh{202, {304}}}, 1});
    objects.push_back({{{}, "Pivot", {}, {}, {}, {1002}}, {}});
    return scene.createBatch(revision, std::move(objects));
}
```

IDs are consecutive in request order. The first object becomes the selection. Cosmic validates the new bindings, compiles the final hierarchy and keeps one undo entry. A failed operation leaves the previous world, high water mark and redo history intact. The native limit is the remaining object and undo capacity. [C# and MCP](Managed.md#creating-objects-together) accept up to 1,024 objects in one call.

Structural edits rebuild the transform graph synchronously. Existing materials, scripts and names are retained. The merge runs backwards for insertions and forwards for removals to preserve scattered subtrees without copying their neighbours. A document can keep spare object capacity after an erase. Use structural commands during editing, outside the fixed simulation callback.

### Reusable branches

A [prefab](Prefabs.md) uses a separate file and an explicit project identity. [Capture](../Engine/Scene/Prefab.cpp) walks the branch in breadth-first order, assigns local object IDs starting at one and records one input for each distinct outside target. Placement maps those IDs back into scene space, applies the script rules and records the new objects as a single undoable edit. Saved scenes still contain ordinary objects.

**C++ compatibility.** `Object::scripts` and `Mesh::materials` now use [AssetIds](../Engine/Scene/AssetIds.hpp) with value semantics. Code that reads the contiguous range or uses list initialization can keep doing so. To reorder IDs or change one entry, copy into a local vector, edit it and assign the range back to the value before submitting the scene command. Mutable iterators and writable `data()` are unavailable. Retain an owning value while reading a span. Treat edits as invalidating views. The stored order and serialized IDs are unchanged.

## Scene format 1

Scenes with script settings can use [version 2](#script-overrides). Scenes with a rigid body require [version 3 or later](ScenePhysics.md#file-format). A [scene-wide solver configuration](ScenePhysics.md#scene-physics-settings) needs version 4 or later. [Scene lighting](#scene-lighting) selects version 5. The following example remains valid and needs no migration.

Use `.scene.json` for authored projects. The existing cooked Sponza `.cscene` and Lightwell `.level` formats remain independent. [Document](../Engine/Scene/Document.cpp) reads UTF-8 with [yyjson 0.13.0](https://github.com/ibireme/yyjson/releases/tag/0.13.0). The loader rejects unknown fields, duplicates, malformed values and unsupported versions. The current caps are 64 MiB per file, 262,144 objects, 1,024 UTF-8 bytes per name, 65,536 material entries per mesh and 64 unique scripts per object.

Object count and file size are independent limits. Large names, material lists and scripts can reach the byte limit before the object limit. A failed save keeps the project and its undo history in memory. An editor should report the error and keep the document open.

```json
{
  "cosmicScene": 1,
  "lastId": "2",
  "objects": [
    {
      "id": "1", "parent": "0", "name": "Turntable",
      "local": [1,0,0,0, 0,1,0,0, 0,0,1,0, 0,0,0,1],
      "scripts": ["1001"]
    },
    {
      "id": "2", "parent": "1", "name": "Planet",
      "local": [1,0,0,0, 0,1,0,0, 0,0,1,0, 2,1,0,1],
      "mesh": { "asset": "202", "materials": ["305"] }
    }
  ]
}
```

This minimal data example has no camera. Use the complete [Observatory](../Samples/Games/Orbit/Observatory.scene.json) for the player.

| Property | Interpretation |
| --- | --- |
| `lastId` and IDs | Canonical unsigned decimal strings without leading zeros. Large values survive JavaScript and JSON clients. |
| `local` | 16 finite numbers, affine and invertible, GLM column order. Translation in metres is at offsets 12, 13 and 14. Parent world multiplies local. |
| `mesh` | `asset` and nonempty `materials` in mesh-local primitive order. Asset presence and slot counts are checked by the active model during publication. |
| `camera` | `verticalFovRadians` between zero and π. Local forward is −Z and up is +Y. Roll is preserved. |
| `light` | `intensity` is linear RGB in candela. `range` and `radius` are metres. The minimum radius is 1 mm and the range must cover it. |
| `scripts` | Ordered script asset IDs. A scene stores no assembly paths or native pointers. |

Cosmic stores transform, camera and light numbers as 32-bit floats. The writer emits decimals that round-trip to the same float. Scenes above 4,096 objects or 65,536 combined material and script references use batches of up to 128 objects. The compact layout puts each object on a line when space permits. Near the byte limit it removes only formatting whitespace. The small scene layout remains indented. A file load lets the JSON reader unescape strings in the owned input buffer. The public `decode` method still accepts read-only data.

`saveNew` validates the document, writes a uniquely named sibling exclusively, closes it and publishes without overwriting an existing file. Two writers competing for the same destination cannot both succeed. Windows uses a same-directory move. The fallback uses a filesystem hard link. This is a save-copy operation. Crash recovery, migration between file versions and collaborative merging are future work.

The [full-size file check](CoreEvidence.md#large-scene-files) exercises 262,144 objects, an exact 64 MiB round trip and a rejected save one byte over the limit.

## Spotlights and moving lamps

Select an object in Studio and use **Inspector → Add Component → Spotlight**. A new spotlight has a 500 cd white core, a range of 10 m and half angles of 18° and 30°. To convert a point light, switch **Shape** to **Spot**. Both shapes use a linear RGB intensity in candela and a physical source radius in metres. The peak stays the same when you narrow the cone, so its total flux drops.

Use **Aim at surface** and click a visible mesh in a lit view. If both views are visible the Scene view takes priority. Escape cancels. The edit rotates the lamp's local −Z axis, retaining translation, scale and parent. Guides show both cones and the spherical end of the range. Undo restores the previous aim in one edit. Use **Track motion** for a lamp attached to an animated object. The renderer can retain indirect lighting between nearby poses. See [local lights](LocalLights.md) for limits on movement.

The optional `spot` and `moving` members on an object's `light` require scene version 5. The file stores half angles in radians with 0 ≤ inner < outer ≤ π/2. Omitting `spot` selects a spherical source. Omitting `moving` selects a stationary one. Range and radius are absolute even under a scaled parent.

```json
{
  "intensity": [500, 500, 500],
  "range": 10,
  "radius": 0.08,
  "spot": { "innerRadians": 0.31415927, "outerRadians": 0.5235988 },
  "moving": true
}
```

## Scene lighting

The optional top-level `environment` object records the light and camera response for the whole scene. It belongs to the level and travels with the edit history, save, play population and frozen render snapshot. Omitted values use the original gallery defaults. Clear the block to save in the earliest format the remaining components need. Older readers cannot open a scene saved with this block.

```json
{
  "cosmicScene": 5,
  "lastId": "0",
  "environment": {
    "sunDirection": [-0.6, 0.3, 0.74],
    "sunLux": 8700,
    "skyLux": 1800,
    "ev100": 10.5,
    "toneMap": "agx"
  },
  "objects": []
}
```

| Property | Meaning and range |
| --- | --- |
| `sunDirection` | Nonzero vector toward the sun in a Y-up world |
| `sunColor`, `skyTint` | Nonnegative linear Rec.709 RGB tints with positive luminance. Adjust intensity with lux. |
| `sunLux`, `skyLux` | Direct normal and sky horizontal illuminance from 0 to 1,000,000 lux |
| `sunRadius`, `skyRotation` | Angular radius from 0.0001 to 0.2 radians and rotation from +X toward +Z in radians |
| `ev100`, `emissionScale` | Exposure from −10 to 30 EV100 and emissive multiplier from 0 to 1000 |
| `whiteBalance`, `tint` | Illuminant from 2000 to 25000 K and green–magenta adjustment from −1 to 1 |
| `bloom`, `bloomAngle` | Fraction of light redistributed from 0 to 1 and half-energy radius from 0.01 to 10 degrees |
| `vignette`, `sharpness` | Amount from 0 to 1 |
| `toneMap` | `aces` (default), `agx`, `filmic` or `neutral` |
| `skyModel` | `panorama` (default) or `atmosphere`. The latter computes sky and direct illuminance from the sun direction and incident light. |
| `sourceLux`, `aerosol`, `ozone` | Incident light from 0 to 1,000,000 lux, relative aerosol density from 0 to 12, ozone from 0 to 1,000 Dobson units |
| `cloudCoverage`, `cloudBase`, `cloudDepth`, `cloudDensity` | Atmospheric sky coverage from 0 to 1, height from 300 to 12,000 m, thickness from 100 to 8,000 m and peak extinction from 0 to 0.2 per meter |
| `windX`, `windZ` | Horizontal cloud velocity along the world axes, −100 to 100 m/s |
| `fogDensity`, `fogBase`, `fogFalloff` | Extinction from 0 to 10 per meter, base height ±10,000 m, height falloff from 0 to 10 per meter |
| `fogColor`, `fogAnisotropy` | Scattering albedo in linear RGB from 0 to 1, phase asymmetry from −0.95 to 0.95 |
| `fogCenter`, `fogRadius` | World-space center within ±100,000 m per axis and radius from 0.1 to 150 m |
| `wetness`, `pooling` | Surface water coverage and concentration in pools, each from 0 to 1 |
| `metering`, `compensation` | `manual` (default) or `auto`, compensation from −16 to 16 stops |
| `minEV`, `maxEV`, `speedUp`, `speedDown` | Automatic exposure range within −10 to 30 EV100, adaptation rates above 0 and up to 100 stops/s |
| `localExposure` | Edge-aware compression from 0 to 1 |
| `focusDistance`, `apertureRadius`, `shutter` | Focus from 0.05 to 10,000 m, pupil radius from 0 to 0.1 m and shutter duration from 0 to 1 frame |

Studio Play and Player use the game clock for cloud motion and shader time. The clock advances at 120 ticks per second across level changes. Resuming a checkpoint includes its saved ticks. For example, 100 m/s along X moves the clouds 50 m by tick 60, even when that tick is the first in another level. Returning to Edit restores time zero. Frame stamps and selection still use the local scene revision.

## Script overrides

When changing script code, [migrate field IDs explicitly](ScriptComponents.md#change-a-saved-field). A successful change to an override marks that history position as modified. Save a copy and reopen it to check the new version.

The [component guide](ScriptComponents.md) covers field declarations, the inspector and the matching MCP calls. A document without scene lighting or solver settings uses version 3 for [saved bodies](ScenePhysics.md#file-format), version 2 for saved script overrides and version 1 otherwise. All versions support the same object IDs and transform representation. A rigid body also requires an unparented rigid transform. Version 1 rejects the `scriptFields` key, even if the array is empty. Older tools that only understand version 1 cannot open a scene with overrides.

For example, this root object has Orbit's turntable script at half speed in reverse. Each entry identifies the attached script by decimal asset ID and one stable field by a positive 32-bit integer. Do not change published field IDs when renaming fields in C#.

```json
{
  "cosmicScene": 2,
  "lastId": "1",
  "objects": [
    {
      "id": "1",
      "name": "Turntable",
      "parent": "0",
      "local": [1,0,0,0, 0,1,0,0, 0,0,1,0, 0,0,0,1],
      "scripts": ["1001"],
      "scriptFields": [
        { "script": "1001", "id": 1, "type": "float", "value": -0.5 }
      ]
    }
  ]
}
```

| Saved type | JSON value |
| --- | --- |
| `bool` | Boolean |
| `int` | Signed 32-bit integer |
| `float` | Finite single-precision number |
| `vector3` | Three finite single-precision numbers in an array |
| `object` | Decimal object ID string, or `"0"` for no target |
| `text` | Up to 1,024 UTF-8 bytes with no embedded zero |

The [native document](../Engine/Scene/ScriptFields.cpp) orders overrides by script and field ID. Up to 64 per script and 256 per object may be stored. Duplicate entries, detached scripts and missing object targets are rejected. Reading a scene needs no .NET runtime. The [managed schema](../Engine/Scripting/ScriptFields.cs) checks the selected assembly's field types and ranges on edits and before play.

Use `setScriptFields` or `setScriptFieldsBatch` to replace all the overrides for each selected attachment in one edit. Empty lists restore the script's initializers. A batch accepts up to 262,144 distinct object and script pairs, subject to the undo budget. A failed entry leaves the document, revision and history unchanged. Removing an attachment removes its settings. Reordering attachments preserves them.

During grouped creation, `Creation::references` can link an object field to another draft by zero-based index. Duplication remaps references inside the copied subtree. Targets outside the subtree stay shared. Deleting a target clears incoming references and undo restores them. These links can form cycles independently of the transform hierarchy. A play snapshot used for rendering omits the scripts and their overrides.

## Simulation and rendering

[TransformGraph](../Engine/Scene/TransformGraph.cpp) keeps local and world matrices, child links and staging storage in arrays. Iterative traversal supports deeply nested files. Sparse changes follow the affected descendants on the caller. A sufficiently large batch or growing affected set switches to a full back buffer. Independent trees can run through a reusable `WorkBatch` even when only some roots move. A failed worker leaves the previous poses and affected list available.

Parent-first groups use contiguous slots directly. Interleaved groups and late parents can use a cached traversal without changing public slot order. Initial tree compilation visits siblings in ascending slot order using a preallocated stack. For large shallow trees with a shared parent or scattered writes, the graph can group slots by depth. Each level finishes before the next begins. The planner limits this path to eight levels and uses 512-slot work blocks, with small levels handled by the caller. Deeper trees keep the general traversal. Reparenting invalidates the plan. See the [script timings](CoreEvidence.md#scripted-worlds) for the costs of different layouts.

[Publication](../Engine/Scene/Publication.cpp) owns the extracted set of a render scene. Use [the catalog binding API](AssetCatalog.md#validate-and-bind) or pass explicit arrays of mesh and material IDs in model slot order. Replace the publication when rebinding a different table. It sorts packets by persistent ID and publishes part zero for each mesh component. The model's primitive table carries the material slots. The existing [extraction API](SceneExtraction.md) supports additional parts for other clients.

A completely unchanged frame skips extraction. Each publication independently reads the latest transform commit and up to seven previous sparse lists of at most 32 affected slots each. This preserves a mesh move even if later simulation ticks change only the camera. Older or denser gaps refresh all poses. Small motion and visibility batches update [just the changed packets](SceneExtraction.md#sparse-motion). External edits to the destination trigger full extraction. Changes to component assignments rebuild the bindings. The adapter exposes point lights in a borrowed span for the current view and resolves cameras separately. The renderer owns the previous submitted transforms.

Build a `PickTicket` at request time with the edit revision, request ID, render scene ID, geometry revision and viewport. Retain the newest ticket per tool. `resolvePick` checks the ticket, renderer handle and current scene object. Camera motion alone does not invalidate a committed click. For hover, issue a new ticket when the pointer or view changes.

[Verification and storage measurements](CoreEvidence.md) cover hierarchy edits, imports, repeated play transitions, stale GPU hits, the separate Flecs study and scripted gameplay.

## Studio documents and recovery

[Studio](Studio.md) distinguishes the startup document, a file explicitly opened by its owner, a saved copy and an automatic recovery checkpoint. A [game project](Projects.md) can have a default scene and additional scene files using the same catalog and component set. Opening an unrelated project creates a separate project session.

- **Prepare and commit.** [SceneLoad](../Engine/Scene/SceneFile.cpp) builds an independent document and transform graph against the current catalog. The [managed client](../Engine/Scripting/SceneFiles.cs) checks script compatibility. The editor can prepare its hierarchy before commit. Only the expected scene revision in edit mode can accept the prepared document. Commit changes the generation and begins a fresh history. An invalid or superseded candidate cannot replace the active scene.
- **Capture.** [SceneCopy](../Engine/Scene/SceneFile.hpp) records the authored generation, content, last ID and object count. A page is limited to 256 objects with an additional payload threshold. A single large object can exceed that threshold. The host serializes pages outside the scene lock and stops if their source changes. Gameplay writes affect a separate world.
- **Save.** [SceneStorage](../Tools/Authoring/SceneStorage.cs) writes a unique temporary file, hashes and flushes it, then publishes it into a new name or replaces a reviewed version. Existing saves use a previous-version backup. An external modification can cause a conflict. An MCP save is a separate new file and leaves the human save point intact. Session-issued names and digests restrict which copies an agent can reopen.
- **Recover.** [Recovery](../Studio/Orbit/Foundation/Recovery.cs) writes two rolling versions per interrupted session, excludes active owners and checks the content digest before loading. A recovered document requires a new file name. Only committed changes present in a completed checkpoint can be restored.

### Hierarchy updates

Persistent object IDs survive reorder and undo. Slots refer to the current native document order. View ranks refer to a depth-first traversal that can be filtered or folded. A property change that leaves the hierarchy unaffected should not force another graph compilation or a fresh copy of the object list.

[Session](../Engine/Scene/Session.cpp) keeps a bounded change history for metadata. An adjacent structural change can supply a slot range. The editor validates the hint before applying it, invalidates the previous view and falls back to a complete read whenever the hint is insufficient. New generations invalidate entity handles even if a row keeps its storage address. Deleting a subtree clears affected object references. Undo restores the original links.

The edit world reserves extra slots at compilation. The reserve is limited to the remaining document capacity and normally ranges from 64 to 8,192 objects. The play graph stays fixed for the duration of a run. See the [editor checks](StudioEvidence.md#creating-moving-and-removing-objects) for measured costs and reference comparisons.
