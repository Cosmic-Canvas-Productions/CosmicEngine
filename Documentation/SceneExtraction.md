# Connecting game objects to a render scene

A simulation can publish all of its visible mesh parts to [`RenderScene::extract`](../Engine/Renderer/SceneExtraction.cpp) once per tick. The game supplies stable keys, mesh indices, world matrices and material slots. The renderer reconciles those inputs with its current instances. The same renderer accepts ordinary `add` calls for independent scenery.

## A minimal publication

This example assumes the active model contains two meshes with one primitive each. Their materials are in slots 0 and 1 of the scene's material table. The two parts belong to the same object. Compute their final world transforms in the game before calling the renderer.

```cpp
#include <Renderer/RenderScene.hpp>
#include <array>

cosmic::ExtractionStats publish(cosmic::RenderScene& world, uint64_t object,
                                const glm::mat4& body, const glm::mat4& trim) {
    constexpr std::array<uint32_t,1> base{0u}, metal{1u};
    const std::array parts{
        cosmic::InstanceInput{{object,0},0,body,base},
        cosmic::InstanceInput{{object,1},1,trim,metal}
    };
    return world.extract(parts);
}
```

**Send one complete set per world.** Combine all game systems' output before the call. Missing keys delete those parts. For a temporarily hidden object, omitting it and later republishing it produces a new handle. An empty set removes everything created by extraction. Manual objects and duplicates are unaffected. A manually deleted part can be recreated on the next publication.

Each `InstanceKey` consists of two opaque 64-bit values. The object can be a persistent game ID or a generation-checked runtime identity. Give each independent mesh part its own stable number. Both values may be zero. Do not use an index into an array that is compacted after deletion. If an unrelated object replaces an old one without an intermediate deletion, assign it a different key.

| Change | Renderer behavior |
| --- | --- |
| Same snapshot, even after reordering | Keeps handles and all revisions. |
| Visible transform update | Retains the handle and motion from the last successful submission. New objects start with no prior motion. |
| Hidden transform update | Keeps the new bounds and transform. Showing the object starts motion at its new position. |
| Material change | Retains the handle. Rebuilds the draw list and invalidates affected light or shadow data. |
| Different mesh at the same key | Retires the previous generation. A delayed hit on one mesh cannot select its replacement. |
| Removal followed by undo | Restores the game identity with a new renderer generation. |
| Duplicate key, invalid mesh or binding, singular or nonfinite transform | Throws before publishing any part of the change. |

Use `world.find(key)` to get an optional live handle and `world.key(handle)` to look up its current game identity. An unowned, stale or foreign handle has no key. `world.materialBindings(handle)` reads material indices in **mesh-local primitive order**. Its span is borrowed until the next edit. Extraction copies changed bindings before publishing any edits. This allows two objects to exchange material spans in one call.

To hide a part temporarily, keep its key in the snapshot and set `visible` to false. The handle and material bindings survive. Moving this part while hidden leaves shadow maps, acceleration structures and accumulated reference samples valid. Showing it refreshes the affected lighting.

Use `instanceRevision()` to detect edits to the mesh instances you published, including hidden transforms. Updating a skeleton or advancing motion history alone leaves this counter unchanged. Use `worldRevision()` for changes that affect transport, including deformation.

## Sparse motion

The scene adapter already handles this case. A custom client that keeps a complete array sorted by `InstanceKey` can call `world.updateMotion(ordered, modified, revision)` when only poses and visibility change. Retain the same scene and its `instanceRevision()` from the last successful publication. Supply the changed array positions in strictly increasing order. These are positions in the sorted snapshot, independent of GPU slots or draw order.

Only entries at the supplied positions are read. An empty list leaves the scene unchanged. Each entry must preserve its key, mesh and material bindings. A stale revision, wrong count, invalid position or invalid edit rejects the whole batch. The returned `unchanged` count includes untouched keys. Save the new revision on success. Use `extract` when membership or bindings change, or if you cannot account for every edit since publication.

## Picking and scene changes

A result belongs to a specific submitted scene, viewport and generation. [The pick pass](UsingRenderer.md#picking-on-the-gpu) returns asynchronously. Keep the click token in the game. Compare the viewport too if the editor has switched between views.

```cpp
while (auto result = renderer.pollPick()) {
    if (result->id != latestClick || result->viewport != selectedView) continue;
    if (auto part = world.pickedKey(*result)) {
        selectObject(part->object, part->part);
    }
}
```

An object that moved still has the same identity. For a placement tool that needs the exact submitted surface, compare `result->worldRevision` with `world.worldRevision()` as well. If the geometry library changed, compare `result->geometryRevision` with `renderer.info().geometryRevision`. Discard stale edits and request a new pick if the tool needs the current intersection.

[Lightwell](../Samples/Lightwell/Gallery.cpp) keeps the architecture independent of the board. The marble has key `{0,0}`. Each ring and post has an authored ID that survives moves, changes of order and saving. For a ring, part 0 is its inner trim, part 1 the active beacon, part 2 the base and part 3 the outer trim. A click on any part selects the same object. When an edit removes the ring, the scene releases its renderer instances. Undo restores the authored ID with fresh instance generations.

[The sample editor](UsingRenderer.md#edit-a-level) stores snapshots of the board and its selection. A new edit after undo preserves the highest used ID. The [integration test](../Samples/Lightwell/EditChecks.cpp) verifies this on a saved board and checks picks delayed across both reload and undo. The same renderer handles two camera submissions for every simulation tick.

## Make an editable scene from a running layout

Use [captureInstances](../Engine/Scene/InstanceCapture.hpp) between submissions. Supply the render scene, the provider's `AssetBindings` and an optional authored `Document` containing cameras, lights or group anchors. Each visible record becomes an object with a fresh persistent ID, its mesh and material IDs, and a transform that preserves its world pose. A resolver may return a name and an existing parent ID or skip the record. Save the returned document with `Document::saveNew` and open it with the matching catalog or library.

The snapshot references the original meshes. Transient deformation, simulation state, hidden objects and game rules are outside the projection. Keep the source unchanged through the call. The [Lightwell example](../Samples/Lightwell/Player.md#edit-the-layout-in-studio) shows how a game maps persistent board IDs to group anchors and accepts layout edits back. For static `.cscene` data, use the [cache converter](Models.md#open-a-static-scene-cache).

## Which limits belong to the examples?

[Lightwell](../Samples/Lightwell/Board.cpp) accepts 32 targets, 64 posts and 16 cameras in a board. Its editor enforces the play surface and spacing rules when a layout comes back from Studio. Other games can publish arbitrary instance keys and keep their own rules. A [scene](Scenes.md) can contain more camera objects than an individual frame displays. The [game camera selector](../Engine/Scene/CameraSelection.hpp) picks one primary and allows up to 255 visible overlays. Native renderers reserve additional views with `RendererOptions::viewportCapacity`. Output sizes and available GPU memory still matter.

[Orrery](../Samples/Renderer/Orrery.cpp) builds its own geometry. [ColumnDemo](../Samples/Renderer/ColumnDemo.cpp) edits existing instances. The [sandbox](../Samples/Renderer/Main.cpp) configures tours, wind, cloth, garden, streaming and insets for its own content. Its command-line combinations describe the available demonstrations. To check a renderer feature on independent content, run `renderer.headless` and `renderer.streaming` from CTest. The [streaming test](../Tests/TextureStreaming.cpp) changes a panel's assigned material in two camera outputs and checks that both observe the same texture residency. It exercises visibility, G-buffer and forward rendering. The [Orchard game check](GameplayScene.md#run-a-separate-game) exercises two outputs with mesh reassignment, wind, cloth and texture budgets in Studio and the exported Player.

## Threading and lifetime

Publish on the thread that owns the render scene, between submissions. Keep matrices and material arrays stable until the call returns. Pass an optional [`WorkBatch`](../Engine/Core/WorkBatch.hpp) to prepare independent transforms concurrently. The call joins all jobs, including when a worker rejects a transform. Publication remains serial. The renderer retains no entity pointers, component spans or worker references.

Sorted input lets a persistent scene compare transforms and bindings in one traversal. A changed order can require sorting by key. `ExtractionStats` counts added, removed, replaced and unchanged entries separately. A surviving part that moves and changes material contributes to both `transformed` and `rebound`. Rebuild a scene's emissive light list when `emissionRevision()` changes.

The game owns serialization, hierarchy propagation, undo and the mapping from asset IDs to the current model's numeric indices. Use a new world for a different geometry library. Rebuild typed bindings against the new model and publish the saved keys. Never serialize a Vulkan handle, a raw instance slot or a previous scene generation.

## Verification

```powershell
ctest --test-dir out/Build/win-x64/Desktop -C Release -R '^renderer\.(scene|picking|click|inset\.click|libraries|lightwell)$' --output-on-failure
./out/Build/win-x64/Desktop/Release/CosmicSceneTests.exe --benchmark-extraction
```

[CPU checks](../Tests/SceneExtraction.cpp) cover sparse and dense motion, repeated edits, a rejected worker batch, stable revisions, reversed order, deletion, mesh replacement and restoration. [GPU tests](../Tests/Picking.cpp) defer pick consumption while deleting, reloading, restoring and replacing the target.

The benchmark prepares 65,536 ordered parts, warms up for five publications and reports 60 timings per case. Stride 0 keeps all transforms unchanged, 100 edits 656 parts and 1 moves them all. The interval is the extraction call alone. It excludes game-side iteration, hierarchy updates, history advancement, GPU uploads and drawing.

A Windows x64 Release build on a Ryzen 7 5700X produced the [following measurements](../build/fast109a.log). Worker count includes the caller.

| Moving parts | One worker, median / p95 | Four workers, median / p95 |
| ---: | ---: | ---: |
| 0 | 1.98 / 2.41 ms | 0.55 / 1.21 ms |
| 656 | 2.05 / 2.36 ms | 0.63 / 0.81 ms |
| 65,536 | 5.83 / 7.92 ms | 2.84 / 4.02 ms |

In the [first implementation](../build/extract109old.log) the same all-moving case with four workers took 23.67 ms at the median. It rebuilt a list of complete instance records. With stable keys, meshes and bindings the new path compares in parallel and stages only changed normals and bounds. It publishes the validated changes in key order. Spawn, removal, material edits and unsorted input can take the general path. These measurements do not establish the cost of those operations.
