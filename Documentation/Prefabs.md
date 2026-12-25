# Reuse a scene branch

A **prefab** stores one object with its descendants, local transforms, mesh and material IDs, lights, cameras, bodies, attached script IDs and exposed fields. Place it in another scene in the same project. Each copy receives new object IDs. The engine creates the C# instances when you press Play.

**Placed copies are independent.** Changing a prefab affects future placements. Editing one copy leaves the library and every other copy unchanged. Files in `Prefabs` belong in source control alongside the project's assets and scripts.

A branch with a spotlight or a light set to **Track motion** saves in prefab format 2, which requires an engine with scene format 5. Other branches continue to use format 1.

## Try it in Studio

1. Create a [DeskFan project](Projects.md#your-first-component) and open it in [Studio](Studio.md). Stop Play before editing.
2. Select **Rotor** in the hierarchy. Press Ctrl+P, choose **Capture selection…** and save the branch as `Desk rotor`. The project now contains `Prefabs/Desk rotor.cosmicprefab`.
3. Select the new asset. Keep the existing Y and Z positions. For a pair of copies set **Copies** to `2`, X to `-1.85`, X spacing to `3.7`, **Scale** to `0.55` and the name to `Companion`. Choose **Place**.
4. Close the library. Press Ctrl+Z to remove both copies in one step and Ctrl+Y to restore them. Press F5 and hold A or D. Each motor runs its own script. Stop with F5 to return to the edit.
5. [Save the scene](Studio.md#scripts-project-health-and-recovery) to keep the placements. Saving the prefab alone leaves the scene file untouched.

![Studio placement controls for a pair of assemblies](StudioPrefabs.png)

The example images use a larger fan with an extra C# component and a reference outside the branch. A stock Desk fan rotor needs no external reference. Your object count and preview can differ.

![Simulation of the original and the two independent assemblies](StudioCopies.png)

### Position and connections

- **Parent** chooses where to attach the new roots. **Use root** places them at scene level. Position and spacing follow the parent's axes. The scale multiplier preserves the stored orientation. Spacing stays the same when the scale changes.
- A saved [rigid body](ScenePhysics.md) must stay at the scene root with unit scale. A visual branch can be a child of a body.
- **Name** overrides the root label. Studio adds a sequence number to a custom name when placing several copies. IDs identify the objects even when labels repeat.
- A C# `ObjectReference` inside the branch follows its copied target. A null reference stays null. Each distinct target outside the branch becomes a required input. Use **Choose target** and search for a scene object. The dialog uses the same input choices for all copies. C# and MCP can supply different choices per placement.
- A target's saved label helps you recognize it. Two different objects with the same label still appear separately. The source object, script and field identify the first use. Multiple fields can share one input.
- The library requires the current scene revision. If another client changes the scene, refresh and check the parent and targets. Studio retains the layout when the selected asset is unchanged. Review it again if the file changed on disk.

### Restore a placed branch

Select a surviving member and choose **Overrides**. Use **Revert** for an individual change or **Restore** to recover a deleted member. **Restore all** recovers several missing members together. A single undo reverses that restoration. Current placement records save the original visibility, selection and hover settings, camera and light attachments, and per-instance mesh properties with the scene. The original prefab can change or move without losing those saved values.

Older version 2 records lack those details. Studio recovers them when it finds the original prefab with the recorded identity and exact content. If the source is missing or has changed, you can still revert an edit such as a rename. Restoring deleted members or reattaching a removed mesh stays unavailable until Studio can recover the missing properties. Reopen the scene with the original revision available to retry.

### Update the library

Select the new source branch in the scene. In the library, select the existing prefab, choose **Replace…** and review the selection before **Replace prefab**. Replacement checks the existing content and preserves the asset ID. The previous version is kept as a named `.bak` file. A later successful update can retire an unchanged backup that the same workspace created. Preserve any version you need independently.

Scene undo covers placement. The file write has its own backup and conflict checks. If a replacement fails, keep other programs' edits and inspect the current file before trying again. Capturing a branch never compiles or embeds a script DLL.

## Use from MCP

In an extracted [Studio kit](Studio.md), create a fresh project for the exercise.

```powershell
.\NewGame.ps1 -Template DeskFan -Destination .\FanWorkshop -Name FanWorkshop
```

Choose one configuration for your client. The first lets the client inspect and place prefabs. The second also lets it create or replace library files. Each command prints an MCP configuration for a separate Studio session.

```powershell
.\Project.ps1 -Studio -TrustedProject .\FanWorkshop -McpConfig
.\Project.ps1 -Studio -TrustedProject .\FanWorkshop -McpConfig -AllowPrefabWrites
```

The project grant for prefab writes is independent of permission to change C# files, export a player, save scene copies or write a checkpoint. Only open projects you trust. Project builds and scripts can run local code. A client with a code grant has much broader access than a client that can only place prefabs.

| Tool | Request and result |
| --- | --- |
| `prefab_list` | Read `names`, `count`, `version`, `next` and `writable`. For the next page send `offset` from `next` and the membership `version`. A replacement can keep the same membership. |
| `prefab_inspect` | Send `name`. Read `asset.digest`, root transform, component counts and `inputs`. Repeat with `digest` and `offset` for later pages. Input indices are zero-based. |
| `prefab_capture` | Send `revision`, source `root`, `name` and `expected`. Use `"new"` when creating, or the exact inspected digest for an update. Check `changed`, `backup` and `review` before continuing. This tool appears only with a write grant. |
| `prefab_instantiate` | Supply `revision`, `name`, `digest` and `placements`. Each entry can override `name`, `parent`, `local` and `inputs`. The result includes `state`, `roots`, `stride` and the field migration summary. |

For a fresh Desk fan use `scene_status` and inspect the hierarchy. Confirm the source ID before capture. The following requests show the arguments. Use actual revision and digest strings from the running session. Supply object IDs as decimal strings.

```json
{"revision":"<current revision>","root":"1","name":"Desk rotor","expected":"new"}
```

```json
{"revision":"<current revision>","name":"Desk rotor","digest":"<asset digest>","placements":[
  {"name":"North","local":[1,0,0,0,0,1,0,0,0,0,1,0,-2,0,0,1]},
  {"name":"South","local":[1,0,0,0,0,1,0,0,0,0,1,0,2,0,0,1]}
]}
```

Omitting `local` keeps the stored transform. The sixteen numbers replace the full local matrix, including orientation. Use [the scene matrix convention](Scenes.md). Omit `parent` for the scene root. Supply existing target IDs in input order. Every input must resolve before placement. Only the complete batch can enter the scene.

## Use from C#

This self-contained console example runs against the [managed runtime](Managed.md). Pass a fresh file path as its single argument. It creates a minimal test scene and keeps all edits in memory. An actual project must reuse the stable game ID in `Game.cosmicproject`.

The first script field points to the lamp inside the mast. The second points to a direction object outside the mast. `Draft` refers to zero-based positions in the original creation batch. The two instances follow different directions. Each mast receives the ID of its own lamp.

```csharp
using Cosmic;
using System.Numerics;

if (args.Length != 1) throw new ArgumentException("Pass a new scene file path");
using (var output = File.Open(args[0], FileMode.CreateNew, FileAccess.Write))
    output.Write("""{"cosmicScene":1,"lastId":"0","objects":[]}"""u8);

Guid gameId = Guid.NewGuid();
using var game = new Project(gameId, args[0], typeof(Signal).Assembly);
Revision Now() => game.State.Revision;
var start = game.CreateBatch(Now(), [
    new NewObject("East", Local: Matrix4x4.CreateTranslation(3, 0, 0)),
    new NewObject("West", Local: Matrix4x4.CreateTranslation(-4, 0, 0)),
    new NewObject("Mast", Scripts: [42], Fields: [
        ScriptField.Draft(42, 1, 3), ScriptField.Draft(42, 2, 0)]),
    new NewObject("Lamp", ParentIndex: 2)
]);

using var capture = game.CapturePrefab(Now(), start + 2, "Signal mast");
using var saved = Prefab.Decode(capture.Encode());
if (saved.Inputs.Count != 1 || saved.Inputs[0].Name != "East")
    throw new Exception("Expected one external target");
var pair = game.InstantiateBatch(Now(), saved, [
    new(Name: "First", Inputs: [start]),
    new(Name: "Second", Inputs: [start + 1])
]);
var left = pair.RootAt(0);
var right = pair.RootAt(1);
game.Play(Now());
game.Advance(Now(), 120);
if (game.Find(left).Local.M43 != 3 || game.Find(right).Local.M43 != -4)
    throw new Exception("The instances did not follow their own targets");
game.Stop(Now());
game.Undo(Now());
if (game.State.Count != 4) throw new Exception("Incomplete undo");
game.Redo(Now());
if (game.State.Count != 8 || game.Find(right + 1).Parent != right)
    throw new Exception("Incomplete redo");
Console.WriteLine($"Placed {pair.Count} assemblies of {pair.Stride} objects each");

[Script(42)]
public sealed class Signal : Behaviour
{
    [Expose(1)] public ObjectReference Lamp;
    [Expose(2)] public ObjectReference Direction;

    public override void OnStart(ScriptContext item)
    {
        if (Lamp.Id != item.ObjectId + 1)
            throw new InvalidOperationException("The lamp belongs to a different mast");
    }

    public override void FixedUpdate(ScriptContext item)
    {
        item.Local.M43 = item.WorldOf(Direction).M41;
    }
}
```

Use `Project.Instantiate` for one copy, or `InstantiateBatch` to share validation and one undo record. The returned `RootAt` accepts a zero-based copy number. `Stride` is the number of objects in a copy. Do not rely on sibling creation order. The file defines the local order.

Dispose a `Prefab` when finished. Its metadata and encoded bytes describe an immutable snapshot. The lower-level `Decode` API accepts the supplied bytes directly. Use Studio's project library for disk freshness, file backups and coordinated access.

## Transfer a kit between games

`Project.RemapPrefab` creates a detached copy in the receiving project's ID namespace. List every mesh, material and script used by the source, including assets that intentionally retain the same number. Mappings use the pair of asset kind and ID, so a mesh and a material can both use ID 7. A missing mapping aborts the transfer. With a catalog, Cosmic also checks the destination entries and mesh slot counts. Install the target assets and trusted scripts in the receiving project first.

```csharp
using var local = destination.RemapPrefab(destination.State.Revision, source, [
    new(AssetKind.Mesh, 7, 804),
    new(AssetKind.Material, 7, 42),
    new(AssetKind.Script, 106, 310)
], localKitId);
var copies = destination.InstantiateBatch(destination.State.Revision, local, [
    new(Name:"East", Inputs:[eastTarget]),
    new(Name:"West", Inputs:[westTarget])
]);
```

Reusing the local kit ID across versions allows selected updates. Omitting the last argument retains the original prefab ID. Migration follows the destination script schema. Overrides declared as [typed asset references](ScriptComponents.md#reusable-components-and-typed-settings) use the same maps. Local scene references and external input ordering stay intact. The transfer leaves the source file and destination scene unchanged until you place the result.

## Update selected copies

Retain the original prefab snapshot, each selected placement's `RootAt` and its external input bindings. Pass a revision of the same kit with stable local ordering. This explicit operation compares the original source, revised source and current copy. Placements stay independent when you save a new source file.

```csharp
PrefabTarget[] selected = [
    new(copies.RootAt(0), [eastTarget]),
    new(copies.RootAt(1), [westTarget])
];
var stamp = destination.State.Revision;
var preview = destination.UpdatePrefabs(stamp, local, revised, selected,
    policy:PrefabPolicy.Preview);
var issues = new PrefabConflict[preview.Conflicts];
var result = destination.UpdatePrefabs(stamp, local, revised, selected, issues);
```

- `Preview` reads the selection and reports the total conflict count even with an empty buffer. `Abort` is the default. Any conflict then leaves every selected placement intact.
- `KeepInstance` keeps local values where both sides changed. `TakeSource` chooses the revised value in those conflicts. Both policies preserve unrelated overrides. An unchanged mesh layout merges per material slot. An unchanged attachment list merges per script field, including field resets.
- `PrefabConflict` names the root, member, property and, where relevant, script ID and field or zero-based material slot. The result reports the total. Read up to the supplied buffer size.
- Incompatible member counts, parent changes, input lists and missing members block the whole operation under every policy. A legacy prefab stores positional local IDs. The caller must retain their meaning across revisions. For reordered siblings or replacement subtrees, place the revised branch separately.
- A successful batch uses one undo command. An already-applied revision consumes no history. Re-read the scene revision if another edit intervenes.

See the [cross-project and conflict checks](../Tests/Managed/Checks/PrefabUpdateChecks.cs) for a complete example.

## Limits and failure handling

- The project library accepts up to 4,096 regular `.cosmicprefab` files, each up to 64 MiB. Use a normalized, case-distinct filename of 1–80 characters and at most 256 UTF-8 bytes. The base name must match the saved name exactly.
- The scene holds up to 262,144 objects. The history memory budget, body limits and asset catalog still apply. The Studio dialog and agent accept 1–1,024 copies per request. The MCP client can submit at most 262,144 input bindings in a request. List and inspect return at most 128 entries per page.
- Existing object IDs, project identity, mesh slots, script availability, exposed fields, parent transforms and target IDs must all be valid. [Field migration](ScriptComponents.md#change-a-saved-field) can upgrade a copy as it enters the scene. The prefab file retains its original field data.
- References inside a prefab use local IDs starting at one. Inputs follow the last local ID. Only typed script references are remapped. IDs stored as ordinary integers or text have no such meaning.
- Place templates during editing and [choose and spawn them at runtime](GameplayScene.md#choose-a-prefab-at-runtime). Source updates require an explicit selection. Use [game checkpoints](Checkpoints.md) for supported script state during play.

See [verification and performance](PrefabEvidence.md) for the native and managed tests, the editor and agent exercises and the limits of the timing comparisons.
