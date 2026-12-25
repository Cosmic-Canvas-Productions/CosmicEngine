using System.Runtime.InteropServices;

namespace Cosmic;

public readonly record struct PrefabAssetMap(AssetKind Kind,ulong Source,ulong Target);

// Preserve the original bindings for each root returned by PrefabInstances.
// External scene references are never inferred from display names.
public readonly record struct PrefabTarget(ulong RootId,ulong[]? Inputs=null);
public enum PrefabPolicy : uint { Preview, Abort, KeepInstance, TakeSource }
public enum PrefabProperty : uint { Structure, Name, Local, Mesh, Material, Camera, Light, Body, Scripts, Field, Particles }

/// <summary>Field is a zero-based slot for a material or a stable field key for a script override.</summary>
[StructLayout(LayoutKind.Sequential)]
public readonly record struct PrefabConflict(ulong RootId,ulong ObjectId,ulong ScriptId,uint Field,PrefabProperty Property);

/// <summary>Conflicts counts all issues even when the caller supplied a smaller buffer.</summary>
public readonly record struct PrefabChanges(uint Objects,uint Conflicts,bool Applied);

internal static unsafe partial class Native
{
    [StructLayout(LayoutKind.Sequential)]
    internal struct PrefabAsset
    {
        internal ulong Source,Target;
        internal AssetKind Kind;
        internal uint Reserved;
    }
    [StructLayout(LayoutKind.Sequential)]
    internal struct PrefabAssetField
    {
        internal ulong Script;
        internal uint Field;
        internal AssetKind Kind;
    }
    [StructLayout(LayoutKind.Sequential)]
    internal struct PrefabChanges
    {
        internal uint Objects,Conflicts,Applied;
    }

    internal static partial class PrefabEdits
    {
        [LibraryImport(Library)]
        internal static partial int cosmic_prefab_remap(RuntimeHandle owner,Revision stamp,PrefabHandle source,
            byte* project,byte* id,PrefabAsset* maps,uint count,PrefabAssetField* fields,uint typed,
            ScriptRule* rules,uint ruleCount,out PrefabHandle result);
        [LibraryImport(Library)]
        internal static partial int cosmic_prefab_update(RuntimeHandle owner,Revision stamp,byte* project,
            PrefabHandle before,PrefabHandle after,ulong* roots,uint count,ulong* targets,uint targetCount,
            PrefabPolicy policy,ScriptRule* rules,uint ruleCount,PrefabConflict* conflicts,uint capacity,
            out PrefabChanges result);
    }
}

public sealed unsafe partial class Project
{
    /// <summary>
    /// Create a detached prefab in this project. Supply an explicit destination for every referenced
    /// mesh, material, script, sound and transform track, including matching IDs. Transform
    /// tracks target CharacterInfo.TransformTracks. The source and scene stay unchanged.
    /// </summary>
    public Prefab RemapPrefab(Revision expected,Prefab source,ReadOnlySpan<PrefabAssetMap> mappings,Guid? id=null)
    {
        ArgumentNullException.ThrowIfNull(source);
        if (GameId==Guid.Empty) throw new InvalidOperationException("Transfer requires a project ID");
        if (mappings.Length>Prefab.MaxBytes/sizeof(Native.PrefabAsset))
            throw new ArgumentOutOfRangeException(nameof(mappings));
        byte* project=stackalloc byte[16];
        byte* asset=stackalloc byte[16];
        GameId.TryWriteBytes(new Span<byte>(project,16),bigEndian:true,out _);
        (id ?? source.Id).TryWriteBytes(new Span<byte>(asset,16),bigEndian:true,out _);
        using var buffer=new CommandBuffer<Native.PrefabAsset>(mappings.Length);
        for (int i=0;i<mappings.Length;++i)
        {
            var map=mappings[i];
            buffer.Data[i]=new() { Source=map.Source,Target=map.Target,Kind=map.Kind };
        }
        PrefabHandle handle;
        lock (gate)
        {
            foreach (var map in mappings)
                if (map.Kind==AssetKind.Sound) ValidateSettingAsset(new(AssetKind.Sound,map.Target));
            var schema=dispatcher.DescribeRules();
            List<Native.PrefabAssetField> assets=[];
            foreach (var script in dispatcher.ScriptTypes)
                foreach (var field in dispatcher.Describe(script.Id))
                    if (field.Asset is { } kind)
                        assets.Add(new() { Script=script.Id,Field=field.Id,Kind=kind });
            fixed (Native.PrefabAssetField* fields=CollectionsMarshal.AsSpan(assets))
            fixed (Native.PrefabAsset* maps=buffer.Data)
            fixed (Native.ScriptRule* rules=schema)
                Native.Check(Native.PrefabEdits.cosmic_prefab_remap(owner,expected,source.Handle,project,asset,
                    maps,(uint)mappings.Length,fields,(uint)assets.Count,rules,(uint)schema.Length,out handle));
        }
        return new Prefab(handle);
    }

    /// <summary>
    /// Compare original, revised, and placed values. A successful edit of all selected instances is
    /// one undo command. Structural ambiguity always blocks the edit, regardless of conflict policy.
    /// </summary>
    public PrefabChanges UpdatePrefabs(Revision expected,Prefab before,Prefab after,
        ReadOnlySpan<PrefabTarget> selected,Span<PrefabConflict> conflicts=default,PrefabPolicy policy=PrefabPolicy.Abort)
    {
        ArgumentNullException.ThrowIfNull(before);
        ArgumentNullException.ThrowIfNull(after);
        if (before.GameId!=GameId || after.GameId!=GameId) throw new ArgumentException("Prefab belongs to a different project");
        if (selected.IsEmpty || selected.Length>262144/before.Objects)
            throw new ArgumentOutOfRangeException(nameof(selected));
        if (conflicts.Length>Prefab.MaxBytes/sizeof(PrefabConflict))
            throw new ArgumentOutOfRangeException(nameof(conflicts));
        int width=before.Inputs.Count;
        long links=(long)width*selected.Length;
        if (links>Prefab.MaxBytes/sizeof(ulong)) throw new ArgumentException("Too many prefab targets");
        using var ids=new CommandBuffer<ulong>(selected.Length);
        using var bindings=new CommandBuffer<ulong>((int)links);
        for (int i=0;i<selected.Length;++i)
        {
            var target=selected[i];
            if ((target.Inputs?.Length ?? 0)!=width) throw new ArgumentException("Supply one target per prefab input");
            ids.Data[i]=target.RootId;
            if (width!=0) target.Inputs!.CopyTo(bindings.Data.Slice(i*width,width));
        }
        byte* project=stackalloc byte[16];
        GameId.TryWriteBytes(new Span<byte>(project,16),bigEndian:true,out _);
        lock (gate)
        {
            var schema=dispatcher.DescribeRules();
            fixed (Native.ScriptRule* rules=schema)
            fixed (ulong* roots=ids.Data)
            fixed (ulong* targets=bindings.Data)
            fixed (PrefabConflict* issues=conflicts)
            {
                Native.Check(Native.PrefabEdits.cosmic_prefab_update(owner,expected,project,before.Handle,after.Handle,
                    roots,(uint)selected.Length,targets,(uint)links,policy,rules,(uint)schema.Length,
                    issues,(uint)conflicts.Length,out var result));
                return new(result.Objects,result.Conflicts,result.Applied!=0);
            }
        }
    }
}
