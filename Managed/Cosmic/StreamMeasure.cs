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
    internal static partial int cosmic_copy_costs(SceneCopyHandle copy,out StreamCosts output);
}

// One frozen provider, one live scene and one saved scene at a time.
// The bytes decoded by native code are the same bytes in the export digest.
internal sealed unsafe class StreamMeasure : IDisposable
{
    private readonly SceneCopyHandle copy;
    private readonly CancellationToken cancel;
    private readonly CancellationTokenRegistration registration;

    internal StreamMeasure(SceneCopyHandle snapshot,CancellationToken cancel)
    {
        this.cancel=cancel;
        copy=snapshot;
        registration=cancel.UnsafeRegister(static value=>Native.cosmic_copy_cancel((SceneCopyHandle)value!),copy);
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

    internal Native.StreamCosts Read()
    {
        cancel.ThrowIfCancellationRequested();
        Check(Native.cosmic_copy_costs(copy,out var result));
        return result;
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

    internal StreamMeasure MeasureModels(Revision expected,CancellationToken cancel)
    {
        cancel.ThrowIfCancellationRequested();
        var copy=BeginBuildCopy(expected);
        try
        {
            CompleteDocument(copy,cancel);
            return new(copy,cancel);
        }
        catch { copy.Dispose(); throw; }
    }
}
