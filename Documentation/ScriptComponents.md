# Script components and scene settings

Cosmic creates a behaviour for each script attached to an object. The engine starts the scene, advances simulation at 120 Hz and tears down the behaviours when play ends. Authors can change a component's settings in the [local inspector](../Tools/ManagedKit/README.md#inspect-and-change-a-component) or over [MCP](Managed.md#local-mcp-server). Both use the same [scene commands](../Engine/Scene/Session.cpp). Each process opens its own project session.

## Try it in the starter

Extract the [Windows C# starter](../build/Cosmic-206/Cosmic-Managed-Windows-x64.zip) and use PowerShell in that folder. Build only trusted game code. To see the complete script catalogue and object index, run the first two commands. The third inspects the pole star. The last two change its height and direction in a new copy and launch that copy.

```powershell
.\Project.ps1 -Meridian -BuildOnly
.\Project.ps1 -Meridian -Inspect
.\Project.ps1 -Meridian -Inspect -ObjectId 13 -Component 4109
.\Project.ps1 -Meridian -Inspect -ObjectId 13 -Component 4109 -Set 'Height=0.98','Reverse=true' -SaveAs Raised.scene.json
.\Project.ps1 -Meridian -Scene .\Raised.scene.json
```

Align both dials beneath the top marker with A/D and W/S and release the controls. The jewel rises higher and spins in reverse. To reset its height while retaining the other setting, inspect the saved copy and supply a new destination.

```powershell
.\Project.ps1 -Meridian -Inspect -Scene .\Raised.scene.json -ObjectId 13 -Component 4109 -Reset Height -SaveAs Reversed.scene.json
```

Use `-Attach` to append a registered script, optionally setting fields in the same command. Use `-Detach` by itself to remove that script and its settings. The installer and inspector never overwrite an existing destination. `-WithoutScripts` reads stored data without loading a game assembly. The server and inspector do not execute behaviour constructors to obtain defaults. Omitted values come from the actual instance when play begins.

In a source build, the same interface is available on [Cosmic.Tools](../Tools/Authoring/Inspector.cs). Supply a scene and its provider for asset checks. Paths, including the trusted DLL, come from the operator.

```powershell
$tool = '.\out\Managed\bin\Cosmic.Tools\release\Cosmic.Tools.exe'
$orbit = @('--scene','Samples\Games\Orbit\Observatory.scene.json','--catalog','Samples\Games\Orbit\Orbit.assets.json',
           '--scripts','out\Managed\bin\Orbit\release\Orbit.dll')
& $tool @orbit --inspect --object 1 --component 1001 --set 'Rate=-1.5' --save-as .\Reverse.scene.json
.\PlayOrbit.cmd .\Reverse.scene.json
```

## Write a component

For large groups of adjacent instances, see [batched fixed updates](Phase2F.md#fixed-updates). A component may implement `IFixedBatch` instead of overriding `FixedUpdate`. Ordinary components need no change.

This example moves a root object to follow a second object's world position. Root objects have no parent, so their local and world translations share the same coordinates. Place this class in your game's project. Attach script `7002` to the follower, give `Target` a valid object ID and set `Offset` if needed.

```csharp
using Cosmic;
using System.Numerics;

[Script(7002)]
public sealed class Follow : Behaviour
{
    [Expose(1)] public ObjectReference Target;
    [Expose(2)] public Vector3 Offset = new(0, 1, 0);
    [Expose(3, Minimum = 0, Maximum = 50)] public float Speed = 5;

    public override void FixedUpdate(ScriptContext item)
    {
        if (!Target.IsSet) return;
        var destination = item.WorldOf(Target).Translation + Offset;
        var delta = destination - item.Local.Translation;
        float distance = delta.Length();
        float travel = Speed * (float)item.Time.DeltaSeconds;
        if (distance > 0) item.Local.Translation += delta * MathF.Min(1, travel / distance);
    }
}
```

Use a public, concrete behaviour with a public parameterless constructor. Choose a unique nonzero script ID and a nonzero 32-bit field ID unique within that script, including inherited fields. Keep these numbers through renames. Only mutable public instance fields opted in with `[Expose]` are published. Static fields, properties, unsupported types and duplicate IDs cannot become settings. Range endpoints are inclusive and apply to authored scalar overrides. The script author controls initializers and any later changes made in code.

| C# field | Scene type | MCP value | Inspector example |
| --- | --- | --- | --- |
| `bool` | `bool` | `"boolean":true` | `Reverse=true` |
| `int` | `int` | `"integer":-2` | `Priority=-2` |
| `float` | `float` | `"number":2.5` | `Speed=2.5` |
| `System.Numerics.Vector3` | `vector3` | `"vector":[0,1.5,0]` | `Offset=0,1.5,0` |
| `ObjectReference` | `object` | `"target":"27"` | `Target=27` |
| `string` | `text` | `"text":"North Ω"` | `Caption=North Ω` |

The inspector accepts an exact field name or its numeric ID. Use a decimal point. Quote each assignment in PowerShell, including comma-separated vectors. The first equals sign splits the assignment. Text permits 1,024 UTF-8 bytes and excludes NUL. Numbers and vector components must be finite. Field lists accept up to 64 overrides per attachment and 256 total per object. A document still has a 64 MiB limit.

## Reusable components and typed settings

A game can share components through a sibling DLL. The project loader discovers public `[Script]` types in the verified managed dependency set. Reference the component library from the game build, or declare `[assembly: GameDependency("GameComponents.dll")]` for a library used only through metadata. Keep it alongside the game's entry assembly. A custom host passing an already loaded `Assembly` uses the explicit declarations to select trusted libraries. Duplicate script IDs report both types. The entry assembly owns global game-state declarations.

```csharp
public enum Mode : short { Automatic=1, Manual=2 }

public struct PaintSettings
{
    [Expose(1)] public Mode Mode;
    [Expose(2, Asset=AssetKind.Material)] public AssetReference Paint;
}

[Script(7003)]
public sealed class PaintTool : Behaviour
{
    [ExposeGroup(100)] public PaintSettings Primary;
    [ExposeGroup(200)] public PaintSettings Secondary;
}
```

Groups are mutable public struct fields. Offsets add to nested current and former IDs, so `Primary.Paint` has key 102 and `Secondary.Paint` has key 202. Only annotated leaves bind. Initializers on all other members survive. `DescribeScript` reports dotted names, enum options, flag support and asset kinds. Use `ScriptField.Choice(7003, 101, Mode.Automatic)` and `ScriptField.Asset(7003, 102, materialId)` for typed edits.

Enum constants must fit a signed 32-bit scene integer. `[Flags]` permits combinations of known bits. Asset references carry a mesh, material or script kind. They store canonical unsigned decimal text to retain all 64 bits, with zero meaning unassigned. Script IDs must be registered. The host checks mesh and material IDs against a loaded catalog. Scene field and text budgets still apply after flattening groups.

See [gameplay scene access](GameplayScene.md) for runtime queries and [the nested setting checks](../Tests/Managed/Checks/SettingsChecks.cs) for a complete round trip.

## Edit through MCP

1. Inspect `scene_script_types` and `scene_list`. Use `scene_scripts` to assign the desired ordered list of script IDs when needed.
2. Call `scene_script_fields` with `{"script":"4109","id":"13"}` in Meridian. The response includes the schema, saved values and current revision. Omitting `id` returns the registered schema alone. With no trusted assembly, supply both IDs to read stored overrides. The schema will be empty and `registered` false.
3. Call `scene_set_script_fields` with the same IDs, `revision` from the last state and the complete replacement `values` for that attachment. Keep any existing values that should survive. An empty list restores all initializers. A stale revision rejects the command.
4. Call `play_begin`, `play_step` and optionally `scene_preview` to see the effect. Stop with `play_end`. Use `scene_undo` or `scene_redo` in edit mode. Persist the result with `scene_save_copy` when the server has a save directory.

For a new group, this is the `objects` array for `scene_create_batch` in a game containing the example `Follow` component. It uses a zero-based index to target the second new object, including when that object has no script. Use the existing object's ID in `target` for a link outside the group.

```json
[
  {
    "name": "Follower",
    "scripts": ["7002"],
    "fields": [
      { "script": "7002", "field": 1, "targetIndex": 1 },
      { "script": "7002", "field": 2, "vector": [0, 1.5, 0] },
      { "script": "7002", "field": 3, "number": 2.5 }
    ]
  },
  { "name": "Anchor" }
]
```

Use `scene_set_script_fields_batch` for up to 262,144 existing components within the document and undo budgets. Supply a revision and a `changes` array. The following example assumes followers with IDs 4 and 5 and a shared anchor with ID 9. Use the actual IDs returned by your server.

```json
[
  { "id": "4", "script": "7002", "values": [{ "field": 1, "target": "9" }, { "field": 3, "number": 2.5 }] },
  { "id": "5", "script": "7002", "values": [{ "field": 1, "target": "9" }, { "field": 3, "number": 4.0 }] }
]
```

Each object and script pair must occur once at most. A malformed entry rejects the whole batch. A change to several components creates one undo action. Submitting the current values again leaves the revision unchanged. The two field-editing tools require a registered assembly. The operator controls which assembly loads.

## Read live component state

Use a saved field for an initial setting such as cart speed. Use a live field for values computed during play, such as a score or the number of ticks until an event. In [Switchyard](Switchyard.md) the two appear separately on the same controller. The live fields are visible only to a tool that has loaded the trusted assembly.

```csharp
using System;
using Cosmic;

[Script(7003)]
public sealed class Travel : Behaviour, IPlayReady
{
    [Expose(1, Minimum = 0, Maximum = 50)] public float Speed = 3;
    [Observe(10)] public float Distance;
    [Observe(11)] public bool Moving;

    public void OnReady(ScriptContext item) => Distance = 0;

    public override void FixedUpdate(ScriptContext item)
    {
        float change = item.Move.X * Speed * (float)item.Time.DeltaSeconds;
        Moving = change != 0;
        Distance += MathF.Abs(change);
        item.Local.M41 += change;
    }
}
```

`IPlayReady` is optional. Its single `OnReady` callback occurs after all `OnStart` calls and before the first pose is published. Both passes see tick zero, the same initial world and any preceding local writes. Use the second pass when another component must register first. Failure in either pass restores the document, stops every successfully started component in reverse order and releases shared services.

The [inspector](../Engine/Scripting/Observation.cs) accepts up to 64 observed fields per type in addition to the 64 editable settings. Mark a public instance field, including a readonly field, with a unique nonzero ID. Use the same six types as saved settings. An observation cannot share its name or ID with a saved field or another observation. Only fields are read. The inspector never calls a property getter or writes an observation back into a document.

- In C#, call `project.DescribeObservations(scriptId)` for the names and types. During play, `project.Observe(revision, objectId, scriptId)` returns a copy in numeric field order. An invalid number, text outside the saved string limits, or a reference to an expired play session rejects the whole reading.
- In the starter, inspect the component with `-Inspect`. Read it after idle ticks with `-Observe -ObjectId ID -Component SCRIPT -Ticks 43`, or replace `-Ticks 43` with `-Replay FILE -AtTick 43` to apply the first 43 recorded inputs. The [Switchyard example](Switchyard.md#inspect-a-decision) shows both an early decision and final verification.
- In MCP, call `scene_script_fields` to see `schema`, `values` and `observations`. When the trusted assembly declares observations, `play_observe` accepts the current play `revision`, object `id` and `script`. A stale revision fails. A successful read leaves the revision unchanged.

Live values can change on each tick. Use a single revision across reads. The dispatcher builds its lookup at play startup and only copies field values when asked. The caller pays for reflection and an owned result on inspection. There is no polling pass in the fixed-update loop.

## Change a saved field

Keep the same script and field IDs when renaming a C# member. A saved value uses those numbers. Renaming `DegreesPerSecond` to `Speed` in the [desk fan project](Projects.md) needs no conversion.

To replace a field ID, put `FormerField` on the **new** field. For example, to move the fan's speed from field 1 to field 8, replace its declaration with the following code.

```csharp
[FormerField(1)]
[Expose(8, Minimum = -180, Maximum = 180)]
public float DegreesPerSecond = 45;
```

You can also change the numeric type. Give the previous type explicitly, even when keeping the ID. To move directly from the original fan's float field 1 to an integer field 8, use this declaration instead.

```csharp
[FormerField(1, ScriptFieldKind.Float)]
[Expose(8, Minimum = -180, Maximum = 180)]
public int DegreesPerSecond = 45;
```

1. On a copy of the original project, save an override of 60. Edit it to 105.5, apply and undo. The current value is now 60 and redo retains 105.5.
2. Save the C# change to an integer and build with Ctrl+Shift+B. A build that would round the redo value fails. The previous code, current scene and redo command remain available. Your edited source stays on disk.
3. With the previous code active, set the value to 105. The new edit replaces that redo branch. Build again. Check field 8, then undo and redo the edit. The inspector should show 60 and 105 on the new field.
4. Save As to a separate file and reopen it. Review other scenes and replays before removing a former field. Cosmic does not scan or rewrite every file in your project.

### What gets converted

- Every scene load using declared former fields checks the saved script attachments and overrides. A [code replacement](ScriptReload.md) also checks retained undo and redo data, including deleted objects and detached components. The operation must succeed for **every** saved value. It adds no command to the undo stack.
- A declaration without a type accepts the current type. A different type is allowed only between `int` and `float`. A number must survive conversion exactly and fit the new range. Fractional values such as 105.5 cannot become integers. The integer 16,777,217 cannot become a single-precision float. A link remains a link to the same object. Missing overrides continue to use the current initializer.
- Each former pair of ID and type maps directly to one current field on the same script. A field may have several former spellings. Do not reuse another current ID or write both old and new values in a scene. Conflicting saved values fail even if their contents match. Each script can have 64 exposed fields and 64 former declarations.
- Changes occur in memory. Studio marks an upgraded scene as modified and shows conversion counts in the console. An upgrade confined to undo or redo leaves the current save point intact. Keep the old source and scene together until you have verified the new copy.
- In MCP, inspect `former` and `lastMigration` in `scene_script_fields`. Send edits using the **current** field ID. The build or reload response includes `migration`. Counts cover the project. `objects` and `fields` count changed live objects and saved overrides, `historyValues` counts changed copies in undo and redo, and `states` counts affected positions in the history. C# exposes [`Project.DescribeFormerFields` and `Project.LastScriptMigration`](../Engine/Scripting/ReloadScripts.cs).

## Lifetime and compatibility

- [Scene versions 2 to 5](Scenes.md#script-overrides) store authored overrides. A [saved body](ScenePhysics.md) requires version 3 or later. [Saved solver settings](ScenePhysics.md#scene-physics-settings) need version 4 or later and [scene lighting](Scenes.md#scene-lighting) uses version 5. Documents with none of these features write version 1. Duplicating a hierarchy redirects internal references to the copied objects. External targets stay shared. Deleting a target clears incoming references to zero. Undo restores those references. Removing a script discards its overrides. Reordering attachments preserves them.
- [Project](../Engine/Scripting/ProjectFields.cs) provides `DescribeScript`, `GetScriptFields`, `SetScriptFields` and `SetScriptFieldsBatch`. The native [session](../Engine/Scene/Session.hpp) checks references, attachment IDs, types, sizes, history limits and revisions. The [dispatcher](../Engine/Scripting/ScriptFields.cs) checks the selected assembly's exposed fields before accepting an override or constructing a behaviour for play.
- Placing a [prefab](Prefabs.md#position-and-connections) remaps references inside each copy and requires a binding for each distinct external reference. Duplicating an object directly in the scene keeps its external targets.
- Keep the script ID stable. For a field ID or type change, check the [conversion rules](#change-a-saved-field) before rebuilding. To remove an override, reset it by numeric ID while the previous code is still available. Keep old scenes until repaired copies replay successfully. Changing an initializer affects scenes that omit that field.
- Cosmic assigns overrides after construction and before `OnStart`. `WorldOf` reads the beginning of the current phase, independent of callback order. A target may be another script's object, an unscripted child or the same object. Cyclic script links are legal. Transform parenting must stay acyclic. Stored references never retain native pointers. A reference captured during a previous play or in another project cannot be used in a new one.
- [ScriptWorld](../Engine/Interop/ScriptWorld.cpp) resolves rows at startup, appends each distinct unscripted target once and commits changed local transforms for scripted objects and physics bodies. Each phase crosses the [versioned C interface](../Engine/Interop/ScriptABI.h) as a single batch. Field records are delivered only at startup. Match the native and managed binaries when deploying. ABI 37 supports [tracking changed body rows](EngineCore.md#body-membership-and-script-rows). ABI 36 added suspension, ABI 35 the [content cache](ContentCache.md) and ABI 34 [model placement](Models.md). ABI 33 added the storage estimate for a decoded prefab. ABI 32 added [prefab capture and placement](Prefabs.md). ABI 31 added an optional confirmation after a successful tick for [checkpoint requests](Checkpoints.md#save-at-a-milestone). ABI 30 added saved solver settings. ABI 29 added field migration. ABI 28 added [saved physics](ScenePhysics.md), grouping, bounds queries and asset capture for [game export](Export.md) to the editor operations in ABI 24. It retains parent flags for [physics registration](Physics.md#body-rules), grouped field edits, [logical actions](Actions.md), streamed replay samples, the [script log](ScriptDiagnostics.md) and [script replacement](ScriptReload.md).
- Scene previews omit script bindings and settings. Changing an override alone can reuse the authored image. Advance play to see the new behaviour. GPU texture changes are separate from script settings. For controlled image comparisons, use the [offscreen reload schedule](Managed.md#replaying-an-art-change).

See the [component measurements](ComponentEvidence.md) for checked scenarios, costs and remaining constraints.

