using System.Runtime.InteropServices;

namespace Cosmic;

public sealed partial class SaveSnapshot
{
    /// <summary>
    /// Return a complete archive for a backup or cloud transport. The result uses slot zero,
    /// serial one and the original game identity. It carries no authority over a local slot.
    /// </summary>
    public byte[] ExportArchive()=>SaveNative.Portable.Export(this);

    /// <summary>Publish a new, complete archive without replacing an existing backup.</summary>
    public void WriteArchive(string path)
    {
        string destination=Path.GetFullPath(path);
        string temporary=Path.Combine(Path.GetDirectoryName(destination)!,".cosmic-"+Guid.NewGuid().ToString("N")+".tmp");
        var archive=ExportArchive();
        var stream=new FileStream(temporary,FileMode.CreateNew,FileAccess.Write,FileShare.None);
        try
        {
            using (stream)
            {
                stream.Write(archive);
                stream.Flush(true);
            }
            File.Move(temporary,destination);
        }
        catch
        {
            try { File.Delete(temporary); } catch (IOException) { } catch (UnauthorizedAccessException) { }
            throw;
        }
    }

    /// <summary>Bound file allocation before reading a transported checkpoint.</summary>
    public static SaveSnapshot ReadArchive(Guid expectedGame,string path,SaveLimits? limits=null)
    {
        var bounds=ImportBounds(expectedGame,limits);
        using var input=new FileStream(path,FileMode.Open,FileAccess.Read,FileShare.Read);
        long length=input.Length;
        if (length>bounds.MaxBytes) throw new SaveException(SaveFailure.Limit,"Archive exceeds the configured size");
        var bytes=GC.AllocateUninitializedArray<byte>((int)length);
        input.ReadExactly(bytes);
        if (input.ReadByte()!=-1) throw new IOException("Archive changed during read");
        return SaveNative.Portable.Import(expectedGame,bytes,bounds);
    }

    private static SaveLimits ImportBounds(Guid expectedGame,SaveLimits? limits)
    {
        if (expectedGame==Guid.Empty) throw new ArgumentException("Expected a game identity",nameof(expectedGame));
        var bounds=limits ?? SaveLimits.Default;
        bounds.Validate();
        return bounds;
    }

    /// <summary>
    /// Read and validate a detached archive without changing any local profile or generation.
    /// Restore the result in the destination game before publishing via GameSaveSlot.Commit.
    /// </summary>
    public static SaveSnapshot ImportArchive(Guid expectedGame,ReadOnlySpan<byte> data,SaveLimits? limits=null)
    {
        var bounds=ImportBounds(expectedGame,limits);
        if (data.Length>bounds.MaxBytes) throw new SaveException(SaveFailure.Limit,"Archive exceeds the configured size");
        return SaveNative.Portable.Import(expectedGame,data.ToArray(),bounds);
    }
}

internal static unsafe partial class SaveNative
{
    internal static partial class Portable
    {
        [LibraryImport(Library)]
        private static partial int cosmic_save_pack(in Target target,ulong tick,SaveRow* rows,
            int count,byte* buffer,int total);
        [LibraryImport(Library)]
        private static partial int cosmic_save_unpack(in Target target,byte* data,int total,
            SaveRow* rows,int capacity,out Summary summary);

        internal static byte[] Export(SaveSnapshot snapshot)
        {
            var destination=Target.Create(snapshot.GameId,0,SaveLimits.Maximum);
            var bytes=GC.AllocateUninitializedArray<byte>(snapshot.StoredBytes);
            // A concurrent save may change the private envelope. The payload is immutable.
            snapshot.Buffer.AsSpan(snapshot.Start,snapshot.PayloadBytes).CopyTo(bytes.AsSpan(snapshot.Start));
            fixed (byte* data=bytes)
            fixed (SaveRow* rows=snapshot.Rows)
                Check(cosmic_save_pack(in destination,snapshot.Tick,rows,snapshot.Count,data,bytes.Length));
            return bytes;
        }

        internal static SaveSnapshot Import(Guid game,byte[] bytes,SaveLimits limits)
        {
            Layout(0,0,out _,out int fixedBytes);
            Layout(1,0,out _,out int oneRecord);
            if (bytes.Length<fixedBytes) throw new SaveException(SaveFailure.Corrupt,"Truncated save archive");
            // Bound allocation by the supplied size and local limits before trusting any
            // header field. Validate our own copy so the transport may reuse its bytes.
            int capacity=Math.Min(limits.MaxRecords,(bytes.Length-fixedBytes)/(oneRecord-fixedBytes));
            var rows=GC.AllocateUninitializedArray<SaveRow>(capacity);
            var destination=Target.Create(game,0,limits);
            Summary summary;
            fixed (byte* source=bytes)
            fixed (SaveRow* records=rows)
                Check(cosmic_save_unpack(in destination,source,bytes.Length,records,capacity,out summary));
            Layout(summary.Records,summary.Payload,out int start,out int total);
            if (total!=bytes.Length || (uint)summary.Records>capacity)
                throw new InvalidDataException("Archive directory changed during validation");
            if (rows.Length!=summary.Records) Array.Resize(ref rows,summary.Records);
            return new(game,summary.Tick,rows,bytes,start,total);
        }
    }
}
