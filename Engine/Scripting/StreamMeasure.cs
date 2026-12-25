using System.Buffers;
using System.Runtime.InteropServices;
using System.Security.Cryptography;

namespace Cosmic;

internal static unsafe partial class Native
{
    [StructLayout(LayoutKind.Sequential)]
    internal struct StreamCosts
    {
        internal ulong Entry,Largest,Upload,Overlap,Together,CombinedUpload;
        internal uint Levels,First,Second,UploadLevel;
    }

    [LibraryImport(Library)]
    internal static partial int cosmic_copy_measure(SceneCopyHandle copy,byte* bytes,uint length);
    [LibraryImport(Library)]
    internal static partial int cosmic_copy_route_costs(SceneCopyHandle copy,byte* routes,uint length,out StreamCosts output);
    [LibraryImport(Library)]
    internal static partial int cosmic_copy_character_scripts(SceneCopyHandle copy,ulong* scripts,uint count,
        PoolRule* pools,uint poolCount,uint known);
    [LibraryImport(Library)]
    internal static partial int cosmic_copy_character_estimate(SceneCopyHandle copy,out PoseEstimate estimate,
        out uint needed,out uint ordinal);
}

// One frozen provider, one live scene and one saved scene at a time.
// The bytes decoded by native code are the same bytes in the export digest.
internal sealed unsafe class StreamMeasure : IDisposable
{
    private readonly SceneCopyHandle copy;
    private readonly CancellationToken cancel;
    private readonly CancellationTokenRegistration registration;
    internal bool Character { get; }
    internal bool KnownScripts { get; }

    internal StreamMeasure(SceneCopyHandle snapshot,CancellationToken cancel,bool character,AnimationLayout? layout)
    {
        this.cancel=cancel;
        copy=snapshot;
        Character=character;
        KnownScripts=layout!=null;
        if (character || layout is { Pools.Length:>0 })
        {
            var controllers=layout?.Controllers ?? [];
            var definitions=layout?.Pools ?? [];
            fixed (ulong* scripts=controllers)
            fixed (Native.PoolRule* pools=definitions)
                Check(Native.cosmic_copy_character_scripts(copy,scripts,(uint)controllers.Length,pools,
                    (uint)definitions.Length,KnownScripts ? 1u : 0u));
        }
        registration=cancel.UnsafeRegister(static value=>Native.cosmic_copy_cancel((SceneCopyHandle)value!),copy);
    }

    internal CharacterCapacity Capacity(out uint ordinal)
    {
        Check(Native.cosmic_copy_character_estimate(copy,out var estimate,out uint minimum,out ordinal));
        return new(minimum,estimate.Slots,estimate.Controllers,estimate.Upload,estimate.Solver,
                   estimate.Vertices,estimate.Indices,estimate.Sections,estimate.RemappedJoints);
    }

    internal void Edited()
    {
        cancel.ThrowIfCancellationRequested();
        Check(Native.cosmic_copy_measure(copy,null,0));
    }

    internal string Saved(FileStream file)
    {
        int length=checked((int)file.Length);
        if (length is <1 or >Project.MaximumSceneBytes) throw new InvalidDataException("Invalid level length");
        byte[] buffer=ArrayPool<byte>.Shared.Rent(length);
        try
        {
            using var sha=IncrementalHash.CreateHash(HashAlgorithmName.SHA256);
            for (int offset=0;offset<length;)
            {
                cancel.ThrowIfCancellationRequested();
                int count=file.Read(buffer,offset,Math.Min(128*1024,length-offset));
                if (count==0) throw new EndOfStreamException("The level changed during measurement");
                sha.AppendData(buffer,offset,count);
                offset+=count;
            }
            cancel.ThrowIfCancellationRequested();
            fixed (byte* bytes=buffer) Check(Native.cosmic_copy_measure(copy,bytes,(uint)length));
            return Convert.ToHexStringLower(sha.GetHashAndReset());
        }
        finally { ArrayPool<byte>.Shared.Return(buffer); }
    }

    internal Native.StreamCosts Read(ReadOnlySpan<byte> routes=default)
    {
        cancel.ThrowIfCancellationRequested();
        fixed (byte* matrix=routes)
        {
            Check(Native.cosmic_copy_route_costs(copy,matrix,(uint)routes.Length,out var result));
            return result;
        }
    }

    private void Check(int code)
    {
        cancel.ThrowIfCancellationRequested();
        Native.Check(code);
    }

    public void Dispose()
    {
        registration.Dispose();
        copy.Dispose();
    }
}

public sealed unsafe partial class Project
{
    private SceneCopyHandle BeginBuildCopy(Revision expected)
    {
        lock (gate)
        {
            Native.Check(Native.cosmic_export_begin(owner,expected,out nint handle));
            return new(handle);
        }
    }

    internal StreamMeasure MeasureModels(Revision expected,CancellationToken cancel,AnimationLayout? compiled=null)
    {
        cancel.ThrowIfCancellationRequested();
        var copy=BeginBuildCopy(expected);
        try
        {
            CompleteDocument(copy,cancel);
            lock (gate)
            {
                if (compiled==null && dispatcher.HasAssembly)
                    compiled=new(dispatcher.AnimationTypes,dispatcher.PoolRules);
                return new(copy,cancel,Character!=null,compiled);
            }
        }
        catch { copy.Dispose(); throw; }
    }
}
