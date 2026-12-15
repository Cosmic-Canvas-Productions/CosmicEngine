# Bring models into a game

Start a project from a local glTF or GLB file. Cosmic copies the model and its dependencies, creates a scene with a framing camera and makes the imported hierarchy available for placement. You can add further sources without replacing the scene. The [project tutorial](Projects.md) covers scripts and builds. Read the [content guide](Content.md) for supported geometry and materials.

## Build a clock in Studio

The [Studio kit](OverallProgress.md#verified-local-builds) includes the Meridian source art. Extract the kit into a fresh folder. Use a separate writable folder for your project. The editor uses Vulkan and .NET 10 on Windows. You need the .NET 10 SDK to compile scripts. Only open projects you trust.

1. Open Studio. Press **Ctrl+N** and choose **Import a model**. Set the project name to `Clock`, choose a parent folder and browse to `Meridian\Assets\Source\Meridian.gltf` in the extracted kit.
2. Enter `0` for the glTF scene, `128` for texture size and `12` for chart density. Enter `Walnut instrument case` and `Engraved bezel` on separate lines in the mesh selection field. Keep strict import enabled by leaving **Allow material approximations** off.
3. Choose **Import project**, review the two imported meshes and select **Open project**. The first C# build runs in the new editor. The original model and its textures can be moved after import.
4. Open **Models…** in Assets, press **Ctrl+I** or use **File → Model library**. The library already includes the case and bezel under the project name. Choose **Import model…** and select the original `Meridian.gltf` again. Name this assembly `Meridian gear train`. Enter the seven mesh names shown below, one per line.

```text
Solar dial
Lunar dial
30 tooth wheel
18 tooth wheel
Western leaf
Eastern leaf
Pole star
```

![Choosing the second set of meshes in the model library](StudioModelImport.png)

5. Choose **Review model**. Check the names, counts and any warnings. This assembly has 11 mesh instances and one additional group, making 12 objects. The source stays in a private staging folder during review. Use **Back** to change the selection. **Add to project** installs the reviewed files, updates the library and backs up the old recipe.
6. Keep the new assembly selected. Leave the position at the origin and use **Place copy** to complete the clock. The hierarchy, local transforms, material assignments and repeated mesh references travel together. You can use the parent picker, set a custom group name, adjust the uniform scale and place multiple copies with spacing in the parent’s local axes.
7. Select the placed group and attach the `Move` script in the inspector. Press **F5** and use the horizontal controls. Press **Esc** to return to the edit scene. Save with **Ctrl+S**. To keep the starting scene intact, use **Ctrl+Shift+S** to save a separate document. Use **Ctrl+Shift+E** to [export the game](Export.md).

![The review of the staged clock assembly](StudioModelReview.png)

**Library changes and placements have different lifetimes.** Adding a model persists project files and leaves scene history intact. Placing copies changes the scene in one undoable edit. Ctrl+Z reverses the placement. Closing a scene without saving discards its unsaved placements. A published asset stays in the project.

## Use the imported assets

- Leave the scene index blank to use the glTF default. Scene indices start at zero. Mesh names are exact and case-sensitive. An empty list selects the active scene. A selection can still produce several instances of one mesh.
- A project uses one texture size, chart density and approximation policy for all sources. Choose 4–4,096 pixels and zero or 0.125–256 chart texels per metre at creation. Zero disables surface charts. A later model inherits these settings. Review approximations for art changes.
- A **model** recreates the imported hierarchy under an identity group. The importer adds a framing camera to the initial game scene only. A [prefab](Prefabs.md) can include more components, custom local poses, script settings, physics bodies, lights and external references. Capture a prefab to reuse an edited branch.
- The [Desk fan](Projects.md), [Balance](Balance.md) and Empty templates use the built-in catalog. This model library requires a trusted project created from a source model. Gallery projects can still save and place prefabs. Earlier editable library projects retain their original scene and can add sources. A legacy source without model metadata does not appear automatically. Capture its authored hierarchy as a prefab to reuse it.
- A model’s name is a display label. Its ID is unique within the project. Changing an original source on another drive has no effect after import. A change to the copied files under `Assets` can affect every mesh user on [asset reload](Content.md). Existing copies retain their own scene transforms.
- The operation runs in edit mode. Stop play, finish any active gesture and apply or discard drafts first. Selection and scene changes can invalidate a review. Choose **Refresh**, inspect the current scene and review again. A successful import can be followed by a separate placement at the new revision.

## Start from PowerShell

Run the following in PowerShell 7 from the extracted Studio kit. Use a new destination. The same project API drives the creation dialog and this command. Creation alone does not compile or run C# code.

```powershell
$clock = Join-Path (Get-Location) 'My clock'
$source = '.\Meridian\Assets\Source\Meridian.gltf'
.\NewGame.ps1 -Source $source -Name 'Clock' -Destination $clock `
    -TextureSize 128 -ChartDensity 12 -SceneIndex 0 `
    -Mesh 'Walnut instrument case','Engraved bezel'
```

To open it visually, use **Ctrl+Shift+O** and select `Game.cosmicproject`. To connect an agent, generate one of the following [Studio MCP configurations](Studio.md#work-with-an-agent). The first can place accepted models. The second can also add model files.

```powershell
.\Project.ps1 -Studio -TrustedProject $clock -McpConfig
.\Project.ps1 -Studio -TrustedProject $clock -McpConfig -AllowModelImports
```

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