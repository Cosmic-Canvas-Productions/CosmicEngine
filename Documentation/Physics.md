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

After building Studio with [BuildStudio.ps1](../Tools/BuildStudio.ps1), repeat the [assembly check](../Tests/Managed/OrbitChecks/PhysicsAssemblyTests.cs) in a fresh directory. It exercises body editing, undo, Play, trace retention, export and the standalone player. Use the same binaries for the player, editor and physics module.

```powershell
ctest --test-dir out/Build/win-x64/Physics -C Release -R '^physics\.' --output-on-failure
$check = 'out/Managed/bin/Cosmic.OrbitChecks/release/Cosmic.OrbitChecks.exe'
$run = Join-Path 'out/Temporary' ('Physics-' + [guid]::NewGuid().ToString('N'))
& $check --physics-assembly $run
```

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
- For several shapes at one pivot, use `Collider.Compound`. `Collider.ConvexHull` accepts a noncoplanar point cloud. `Collider.TriangleMesh` preserves holes and concave sections on a static body. See [baking and joints](ScenePhysics.md#compound-bodies-hulls-and-static-surfaces).
- Use metres, seconds, kilograms and radians. The default gravity vector is `(0, -9.81, 0)`. `AddForce` and `AddImpulse` act at the centre of mass. `AddForceAt` and `AddImpulseAt` take a world point and can generate rotation. Forces and torques last one tick. Impulses apply once. Velocity commands set the requested velocity before integration. `MoveKinematic` takes a target pivot and a unit quaternion in world coordinates. An uncommanded kinematic body holds its last pose.
- `BodyFlags.Continuous` enables linear casts for dynamic solids and [swept detection for sensors](#fast-sensors-and-collision-layers). Test high speeds, rapid rotation and thin surfaces at the chosen tick rate. `NeverSleep` and `LockRotation` are dynamic-only options.
- Treat the read-only spans as callback-local data. `Poses` is in body registration order. Contact IDs are ordered from smaller to larger. On `Added`, the normal points from the first to the second and the point is representative. `Removed` carries IDs and sensor status. A resting contact stays present while asleep. Waking it alone should never produce another landing. These events describe changes to a pair. They omit the full contact manifold.
- `PhysicsRay` takes a start and a **displacement**. A hit fraction of 0.25 is a quarter of the distance along that segment. An inside start can yield a zero normal. Sensors are excluded unless requested. For batch queries provide disjoint buffers and at least one hit slot per ray. Check `Hit` before using the result.

## Give a moving body back to the solver

Use `MoveKinematic` on a permanently kinematic registration. To animate a **dynamic** body and release it into simulation, call `DriveKinematic(handle, position, rotation)` in each `FixedUpdate` of the animated segment. The target is the body pivot in world space. The solver computes both linear and angular velocity from the motion. During the drive, the body behaves as a kinematic collider. It holds its last pose with zero velocity for any tick without a target.

Call `ReleaseDynamic(handle)` on the next fixed tick to carry the final velocity into free motion. A release after a stationary hold starts from rest. Put any velocity override, impulse or force **after** the release, in the same tick. A drive and a release cannot target the same slot in one tick. Suspension ends the drive and clears motion.

During `OnStart`, use `TryGetAuthoredBody` to see the saved definition. From `OnReady` onward, `Definition` and `RegisteredMotion` report the registration. `IsDriven` reports the last completed tick. These reads exclude commands queued for the next step.

[Body and spawn continuations](Checkpoints.md#continue-moving-actors) preserve the driven flag and velocities. Undriven records still use version 1. Version 2 encodes a driven dynamic body in the same number of bytes. Restore the controlling script's time alongside its body so the next command arrives on the same tick. Joint anchors use the original reference pose.

## Capsule movement with arbitrary gravity

`TestMove` predicts one fixed step against the last completed world. Supply a unit `up` and align the capsule's local Y axis with it. Gravity, jumps, carrying and pushing are choices for the game. The query skips sensors, the ignored object and layers outside the mask. Static and kinematic solids participate by default. Choose `includeDynamic: true` to stand on a dynamic body or have a crate block a move.

Here is one policy for a kinematic character in `FixedUpdate`. The inputs are a body handle `actor`, its unit `up` direction and the desired velocity relative to its support, including gravity for this tick. The game adds platform velocity when grounded and limits a sideways push to 2 N·s.

```csharp
var physics = item.Physics;
var pose = physics.Pose(actor);
var query = new CapsuleMove(pose.Position, velocity, .3f, .5f,
    ignore: actor.ObjectId, up: up, includeDynamic: true, maxHits: 512);
var support = physics.TestMove(query.WithMotion(pose.Position, Vector3.Zero));
if (support.Grounded)
    velocity += support.SurfaceVelocity;
var move = physics.TestMove(query.WithMotion(pose.Position, velocity));
if (move.DynamicBodyId != 0 && move.ClosingSpeed > 0 &&
    MathF.Abs(Vector3.Dot(move.DynamicNormal, up)) < .5f &&
    physics.TryGetBody(move.DynamicBodyId, out var crate) && !physics.IsDriven(crate))
{
    var impulse = -move.DynamicNormal * MathF.Min(2f, .5f * move.ClosingSpeed);
    physics.AddImpulseAt(crate, impulse, move.DynamicPoint);
}
physics.MoveKinematic(actor, move.Position, pose.Rotation);
```

Reading support does not carry the actor by itself. A platform at 3 m/s contributes 0.025 m in a 1/120 s tick when its velocity is added. `SurfaceVelocity` is measured at the support point. `DynamicSupport` identifies dynamic support. `DynamicBodyId`, `DynamicPoint`, `DynamicNormal` and `ClosingSpeed` describe the strongest closing dynamic contact. The normal points from the obstacle toward the capsule. Queries leave the world untouched. An explicit impulse adds to any reaction from the character's own solid body when the solver runs. Choose whether the controller or a solid body should supply the push.

`maxHits` budgets actual contacts per collision pass. Zero selects 256, with a maximum of 4,096. A crowded bounding box alone cannot exhaust that budget. If a collision pass exceeds the limit, the query reports `PhysicsBudget.CharacterHits` and returns no partial answer. Retry with a larger value, change the filter or simplify the overlapping surfaces.

`TraceCapsule` predicts 1 to 240 steps with other bodies frozen. Include the first step of gravity in the initial velocity. Supply world acceleration in m/s² for subsequent steps. The vector overload supports changes in both lateral and vertical velocity. Height and support use the query's up direction. The scalar overload applies acceleration along world Y. The MCP tool `play_trace_capsule` accepts `gravity` as XYZ or `gravityY` as a number.

## Fast sensors and collision layers

Choose a layer from 0 to 31. Both bodies' masks must contain the bit for the other layer. A mask of 1 accepts only layer zero. `PhysicsLimits.DefaultMask` is 255 and keeps existing games and queries on layers 0 through 7. Use `1u << 31` for layer 31 alone or `PhysicsLimits.AllLayers` for all 32. A world supports up to 65,535 distinct combinations of layer, mask and mobility.

A sensor reports overlaps without pushing. Existing sensors use discrete detection. To detect a complete crossing between two samples, enable **both** `BodyFlags.Sensor` and `BodyFlags.Continuous` on the sensor, including a stationary trigger. Continuous mode on the moving solid alone leaves the trigger discrete. The opt-in pass compares the bodies' relative linear travel during each solver substep.

When the bodies start and finish outside, a complete crossing can publish both `Added` and `Removed` in the same fixed tick. Read all events in order. A body that ends inside stays tracked until it leaves or is suspended. The test respects collision masks and connected-body exclusions. Teleports between ticks do not trace the intervening distance. Rotations are sampled at substep boundaries. Increase substeps for fast rotation or repeated crossings within a tick.

## Capacity and failure

The [C# API](../Engine/Scripting/Physics.cs) uses a single worker by default, including the caller. Supported settings include 1–16 workers and 1–8 substeps. Every world reserves its own command buffer, contact storage, scratch space and temporary allocation blocks. Default capacities are 4,096 commands, 4,096 pairs, 2,048 constraints, 1,024 contact events and 4 MiB of scratch space. Size them for peak simultaneous interactions, including sensor activity and substeps. The 65,536 body cap is an input limit. It does not imply a frame-rate guarantee.

Read `item.Physics.Stats` for active bodies, suspended bodies, membership changes this tick, events, peak scratch use and cumulative scratch and buffer fallbacks. A fallback can allocate. Investigate it with the [measurement tools](PhysicsEvidence.md) before increasing the budget. The [validation rules](../Engine/Physics/Validation.hpp) give exact limits on size, values, speeds and counts.

A rejected native command identifies the first invalid index. Invalid inputs and stale stamps leave the world available for a corrected native call. A solver failure or an overflow during simulation invalidates the world. The managed host stops the failed play. Use [diagnostics](ScriptDiagnostics.md) to review the error. A new play creates a fresh world.

For a native consumer, see the [C header](../Engine/Physics/Physics.h) and [C17 test program](../Engine/Physics/Client.c). Calls for one world serialize. Ensure all users have finished before closing a world. Separate worlds may advance concurrently. Use the original slot indices even when scene IDs are sparse. Read the thread-local error before calling the API again.

The 65,536 body slots include suspended bodies and all reserved instances. A step accepts at most 524,288 commands. World limits are 1,048,576 body pairs, 262,144 contact constraints, 1,048,576 contact events and 262,144 joints. Place the origin so body pivots stay within ±100,000 metres on each axis. These are upper bounds. The configured budgets and available memory may be smaller. See [PhysicsLimits](../Engine/Scripting/PhysicsLimits.cs).

Handle `PhysicsCapacityException` separately from invalid arguments. Its `Budget` reports the tick, exhausted resource flags, capacity and a lower bound on the amount required when known. A zero `Required` means the solver did not return a count. Use `PairLimit` and `ConstraintLimit` to distinguish pair or manifold pressure from contact constraint pressure. The flags distinguish raw callback storage, published contact events, sleeping pairs, compound contacts and swept sensor pairs. A query overflow permits a corrected retry. A terminal step failure stops the world without publishing partial poses or contacts.

The native physics ABI is version 5. Rebuild consumers with the current headers and deploy the matching module. Read `cosmic_physics_error_budget` alongside the thread-local error after a capacity failure. The extended body descriptor borrows its shape and joint arrays for the duration of a call. Keep the arrays alive until that call returns.

## Scope

Body slots are registered at startup. [Suspend and resume](BodyPools.md) move registered bodies out of the simulation or back into it without invalidating their handles. Dynamic object populations use reserved templates. A rigid root owns its shape and moves all its visual children. Use joints for articulated objects, static surfaces for concave scenery and compound convex pieces for moving concave shapes. Character movement predicts a step while the game chooses input, jump, carry and push response. The engine does not promise network rollback or bitwise equality across processors. Preserve the exact scene, settings, scripts and native binaries with a reference run.
