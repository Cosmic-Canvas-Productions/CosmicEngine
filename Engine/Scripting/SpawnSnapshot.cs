using System.Buffers.Binary;

namespace Cosmic;

/// <summary>
/// A normal checkpoint participant outside pools. Inside a pool this component
/// opts into its owner's explicit SpawnSnapshot. A fresh activation must reset
/// state in OnSpawn. Restored data is available before OnSpawn is invoked.
/// </summary>
public interface ISpawnState : ISpawnListener,ISaveState { }

/// <summary>
/// Portable activation state, including the root's motion, lifetime, tag and
/// all opted-in components on any descendant. Reuse an instance to capture
/// without allocating on the fixed path. Save and read it from a persistent
/// owner's state. It contains values only, never scene or component handles.
/// </summary>
public sealed class SpawnSnapshot
{
    private SaveBuffer saved,scratch;
    // Temporary links between value snapshots only. No script, scene or
    // spawn handle survives a capture. A new publication cancels the old one.
    internal SpawnSnapshot? NextCapture;
    internal int PendingSlot=-1;
    public bool HasValue=>saved.Position!=0;
    public int Length=>saved.Position;
    public SpawnContinuation Root { get; private set; }
    public ulong Tick { get; private set; }

    /// <param name="maxBytes">Per-image byte ceiling including component headers.</param>
    /// <param name="reserveBytes">Reserve this many bytes in each of two transactional buffers.</param>
    public SpawnSnapshot(int maxBytes=16<<20,int reserveBytes=0)
    {
        if (maxBytes<=0 || maxBytes>SaveLimits.Maximum.MaxBytes) throw new ArgumentOutOfRangeException(nameof(maxBytes));
        saved=new(0,0,maxBytes,reserveBytes);
        scratch=new(0,0,maxBytes,reserveBytes);
    }

    public void Clear()
    {
        PendingSlot=-1;
        Root=default;
        Tick=0;
        saved.Position=0;
    }

    public void Write(StateWriter writer)
    {
        writer.Write(Length);
        if (HasValue) writer.WriteBytes(Bytes);
    }

    public void Read(ref StateReader input)
    {
        var reader=input;
        int length=reader.ReadInt32();
        if (length==0) Clear();
        else Import(reader.ReadBytes(length));
        input=reader;
    }

    internal ReadOnlySpan<byte> Bytes=>saved.Data.AsSpan(0,saved.Position);

    internal static StateReader Open(ReadOnlySpan<byte> bytes,out SpawnContinuation root,out ulong tick,out int count)
    {
        var reader=new StateReader(bytes);
        if (reader.ReadByte()!=1) throw new InvalidDataException("Unknown spawn snapshot format");
        root=SpawnContinuation.Read(ref reader);
        tick=reader.ReadUInt64();
        count=reader.ReadInt32();
        if ((uint)count>reader.Remaining/24 || (count!=0 && root.NextAgeTicks==0))
            throw new InvalidDataException("Invalid saved spawn component count");
        return reader;
    }

    internal void Import(ReadOnlySpan<byte> bytes)
    {
        if (bytes.Length>scratch.Limit) throw new InvalidDataException("Spawn snapshot exceeds its byte limit");
        var reader=Open(bytes,out var root,out ulong tick,out int count);
        SaveKey previous=default;
        for (int i=0;i<count;++i)
        {
            var key=new SaveKey(reader.ReadUInt64(),reader.ReadUInt64());
            if (key.Type==0 || key.Owner==0 || previous.CompareTo(key)>=0 || reader.ReadUInt32()==0)
                throw new InvalidDataException("Invalid saved spawn component");
            previous=key;
            reader.ReadBytes(reader.ReadInt32());
        }
        reader.RequireEnd();
        bytes.CopyTo(Begin().Reserve(bytes.Length));
        Publish(root,tick);
    }

    internal SaveBuffer Begin()
    {
        scratch.Position=0;
        return scratch;
    }

    internal void Publish(in SpawnContinuation root,ulong tick)
    {
        PendingSlot=-1;
        (saved,scratch)=(scratch,saved);
        Root=root;
        Tick=tick;
    }
}

public readonly ref partial struct SpawnContext
{
    /// <summary>True when the current lifetime restored component records before OnSpawn.</summary>
    public bool HasRestoredState=>book?.Restored(row)==true;

    /// <summary>Capture queued or active lifetimes. Sample active physical roots in AfterPhysics.
    /// Target listeners finalize their records after this tick's target callbacks.
    /// Clearing or replacing a snapshot cancels the previous capture's updates.</summary>
    public bool TryCapture(SpawnHandle handle,SpawnSnapshot destination)
    {
        ArgumentNullException.ThrowIfNull(destination);
        return book!=null && book.Capture(handle,tick,gameTick,phase,physics,rows,destination);
    }

    /// <summary>Resolve the original template by ID and resume in a fresh slot on the first tick.</summary>
    public bool TryResume(SpawnSnapshot source,out SpawnHandle handle)
    {
        if (phase!=LogPhase.Ready) throw new InvalidOperationException("Resume saved actors in OnReady");
        ArgumentNullException.ThrowIfNull(source);
        handle=default;
        return book!=null && book.Resume(source,physics,out handle);
    }
}

internal sealed unsafe partial class SpawnBook
{
    private readonly record struct Participant(SaveKey Key,ISpawnState Script,int Binding,AnimationTargets.Entry? Listener);
    private SpawnSnapshot? firstCapture,lastCapture;
    private Dictionary<int,Participant[]>? participants;
    private Dictionary<int,byte[]>? savedActors;

    internal bool Restored(int row)
    {
        int index=LiveSlot(row);
        return index>=0 && slots[index].Restored;
    }

    // Prepare stable record keys once. A copy's local authoring identity
    // survives arbitrary scene ordering, FIFO slot changes and level travel.
    internal void BindRecords(Native.Call* call,Behaviour[] scripts,AnimationTargets? targets)
    {
        for (int i=0;i<slots.Length;++i)
        {
            ref readonly var slot=ref slots[i];
            List<Participant>? records=null;
            foreach (int binding in bindings.AsSpan(slot.First,slot.Count))
            {
                if (scripts[binding] is not ISpawnState script) continue;
                if ((Native.ScriptOptions.Supported&Native.GameplayCommands)==0)
                    throw new NotSupportedException("The active host cannot resolve saved pool members");
                ref readonly var link=ref call->Bindings[binding];
                Native.Check(Native.Gameplay.cosmic_gameplay_object(call->Generation,call->Rows[link.Row].Id,0,out var row));
                if (row.Member!=i || row.Source==0) throw new InvalidOperationException("Invalid saved pool member");
                var listener=script is IAnimationTargetListener ? targets?.Find((uint)binding,1) : null;
                (records??=[]).Add(new(new(link.Script,row.Source),script,binding,listener));
            }
            if (records==null) continue;
            records.Sort((a,b)=>a.Key.CompareTo(b.Key));
            (participants??=[]).Add(i,records.ToArray());
        }
    }

    private ReadOnlySpan<Participant> Records(int index)=>
        participants!=null && participants.TryGetValue(index,out var records) ? records : [];

    internal bool Capture(SpawnHandle handle,ulong tick,ulong gameTick,LogPhase phase,PhysicsWorld? physics,
        ReadOnlySpan<Native.Row> rows,SpawnSnapshot destination)
    {
        if (!TryCapture(handle,tick,phase,physics,rows,out var root)) return false;
        if (savedActors!=null && savedActors.TryGetValue(handle.Index,out var prior))
        {
            destination.Import(prior);
            return true;
        }
        var records=Status(handle)==SpawnStatus.Active ? Records(handle.Index) : [];
        var buffer=destination.Begin();
        buffer.GameTick=gameTick;
        var writer=new StateWriter(buffer);
        writer.Write((byte)1);
        root.Write(writer);
        writer.Write(gameTick);
        writer.Write(records.Length);
        bool watchTargets=false;
        foreach (ref readonly var record in records)
        {
            writer.Write(record.Key.Type);
            writer.Write(record.Key.Owner);
            WriteComponent(buffer,record.Script);
            watchTargets|=record.Listener!=null;
        }
        destination.Publish(root,gameTick);
        if (watchTargets) TrackCapture(destination,handle.Index);
        return true;
    }

    private static void WriteComponent(SaveBuffer buffer,ISaveState script)
    {
        uint version=script.StateVersion;
        if (version==0) throw new InvalidDataException("Spawn state requires a positive schema version");
        var writer=new StateWriter(buffer);
        writer.Write(version);
        writer.Write(0);
        int start=buffer.Position;
        script.WriteState(writer);
        BinaryPrimitives.WriteInt32LittleEndian(buffer.Data.AsSpan(start-4),buffer.Position-start);
    }

    // Queue each destination once, even when multiple captures replace its
    // contents. Existing snapshot storage keeps this path allocation-free.
    private void TrackCapture(SpawnSnapshot snapshot,int slot)
    {
        snapshot.PendingSlot=slot;
        if (snapshot.NextCapture!=null || snapshot==lastCapture) return;
        if (lastCapture==null) firstCapture=snapshot;
        else lastCapture.NextCapture=snapshot;
        lastCapture=snapshot;
    }

    private SpawnSnapshot TakeCapture(out int slot)
    {
        var snapshot=firstCapture!;
        firstCapture=snapshot.NextCapture;
        if (firstCapture==null) lastCapture=null;
        slot=snapshot.PendingSlot;
        snapshot.NextCapture=null;
        snapshot.PendingSlot=-1;
        return snapshot;
    }

    internal void DiscardTargetCaptures()
    {
        while (firstCapture!=null) TakeCapture(out _);
    }

    // TryCapture precedes target notification. Replace just the notified
    // components, preserving the root and unrelated scripts as sampled.
    // Use the second buffer since clocks and custom payloads can change size.
    internal void FinishTargetCaptures(in Native.Journal journal,LogPhase phase)
    {
        uint binding=uint.MaxValue;
        try
        {
            while (firstCapture!=null)
            {
                var snapshot=TakeCapture(out int slot);
                if (slot<0) continue;
                var bytes=snapshot.Bytes;
                var reader=SpawnSnapshot.Open(bytes,out var root,out ulong tick,out int count);
                var records=Records(slot);
                if (records.Length!=count) throw new InvalidOperationException("Spawn capture changed during publication");
                var buffer=snapshot.Begin();
                buffer.GameTick=tick;
                int offset=0;
                foreach (ref readonly var record in records)
                {
                    reader.ReadBytes(16); // type and source ID
                    int start=bytes.Length-reader.Remaining;
                    reader.ReadUInt32(); // schema version
                    reader.ReadBytes(reader.ReadInt32());
                    if (record.Listener is not { Notified:true }) continue;
                    binding=(uint)record.Binding;
                    bytes[offset..start].CopyTo(buffer.Reserve(start-offset));
                    WriteComponent(buffer,record.Script);
                    offset=bytes.Length-reader.Remaining;
                }
                if (offset==0) continue;
                bytes[offset..].CopyTo(buffer.Reserve(bytes.Length-offset));
                snapshot.Publish(root,tick);
            }
        }
        catch (Exception error)
        {
            journal.Failure(binding,phase,error);
            throw;
        }
    }

    internal bool Resume(SpawnSnapshot source,PhysicsWorld? physics,out SpawnHandle handle)
    {
        handle=default;
        if (!source.HasValue || !TryGetTemplate(source.Root.TemplateId,out var template)) return false;
        int index=pools[Find(template)].Head;
        if (index<0) return false;
        var root=source.Root;
        byte[]? pendingImage=null;
        if (root.NextAgeTicks!=0)
        {
            int binding=-1;
            Transfer(source.Bytes,index,null,ref binding);
            pendingImage=source.Bytes.ToArray();
        }
        if (!TryResume(template,root,physics,out handle)) return false;
        if (pendingImage!=null) (savedActors??=[]).Add(index,pendingImage);
        return true;
    }

    // Validate the entire attachment list and payload bounds before claiming
    // a slot. Execute game readers only during activation on the owning thread.
    private void Transfer(ReadOnlySpan<byte> bytes,int index,ulong? applying,ref int binding)
    {
        var reader=SpawnSnapshot.Open(bytes,out var root,out ulong tick,out int count);
        var records=Records(index);
        if (count!=records.Length || pools[slots[index].Pool].Id!=root.TemplateId)
            throw new InvalidDataException($"Saved activation no longer matches template {root.TemplateId}");
        foreach (ref readonly var entry in records)
        {
            binding=entry.Binding;
            var key=new SaveKey(reader.ReadUInt64(),reader.ReadUInt64());
            uint version=reader.ReadUInt32();
            var payload=reader.ReadBytes(reader.ReadInt32());
            if (key!=entry.Key || version==0)
                throw new InvalidDataException($"Expected saved spawn component {entry.Key.Type} on source {entry.Key.Owner}");
            if (!applying.HasValue)
            {
                Dispatcher.RequireVersion(entry.Script,key,version,entry.Script.StateVersion);
                continue;
            }
            var part=new StateReader(payload);
            entry.Script.ReadState(ref part,version,tick);
            part.RequireEnd();
            // The first restored simulation step advances one tick. Time
            // spent away in another level does not age hidden animations.
            if (entry.Script is AnimatedBehaviour actor && applying.Value-1!=tick)
                actor.Track=new(applying.Value,actor.Track.At(tick).Advance(1));
        }
        reader.RequireEnd();
    }

    private void RestoreComponents(int index,PlayScope scope,ulong tick,ref int binding)
    {
        if (savedActors==null || !savedActors.Remove(index,out var image)) return;
        ulong now=checked((scope.RestoredTick ?? 0)+(scope.Levels?.Origin ?? 0)+tick);
        Transfer(image,index,now,ref binding);
        slots[index].Restored=true;
    }
}
