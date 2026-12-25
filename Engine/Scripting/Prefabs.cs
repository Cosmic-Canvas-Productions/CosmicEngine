using System.Numerics;
using System.Runtime.InteropServices;
using Microsoft.Win32.SafeHandles;

namespace Cosmic;

internal sealed class PrefabHandle : SafeHandleZeroOrMinusOneIsInvalid
{
    private long pressure;
    public PrefabHandle() : base(true) {}

    internal void Account(long retained)
    {
        if (retained<65536) return;
        GC.AddMemoryPressure(retained);
        pressure=retained;
    }

    protected override bool ReleaseHandle()
    {
        Native.cosmic_prefab_close(handle);
        if (pressure!=0) GC.RemoveMemoryPressure(pressure);
        return true;
    }
}

internal sealed class PrefabEncodingHandle : SafeHandleZeroOrMinusOneIsInvalid
{
    public PrefabEncodingHandle() : base(true) {}
    protected override bool ReleaseHandle() { Native.cosmic_prefab_encoding_close(handle); return true; }
}

internal static unsafe partial class Native
{
    [StructLayout(LayoutKind.Sequential)]
    internal struct PrefabInput
    {
        internal nint Name, Source;
        internal ulong Object, Script;
        internal uint Field, Uses;
    }

    [StructLayout(LayoutKind.Sequential)]
    internal struct PrefabInfo
    {
        internal fixed byte Project[16];
        internal fixed byte Id[16];
        internal nint Name, Root;
        internal PrefabInput* Inputs;
        internal uint InputCount, Objects, Meshes, Scripts, Cameras, Lights, Bodies, Reserved;
        internal Matrix4x4 Local;
        internal ulong StorageBytes;
    }

    [StructLayout(LayoutKind.Sequential)]
    internal struct Placement
    {
        internal ulong Parent;
        internal uint Flags, NameBytes;
        internal byte* Name;
        internal Matrix4x4 Local;
    }

    [LibraryImport(Library)]
    internal static partial int cosmic_prefab_capture(RuntimeHandle owner, Revision stamp, ulong root, byte* project,
                                                       byte* id, byte* name, uint nameBytes, out PrefabHandle result);
    [LibraryImport(Library)]
    internal static partial int cosmic_prefab_decode(byte* data, uint length, out PrefabHandle result);
    [LibraryImport(Library)]
    internal static partial PrefabInfo* cosmic_prefab_info(PrefabHandle asset);
    [LibraryImport(Library)]
    internal static partial int cosmic_prefab_encode(PrefabHandle asset, out PrefabEncodingHandle encoding,
                                                     out byte* text, out uint size);
    [LibraryImport(Library)]
    internal static partial int cosmic_prefab_placement_data(PrefabHandle asset,out PrefabEncodingHandle encoding,
                                                             out byte* text,out uint size);
    [LibraryImport(Library)]
    internal static partial void cosmic_prefab_encoding_close(nint encoding);
    [LibraryImport(Library)]
    internal static partial void cosmic_prefab_close(nint asset);
    [LibraryImport(Library)]
    internal static partial int cosmic_instantiate(RuntimeHandle owner, Revision stamp, byte* project, PrefabHandle asset,
        Placement* items, uint count, ulong* targets, uint targetCount, ScriptRule* rules, uint ruleCount,
        out PrefabInstances result);
}

// Input order is part of the asset. A name is a hint, never a lookup key.
// Object, Script and Field identify the first saved override using this input.
public readonly record struct PrefabInput(string Name, string Source, ulong Object, ulong Script, uint Field, uint Uses);
public readonly record struct PrefabPlacement(ulong Parent = 0, Matrix4x4? Local = null, string? Name = null,
                                               ulong[]? Inputs = null);

[StructLayout(LayoutKind.Sequential)]
public readonly record struct PrefabInstances(ulong FirstId, uint Count, uint Stride, ScriptMigration Migration)
{
    public ulong RootAt(uint index) => index<Count ? checked(FirstId+(ulong)index*Stride)
                                                   : throw new ArgumentOutOfRangeException(nameof(index));
}

// A prefab owns detached native data. It survives the source Project and
// supports concurrent reads. Disposing it never changes existing instances.
public sealed unsafe class Prefab : IDisposable
{
    internal PrefabHandle Handle { get; }
    public const int MaxBytes = 64*1024*1024;
    public const int MaxNameBytes = 256;
    public Guid GameId { get; }
    public Guid Id { get; }
    public string Name { get; }
    public string RootName { get; }
    public Matrix4x4 Local { get; }
    public uint Objects { get; }
    public uint Meshes { get; }
    public uint Scripts { get; }
    public uint Lights { get; }
    public uint Cameras { get; }
    public bool HasBody { get; }
    public IReadOnlyList<PrefabInput> Inputs { get; }
    // Logical native capacities plus managed name and input storage.
    // Shared blocks are counted in full. Use for cache budgeting.
    public long StorageBytes { get; }

    internal Prefab(PrefabHandle handle)
    {
        Handle=handle;
        try
        {
            // The new handle is private until this constructor succeeds.
            var p=Native.cosmic_prefab_info(handle);
            if (p==null || p->Reserved!=0 || p->StorageBytes==0 || p->Objects is 0 or >262144 || p->InputCount>262144-p->Objects ||
                (p->InputCount!=0 && p->Inputs==null) || p->Bodies>1)
                throw new InvalidDataException("Invalid prefab metadata");
            GameId=new Guid(new ReadOnlySpan<byte>(p->Project,16),bigEndian:true);
            Id=new Guid(new ReadOnlySpan<byte>(p->Id,16),bigEndian:true);
            static string Text(nint text) => Marshal.PtrToStringUTF8(text) ?? throw new InvalidDataException("Missing label");
            Name=Text(p->Name);
            RootName=Text(p->Root);
            Local=p->Local;
            (Objects,Meshes,Scripts,Lights,Cameras,HasBody)=(p->Objects,p->Meshes,p->Scripts,p->Lights,p->Cameras,p->Bodies==1);
            long retained=checked((long)p->StorageBytes);
            handle.Account(retained);
            var inputs=new PrefabInput[p->InputCount];
            long metadata=256L+(Name.Length+RootName.Length)*sizeof(char);
            for (int i=0; i<inputs.Length; ++i)
            {
                ref readonly var v=ref p->Inputs[i];
                inputs[i]=new(Text(v.Name),Text(v.Source),v.Object,v.Script,v.Field,v.Uses);
                metadata+=112L+(inputs[i].Name.Length+inputs[i].Source.Length)*sizeof(char);
            }
            Inputs=Array.AsReadOnly(inputs);
            StorageBytes=checked(retained+metadata);
            GC.KeepAlive(handle);
        }
        catch { handle.Dispose(); throw; }
    }

    public static Prefab Decode(ReadOnlySpan<byte> utf8)
    {
        if (utf8.Length is 0 or >MaxBytes) throw new ArgumentException("Invalid prefab file size",nameof(utf8));
        Native.VerifyLayout(Native.cosmic_version());
        fixed (byte* bytes=utf8)
        {
            Native.Check(Native.cosmic_prefab_decode(bytes,(uint)utf8.Length,out var asset));
            return new Prefab(asset);
        }
    }

    public byte[] Encode()
    {
        Native.Check(Native.cosmic_prefab_encode(Handle,out var buffer,out byte* data,out uint size));
        using (buffer) return new ReadOnlySpan<byte>(data,checked((int)size)).ToArray();
    }

    // Detached payload for Studio's placement baselines. Only fields that
    // are absent from ordinary creation records need this extra copy.
    internal byte[] PlacementData()
    {
        Native.Check(Native.cosmic_prefab_placement_data(Handle,out var buffer,out byte* data,out uint size));
        using (buffer) return new ReadOnlySpan<byte>(data,checked((int)size)).ToArray();
    }

    public void Dispose() => Handle.Dispose();
}

public sealed unsafe partial class Project
{
    // Projects own the script and asset ID namespace. No file path or
    // external object ID is persisted by this operation.
    public Prefab CapturePrefab(Revision expected, ulong root, string name, Guid? id = null)
    {
        if (GameId==Guid.Empty) throw new InvalidOperationException("Capture requires a project ID");
        ArgumentNullException.ThrowIfNull(name);
        if (name.Length is 0 or >Prefab.MaxNameBytes || StrictUtf8.GetByteCount(name)>Prefab.MaxNameBytes)
            throw new ArgumentException("Invalid prefab name length",nameof(name));
        byte* text=stackalloc byte[Prefab.MaxNameBytes];
        int length=StrictUtf8.GetBytes(name,new Span<byte>(text,Prefab.MaxNameBytes));
        byte* project=stackalloc byte[16];
        byte* asset=stackalloc byte[16];
        GameId.TryWriteBytes(new Span<byte>(project,16),bigEndian:true,out _);
        (id ?? Guid.NewGuid()).TryWriteBytes(new Span<byte>(asset,16),bigEndian:true,out _);
        PrefabHandle handle;
        lock (gate) Native.Check(Native.cosmic_prefab_capture(owner,expected,root,project,asset,text,(uint)length,out handle));
        return new Prefab(handle);
    }

    public PrefabInstances Instantiate(Revision expected, Prefab prefab, PrefabPlacement placement = default)
        => InstantiateBatch(expected,prefab,new ReadOnlySpan<PrefabPlacement>(in placement));

    // Independent placements, validated against one scene revision,
    // go into a single history entry. Parent and input IDs refer to the
    // existing scene. All internal links are rebound by the native session.
    public PrefabInstances InstantiateBatch(Revision expected, Prefab prefab, ReadOnlySpan<PrefabPlacement> placements)
    {
        ArgumentNullException.ThrowIfNull(prefab);
        if (prefab.GameId!=GameId) throw new ArgumentException("Prefab belongs to a different project",nameof(prefab));
        if (placements.IsEmpty || placements.Length>262144/prefab.Objects)
            throw new ArgumentOutOfRangeException(nameof(placements));
        int width=prefab.Inputs.Count;
        long links=(long)width*placements.Length;
        const int budget=64*1024*1024;
        if (links>budget/sizeof(ulong)) throw new ArgumentException("Too many prefab targets");
        int bytes=0;
        foreach (ref readonly var p in placements)
        {
            if ((p.Inputs?.Length ?? 0)!=width) throw new ArgumentException("Supply one target per prefab input");
            if (p.Name!=null) bytes+=NameBytes(p.Name);
            if (bytes+links*sizeof(ulong)>budget) throw new ArgumentException("Placement exceeds undo memory budget");
        }
        using var items=new CommandBuffer<Native.Placement>(placements.Length);
        using var names=new CommandBuffer<byte>(bytes);
        using var targets=new CommandBuffer<ulong>((int)links);
        byte* project=stackalloc byte[16];
        GameId.TryWriteBytes(new Span<byte>(project,16),bigEndian:true,out _);
        fixed (Native.Placement* start=items.Data)
        fixed (byte* text=names.Data)
        fixed (ulong* ids=targets.Data)
        {
            int offset=0;
            for (int i=0; i<placements.Length; ++i)
            {
                var p=placements[i];
                int length=p.Name==null ? 0 : StrictUtf8.GetBytes(p.Name,names.Data[offset..]);
                if (width!=0)
                {
                    if (p.Inputs?.Length!=width) throw new ArgumentException("Prefab targets changed");
                    p.Inputs.CopyTo(targets.Data.Slice(i*width,width));
                }
                items.Data[i]=new Native.Placement
                {
                    Parent=p.Parent, Flags=(p.Local.HasValue?1u:0)|(p.Name!=null?2u:0),
                    NameBytes=(uint)length, Name=length==0 ? null : text+offset, Local=p.Local.GetValueOrDefault()
                };
                offset+=length;
            }
            lock (gate)
            {
                var schema=dispatcher.DescribeRules();
                fixed (Native.ScriptRule* rules=schema)
                {
                    Native.Check(Native.cosmic_instantiate(owner,expected,project,prefab.Handle,start,
                        (uint)placements.Length,ids,(uint)links,rules,(uint)schema.Length,out var result));
                    return result;
                }
            }
        }
    }
}
