# Gameplay scene access and actor lifetimes

Use `ScriptContext.Scene` in `OnReady`, `FixedUpdate` and `AfterPhysics` to work with the current play world. Objects without scripts participate in the same queries. Each read samples the committed scene at the beginning of the phase. A collision, ray or contact result supplies an object ID that `Scene.TryGet` can resolve directly.

## Pick up a tool and change a light

Attach the component below to a controller. Assign the hand, tool and lamp in the [script settings](ScriptComponents.md) and give the tool at least one material slot. Assign a material from the active game. Use a visual object for the tool and a regular transform for the hand. The example moves the tool into the hand on tick one and releases it on tick 60.

```csharp
using Cosmic;
using System.Numerics;

[Script(7600)]
public sealed class Pickup : Behaviour, IPlayReady
{
    [Expose(1)] public ObjectReference Tool;
    [Expose(2)] public ObjectReference Hand;
    [Expose(3)] public ObjectReference Lamp;
    [Expose(4, Asset=AssetKind.Material)] public AssetReference Highlight;
    private SceneHandle held;

    public void OnReady(ScriptContext item)
    {
        held = item.Scene.Get(Tool.Id).Handle;
    }

    public override void FixedUpdate(ScriptContext item)
    {
        var scene = item.Scene;
        if (!scene.TryGet(held, out var tool)) return;
        if (item.Time.Tick == 1)
        {
            tool.Reparent(scene.Get(Hand.Id).Handle, keepWorld:false);
            tool.SetLocal(Matrix4x4.Identity);
            if (Highlight.IsSet) tool.SetMaterial(0, Highlight.Id);
            var lamp = scene.Get(Lamp.Id);
            if (lamp.Light is { } light)
                lamp.SetLight(light with { Intensity=light.Intensity * .25f });
        }
        if (item.Time.Tick == 60) tool.Detach();
    }
}
```

`Scene.Query(SceneParts.Mesh | SceneParts.Visible)` enumerates every object that meets both conditions. Other filters include `Camera`, `Light`, `Body`, `Scripts` and `Pooled`. Omit the filter to include hidden objects. A dormant or queued actor stays out of gameplay queries until activation. Use `SceneItem.NameUtf8` for an allocation-free comparison and `Name` when a string is needed.

- Keep a `SceneHandle` across ticks. It expires on retirement, slot reuse, stop and level change. A raw numeric ID means the current occupant. `SourceId` identifies the authored object behind a copied member.
- `TryGetComponent<T>` resolves the first matching behaviour or interface in attachment order. `Scripts` lists stable type IDs and `ComponentAt` indexes the same order. Resolve again through the handle when a later tick needs that component. A behaviour object can outlive an activation.
- `TryGetBody` resolves a solver handle for the current lifetime. A pooled component may cache its own registration from `AddBody` or its own `OnReady`. Other lookups exclude dormant members and expire when that lifetime ends. Move a physical root through `item.Physics`.
- `SetWorld` resolves the requested pose against the final parent pose, even when both move during this phase. `Reparent` and `Detach` preserve the original world pose by default. A cyclic graph fails the transaction. Reserved hierarchies keep their original topology.
- Use `SetMesh`, `SetMaterial`, `SetLight` and `SetCamera` for visual changes. `SetCamera` takes a vertical field of view in radians. `ClearMesh`, `ClearLight` and `ClearCamera` remove components. `SetVisible` controls the local flag. Retire a pool root through `Spawns`.
- Scene writes publish with the simulation batch. Invalid transforms, missing catalog entries or a failed callback prevent partial publication. Stopping play discards these edits. Code that directly mutates a C# instance or writes to an external system owns those side effects.

## Query and compute in batches

`Scene.Query(new SceneFilter(...))` matches all requested scene parts and script IDs. Each nonempty `any` or `anyScripts` list also requires a match. `exclude` and `excludeScripts` veto a match. Enumerate `query.Components<T>()` to visit every matching class or interface in object order and then attachment order. Each result exposes `Owner`, `Index`, `Script` and `Value`. Use the query within the callback that created it. Dormant pool members stay outside the result.

Use a reusable `SceneBatch` when many objects need independent calculations. This conveyor moves objects with a particular component. The component ID and buffer size belong to the game.

```csharp
using Cosmic;

[Script(7001)]
public sealed class Parcel : Behaviour { }

[Script(7002)]
public sealed class Conveyor : Behaviour
{
    private static readonly ulong[] parcels = [7001];
    private readonly SceneBatch<Move, float, float> batch = new(4096, grain: 64);

    public override void FixedUpdate(ScriptContext context)
    {
        var filter = new SceneFilter(SceneParts.Visible, exclude: SceneParts.Body, scripts: parcels);
        batch.Run(context.Scene.Query(filter), new Move(.01f));
    }

    private readonly struct Move(float step) : ISceneJob<float, float>
    {
        public bool TryRead(SceneItem item, out float value)
        {
            value = item.Local.M41;
            return true;
        }

        public float Compute(in float value) => value + step;

        public void Apply(SceneItem item, in float result)
        {
            var pose = item.Local;
            pose.M41 = result;
            item.SetLocal(pose);
        }
    }
}
```

1. The script thread calls `TryRead` for each selected object. Returning false skips the row. Read only during this phase. Capacity counts accepted rows and can be set up to the document object limit.
2. The scene worker team computes from copied unmanaged values. Each call receives a fresh copy of the job. Avoid shared state, static project access and any dependency on callback order. The participating caller also relinquishes its live scene access while computing.
3. After the join, `Apply` runs on the script thread in query order. Failed reads, insufficient capacity or a failed computation produce no apply calls. If several computations fail, the batch reports the earliest failing row. Let an apply error propagate so the engine can abort the failed callback.

The return value gives the accepted row count and available lanes. Select a [worker limit](Managed.md#player-worker-limits) and measure the workload. Copying, dispatch and ordered writes can cost more than a simple loop. Existing lifecycle callbacks keep their order. `IFixedBatch` continues to combine only adjacent live attachments.

## Run a separate game

[Orchard](../Tests/Managed/TestAssets/Orchard.cs) is a small game script compiled as a project's own source. A sprinkler waters the driest visible bed. Sand and spring components adjust moisture independently. A dormant bed stays out of the query even when it would win. The script sizes a job from the current population, compares updated values, breaks ties by ID, clears the previous mesh and assigns the nozzle's mesh and materials to the next bed. It needs no reserved visual object per bed and no native game module.

From a matching desktop build with Studio, OrbitChecks, the import tool, Player, the runtime licenses and the Vulkan validation layer available, run the [harness](../Tests/Managed/OrbitChecks/PublicGame.cs) twice. Supply fresh output directories. It creates the projects, compiles their scripts, steps Studio Play, checks the selected beds in each view, stops Play, exports, then launches each game's own Player.

```powershell
$checks = 'out/Managed/bin/Cosmic.OrbitChecks/release/Cosmic.OrbitChecks.exe'
$work = Join-Path 'out/Checks' ([Guid]::NewGuid().ToString('N'))
$env:COSMIC_CHECK_DESKTOP = 'separate'
& $checks --public-game "$work/Flat" flat
& $checks --public-game "$work/Terraces" terraces
```

The two layouts use 73 flat beds or 117 beds under transformed terrace parents with reversed ordering. Each game has 81 border pieces and 21 authored cameras. Only a perspective view and an orthographic overlay are active. The test checks the rendered assignment across two watering cycles and follows a moving supply valve. The exported transform digest must change between cycles and agree at 1, 2 and 8 worker limits within each layout. These are correctness checks. They do not measure throughput or maximum supported populations.

[Switchyard](Switchyard.md) runs its simulation in a private Flecs module, communicates through its own C# and C++ protocol and binds preassigned visual slots over shared track geometry. The [gameplay storage and dispatch comparisons](../Tools/GameplayStudy/README.md), [scene store experiments](../Tools/SceneStudy/Main.cpp) and [checkpoint study](../Tools/CheckpointStudy/Program.cs) measure their respective workloads. None of those formats, structures or native modules is required to use the scene query API.

## Choose a prefab at runtime

Place a [prefab](Prefabs.md) with a script on its root. Each placement with that marker defines a template, ordered by persistent root ID. The original counts toward capacity. Distinct templates use disjoint scene roots. The play world reserves the requested storage before callbacks and keeps unused copies inactive. Pick from these templates during gameplay without reading files or allocating new branches on a simulation tick.

```csharp
[Script(7601, PoolSize=8, PoolSizeField=1)]
public sealed class Projectile : Behaviour, ISpawnListener
{
    [Expose(1, Minimum=1, Maximum=512)] public int Capacity;
    public uint Damage;
    public void OnSpawn(ScriptContext item) => Damage = item.Spawns.Tag;
    public void OnDespawn(ScriptContext item) => Damage = 0;
}
```

An explicit integer override on field 1 changes just that placement's capacity. Omitting it uses 8, including for the bound `Capacity` member. For example, set one placement to 12 and another to 96. Use `ReadTemplates` to page through `SpawnStats` or resolve a selected root with `TryGetTemplate`. The sample below queues a pair on a controller. Keep the two arrays as fields on that controller.

```csharp
private readonly SpawnRequest[] shots = new SpawnRequest[2];
private readonly SpawnHandle[] handles = new SpawnHandle[2];

public SpawnResult Fire(ScriptContext item, ulong templateId, Vector3 position)
{
    var book = item.Spawns;
    if (!book.TryGetTemplate(templateId, out var template))
        return new(SpawnFailure.UnknownTemplate, 0);
    shots[0] = new(template, position, Quaternion.Identity, 5);
    shots[1] = new(template, position + Vector3.UnitX, Quaternion.Identity, 10);
    return book.SpawnBatch(shots, handles);
}
```

`SpawnBatch` preflights every pose and reservation. A failed result names the reason and first failing index and leaves membership and the output unchanged. `RetireBatch` rejects invalid or duplicate handles as one request. The single-item `TrySpawn` and `TryRetire` calls remain available. Queue from `OnReady`, `FixedUpdate` or `AfterPhysics`. A request takes effect at the start of the next simulation tick. Lifecycle listeners cannot enqueue recursively.

For a single request, `item.Spawns.Spawn(request, out var handle)` returns a `SpawnResult` with the failure reason. On `SpawnFailure.Exhausted`, choose a gameplay response such as deferring the request. `TryGetStats`, `ReadTemplates` and the MCP tool `play_pools` expose the number of exhausted requests and the latest failure tick as `Exhaustions` and `LastExhaustionTick`. A failed batch counts once against its first exhausted template. The counters cover one play.

A reserved branch can contain cameras and a physical root. The solver starts the root suspended and applies its configured velocities at each fresh launch. Explicit `StartSuspended` still requires zero initial velocity. Budget one physics command for activation or retirement. A launch with nonzero linear or angular velocity needs one additional command. A restored driven body uses that extra command to transfer its drive and velocities. Reuse resets child placements, gameplay visual edits and animation clocks. Reset ordinary script-owned data in `OnSpawn`.

## Save a specific actor

Use `ISpawnState` on components that should contribute to the actor's snapshot, including children. Use `ITransientWhenPooled` for a component that saves on an ordinary object and always starts fresh inside a pool. An ordinary persistent owner chooses which activations to retain for a [checkpoint](Checkpoints.md#continue-moving-actors).

1. Give the owner a reusable `SpawnSnapshot`. Its byte limit includes the root motion and component headers. Preallocate both internal buffers with `reserveBytes` when capture is frequent.
2. Call `item.Spawns.TryCapture(handle, snapshot)` while queued or active. Capture active physical roots in `AfterPhysics`. Clear snapshots for actors the game deliberately discards.
3. In the owner's `WriteState` call `snapshot.Write(writer)`. In `ReadState` call `snapshot.Read(ref reader)`. Check `snapshot.HasValue` before resuming.
4. In `OnReady` call `item.Spawns.TryResume(snapshot, out var fresh)`. This resolves the original template ID and verifies the component identities and versions. Save progress and IDs, since the newly reserved slot may differ from the original.
5. The engine restores participating records before `OnSpawn`. Check `item.Spawns.HasRestoredState` to preserve restored values or initialize fresh ones. Use `IsResuming` to distinguish an active continuation from a queued launch.

The snapshot includes the activation clock, launch parameters, root motion and participating script state. Save any gameplay-specific child pose or visual choice that must survive a checkpoint in a participating component. Stable template, source object and script IDs identify the saved records. A mismatched attachment set or a truncated record fails validation.

When a pooled `ISpawnState` controller receives `OnAnimationTargetChanged`, Cosmic refreshes its record in snapshots captured during that tick. This includes first activation and costume changes. The owner's `WriteState` sees the final animation clock. Root motion and unrelated records keep their values from the capture. Clearing or replacing a snapshot cancels its earlier update. Keep component writers free of side effects, as Cosmic can call them twice. Reserve enough space for the largest transition and any extra component state.

The [scene transaction](../Tests/Managed/Checks/GameplayChecks.cs), [runtime prefab](../Tests/Managed/Checks/MovablePrefabChecks.cs) and [actor continuation](../Tests/Managed/Checks/SpawnStateChecks.cs) checks exercise these paths through the public managed API.
