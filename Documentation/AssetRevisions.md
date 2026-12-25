# Revising model slots and retiring materials

These steps apply to Cosmic projects with an editable asset library. Use Studio or the managed starter kit for the project-copy commands. If you have the native renderer SDK alone, install one of those kits to use this workflow.

Use **Reimport** to refresh compatible art and **Relink or replace** to move an existing selection to a new source folder. Use a reviewed copy when the number of primitives changes, a mesh or material is renamed, or a published material instance needs to be removed.

## In Studio

Save the project first. In the Project browser, right-click an imported static model and choose **Migrate model in a copy**. Pick a replacement glTF, GLB or FBX file. To retire a published variant, open its graph, select the saved instance, choose **Retire in a copy** and pick the replacement material. Keep the graph's base material.

Choose an unused project directory. Review the files, mesh defaults, slot mapping and before-and-after assignments, including any removed overrides. Resolve any conflicts before choosing **Create verified copy**. If the review asks for an explicit slot mapping, use the CLI instructions below. Open the copy separately, check the scene, prefab comparisons, lighting, scripts and game-specific saves, then export it. The original workspace remains open. Unsaved changes in other editors are outside the saved project.

## In the CLI

This example adds or changes slots on a model and retires a variant in one transaction. File names and IDs come from your own `Assets/Game.library.json`. Both changes are optional individually. A replacement path can be absolute or relative to the request file. Use the existing source's forward-slash path under Assets. Run the PowerShell commands from the extracted kit or the source build's `out/Managed` directory.

```json
{
  "cosmicAssetChange": 1,
  "model": {
    "source": "Source/Prism.gltf",
    "replacement": "Artwork/PrismRevision.glb"
  },
  "retire": { "material": 18, "replaceWith": 12 }
}
```

```powershell
$tool = '.\bin\Cosmic.Tools\release\Cosmic.Tools.exe'
$revision = @('D:\Games\Prism', '--changes', 'D:\Review\Change.json', '--destination', 'D:\Games\Prism Revised')
$report = & $tool --plan-asset-copy @revision | ConvertFrom-Json
$report.plan | ConvertTo-Json -Depth 15
```

Read the returned status, notes, conflicts and reference list. Only use a reviewed plan with status `planned`. Use the same tool and arguments to publish it.

```powershell
& $tool --asset-copy @revision --confirm $report.planId
```

## Identity and overrides

- The replacement uses the library's existing texture size, chart density and approximation settings. By default it keeps the selected scene, discovers its meshes, and preserves the model ID and placement name. Supply `scene` and `meshes` inside `model` to select a scene index or named meshes explicitly. Each old mesh must resolve. For animated source changes use character reimport with a compatible skeleton, parts and clips.
- Matching uses unique selectors or saved graph bindings. A bare numeric position has no stable identity. For a rename add `"bindings": [{"kind":"mesh","id":9,"name":"CabinV2"}]` inside `model`. Use `"material"` to bind a material. The incoming name or binding fingerprint must identify exactly one row. Missing old material selections stay available from the previous source, so keep its dependencies.
- For each surviving mesh, matching material IDs retain their old slot order and overrides. New slots follow, using their incoming defaults. If a material appears more than once in either version, automatic matching follows occurrence order when every possible match gives the same assignment. When an override could land on different primitives, the review identifies the affected file, object, mesh and material. Publication waits for an explicit mapping.
- Supply one `slots` entry per mesh needing a mapping. For example, `"slots": [{"mesh":9,"from":[1,-1,0]}]` inside `model` assigns the old second slot, a new default and the old first slot to the three incoming primitives in source order. Each old slot can appear only once. Use `-1` for each incoming default you want to keep. The CLI uses zero-based indexes. Studio displays slot numbers starting at one. A dropped slot loses its override in the copy.
- Stored script fields use text for asset references. Studio uses the loaded script schema. The CLI never loads game assemblies to guess field types. For a conflict add a top-level `"fields": [{"script":923,"field":5,"material":true},{"script":923,"field":6,"material":false}]`. Only declared material values that equal the retired ID are changed. Ordinary text stays intact. A material retirement reserves the previous maximum ID as `lastMaterial`, even if the retired variant was the last one.

## Verification and limits

The plan covers the saved start scene, registered levels and hashes, named `.scene.json` copies under Scenes, local prefabs and associated placement comparison data. It lists the source-only folders. Build outputs, caches, Git metadata, local recovery and user saves stay behind. It cannot infer IDs in custom code, external save games, third-party packages, unregistered art, procedural data or an independently backed-up scene. Review those separately. Do not edit the project while copying it.

The tool imports replacement assets in a temporary workspace. It checks the source inventory, plan and file digests again while publishing. It loads the revised library and checks the start scene, registered levels and their pinned hashes, every saved scene under `Scenes` including subfolders, and local prefabs through the engine. A broken saved scene blocks publication even if the start scene is valid. Correct the reported file in the source project and review a new plan. A failure during validation can leave an unpublished staging directory for inspection. No project build or game scripts are run by the migration. Test the resulting project in Play before adopting it.

In a source checkout, run `Tools/TestAssetCopy.ps1` with `-Checks` pointing to Cosmic.OrbitChecks.dll, `-Tools` pointing to Cosmic.Tools.exe and `-Output` set to an unused directory. It uses a fresh Studio project and verifies the exported copy. Add `-FullSize` for the 4,096-pixel material test on a suitable GPU.
