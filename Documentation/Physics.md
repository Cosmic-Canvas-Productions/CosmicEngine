# Rigid bodies and C# scripts

Cosmic runs a fixed-step physics world when a scene registers bodies. The engine owns its lifetime and clock. Game scripts set up bodies during startup, queue forces or targets before a step and react to contacts afterward. The Windows player, inspector, MCP tools and embedded C# host all use the same [simulation module](../Engine/Physics). The [Relay game](Relay.md) shows a working example.

The module is optional. Its C interface uses ordered object IDs, arrays of value data and a world and tick stamp. The implementation uses [Jolt Physics 5.7.0](https://github.com/jrouwe/JoltPhysics/releases/tag/v5.7.0) under the MIT license. Keep its notice with the module. Native graphics and headless projects can still build without Jolt or .NET.

A [saved rigid body](ScenePhysics.md) works without a script. Attach a behaviour only when the game needs custom logic. The [Balance template](Balance.md) drives three authored kinematic bodies and observes the motion of a ball. [Relay](Relay.md) registers its own bodies at runtime.

## Try a falling ball

Extract the [Windows C# starter](../build/Cosmic-206/Cosmic-Managed-Windows-x64.zip) into a fresh writable folder. Use a PowerShell prompt there and the .NET 10 SDK. This exercise adds two components to a **copy** of the Relay project. It uses two meshes from the included Orbit catalog. Only run code you trust.

Save this as `Relay\Drop.cs`.

```csharp
using Cosmic;
using System.Numerics;

[Script(7101)]
public sealed class Drop : Behaviour, IAfterPhysics
{
    private BodyHandle body;
    [Observe(1)] public Vector3 Position;
    [Observe(2)] public int Landings;
    [Observe(3)] public float FloorDistance;

    public override void OnStart(ScriptContext item)
    {
        body = item.Physics.AddBody(BodyDefinition.Dynamic(Collider.Sphere(0.25f)));
    }

    public void AfterPhysics(ScriptContext item)
    {
        var world = item.Physics;
        Position = world.Pose(body).Position;
        var hit = world.Raycast(new PhysicsRay(Position, new Vector3(0, -4, 0), item.ObjectId));
        FloorDistance = hit.Hit ? 4 * hit.Fraction : -1;
        foreach (ref readonly var contact in world.Contacts)
            if (contact.Transition == ContactTransition.Added && !contact.Sensor &&
                (contact.First == item.ObjectId || contact.Second == item.ObjectId))
                Landings++;
    }
}

[Script(7102)]
public sealed class Floor : Behaviour
{
    public override void OnStart(ScriptContext item) =>
        item.Physics.AddBody(BodyDefinition.Static(Collider.Box(new Vector3(2, 0.1f, 2))));
}
```

Save this as `Drop.scene.json` in the folder containing `Project.ps1`. The two roots have rigid transforms. The child meshes carry the visual scale. A box takes half extents and a sphere takes a radius, both in metres.

```json
{
  "cosmicScene": 2,
  "lastId": "5",
  "objects": [
    {"id":"1","parent":"0","name":"Ball","local":[1,0,0,0,0,1,0,0,0,0,1,0,0,2,0,1],"scripts":["7101"]},
    {"id":"2","parent":"0","name":"Ground","local":[1,0,0,0,0,1,0,0,0,0,1,0,0,-0.1,0,1],"scripts":["7102"]},
    {"id":"3","parent":"1","name":"Porcelain","local":[0.5,0,0,0,0,0.5,0,0,0,0,0.5,0,0,0,0,1],"mesh":{"asset":"202","materials":["306"]}},
    {"id":"4","parent":"2","name":"Slate","local":[4,0,0,0,0,0.2,0,0,0,0,4,0,0,0,0,1],"mesh":{"asset":"201","materials":["309"]}},
    {"id":"5","parent":"0","name":"Camera","local":[1,0,0,0,0,0.8,-0.6,0,0,0.6,0.8,0,0,4.6,4.8,1],"camera":{"verticalFovRadians":0.8}}
  ]
}
```

Build and inspect the same ball at two times. Each observation runs a fresh play without starting the graphics system.

```powershell
$game = @{
    GameDirectory = ".\Relay"
    Catalog = ".\Game\Orbit.assets.json"
    Scene = ".\Drop.scene.json"
}
.\Project.ps1 @game -BuildOnly
.\Project.ps1 @game -Observe -ObjectId 1 -Component 7101 -Ticks 30
.\Project.ps1 @game -Observe -ObjectId 1 -Component 7101 -Ticks 360
```

At tick 30 the centre should be about 1.685 m above the floor with zero landings. At tick 360 it should have landed once and come to rest near 0.25 m. The downward ray ignores the ball itself. The distance is measured from the centre. Run `.\Project.ps1 @game` to watch the scene in the Vulkan player.

## Build from the checkout

From the repository root, follow the [normal Windows build](../README.md) for graphics first. Use x64 MSVC, CMake and the .NET 10 SDK. Keep the two build directories separate.

```powershell
.\Tools\BuildPhysics.ps1
.\Tools\BuildManaged.ps1 -Player -Physics
.\PlayRelay.cmd --check
```

The [physics build](../Tools/BuildPhysics.ps1) can also run on its own. The first build fetches a [hash-pinned source archive](../Engine/Physics/CMakeLists.txt). Pass `-JoltSource C:\path\to\JoltPhysics-5.7.0` to use an existing source tree. With a local override, verify that source independently. `BuildManaged.ps1 -Physics` copies the Release DLL and its license. Omit `-Player` for the CPU and managed tests alone. [Full local verification](../Tools/VerifyWindows.ps1) accepts `-Physics` and also respects `-JoltSource`.

## When callbacks run

| Phase | Script and engine work |
| --- | --- |
| `OnStart` | If [scene settings](ScenePhysics.md#scene-physics-settings) are present, inspect them with `item.Physics.TryGetAuthoredSettings(out var settings)`. Otherwise at most one script may call `item.Physics.Configure(new PhysicsSettings { ... })`. Saved bodies register before any script starts. Inspect them here with `TryGetAuthoredBody`. A script may register a body for its own object if the object has none. Use one body per root. Set gravity in the coordinate system of the scene. |
| After all starts | Cosmic checks unique IDs, parentage, transforms, shapes and capacities, creates the native world and loads the initial poses. Explicit script configuration requires a body. Scene settings alone can exist without creating a world. |
| `IPlayReady.OnReady` | Resolve other bodies with `TryGetBody(objectId, out handle)` or read initial poses. A handle belongs to this play. Store object references in the scene and resolve them again after restarting. |
| `FixedUpdate` | Read the last committed poses and contacts. Queue [membership changes](BodyPools.md#switch-the-active-body), dynamic body commands or a kinematic target for this tick. Commands for this tick are invisible to earlier-state queries. |
| Physics | The engine validates the complete command batch and advances one tick. Jolt worker threads collect raw events. Cosmic publishes contact transitions and copies changed body poses to the local transforms. |
| `IAfterPhysics.AfterPhysics` | Inspect the results of this tick, update gameplay and record observations. Use `Pose` or `Poses` for current body data. The hierarchy’s world matrices are recomputed after callbacks. |
| Stop or failure | The engine retires the play world and restores the authored scene. The script log can still identify the failing object, component and phase. Changes to outside files or static game state cannot be rolled back. |

The default tick is 1/120 s. Each tick has one solver substep unless configured otherwise. Increasing `Substeps` does not invoke game scripts more often. Starting, pausing and replaying use the same [engine clock and input](Actions.md) as other games. Never drive this world from an independent timer.

The host prepares the native bindings and the managed physics dispatch methods before advancing tick one. The assembly scan resolves the actual `IAfterPhysics` targets, including explicit interface implementations. Cosmic also prepares the managed journal writer to avoid [first-log work during contact handling](BodyPoolEvidence.md#the-first-log-entry). Preparation runs no user callbacks. The [startup study](PrefabEvidence.md#physics-startup) covers both the first collision and subsequent ticks. For additional cold launches, set `-PhysicsLaunches` on [BuildManaged.ps1](../Tools/BuildManaged.ps1) when using `-Physics`. The default is four separate processes. A game can still allocate in its own handlers.

## Body rules

- Use `BodyDefinition.Static` for floors and walls, `Kinematic` for scripted motion and `Dynamic` for objects the solver can move. A physics root must be parentless and free of scale, shear and reflection. After startup, write visual effects on children. A script that writes a body’s transform fails play.
- `Collider.Box` takes three positive half extents. A box has rounded edges, with a radius up to 5 cm or a quarter of its shortest half extent. `Collider.Capsule(radius, halfCylinderLength)` has end centres along local Y. The total length is twice the sum of both inputs. Rotate the root to align it with another axis.
- Use metres, seconds, kilograms and radians. The default gravity vector is `(0, -9.81, 0)`. Forces and impulses act at the centre of mass. `AddForce` and `AddTorque` last one tick. `AddImpulse` and `AddAngularImpulse` apply once. Velocity commands set the requested velocity before integration. `MoveKinematic` takes a target centre and a unit quaternion in world coordinates. An uncommanded kinematic body holds its last pose.
- `BodyFlags.Continuous` enables linear casts for dynamic solids. Use it for small fast objects. The solver still uses finite time steps and contact margins. Test high speeds, rapid rotation and thin surfaces at the chosen tick rate. `NeverSleep` and `LockRotation` are dynamic-only options.
- Assign a layer number from 0 to 7. Both masks must contain the bit for the other layer. A mask of 1 accepts only layer zero. A sensor reports overlaps without pushing an object. Continuous sensors are unsupported. For a fast crossing use substeps or a segment query.
- Treat the read-only spans as callback-local data. `Poses` is in body registration order. Contact IDs are ordered from smaller to larger. On `Added`, the normal points from the first to the second and the point is representative. `Removed` carries IDs and sensor status. A resting contact stays present while asleep. Waking it alone should never produce another landing. These events describe changes to a pair. They omit the full contact manifold.
- `PhysicsRay` takes a start and a **displacement**. A hit fraction of 0.25 is a quarter of the distance along that segment. An inside start can yield a zero normal. Sensors are excluded unless requested. For batch queries provide disjoint buffers and at least one hit slot per ray. Check `Hit` before using the result.

## Capacity and failure

The [C# API](../Engine/Scripting/Physics.cs) uses a single worker by default, including the caller. Supported settings include 1–16 workers and 1–8 substeps. Every world reserves its own command buffer, contact storage, scratch space and temporary allocation blocks. Default capacities are 4,096 commands, 4,096 pairs, 2,048 constraints, 1,024 contact events and 4 MiB of scratch space. Size them for peak simultaneous interactions, including sensor activity and substeps. The 65,536 body cap is an input limit. It does not imply a frame-rate guarantee.

Read `item.Physics.Stats` for active bodies, suspended bodies, membership changes this tick, events, peak scratch use and cumulative scratch and buffer fallbacks. A fallback can allocate. Investigate it with the [measurement tools](PhysicsEvidence.md) before increasing the budget. The [validation rules](../Engine/Physics/Validation.hpp) give exact limits on size, values, speeds and counts.

A rejected native command identifies the first invalid index. Invalid inputs and stale stamps leave the world available for a corrected native call. A solver failure or an overflow during simulation invalidates the world. The managed host stops the failed play. Use [diagnostics](ScriptDiagnostics.md) to review the error. A new play creates a fresh world.

For a native consumer, see the [C header](../Engine/Physics/Physics.h) and [C17 test program](../Engine/Physics/Client.c). Calls for one world serialize. Ensure all users have finished before closing a world. Separate worlds may advance concurrently. Use the original slot indices even when scene IDs are sparse. Read the thread-local error before calling the API again.

## Scope

Body slots are registered at startup. [Suspend and resume](BodyPools.md) move registered bodies out of the simulation or back into it without invalidating their handles. This version supports primitives, forces, ray queries and contact transitions. Runtime spawning, joints, terrain, arbitrary mesh collision, a character controller and network rollback are still open. Replays compare actual poses for one build and platform. Preserve the exact scene, settings, scripts and native binaries with a reference run.
