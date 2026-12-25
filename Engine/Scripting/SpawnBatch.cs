using System.Numerics;

namespace Cosmic;

/// <summary>A reservation for exactly one activation in the current play world.</summary>
public readonly record struct SpawnRequest(ObjectReference Template,Vector3 Position,Quaternion Rotation,uint Tag=0);

public enum SpawnFailure { None,UnknownTemplate,InvalidPose,Exhausted,Expired,Duplicate,SerialOverflow }

/// <summary>Index is the first failing request. A successful batch reports -1.</summary>
public readonly record struct SpawnResult(SpawnFailure Failure,int Index)
{
    public bool Succeeded=>Failure==SpawnFailure.None;
    internal static SpawnResult Success=>new(SpawnFailure.None,-1);
}

public readonly ref partial struct SpawnContext
{
    /// <summary>Page through templates in ascending persistent root ID order, including full pools.</summary>
    public SpawnPage ReadTemplates(Span<SpawnStats> result,int offset=0)
    {
        if (book!=null) return book.Read(offset,result);
        if (offset!=0) throw new ArgumentOutOfRangeException(nameof(offset));
        return default;
    }

    /// <summary>Choose a template at runtime. References expire on stop or level change.
    /// The stable ID may be stored in a save and resolved again in the destination.</summary>
    public bool TryGetTemplate(ulong templateId,out ObjectReference template)
    {
        template=default;
        return book!=null && book.TryGetTemplate(templateId,out template);
    }

    /// <summary>Reserve one instance and report the specific rejection without throwing
    /// on invalid pose, exhausted capacity or an unknown template.</summary>
    public SpawnResult Spawn(in SpawnRequest request,out SpawnHandle handle)
    {
        CheckPhase();
        handle=default;
        if (book==null) return new(SpawnFailure.UnknownTemplate,0);
        return book.SpawnBatch(new ReadOnlySpan<SpawnRequest>(in request),new Span<SpawnHandle>(ref handle),tick);
    }

    /// <summary>Queue all reservations in order, or leave membership and the output untouched.
    /// A rejected capacity request increments the first exhausted pool's diagnostic count.</summary>
    public SpawnResult SpawnBatch(ReadOnlySpan<SpawnRequest> requests,Span<SpawnHandle> handles)
    {
        CheckPhase();
        if (handles.Length<requests.Length)
            throw new ArgumentException("Supply space for every requested spawn",nameof(handles));
        if (requests.IsEmpty) return SpawnResult.Success;
        return book==null ? new(SpawnFailure.UnknownTemplate,0) : book.SpawnBatch(requests,handles,tick);
    }

    /// <summary>Queue one retirement per active lifetime. Reject duplicates and expired handles atomically.</summary>
    public SpawnResult RetireBatch(ReadOnlySpan<SpawnHandle> handles)
    {
        CheckPhase();
        if (handles.IsEmpty) return SpawnResult.Success;
        return book==null ? new(SpawnFailure.Expired,0) : book.RetireBatch(handles);
    }
}

internal sealed unsafe partial class SpawnBook
{
    internal bool TryGetTemplate(ulong id,out ObjectReference template)
    {
        int index=Lookup(id);
        template=index<0 ? default : new(id,identity,(uint)slots[pools[index].First].Row);
        return index>=0;
    }

    private static bool ValidPose(Vector3 position,Quaternion rotation)=>
        MathF.Abs(position.X)<=100000 && MathF.Abs(position.Y)<=100000 && MathF.Abs(position.Z)<=100000 &&
        rotation.LengthSquared() is >=0.999f and <=1.001f;

    // Preflight walks the same free lists in the same order as the commit.
    // No listener or other callback can interleave the two passes.
    internal SpawnResult SpawnBatch(ReadOnlySpan<SpawnRequest> requests,Span<SpawnHandle> output,ulong tick)
    {
        int prepared=0;
        try
        {
            for (;prepared<requests.Length;++prepared)
            {
                ref readonly var request=ref requests[prepared];
                int group=Find(request.Template);
                if (group<0) return new(SpawnFailure.UnknownTemplate,prepared);
                if (!ValidPose(request.Position,request.Rotation)) return new(SpawnFailure.InvalidPose,prepared);
                ref var pool=ref pools[group];
                int index=pool.Planning ? pool.Cursor : pool.Head;
                if (index<0)
                {
                    pool.RecordExhaustion(tick);
                    return new(SpawnFailure.Exhausted,prepared);
                }
                if (slots[index].Serial==ulong.MaxValue) return new(SpawnFailure.SerialOverflow,prepared);
                pool.Planning=true;
                pool.Cursor=slots[index].Next;
            }
        }
        finally
        {
            for (int i=0;i<prepared;++i) pools[Find(requests[i].Template)].Planning=false;
        }
        for (int i=0;i<requests.Length;++i)
        {
            ref readonly var item=ref requests[i];
            if (!TrySpawn(item.Template,item.Position,item.Rotation,item.Tag,out output[i]))
                throw new InvalidOperationException("The prepared spawn reservation was lost");
        }
        return SpawnResult.Success;
    }

    internal SpawnResult RetireBatch(ReadOnlySpan<SpawnHandle> handles)
    {
        int prepared=0;
        try
        {
            for (;prepared<handles.Length;++prepared)
            {
                ref readonly var handle=ref handles[prepared];
                if (Status(handle)!=SpawnStatus.Active) return new(SpawnFailure.Expired,prepared);
                ref var slot=ref slots[handle.Index];
                if (slot.Planning) return new(SpawnFailure.Duplicate,prepared);
                slot.Planning=true;
            }
        }
        finally
        {
            for (int i=0;i<prepared;++i) slots[handles[i].Index].Planning=false;
        }
        foreach (var handle in handles)
            if (!TryRetire(handle)) throw new InvalidOperationException("The prepared retirement was lost");
        return SpawnResult.Success;
    }
}
