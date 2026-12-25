using System.Numerics;

namespace Cosmic;

// Inspector records contain values only. A persistent ID identifies a row
// of one play world. The serial alone cannot authorize a gameplay command.
public readonly record struct SpawnInstance(ulong TemplateId,ulong RootId,int Ordinal,SpawnStatus Status,
    ulong Serial,ulong AgeTicks,uint Tag,Vector3 StartPosition,Quaternion StartRotation);

public readonly record struct SpawnPage(int Count,int Total);

internal sealed unsafe partial class SpawnBook
{
    internal SpawnPage Read(int offset,Span<SpawnStats> result)
    {
        if ((uint)offset>pools.Length) throw new ArgumentOutOfRangeException(nameof(offset));
        int size=Math.Min(pools.Length-offset,result.Length);
        for (int i=0;i<size;++i) result[i]=pools[offset+i].Stats;
        return new(size,pools.Length);
    }

    private int Lookup(ulong id)
    {
        // Template identifiers come from the scene and need not be dense.
        int first=0,last=pools.Length;
        while (first<last)
        {
            int mid=first+((last-first)>>1);
            if (pools[mid].Id<id) first=mid+1;
            else last=mid;
        }
        return first==pools.Length || pools[first].Id!=id ? -1 : first;
    }

    internal SpawnInstance Instance(int index,ulong tick,out SpawnStats stats)
    {
        if ((uint)index>=slots.Length) throw new InvalidOperationException("Unknown spawn index");
        ref readonly var slot=ref slots[index];
        ref readonly var pool=ref pools[slot.Pool];
        stats=pool.Stats;
        // An expired lifetime has no public serial, tag or placement.
        if (slot.State==SpawnStatus.Invalid)
            return new(pool.Id,slot.Id,index-pool.First,SpawnStatus.Dormant,0,0,0,default,Quaternion.Identity);
        return new(pool.Id,slot.Id,index-pool.First,slot.State,slot.Serial,slot.Live ? slot.Age(tick) : 0,
                   slot.Tag,slot.Position,slot.Rotation);
    }

    internal SpawnPage Read(ulong id,int offset,Span<SpawnInstance> result,ulong tick,out SpawnStats stats)
    {
        int index=Lookup(id);
        if (index<0) throw new ArgumentException("Expected a live template ID",nameof(id));
        ref readonly var pool=ref pools[index];
        if ((uint)offset>pool.Size) throw new ArgumentOutOfRangeException(nameof(offset));
        stats=pool.Stats;
        int size=Math.Min(pool.Size-offset,result.Length);
        for (int i=0;i<size;++i) result[i]=Instance(pool.First+offset+i,tick,out _);
        return new(size,pool.Size);
    }
}

internal sealed unsafe partial class Dispatcher
{
    internal SpawnBook? Spawns => scope.Spawns;
    internal bool RequiresPersistence(ulong id)=>Persistent(id) && !transientWhenPooled.Contains(id);
    internal bool ControlsTransform(ulong id)=>localControllers.Count!=0 && localControllers.Contains(id);
    internal bool HasTransformControllers=>localControllers.Count!=0;

    internal static InvalidOperationException CompetingControllers(ulong owner,ulong first,ulong next)=>
        new($"Object {owner} has competing local transform controllers {first} and {next}. Keep one controller.");
}

public sealed unsafe partial class Project
{
    // Check the authored hierarchy before expansion. Parents need not
    // precede children and script-free transforms can occur in a branch.
    // Cache resolved paths so a long chain costs one walk in total.
    internal void ValidateAttachments(Revision expected)
    {
        lock (ScriptGate)
        {
            var state=State;
            if (state.Playing || state.Revision!=expected)
                throw new InvalidOperationException("Inspect script attachments at the current edit revision");
            foreach (var use in SoundUses())
                if (audio==null || !audio.Bank.Catalog.TryFind(use.Sound,out _))
                    throw new InvalidDataException($"{use.Source} requires sound {use.Sound}");
            if (dispatcher.HasTransformControllers || dispatcher.PoolRules.Length!=0 && dispatcher.HasPersistentTypes)
                _=InspectPersistence(state.Count,validate:true);
        }
    }

    private int InspectPersistence(uint objects,bool validate)
    {
        int count=0;
        bool pools=dispatcher.PoolRules.Length!=0;
        var markers=pools ? dispatcher.PoolRules.Select(x=>x.Script).ToHashSet() : null;
        var parents=pools ? new Dictionary<ulong,ulong>(checked((int)objects)) : null;
        var roots=pools ? new Dictionary<ulong,ulong> { [0]=0 } : null;
        var persistent=pools ? new List<(ulong Member,ulong Script)>() : null;
        for (uint index=0;index<objects;++index)
        {
            Native.Check(Native.cosmic_object_profiled(owner,0,index,out var item,out _));
            parents?.Add(item.Id,item.Parent);
            ulong writer=0;
            foreach (var script in new ReadOnlySpan<ulong>(item.Scripts,checked((int)item.ScriptCount)))
            {
                if (validate && dispatcher.ControlsTransform(script))
                {
                    if (writer!=0) throw Dispatcher.CompetingControllers(item.Id,writer,script);
                    writer=script;
                }
                if (markers?.Contains(script)==true) roots![item.Id]=item.Id;
                if (!dispatcher.Persistent(script)) continue;
                if (pools) persistent!.Add((item.Id,script));
                else ++count;
            }
        }
        GC.KeepAlive(owner);
        if (!pools) return count;
        foreach (var (member,script) in persistent!)
        {
            var at=member;
            ulong template;
            while (!roots!.TryGetValue(at,out template)) at=parents![at];
            if (template==0) ++count;
            else if (validate) SpawnBook.RequireTransient(dispatcher.RequiresPersistence(script),template,member,script);
            for (var id=member;id!=at;id=parents![id]) roots[id]=template;
        }
        return count;
    }

    private SpawnBook? PlayingPools(Revision expected)
    {
        var current=State;
        if (current.Revision!=expected || !current.Playing)
            throw new InvalidOperationException("Expected the current playing revision");
        return dispatcher.Spawns;
    }

    // Results are ordered by template ID, then by zero-based slot ordinal.
    // An empty output span reports the total. The unused tail is untouched.
    public SpawnPage ReadSpawnPools(Revision expected,int offset,Span<SpawnStats> result)
    {
        lock (ScriptGate)
        {
            if (PlayingPools(expected) is { } book) return book.Read(offset,result);
            if (offset!=0) throw new ArgumentOutOfRangeException(nameof(offset));
            return default;
        }
    }

    public SpawnPage ReadSpawnInstances(Revision expected,ulong templateId,int offset,
                                        Span<SpawnInstance> result,out SpawnStats stats)
    {
        lock (ScriptGate)
        {
            var book=PlayingPools(expected) ?? throw new ArgumentException("No templates in this play",nameof(templateId));
            return book.Read(templateId,offset,result,expected.Tick,out stats);
        }
    }

    // Resolve any descendant directly, including a visual with no script,
    // a dormant member and a child which is never referenced by game code.
    public bool TryReadSpawn(Revision expected,ulong objectId,out SpawnInstance instance,out SpawnStats stats)
    {
        lock (ScriptGate)
        {
            Native.Check(Native.cosmic_spawn_index(owner,expected,objectId,out uint index));
            if (index==uint.MaxValue)
            {
                instance=default;
                stats=default;
                return false;
            }
            var book=dispatcher.Spawns ?? throw new InvalidOperationException("Missing spawn table");
            instance=book.Instance(checked((int)index),expected.Tick,out stats);
            return true;
        }
    }
}
