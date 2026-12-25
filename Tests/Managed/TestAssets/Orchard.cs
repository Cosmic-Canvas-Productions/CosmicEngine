using Cosmic;
using System;

namespace Orchard;

// A sprinkler serves the driest visible bed. Both ground cover and
// irrigation channels affect water loss, in any attachment order.
[Script(882501)]
public sealed class Bed : Behaviour
{
    [Expose(1, Minimum=0, Maximum=1000000)] public int Moisture;
}

public interface IWaterLoss
{
    int PerTick { get; }
}

[Script(882502)]
public sealed class Sand : Behaviour,IWaterLoss
{
    [Expose(1, Minimum=0, Maximum=1000)] public int Drainage=8;
    public int PerTick=>Drainage;
}

[Script(882503)]
public sealed class Spring : Behaviour,IWaterLoss
{
    [Expose(1, Minimum=0, Maximum=1000)] public int Flow=5;
    public int PerTick=>-Flow;
}

[Script(882504)]
public sealed class Dormant : Behaviour { }

[Script(882505)]
public sealed class Sprinkler : Behaviour
{
    [Expose(1)] public ObjectReference Nozzle;
    [Expose(2, Minimum=1)] public int CycleTicks=120;
    private static readonly ulong[] beds=[882501], dormant=[882504];
    private SceneBatch<Dry,Reading,int>? drying;
    private SceneHandle active;
    private int remaining;

    private readonly record struct Reading(int Moisture,int Loss);
    private readonly struct Dry : ISceneJob<Reading,int>
    {
        public bool TryRead(SceneItem item,out Reading input)
        {
            if (!item.TryGetComponent<Bed>(out var bed))
                throw new InvalidOperationException("Missing bed");
            int loss=0;
            for (int i=0;i<item.Scripts.Length;i++)
                if (item.ComponentAt(i) is IWaterLoss effect) loss+=effect.PerTick;
            input=new(bed.Moisture,loss);
            return true;
        }

        public int Compute(in Reading input)=>Math.Clamp(input.Moisture-input.Loss,0,1000000);

        public void Apply(SceneItem item,in int value)
        {
            if (item.TryGetComponent<Bed>(out var bed)) bed.Moisture=value;
        }
    }

    public override void FixedUpdate(ScriptContext item)
    {
        var scene=item.Scene;
        var rows=scene.Query(new SceneFilter(SceneParts.Visible,scripts:beds,excludeScripts:dormant));
        int count=0;
        foreach (var _ in rows) ++count;
        if (count>0)
        {
            if (drying==null || count>drying.Capacity) drying=new(count,8);
            drying.Run(rows,new());
        }

        if (active.IsSet && scene.TryGet(active,out var watered))
        {
            if (watered.VisibleInHierarchy && watered.TryGetComponent<Bed>(out var bed) &&
                !watered.TryGetComponent<Dormant>(out _))
            {
                bed.Moisture=Math.Min(1000000,bed.Moisture+10000);
                if (--remaining>0) return;
            }
        }

        SceneHandle next=default;
        int driest=int.MaxValue;
        foreach (var candidate in rows.Components<Bed>())
        {
            int moisture=candidate.Value.Moisture;
            if (moisture>driest || (moisture==driest && candidate.Owner.Id>next.Id)) continue;
            next=candidate.Owner.Handle;
            driest=moisture;
        }
        remaining=CycleTicks;
        if (next==active) return;
        if (active.IsSet && scene.TryGet(active,out var previous)) previous.ClearMesh();
        if (next.IsSet)
        {
            var template=scene.Get(Nozzle.Id);
            var bed=scene.Get(next);
            bed.SetMesh(template.Mesh,template.Materials);
            // Slide the supply valve along its rail to the same column.
            var valve=item.World;
            valve.M41=bed.World.M41;
            scene.Get(item.ObjectId).SetWorld(valve);
            item.Log("Watering bed "+next.Id);
        }
        active=next;
    }
}
