using Microsoft.Win32.SafeHandles;
using System.Numerics;
using System.Runtime.InteropServices;
using System.Text.Json.Serialization;

namespace Cosmic;

[JsonConverter(typeof(JsonStringEnumConverter<LibraryCacheState>))]
public enum LibraryCacheState : uint { Disabled, Empty, Hit, Changed, Rejected, Unavailable }
public readonly record struct LibraryCache(LibraryCacheState State, bool WriteFailed,
                                           ulong AcceptedBytes, ulong WrittenBytes);

public sealed record LibraryInfo(string Digest, ulong BytesRead, uint Files, uint Warnings,
                                 uint TextureSize, float ChartDensity, bool Packed,
                                 uint ReusedMeshes, uint ReusedMaterials, uint DecodedImages,
                                 uint ChartsBaked, ulong ChartBytes, ulong CookedBytes,
                                 ulong ChartScratchPeak, ulong ImageScratchPeak, ulong PayloadBytes,
                                 uint GeometryStreams, uint PixelStreams, ulong HashOnlyBytes)
{
    public uint Models { get; init; }
    public bool Approximate { get; init; }
    public LibraryCache Cache { get; init; }
}
public sealed record SourceFile(uint Index, string Path, string Digest, ulong Size)
{
    /// <summary>Compare the accepted bytes without loading or publishing a replacement library.</summary>
    public unsafe bool Matches(string file)
    {
        ArgumentException.ThrowIfNullOrWhiteSpace(file);
        Span<byte> digest=stackalloc byte[32];
        fixed (byte* result=digest)
            Native.Check(Native.cosmic_source_digest(System.IO.Path.GetFullPath(file),Size,result));
        return string.Equals(Digest,Convert.ToHexStringLower(digest),StringComparison.Ordinal);
    }
}
public sealed record MeshMetrics(uint Vertices, uint Triangles, uint ChartTexels, Vector3 Lower, Vector3 Upper);
public sealed record MaterialMetrics(string Mode, float Cutoff);
public sealed record AssetOrigin(string Inputs, uint[] Files, ulong[] Materials, uint NextFile, uint NextMaterial,
                                 ulong CookedBytes, MeshMetrics? Mesh, MaterialMetrics? Material, ulong StorageOwner);

// Opaque native digest, scoped to this project's accepted resources.
[StructLayout(LayoutKind.Sequential)]
internal readonly record struct SnapshotKey(ulong Assets, ulong A, ulong B, ulong C, ulong D);

internal static unsafe partial class Native
{
    [StructLayout(LayoutKind.Sequential)]
    internal struct LibraryStats
    {
        public byte* Digest;
        public ulong BytesRead;
        public uint Files, Warnings, TextureSize, Packed, ReusedMeshes, ReusedMaterials, DecodedImages;
        public float ChartDensity;
        public ulong ChartBytes, CookedBytes;
        public uint ChartsBaked, Reserved;
        public ulong ChartScratchPeak, ImageScratchPeak;
        public ulong PayloadBytes;
        public uint GeometryStreams, PixelStreams;
        public ulong HashOnlyBytes;
        public uint Models, Approximate;
        public LibraryCacheState CacheState;
        public uint CacheWriteFailed;
        public ulong CacheAcceptedBytes, CacheWrittenBytes;
    }

    [StructLayout(LayoutKind.Sequential)]
    internal struct Source
    {
        public nint Path;
        public byte* Digest;
        public ulong Size;
    }

    [StructLayout(LayoutKind.Sequential)]
    internal struct Origin
    {
        public byte* Inputs;
        public uint* Files;
        public ulong* Materials;
        public uint FileCount, MaterialCount;
        public ulong CookedBytes;
        public uint Vertices, Triangles, ChartTexels, Mode;
        public Vector3 Lower, Upper;
        public float Cutoff;
        public uint Reserved;
        public ulong StorageOwner;
    }

    [LibraryImport(Library, StringMarshalling = StringMarshalling.Utf8)]
    internal static partial int cosmic_open_library(string path, string file, uint workerLimit, out nint result);
    [LibraryImport(Library, StringMarshalling = StringMarshalling.Utf8)]
    internal static partial int cosmic_open_library_cached(string path, string file, string directory,
                                                           uint workerLimit, out nint result);
    [LibraryImport(Library)] internal static partial int cosmic_library_info(RuntimeHandle owner, out LibraryStats result);
    [LibraryImport(Library)] internal static partial int cosmic_source_file(RuntimeHandle owner, uint index, out Source result);
    [LibraryImport(Library, StringMarshalling = StringMarshalling.Utf8)]
    internal static partial int cosmic_source_digest(string path,ulong bytes,byte* result32);
    [LibraryImport(Library)]
    internal static partial int cosmic_inspect_bindings(byte* json,uint bytes,byte* meshes,uint meshBytes,
                                                        byte* materials,uint materialBytes);
    [LibraryImport(Library)] internal static partial int cosmic_library_warning(RuntimeHandle owner, uint index, out nint text);
    [LibraryImport(Library)] internal static partial int cosmic_source_users(RuntimeHandle owner, uint index,
                                                                           out uint* entries, out uint count);
    [LibraryImport(Library)] internal static partial int cosmic_origin(RuntimeHandle owner, AssetKind kind, ulong id,
                                                                     out Origin result);
    [LibraryImport(Library)] internal static partial int cosmic_load_begin(RuntimeHandle owner, Revision stamp, out LoadHandle load);
    [LibraryImport(Library)] internal static partial int cosmic_load_prepare(LoadHandle load);
    [LibraryImport(Library)] internal static partial void cosmic_load_cancel(LoadHandle load);
    [LibraryImport(Library)] internal static partial int cosmic_load_commit(RuntimeHandle owner, Revision stamp, LoadHandle load);
    [LibraryImport(Library)] internal static partial void cosmic_load_close(nint load);
    [LibraryImport(Library)] internal static partial int cosmic_freeze(RuntimeHandle owner, Revision stamp, out nint snapshot);
    [LibraryImport(Library)] internal static partial int cosmic_snapshot_key(FrozenScene snapshot, out SnapshotKey result);
    [LibraryImport(Library, StringMarshalling = StringMarshalling.Utf8)]
    internal static partial int cosmic_write_snapshot(FrozenScene snapshot, string scene, string assets);
    [LibraryImport(Library)] internal static partial void cosmic_snapshot_close(nint snapshot);
}

internal sealed class LoadHandle : SafeHandleZeroOrMinusOneIsInvalid
{
    public LoadHandle() : base(true) {}
    protected override bool ReleaseHandle()
    {
        Native.cosmic_load_close(handle);
        return true;
    }
}

// Read-only by construction. The native document and its retained assets
// outlive the session and need no project lock during a pack write.
internal sealed class FrozenScene : SafeHandleZeroOrMinusOneIsInvalid
{
    internal FrozenScene(nint value) : base(true) => SetHandle(value);
    internal SnapshotKey GetKey()
    {
        Native.Check(Native.cosmic_snapshot_key(this, out var key));
        return key;
    }
    internal void Write(string scene, string assets) =>
        Native.Check(Native.cosmic_write_snapshot(this, scene, assets));
    protected override bool ReleaseHandle()
    {
        Native.cosmic_snapshot_close(handle);
        return true;
    }
}

public sealed partial class Project
{
    public bool HasLibrary { get; }
    private bool loading;
    private static unsafe string Hash(byte* data) => Convert.ToHexStringLower(new ReadOnlySpan<byte>(data, 32));

    public unsafe LibraryInfo Library
    {
        get
        {
            lock (gate)
            {
                Native.Check(Native.cosmic_library_info(owner, out var info));
                var digest = Hash(info.Digest);
                GC.KeepAlive(owner);
                return new(digest, info.BytesRead, info.Files, info.Warnings, info.TextureSize, info.ChartDensity,
                           info.Packed != 0, info.ReusedMeshes, info.ReusedMaterials, info.DecodedImages,
                           info.ChartsBaked, info.ChartBytes, info.CookedBytes,
                           info.ChartScratchPeak, info.ImageScratchPeak, info.PayloadBytes,
                           info.GeometryStreams, info.PixelStreams, info.HashOnlyBytes)
                {
                    Models=info.Models, Approximate=info.Approximate!=0,
                    Cache=new(info.CacheState,info.CacheWriteFailed!=0,info.CacheAcceptedBytes,info.CacheWrittenBytes)
                };
            }
        }
    }

    public unsafe SourceFile SourceAt(uint index)
    {
        lock (gate)
        {
            Native.Check(Native.cosmic_source_file(owner, index, out var file));
            var path = Marshal.PtrToStringUTF8(file.Path)!;
            var digest = Hash(file.Digest);
            GC.KeepAlive(owner);
            return new(index, path, digest, file.Size);
        }
    }

    public string LibraryWarning(uint index)
    {
        lock (gate)
        {
            Native.Check(Native.cosmic_library_warning(owner, index, out var message));
            var warning = Marshal.PtrToStringUTF8(message)!;
            GC.KeepAlive(owner);
            return warning;
        }
    }

    // Results index AssetAt for the same accepted revision.
    public unsafe ReferencePage SourceUsers(uint file, uint offset, Span<uint> result)
    {
        if (result.IsEmpty) throw new ArgumentException("Supply result storage");
        lock (gate)
        {
            Native.Check(Native.cosmic_source_users(owner, file, out var entries, out var count));
            if (offset > count) throw new ArgumentOutOfRangeException(nameof(offset));
            uint size = Math.Min((uint)result.Length, count - offset);
            new ReadOnlySpan<uint>(entries + offset, (int)size).CopyTo(result);
            GC.KeepAlive(owner);
            return new(size, offset + size == count ? 0 : offset + size);
        }
    }

    // Slice both native spans before allocating managed storage. A request
    // for a single binding has constant cost even on a many-section mesh.
    public unsafe AssetOrigin Origin(AssetKind kind, ulong id, uint fileOffset = 0, uint materialOffset = 0,
                                     int limit = int.MaxValue)
    {
        if (limit < 1) throw new ArgumentOutOfRangeException(nameof(limit));
        lock (gate)
        {
            Native.Check(Native.cosmic_origin(owner, kind, id, out var value));
            if (fileOffset > value.FileCount) throw new ArgumentOutOfRangeException(nameof(fileOffset));
            if (materialOffset > value.MaterialCount) throw new ArgumentOutOfRangeException(nameof(materialOffset));
            var inputs = Hash(value.Inputs);
            uint nf = Math.Min((uint)limit, value.FileCount - fileOffset);
            uint nm = Math.Min((uint)limit, value.MaterialCount - materialOffset);
            var files = new ReadOnlySpan<uint>(value.Files + fileOffset, (int)nf).ToArray();
            var defaults = new ReadOnlySpan<ulong>(value.Materials + materialOffset, (int)nm).ToArray();
            GC.KeepAlive(owner);
            var mesh = kind == AssetKind.Mesh ?
                new MeshMetrics(value.Vertices, value.Triangles, value.ChartTexels, value.Lower, value.Upper) : null;
            var material = kind == AssetKind.Material ?
                new MaterialMetrics(value.Mode switch
                {
                    0 => "opaque", 1 => "masked", 2 => "decal",
                    _ => throw new InvalidOperationException("Unexpected material mode")
                }, value.Cutoff) : null;
            return new(inputs, files, defaults, nf + fileOffset == value.FileCount ? 0 : nf + fileOffset,
                       nm + materialOffset == value.MaterialCount ? 0 : nm + materialOffset,
                       value.CookedBytes, mesh, material, value.StorageOwner);
        }
    }

    internal FrozenScene Freeze(Revision expected)
    {
        lock (gate)
        {
            Native.Check(Native.cosmic_freeze(owner, expected, out var snapshot));
            return new(snapshot);
        }
    }

    // Allow one import per project. The job owns its input revision until
    // disposal. The only cross-thread call on a running import is cancel.
    internal sealed partial class Reload : IDisposable
    {
        private readonly Project project;
        private readonly Revision stamp;
        private readonly LoadHandle load;
        private int disposed;

        // Studio supplies the proposed recipe to its specialized compiler.
        // The normal reload transaction still owns the job and publication.
        internal LoadHandle NativeRequest=>load;

        internal bool Preview { get; }

        internal Reload(Project project, Revision stamp, LoadHandle load,bool preview) =>
            (this.project,this.stamp,this.load,Preview)=(project,stamp,load,preview);

        public void Prepare(CancellationToken cancel)
        {
            cancel.ThrowIfCancellationRequested();
            using var registration = cancel.UnsafeRegister(static value => Native.cosmic_load_cancel((LoadHandle)value!), load);
            int code = Native.cosmic_load_prepare(load);
            cancel.ThrowIfCancellationRequested();
            Native.Check(code);
        }

        public void Commit(CancellationToken cancel)
        {
            lock (project.gate)
            {
                cancel.ThrowIfCancellationRequested();
                var current=Preview ? project.State.Revision : stamp;
                Native.Check(Native.cosmic_load_commit(project.owner, current, load));
                if (!Preview) project.RefreshCharacter();
            }
        }

        public void Dispose()
        {
            if (Interlocked.Exchange(ref disposed,1)!=0) return;
            load.Dispose();
            lock (project.gate) project.loading = false;
        }
    }

    internal Reload BeginReload(Revision expected)
    {
        lock (gate)
        {
            if (loading) throw new InvalidOperationException("A library reload is already running");
            Native.Check(Native.cosmic_load_begin(owner, expected, out var load));
            try
            {
                var result = new Reload(this, expected, load,State.Playing);
                loading = true;
                return result;
            }
            catch { load.Dispose(); throw; }
        }
    }

    public async Task ReloadAssetsAsync(Revision expected, CancellationToken cancel = default)
    {
        cancel.ThrowIfCancellationRequested();
        if (!HasLibrary)
        {
            await Task.Run(() => ReloadAssets(expected), cancel).ConfigureAwait(false);
            return;
        }
        using var request = BeginReload(expected);
        await Task.Run(() => request.Prepare(cancel), cancel).ConfigureAwait(false);
        request.Commit(cancel);
    }
}

