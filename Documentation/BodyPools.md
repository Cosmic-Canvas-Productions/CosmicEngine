# Reuse a rigid body during play

A marble can wait on a rack, enter the solver, roll across the table and return to its socket. The object stays visible and keeps its ID, attached scripts, children, collider and body handle throughout the play. A suspended marble has no velocity, collisions or ray hits. A sleeping marble still collides and can wake up.

![The ivory marble moves while the turquoise marble waits in its socket](MarbleRack.png)

## Run Marble Rack

Extract the [Studio kit](../build/Cosmic-206/Cosmic-Studio-Windows-x64.zip) into a new writable directory. Use PowerShell from that directory and the .NET 10 SDK. Run only trusted projects. The [example script](../Samples/Games/MarbleRack/Rack.cs) controls the [scene](../Samples/Games/MarbleRack/Game.scene.json). The first two commands build the game and inspect it without opening a window. The final command prints a local MCP configuration.

```powershell
$rack = @{
    GameDirectory = ".\MarbleRack"
    Catalog = ".\Game\Orbit.assets.json"
    Scene = ".\MarbleRack\Game.scene.json"
}
.\Project.ps1 @rack -BuildOnly
.\Project.ps1 @rack -Observe -ObjectId 1 -Component 7120 -Ticks 181
.\Project.ps1 @rack -McpConfig
```

At tick 181, the ivory marble returns to the left socket and the turquoise marble starts moving. Expect `Turns = 2`, `Stored = 1` and `Changes = 2`. Each observation starts a fresh play.

Run `.\Project.ps1 @rack -Studio` to open the scene or `.\Project.ps1 @rack` to watch it in the player. In Studio, press **F5** to play. Use **F7** to pause and **F6** to step. Select **Ivory marble** or **Sea glass marble** in the hierarchy. Stop with **Esc**. Select **Marble rack** to inspect the two exposed references on the Rack component. Set **Lift** to 3, apply the settings and play again to see a lower arc. With the supplied scene the marble reaches 1.357 m at tick 56 with the default lift, or 0.603 m after the edit.

## Set up the reserve

1. Give each reusable object a [rigid body](ScenePhysics.md#in-studio). Use a parentless rigid transform. Put scale on visual children.
2. Select **Start suspended** in the rigid body inspector and apply. This setting clears the initial linear and angular velocities. Other settings such as friction and damping still apply. The editor asks for review if applying would erase a launch velocity changed by another writer.
3. Attach a script to manage the reserve. Give it an exposed `ObjectReference` for each marble. Resolve handles with `TryGetBody` in `IPlayReady.OnReady` and keep the starting `BodyPose` for each socket. Resolve the references again on every play.
4. During **Play**, a body outside the solver shows **Suspended** in the live inspector. Select a child mesh to inspect its visual transform separately. Stopping a play restores the scene.

[Start suspended in Studio](StudioSuspension.png) · [Paused inspector](StudioParked.png) · [C# body definitions](../Engine/Scripting/Physics.cs)

Authored bodies store the optional boolean `startSuspended` in the [scene file](ScenePhysics.md#file-format). In C#, combine `BodyFlags.StartSuspended` with the other body flags. The flag works on static, kinematic and dynamic bodies, including bodies added by a script at startup. Both initial velocities must be zero.

## Switch the active body

The Rack script uses two handles. On the first tick of each 180-tick turn, it parks the previous marble with an explicit placement. It calls `Resume` without a placement to use the next marble’s existing socket. The impulse starts the new flight in the same step. This excerpt is part of the [full component](../Samples/Games/MarbleRack/Rack.cs).

```csharp
    public override void FixedUpdate(ScriptContext item)
    {
        if ((item.Time.Tick - 1) % TurnTicks != 0) return;
        var world = item.Physics;
        if (item.Time.Tick != 1)
        {
            var socket = fromLeft ? leftSocket : rightSocket;
            world.Suspend(moving, socket.Position, socket.Rotation);
        }
        fromLeft = !fromLeft;
        moving = fromLeft ? left : right;
        world.Resume(moving);
        world.AddImpulse(moving, new Vector3(fromLeft ? 2.2f : -2.2f, Lift, 0));
        ++Turns;
    }

    public void AfterPhysics(ScriptContext item)
    {
        var world = item.Physics;
        Moving = world.Pose(moving).Position;
        Stored = (int)world.Stats.Suspended;
        Changes = (int)world.Stats.MembershipChanges;
    }
```

| Request | Behaviour |
| --- | --- |
| `Suspend(body)` | Remove a participating body. Park at its current position and orientation. Clear linear and angular motion. |
| `Suspend(body, position, rotation)` | Remove it and publish the chosen parking pose to the scene and children. |
| `Resume(body)` | Return a suspended body to simulation at its parked pose, starting from rest. |
| `Resume(body, position, rotation)` | Return it at a new world position and a unit quaternion. |

Queue changes only in `FixedUpdate`. A membership change must be the **first command for that body** in a tick. After suspension, wait for a later tick to resume. After resuming a dynamic body, forces, impulses and velocity commands may follow in that tick. A resumed kinematic body can take a target starting on the next tick. Allow one entry per request in the [command budget](Physics.md#capacity-and-failure). Include actions issued by other scripts.

Read `Pose(body).Suspended` for the current state. `Active == false` can also mean static or sleeping. During `FixedUpdate` a physics query still sees the previous committed state. In `AfterPhysics`, the solver exposes the new poses and contact changes. `World` and `WorldOf` retain the start-of-tick matrices until the batch commits. The next fixed update sees the recomputed hierarchy.

If a command is invalid, the managed host stops the failed play. Use the [script log](ScriptDiagnostics.md) to find the issuer and target. Never save a handle in a checkpoint. Store persistent object IDs and the game state required to reconstruct a new play.

## Work with MCP

Use the generated configuration with a trusted local client. This opens a separate headless session. To share the editor session instead, use `.\Project.ps1 @rack -Studio -McpConfig` and follow the [Studio guide](Studio.md#working-with-an-mcp-client).

1. Call `scene_status` and `scene_get`. Inspect the saved `body.startSuspended` flag. For a body change use `scene_set_bodies` with the complete definition and the current `revision`. Send zero initial velocities for a parked body.
2. Call `play_begin`. Use the returned revision for `play_step` with `ticks` set to 180. Call `play_physics` and inspect IDs 2 and 3. Step once more using the latest revision. The suspended flag switches between the two marbles.
3. Check `stats.suspended` for the total reserve and `stats.membershipChanges` for the **last tick only**. `stats.bodies` counts all registered handles. Query `play_observe` for object `"1"` and script `"7120"` to compare with the component. End with `play_end`.
4. To change the impulse, read `scene_script_fields` on that attachment first. `scene_set_script_fields` replaces its entire override list. Preserve fields 1 and 2, the two object references, when adding field 3 with a numeric value. Use the revision you read. A stale edit should fail.

## Capacity and scope

Suspension leaves each slot allocated. It preserves any scripts on the object, and those scripts still run. It does not create, hide, delete or disable a scene object. The scene and solver are still subject to the 65,536 body cap. Budget for simultaneous insertions, colliding pairs, contacts and the visual descendants that must move. The [measurements and failure tests](BodyPoolEvidence.md) cover sparse updates, dense bursts and memory use. For native hosts see [the physics C interface](../Engine/Physics/Physics.h) and [the script boundary](../Engine/Interop/ScriptABI.h).
