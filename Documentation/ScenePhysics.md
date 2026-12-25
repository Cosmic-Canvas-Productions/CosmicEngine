# Physics in an authored scene

A scene can store a rigid body, its collider and joints on a root object. A [compound collider](#compound-bodies-hulls-and-static-surfaces) gives a single body several shapes. Cosmic builds the solver on Play, advances it at 120 Hz and discards it on Stop. A falling or rolling object needs no C# setup code. Use a [script](Physics.md#when-callbacks-run) to add forces, move a platform or react to a contact. The [Balance project](Balance.md) combines all three motion types with attached C# components.

[Add a body](#in-studio) · [Fit a model](#scaled-models-and-child-objects) · [Try a falling ball](#run-a-scene-without-scripts) · [Solver settings](#scene-physics-settings) · [MCP tools](#use-from-mcp)

## In Studio

1. Open a copy of a project in [Studio](Studio.md). Select a root with unit scale. Press **+ Rigid body**. Pick **Static** for a floor, **Kinematic** for a moving platform or **Dynamic** for an object affected by forces.
2. Select **Box**, **Sphere** or **Capsule** for a primitive. For more complex geometry, add [parts or bake a visual](#compound-bodies-hulls-and-static-surfaces). Enter dimensions in metres. A box takes half the full size on each local axis. A capsule extends along local Y. The half length excludes the two end caps. A capsule with radius 0.2 and half length 0.5 has a total height of 1.4.
3. Under **Fit box**, choose **Mesh** for this object or **Branch** to include every child. Fitting an existing rigid root keeps its pivot. Use the collider overlay to check for excess space around a mesh.
4. Set friction, bounce, collision layer and mask. The default mask selects layers 0 through 7. Select higher layers explicitly on both sides when needed. On dynamic bodies, expand **Velocity and damping** for the initial motion, gravity multiplier and drag. Select **Add body** or **Apply**. Use **Remove** to detach a saved component. Each change has one undo step.
5. Use [**Start suspended**](BodyPools.md#set-up-the-reserve) if the object should wait outside the simulation until a script activates it. Applying suspension clears the initial velocities.
6. Press **F5** to play. Select the moving object to inspect its speed. **F7** pauses, **F6** advances one fixed tick and **Esc** returns to the authored poses. Save edits with **Ctrl+S**.

The selected collider is visible through geometry in Scene view. Orange indicates a proposal, mint a solid body and lavender a sensor. Toggle the collider overlay in the viewport. The overlay belongs to Studio. It stays out of the game image and the pixels returned by `studio_frame`.

![Editing a capsule and checking its wireframe against the scene](StudioPhysics.png)

## Scaled models and child objects

Use **+ Physics root** on a scaled or parented visual. Choose World axes or Object axes when available. Set **Offset** in the chosen axes or fit a box. **Create root** gives the branch a new rigid parent. The object and its descendants retain their original IDs. The branch leaves its former parent and stops following it. Undo puts the whole branch back. Finish any pending transform edit first.

A body must have no parent and a right-handed, orthonormal transform. Keep scale, reflections and shear on child meshes. If preserving world positions would lose too much precision, the command rejects the entire change. Choose a pivot closer to the model. The [group operation](../Engine/Scene/TransformGraph.cpp) checks the descendants too.

A mesh fit encloses the transformed local bounding boxes of mesh instances. It can leave gaps on an angled, curved or hollow model. The calculation uses conservative rounding. A centered fit checks the actual rounded pivot again. A flat mesh gets at least 0.01 m on each half axis. A fit outside the body limits has no suggested box. Moving the geometry after a fit can invalidate the proposal. Studio rechecks before applying it.

[Imported geometry](Content.md) supplies its own bounds. For procedural assets, use a [version 2 catalog](../Samples/Games/Orbit/Orbit.assets.json) with `bounds` on each mesh in minimum XYZ, maximum XYZ order. The player validates these entries against the mesh provider. A version 1 catalog still works for rendering. Fitting reports missing extents if any required mesh lacks bounds. An empty branch has zero meshes. Press **F** to frame the selected branch in Studio.

## Compound bodies, hulls and static surfaces

In **Physics and contacts**, choose **Compound** to edit each part's shape, local centre and unit quaternion in XYZW order. A compound has one mass, material, layer filter and body ID. Part offsets are relative to the body's pivot. The solver derives the centre of mass separately. Parts move together, so wheels modelled this way contribute to contact and support without independent suspension or steering.

For an indexed visual, **Bake collision** can use one mesh or a whole branch. Choose the simplest geometry that captures how the game interacts with the asset.

| Bake as | What the solver receives |
| --- | --- |
| Box per mesh | Local boxes covering individual mesh instances, combined into a rigid compound |
| Hull per mesh | A compound of convex volumes, preserving space between separate meshes |
| Convex hull | A single convex volume around the selected points, filling recesses |
| Triangle mesh | The indexed surface, including holes and concave sections, on a static body |

Use noncoplanar points for a hull. Inspect a hull made from a dense source and split it into smaller volumes where important details disappear. Jolt retains up to 256 extreme points on the final hull. A triangle mesh uses counterclockwise front faces. The baker preserves facing when a visual is mirrored and reports how many degenerate triangles it omitted. Static triangle meshes can be part of a static compound. For moving concave objects use multiple convex parts.

**Apply** stores a self-contained collider in the scene. The source visual remains editable. Bake again after a geometry change. A catalog with only bounding boxes supports a box fit. Surface and hull baking require indexed source geometry. The editor draws sampled outlines for dense shapes. Use a physics query to check a narrow gap or exact hit location.

### Connect bodies

Select a dynamic body and choose **Add joint**. Set **Other ID** to zero for a world anchor or enter the ID of another body. Each joint starts at the authored relative pose. Pivot and axis are local to the dynamic body. Use a unit axis and an interval containing zero.

| Joint | What can move | Limits and friction |
| --- | --- | --- |
| Hinge | Rotation around its axis through the pivot | Radians within ±π, torque in N m |
| Slider | Translation along its axis | Metres, force in N |
| Point | Rotation in any direction around the pivot | None |
| Fixed | Neither translation nor rotation relative to the anchor | None |

Connected bodies ignore each other's collisions unless you enable **Collide connected**. The collision masks still apply. Suspending either body also suspends their joint. Remove a joint before deleting only its other body, or change both bodies together in a batch. Duplicate a complete assembly to remap the copied internal references. A reference to a body outside a captured prefab becomes an input. Bind that input to a body when placing the prefab.

For example, build a chassis with four rigid contact points or attach a swinging door to the world in C#.

```csharp
var wheel = Collider.Sphere(.3f);
var chassis = BodyDefinition.Dynamic(Collider.Compound(
    new ColliderPart(Collider.Box(new Vector3(.9f, .22f, 1.65f))),
    new ColliderPart(wheel, new Vector3(-.85f, -.3f, -1.2f)),
    new ColliderPart(wheel, new Vector3( .85f, -.3f, -1.2f)),
    new ColliderPart(wheel, new Vector3(-.85f, -.3f,  1.2f)),
    new ColliderPart(wheel, new Vector3( .85f, -.3f,  1.2f))), 950);
var door = BodyDefinition.Dynamic(Collider.Box(new Vector3(.5f, 1, .05f)), 12)
    .WithJoints(BodyJoint.Hinge(new Vector3(-.5f, 0, 0), Vector3.UnitY, 0, 1.6f,
                                frictionTorque: .4f));
```

A body accepts up to 1,024 parts, 1,048,576 source vertices, 1,048,576 triangles and 256 joints. Build nested shapes in C# if convenient. `Collider.Compound` flattens them and composes their local transforms. Scene files store the resulting flat array.

### Fit an animated character

In **Fit pose**, choose **Rest** or select a clip and enter the time in seconds. Under **Fit box**, choose **Mesh** or **Branch**. **Use interval** measures several poses, including both endpoints. It encloses the sampled positions only. Add more samples or include particular poses if the character reaches further between frames. Bake surfaces and hulls at one pose. A baked shape stays rigid as the animation plays.

```csharp
var reach = new CollisionPose(2, .5);
var bounds = project.Bounds(revision, id, pose: reach);
var poses = CollisionPose.Interval(2, 0, 1, 9);
var envelope = project.FitBoxForPoses(revision, id, poses, recenter: true);
var baked = project.FitCollider(revision, id, CollisionFitKind.ConvexHull, pose: reach);
```

Choose 2 to 4,096 samples for an interval. `Bounds`, `FitBox` and `FitCollider` default to `CollisionPose.Rest`. A fit uses a private sample of the character and leaves the current animation alone. Pass a rigid world `frame` to fit an existing body at its own pivot.

## Run a scene without scripts

Extract the [managed Windows kit](../build/Cosmic-206/Cosmic-Managed-Windows-x64.zip) in a writable folder. Save this as `Drop.scene.json` there. The two shapes are enough for a headless simulation. There is no camera or renderable mesh in this file.

```json
{
  "cosmicScene": 3,
  "lastId": "2",
  "objects": [
    {"id":"1","parent":"0","name":"Floor",
     "local":[1,0,0,0,0,1,0,0,0,0,1,0,0,-0.5,0,1],
     "body":{"motion":"static","collider":{"type":"box","halfExtents":[3,0.5,3]},"layer":0,"mask":2}},
    {"id":"2","parent":"0","name":"Ball",
     "local":[1,0,0,0,0,1,0,0,0,0,1,0,0,2,0,1],
     "body":{"motion":"dynamic","collider":{"type":"sphere","radius":0.25},"layer":1,"mask":1,"continuous":true}}
  ]
}
```

In PowerShell, from the extracted kit, run these two independent plays.

```powershell
$tool = '.\bin\Cosmic.Tools\release\Cosmic.Tools.dll'
dotnet $tool --scene .\Drop.scene.json --ticks 30 --body 2
dotnet $tool --scene .\Drop.scene.json --ticks 360 --physics
```

At tick 30 the ball was at Y = 1.6846 m in the [local run](../build/core147/DropScene2/Result.txt). At tick 360 it was asleep at Y = 0.249 m on the floor. Use `--contacts` in place of `--physics` for transitions on the last tick. The CLI returns up to 128 bodies or events. The MCP and C# interfaces can read further pages.

## File format

The scene writer selects the lowest version that can store every authored feature. Primitive bodies need `cosmicScene` 3 or later and [saved solver settings](#scene-physics-settings) need at least 4. Compounds, hulls, triangle meshes, joints, layers above 7, masks above 255 and continuous sensors require `cosmicScene` 7 or `cosmicPrefab` 4. Scenes 1 through 6 and prefabs 1 through 3 still load with their original collision filters and discrete sensor behavior. Earlier formats reject advanced fields. Omit `body` on objects without physics. Only `motion` and `collider` are required inside a body. The writer elides defaults.

| Setting | Default | Accepted values |
| --- | --- | --- |
| `motion` | Required | `static`, `kinematic` or `dynamic` |
| `collider` | Required | Set `type` to `box` with `halfExtents` [X, Y, Z], `sphere` with `radius` or `capsule` with `radius` and `halfCylinderLength`. Primitive dimensions are 0.01 through 10,000 m. For other types see below. |
| `joints` | None | Array on a dynamic body. Each joint has a `type`, `pivot` [X, Y, Z] and optional `other` object ID. Omit `other` for the world. |
| `layer`, `mask` | 0, 255 | Layer 0 through 31 and an unsigned 32-bit mask. Both masks must admit the other layer. Use 4294967295 to select all layers. |
| `mass` | 1 kg for dynamic, 0 otherwise | 0.001 through 1,000,000 kg on dynamic bodies. Zero on other bodies. |
| `friction`, `restitution` | 0.5, 0 | Friction 0 through 10. Bounce 0 through 1. |
| `linearDamping`, `angularDamping` | 0.05 each | 0 through 1 |
| `gravityFactor` | 1 | −100 through 100 |
| `linearVelocity`, `angularVelocity` | [0, 0, 0] | Only dynamic bodies can start moving. Speeds are limited to 1,000 m/s and 200 rad/s. |
| `sensor` | false | Report contacts without applying a collision response. |
| `startSuspended` | false | Wait outside simulation and ray queries until `Resume`. Requires zero initial linear and angular velocity. |
| `continuous` | false | Enable continuous collision on a dynamic solid, or [swept detection](Physics.md#fast-sensors-and-collision-layers) on a sensor of any motion type. |
| `neverSleep`, `lockRotation` | false | Dynamic only. Rotation lock requires zero initial spin. |

A `convexHull` stores `vertices` as XYZ triples. A `triangleMesh` adds a flat `indices` array with three zero-based indices per face. A `compound` stores `parts`. Each part has a non-compound `shape` and optional local `position` [X, Y, Z] and `rotation` [X, Y, Z, W]. The defaults place it at the body origin with identity rotation.

A `hinge` or `slider` requires `axis`, `minimum` and `maximum`. Its optional `friction` defaults to zero. A `point` or `fixed` joint omits those fields. For joints between two bodies, `collideConnected` defaults to false. See [Connect bodies](#connect-bodies) for units.

The example assigns layer 1 to the ball. A mask of 2 on the floor admits layer 1 because bit 1 is set. The ball's mask of 1 admits layer 0. All numbers must be finite. Body positions are limited to ±100,000 m per axis. The [shared validation rules](../Engine/Core/BodyRules.hpp) run when setting a body and at solver creation. The scene and solver each support up to 65,536 bodies. A valid large scene can still exceed the chosen solver or machine budget. See [physics limits](Physics.md#capacity-and-failure).

## Use from C#

Use `SceneObject.Body` for the saved definition. `NewObject.Body` supplies a body during creation. `Project.SetBody` replaces a definition. Passing `null` removes it. `Project.SetBodies` applies 1 through 1,024 changes as a single undo step. Invalid, stale or duplicate entries reject the group. Read the new revision after each successful command.

```csharp
using Cosmic;

static void ChangeBall(Project project, ulong id)
{
    var before = project.State.Revision;
    var body = BodyDefinition.Dynamic(Collider.Sphere(0.25f), 1.25f) with
    {
        Flags = BodyFlags.Continuous,
        Layer = 1,
        Mask = 1,
        Restitution = 0.35f
    };
    project.SetBody(before, id, body);
}
```

Use `Project.Bounds` for a measurement or `Project.FitBox` for the extent and suggested box. `Project.Group` moves one or more disjoint branches under a new root. A group can include a pivot and a body in the same command.

The engine registers authored bodies before `OnStart`. Every script can call `item.Physics.TryGetAuthoredBody` during that callback. A script that calls `AddBody` on an occupied object will fail startup. Use `TryGetBody` once the solver exists in `OnReady`. `item.Physics.Definition(handle)` reports the registered settings, including script-created bodies. After startup, send forces or kinematic targets through physics. Writing the same body's transform directly fails the play. Game scripts can read resulting contacts and poses in `AfterPhysics`. See the [beam component](../Templates/Beam.cs.in) for a complete example.

For tools, `Project.PhysicsStatus`, `TryReadBody`, `TryReadBodyDefinition`, `CopyBodyPoses` and `CopyContacts` take a current play revision. Copy into caller-owned spans for repeated queries. See [body access](../Engine/Scripting/BodyComponents.cs).

## Use from MCP

A person and a local agent can work on the same document. Start a [shared Studio session](Studio.md#working-with-an-mcp-client). Keep the revision from each reply. A revision includes the play tick. On a conflict, read the current state and reconcile the change first.

| Intent | Tool and arguments |
| --- | --- |
| Inspect | `scene_status`, then `scene_get` with an ID string. Check `canHostBody` and any saved `body`. |
| Measure | `scene_bounds` with `revision` and `id`. Descendants are included by default. Supply `frame` as 16 numbers like `scene_get.world`. The default is the world frame. |
| Fit a character | In `scene_bounds`, set `clip` and `seconds`. Supply `endSeconds` and `samples` to measure an interval. |
| Bake collision | In `scene_bounds`, set `collision` to `compoundBoxes`, `compoundHulls`, `convexHull` or `triangleMesh` for one pose. Apply `collision.collider` at `collision.pivot`. |
| Fit an existing root | Use its rigid world frame. Pass `box.collider` with the desired motion and settings to `scene_set_bodies`. Each item in `changes` contains an `id` and a complete `body`. Explicit `null` removes it. |
| Fit a new root | Measure with `recenter=true`. Pass the result's `box.pivot`, collider, motion, `name` and `members` to `scene_group`. The result's `selection` is the new root ID. |
| Simulate | Call `play_begin`, `play_step`, `play_physics` and `play_end`. See the [suspended state and counters](BodyPools.md#work-with-mcp). Pause a running Studio game first for stable multi-page reads. |
| Inspect a tick | Supply `id` for one body or use `offset` and `limit` up to 128. Use `contacts=true` for added and removed events. Rotations use XYZW quaternion order. The normal on an added contact points from the first object toward the second. |

`scene_create_batch` also accepts body definitions at creation. Use `scene_undo` in edit mode to revert a command. [The protocol implementation](../Tools/Authoring/PhysicsTools.cs) shares the project validation and command history with Studio. The [test results](ScenePhysicsEvidence.md) cover round trips, rejected edits, fitting, physics and collaboration.

## Scene physics settings

Use **Tools → Physics and contacts → Solver** while editing. Set the gravity and substeps, then choose **Save settings**. Save the scene to keep the change. Undo restores the previous settings in one action.

![Studio showing the saved physics options for a scene with gravity directed down the Y axis.](StudioSettings.png)

**Earth** sets gravity to the usual downward acceleration. **Zero** removes gravity. **Use engine defaults** resets all the values and leaves the scene in charge. To give control back to scripts, uncheck **Save settings in scene** and apply. These choices matter even when all the numbers match the defaults.

The dialog keeps a local draft. If an agent changes a different value, Studio keeps that edit. This also applies to different gravity axes. Conflicting changes ask for review before replacement. If the scene changes again during review, apply again using the new revision. Closing the dialog with **Cancel** discards your draft.

### Who configures play

A scene with saved settings supplies them to every script from `OnStart`. The engine constructs a solver only if there are bodies. A second call to `Configure` in a scene with saved options fails startup. When there are no saved options, one component may configure the solver. Otherwise Cosmic uses the defaults.

For a game that supports both workflows, give one script the following startup logic.

```csharp
public override void OnStart(ScriptContext item)
{
    if (!item.Physics.TryGetAuthoredSettings(out _))
        item.Physics.Configure(new PhysicsSettings { Substeps = 2 });
}
```

[Balance](Balance.md) requires at least two substeps. Existing Balance projects can continue using their original script configuration. Update the [beam component](../Templates/Beam.cs.in) before saving settings in an older project. Relay still configures its own world.

### Limits and defaults

A [scene file](../Engine/Scene/Document.cpp) stores a `physics` object at the top level and sets `cosmicScene` to at least 4. For example, `"physics":{"substeps":2}` splits the 1/120 s tick into two solver steps. Gameplay scripts still receive one fixed update. An empty object saves the defaults. Omit the entire property to leave configuration to scripts. Omit individual entries in a file to use their defaults.

| Field | Default | Allowed values |
| --- | --- | --- |
| `gravity` | `[0,-9.81,0]` | X, Y and Z in m/s². Each component from −10,000 to 10,000 |
| `workers` | 1 | 1 to 16 including the calling thread |
| `substeps` | 1 | 1 to 8 per simulation tick |
| `maxPairs` | 4,096 | 64 to 1,048,576 |
| `maxConstraints` | 2,048 | 64 to 262,144 |
| `maxContactEvents` | 1,024 | 1 to 1,048,576 |
| `maxCommands` | 4,096 | 1 to 524,288 |
| `scratchBytes` | 4,194,304 | 1,024 to 536,870,912 bytes |

These are [accepted input ranges](../Engine/Core/BodyRules.hpp). Available memory and the actual workload determine practical capacities. A larger limit can reserve more memory for every running world. Use [physics statistics and diagnostics](Physics.md) when tuning a game.

### Inspect or edit settings from tools

Use the [drop example](#run-a-scene-without-scripts) above. Run this in the same extracted folder. The commands create a separate copy with zero gravity and inspect it before and during play. The sphere should stay at Y = 2 m through tick 360.

```powershell
$tool = '.\bin\Cosmic.Tools\release\Cosmic.Tools.dll'
$scene = Get-Content -LiteralPath .\Drop.scene.json -Raw | ConvertFrom-Json
$scene.cosmicScene = 4
$scene | Add-Member -NotePropertyName physics -NotePropertyValue @{gravity=@(0,0,0);substeps=2}
New-Item -ItemType File -Path .\Float.scene.json -Value ($scene | ConvertTo-Json -Depth 20) | Out-Null
dotnet $tool --scene .\Float.scene.json --physics-settings
dotnet $tool --scene .\Float.scene.json --ticks 360 --physics-settings
dotnet $tool --scene .\Float.scene.json --ticks 360 --body 2
```

- In MCP, call `scene_physics_settings` with the current `revision`. The reply shows `saved`, `settings` and, when there is a running solver, `active`. Active values can differ from the defaults in a script-configured scene.
- In edit mode, call `scene_set_physics_settings` with `revision` and a patch such as `"settings":{"substeps":2}`. Missing or null members keep their current values. Specify the full three-component gravity vector when changing it. An empty patch saves the current values. To remove the settings, omit the patch and send `"clear":true`. Use the new revision for the next command. `studio_status` shows `physicsPanelOpen` and `physicsPending` for the shared window.
- In C#, call [`Project.GetScenePhysics`, `SetScenePhysics` or `ActivePhysicsSettings`](../Engine/Scripting/ScenePhysics.cs) with an up-to-date revision. `SetScenePhysics` takes the whole settings record. Pass `null` to remove it. In a running component, `item.Physics.Settings` reads the active solver settings.
