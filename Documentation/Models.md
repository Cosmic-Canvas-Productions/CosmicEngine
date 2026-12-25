# Bring models into a game

Start a project from a local glTF, GLB, FBX or OBJ file. Cosmic copies the model and its dependencies, creates a scene with a framing camera and makes the imported hierarchy available for placement. You can add further sources without replacing the scene. The [project tutorial](Projects.md) covers scripts and builds. Read the [content guide](Content.md) for supported geometry and materials.

For an existing trusted project with an editable library, drag models from your file manager into **Project**. Drop into **Scene** to place each assembly as it imports. **Assets → Import model** accepts the same files. Studio reads the default scene, names each assembly after its source and follows relative dependencies. Use **Import model with options** for the custom selection in the tutorial below.

## Build a clock in Studio

The [Studio kit](OverallProgress.md#verified-local-builds) includes the Meridian source art. Extract the kit into a fresh folder. Use a separate writable folder for your project. The editor uses Vulkan and .NET 10 on Windows. You need the .NET 10 SDK to compile scripts. Only open projects you trust.

1. Follow [Start from PowerShell](#start-from-powershell) to generate the Clock project from the included Meridian glTF file. Select only `Walnut instrument case` and `Engraved bezel` for the initial project.
2. Run `OpenStudio.cmd`, choose **Inspect project…** and select the new folder. Review the project before choosing **Open trusted project**. The first C# build runs in Studio.
3. The Project panel contains the case and bezel. Use **Assets → Import model with options** to add the rest of the model.
4. Select `Meridian\Assets\Source\Meridian.gltf` again and name the assembly `Meridian gear train`. Use scene `0` and enter these seven mesh names one per line.

```text
Solar dial
Lunar dial
30 tooth wheel
18 tooth wheel
Western leaf
Eastern leaf
Pole star
```

For placement, material assignment and repair instructions see [Import, place and repair art](Studio.md#import-place-and-repair-art).

5. Choose **Review import**. Check the names, counts and warnings. This assembly has 11 mesh instances and one additional group, making 12 objects. The source stays in a private staging folder during review. **Import** installs the reviewed files, updates the library and backs up the old recipe.
6. Place the new assembly at the origin to complete the clock. The hierarchy, local transforms, material assignments and repeated mesh references travel together.
7. Select the placed group and attach the `Move` script in the inspector. Press **F5** and use the horizontal controls. Press **F5** to return to the edit scene. Save with **Ctrl+S**. To keep the starting scene intact, use **Ctrl+Shift+S** to save a separate document. Use **Build → Windows build profiles** to [export the game](Export.md).

![The review of the staged clock assembly](StudioModelReview.png)

**Library changes and placements have different lifetimes.** Adding a model persists project files and leaves scene history intact. Placing copies changes the scene in one undoable edit. Ctrl+Z reverses the placement. Closing a scene without saving discards its unsaved placements. A published asset stays in the project.

## Use the imported assets

- Leave the scene index blank to use the glTF default. Scene indices start at zero. Mesh names are exact and case-sensitive. An empty list selects the active scene. A selection can still produce several instances of one mesh.
- New models follow the project's texture and lighting settings. Studio checks new imports strictly, including projects with older approximations. Check Activity for details.
- A **model** recreates the imported hierarchy under an identity group. Complete scene imports include [point lights and spotlights](Content.md#imported-lights). The importer sets up the sun and framing camera only in the initial game scene. A [prefab](Prefabs.md) can include more components, custom local poses, script settings, physics bodies and external references. Capture a prefab to reuse an edited branch.
- The [Desk fan](Projects.md), [Balance](Balance.md) and Empty templates use the built-in catalog. This model library requires a trusted project created from a source model. Gallery projects can still save and place prefabs. Earlier editable library projects retain their original scene and can add sources. A legacy source without model metadata does not appear automatically. Capture its authored hierarchy as a prefab to reuse it.
- A model’s name is a display label. Its ID is unique within the project. Two models can share a name and still have separate working copies, placements and material assignments.
- The operation runs in edit mode. Stop play, finish any active gesture and apply or discard drafts first. Selection and scene changes can invalidate a review. Choose **Refresh**, inspect the current scene and review again. A successful import can be followed by a separate placement at the new revision.

## Update an imported model

1. Save your changes in the original glTF, GLB, FBX or OBJ file or in one of its linked textures or material libraries.
2. In **Project**, right-click the model and choose **Reimport original**. Studio reads the working copy and its dependencies. Compatible changes update the model while preserving existing scene transforms and per-instance material assignments.
3. Use **Preview and dependencies** to see which copy Studio can read. The working path stays in your local Studio profile. The project keeps the source and its selected dependencies so you can move it to another computer.

If Studio has no working path or the original is offline, **Reimport original** checks and uses the saved project copy. Choose **Relink or replace…** to point the model at another working file. For deliberate edits to files under `Assets`, use [**Reimport library**](Content.md). These changes can affect every mesh that uses those files.

If the replacement is incompatible, a required file is missing or an input changes during review, Studio leaves the accepted library active. **Activity** identifies the failure. If another program modified the proposed destination, Studio preserves those files for inspection.

## Start from PowerShell

Run the following in PowerShell 7 from the extracted Studio kit. Use a new destination. Creation alone does not compile or run C# code.

```powershell
$clock = Join-Path (Get-Location) 'My clock'
$source = '.\Meridian\Assets\Source\Meridian.gltf'
.\NewGame.ps1 -Source $source -Name 'Clock' -Destination $clock `
    -TextureSize 128 -ChartDensity 12 -SceneIndex 0 `
    -Mesh 'Walnut instrument case','Engraved bezel'
```

To open it visually, use **Ctrl+Shift+O** and select `Game.cosmicproject`. To connect an agent, generate one of the following [Studio MCP configurations](Studio.md#working-with-an-mcp-client). The first can place accepted models. The second can also add model files.

```powershell
.\Project.ps1 -Studio -TrustedProject $clock -McpConfig
.\Project.ps1 -Studio -TrustedProject $clock -McpConfig -AllowModelImports
```

## Open a static scene cache

The kit's `CosmicImport` can recover the layout from a version 3 `.cscene` cache, including the static geometry in the renderer sample. Choose a new directory and use the generated scene and library together.

```powershell
CosmicImport convert-cache .\Atrium.cscene .\Atrium --size 1024 --workers 2
Cosmic.Studio --scene .\Atrium\Scene.scene.json --library .\Atrium\Scene.library.json --save-directory .\Atrium
```

The converter verifies the header, triangle and binding ranges, creates editable glTF source and PNG maps, opens the generated library, validates each instance and adds a framing camera before publishing the directory. Repeated placements share a mesh while retaining individual transforms and material bindings. `Conversion.txt` records settings and compromises. A failed conversion leaves the input and existing destinations untouched.

The cache stores world poses. Recovering a parent tree, gameplay, procedural vegetation, cloth, lamps and sky settings requires the original project data. The working texture size defaults to 1,024 pixels and `--density` defaults to zero. The exported PNG files retain the stored resolution. Glass uses the library pane profile. Unlit and emitting surfaces use an editable emitter with `--emitter-nits` defaulting to 1,000. Decals convert stored transmittance to sorted alpha blending. Use `--decal-opacity` from zero to one to scale opacity.

The source geometry budget is 1 GiB and the cache may contain up to 256 materials. Generated files must also meet the ordinary scene, glTF and content budgets. The source glTF alone lacks the library's material profiles. For new work, use the original model and its authored hierarchy when available.

## Place and import through MCP

Use one connection throughout a review. An agent starts its own Studio window. Source editing, prefab capture, writing scene copies, checkpoints and exporting a game each have their own permissions.

| Operation | Inputs and result |
| --- | --- |
| `model_list` | Pass the revision from `scene_status`. Each item’s zero-based index is the page offset plus its position on the page. Return with `offset = next` while next is nonzero. The default limit is 64 and the maximum is 128. Check `canImport`, project settings and model IDs. |
| `model_instantiate` | Supply revision, index, model ID and 1–1,024 placements. Each may specify a parent object ID as a decimal string, a root name and a local matrix of 16 values in [scene order](Scenes.md). An empty placement object uses identity at the scene root. The result gives new root IDs, stride and scene state. |
| `model_incoming` | The operator provides trusted local source trees under the project’s `Incoming` directory. Only the import grant exposes this and the following operations. Read at most 32 names at a time. Return the membership version with each later page. The version covers names only. |
| `model_review` | Pass the current revision, an exact relative filename returned by `model_incoming`, a model name and optionally a scene index and up to 256 exact mesh names. Read the returned object and asset counts, warnings, ID and digest. A successful review replaces the previous proposal. |
| `model_review_warnings` | Supply the reviewed revision, ID, digest and next warning offset to read up to 16 more. Stop when no next offset is present. |
| `model_import` | Supply the reviewed revision, ID and digest. The server consumes this proposal, restages from the offered files and requires the same resulting digest. Check the new state, index and backup. A true `review` flag indicates a possible concurrent change. Inspect the files and reopen before continuing. Use a separate `model_instantiate` call to place the asset. |

A remote review keeps a receipt in memory. The temporary source copies and native candidate are released before the response. A changed input therefore requires another review. The visual dialog keeps the reviewed copy until the operator confirms, goes back or closes the dialog. Both paths verify current project inputs and the staged files again before publication.

## Read and place from C#

Use this console example with the [managed runtime](Managed.md). Pass the fresh Clock folder created by the PowerShell example before attaching scripts or importing the second model. The program opens the editable recipe, reads a detached [prefab](Prefabs.md) asynchronously, places two copies and undoes both in memory. Keep the revision captured before the read so an intervening edit cannot move the intended target.

```csharp
using Cosmic;
using System.Numerics;
using System.Text.Json;

if (args.Length != 1) throw new ArgumentException("Pass the Clock project folder");
string folder = Path.GetFullPath(args[0]);
string Asset(string file) => Path.Combine(folder, "Assets", file);
using var manifest = JsonDocument.Parse(File.ReadAllBytes(Path.Combine(folder, "Game.cosmicproject")));
Guid projectId = manifest.RootElement.GetProperty("id").GetGuid();
using var project = new Project(projectId, Asset("Game.scene.json"),
    libraryFile: Asset("Game.library.json"));

if (project.Library.Models != 1) throw new Exception("Start with the unmodified Clock project");
var model = project.ModelAt(0);
var current = project.State;
using var assembly = await project.ReadModelAsync(current.Revision, 0);
if (assembly.Id != model.Id || assembly.GameId != projectId || assembly.Objects != model.Objects)
    throw new Exception("Wrong assembly");

var pair = project.InstantiateBatch(current.Revision, assembly, [
    new(Name: "Left", Local: Matrix4x4.CreateTranslation(-4, 0, 0)),
    new(Name: "Right", Local: Matrix4x4.CreateTranslation(4, 0, 0))
]);
if (project.State.Count != current.Count + 2 * assembly.Objects ||
    project.Find(pair.RootAt(0)).Local.M41 != -4 || project.Find(pair.RootAt(1)).Name != "Right")
    throw new Exception("A copy lost its position or name");
project.Undo(project.State.Revision);
if (project.State.Count != current.Count) throw new Exception("Incomplete undo");
Console.WriteLine($"{pair.Count} assemblies of {pair.Stride} objects. The scene is back to {current.Count}.");
```

## File ownership and recovery

Keep `Game.cosmicproject`, the editable `Assets\Game.library.json` recipe and the copied source directories together. Existing mesh and material IDs remain stable as a new source is appended. The project keeps the new source in a dedicated `Assets\Model-…` directory. Source files outside the project are never rewritten.

- The recipe is the publication point. A failed operation before publication leaves the previous library usable. If an OS error makes the replacement outcome ambiguous, the editor retains the installed source directory. Inspect the current recipe and its backup before removing any files.
- Keep the library and sources under version control. An old recipe backup predates the new IDs. Reverting only that file can leave later scenes or prefabs referring to missing assets. Restore a consistent revision of the project when reverting an import.
- The project lock coordinates Cosmic tools. Use a local disk and trusted files. Avoid concurrent changes through an external tool while publication is in progress. Never point `Incoming` at a link or include links or private files. A separate export grant compiles and packages the current scene with the accepted cooked library. Source trees, model placement metadata and review data stay outside the runtime pack.

- Reopening a trusted project checks the source bytes and can reuse the [generated conversion cache](ContentCache.md). Keep `Library` out of source control. The player uses its own pack.

See the [model checks and performance measurements](ModelEvidence.md).
