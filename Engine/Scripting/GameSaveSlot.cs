using System.Runtime.InteropServices;

namespace Cosmic;

[StructLayout(LayoutKind.Sequential)]
public readonly record struct SaveRevision
{
    private readonly ulong latest, selected;
    private readonly ulong hash0, hash1, hash2, hash3;

    public ulong Latest => latest;
    public ulong Selected => selected;
    public bool Recovered => selected != latest;

    public string Digest
    {
        get
        {
            Span<ulong> words = stackalloc ulong[] { hash0, hash1, hash2, hash3 };
            return Convert.ToHexStringLower(MemoryMarshal.AsBytes(words));
        }
    }
}

public readonly record struct SaveLoad(SaveRevision Revision, SaveSnapshot? Snapshot);

public readonly record struct SaveReceipt(SaveRevision Revision, bool SyncPending, bool CleanupPending);

public enum SaveFailure
{
    Invalid = 1, Busy, Stale, Corrupt, Incompatible, Layout, Limit, Cancelled, IO, Memory, Internal
}

public sealed class SaveException : IOException
{
    public SaveFailure Reason { get; }
    internal SaveException(SaveFailure reason, string message) : base(message) => Reason = reason;
}

// Use a dedicated, trusted local root. This type never reads from a project
// or a build folder unless the host explicitly designates it as that root.
public sealed class GameSaveSlot
{
    private readonly string root;
    private readonly SaveNative.Target target;
    public Guid GameId { get; }
    public uint Slot { get; }
    public SaveLimits Limits { get; }
    public string DirectoryPath=>root;

    /// <summary>Open an isolated profile beneath a trusted save root. Existing unnamed slots stay in the root.</summary>
    public static GameSaveSlot OpenProfile(string root,string profile,Guid gameId,uint slot,SaveLimits? limits=null)
    {
        ArgumentException.ThrowIfNullOrWhiteSpace(root);
        ArgumentException.ThrowIfNullOrWhiteSpace(profile);
        if (profile.Length>48 || profile.Any(c=>c is not (>= 'a' and <= 'z' or >= '0' and <= '9' or '-' or '_')))
            throw new ArgumentException("Use 1–48 lowercase letters, digits, hyphens or underscores for a profile",nameof(profile));
        var result=new GameSaveSlot(Path.Combine(root,"profile-"+profile),gameId,slot,limits);
        var directory=Directory.CreateDirectory(result.DirectoryPath);
        if ((directory.Attributes&FileAttributes.ReparsePoint)!=0)
            throw new IOException("A checkpoint profile must be an ordinary local directory");
        return result;
    }

    public GameSaveSlot(string root, Guid gameId, uint slot, SaveLimits? limits = null)
    {
        if (gameId == Guid.Empty) throw new ArgumentException("Expected a game identity",nameof(gameId));
        Limits = limits ?? SaveLimits.Default;
        Limits.Validate();
        ArgumentException.ThrowIfNullOrWhiteSpace(root);
        this.root = Path.GetFullPath(root);
        _ = StateWriter.Utf8.GetByteCount(this.root);
        GameId = gameId;
        Slot = slot;
        target = SaveNative.Target.Create(gameId,slot,Limits);
    }

    public SaveLoad Read(CancellationToken cancellation = default) =>
        SaveNative.Load(root,in target,GameId,cancellation);

    public SaveReceipt Commit(SaveRevision expected, SaveSnapshot snapshot, CancellationToken cancellation = default)
    {
        ArgumentNullException.ThrowIfNull(snapshot);
        if (snapshot.GameId != GameId) throw new ArgumentException("Snapshot belongs to another game",nameof(snapshot));
        CheckSize(snapshot.Count,snapshot.StoredBytes);
        cancellation.ThrowIfCancellationRequested();
        // Two slots may use one detached snapshot. Only the hidden envelope
        // changes, and readers continue to see the same immutable payload.
        lock (snapshot.Buffer)
            return SaveNative.Commit(root,in target,in expected,snapshot.Tick,snapshot.Rows,
                                     snapshot.Buffer.AsSpan(0,snapshot.StoredBytes),cancellation);
    }

    private void CheckSize(int count,int storedBytes)
    {
        if (count > Limits.MaxRecords || storedBytes > Limits.MaxBytes)
            throw new SaveException(SaveFailure.Limit,"Snapshot exceeds this slot's limits");
    }

    // Only the asynchronous checkpoint worker owns these bytes while
    // publishing. No public snapshot can refer to this staging buffer.
    internal SaveReceipt CommitPrivate(in SaveRevision expected,Guid game,ulong tick,ReadOnlySpan<SaveRow> rows,
                                       Span<byte> storage)
    {
        if (game!=GameId) throw new ArgumentException("Unexpected checkpoint owner");
        CheckSize(rows.Length,storage.Length);
        return SaveNative.Commit(root,in target,in expected,tick,rows,storage,default);
    }

    public Task<SaveLoad> ReadAsync(CancellationToken cancellation = default) =>
        Task.Run(() => Read(cancellation),cancellation);

    public Task<SaveReceipt> CommitAsync(SaveRevision expected, SaveSnapshot snapshot,
                                          CancellationToken cancellation = default) =>
        Task.Run(() => Commit(expected,snapshot,cancellation),cancellation);
}

internal static unsafe partial class SaveNative
{
    private const string Library = "CosmicNative";

    [StructLayout(LayoutKind.Sequential)]
    internal struct Target
    {
        private fixed byte game[16];
        private uint slot;
        private int maxRecords, maxBytes, reserved;

        internal static Target Create(Guid id, uint slot, SaveLimits limits)
        {
            Target result = new() { slot = slot, maxRecords = limits.MaxRecords, maxBytes = limits.MaxBytes };
            if (!id.TryWriteBytes(new Span<byte>(result.game,16),bigEndian:true,out int length) || length != 16)
                throw new InvalidOperationException("Failed to encode game identity");
            return result;
        }
    }

    [StructLayout(LayoutKind.Sequential)]
    private struct Summary
    {
        internal SaveRevision Revision;
        internal ulong Tick;
        internal int Records, Payload;
    }

    [StructLayout(LayoutKind.Sequential)]
    private struct Receipt
    {
        internal SaveRevision Revision;
        internal uint SyncPending, CleanupPending;
    }

    static SaveNative()
    {
        if (IntPtr.Size != 8 || sizeof(Target) != 32 || sizeof(SaveRow) != 32 || sizeof(SaveRevision) != 48 ||
            sizeof(Summary) != 64 || sizeof(Receipt) != 56 || cosmic_save_api() != 1)
            throw new NotSupportedException("Incompatible Cosmic save library");
        NativeBindings.Prepare(typeof(SaveNative));
    }

    private static void Check(int result, CancellationToken cancellation = default)
    {
        if (result == 0) return;
        var reason = (SaveFailure)result;
        var text = Marshal.PtrToStringUTF8(cosmic_save_error()) ?? "Game save failed";
        if (reason == SaveFailure.Cancelled) throw new OperationCanceledException(text,cancellation);
        if (reason == SaveFailure.Memory) throw new OutOfMemoryException(text);
        throw new SaveException(reason,text);
    }

    private readonly ref struct Job
    {
        internal readonly nint Value;
        private readonly CancellationTokenRegistration registration;

        internal Job(CancellationToken cancellation)
        {
            this = default;
            if (!cancellation.CanBeCanceled) return;
            cancellation.ThrowIfCancellationRequested();
            Check(cosmic_save_job(out Value));
            try
            {
                registration = cancellation.UnsafeRegister(
                    static value => cosmic_save_cancel((nint)value!),Value);
            }
            catch
            {
                cosmic_save_end(Value);
                throw;
            }
        }

        public void Dispose()
        {
            if (Value == 0) return;
            registration.Dispose();
            cosmic_save_end(Value);
        }
    }

    internal static void Layout(int count, int payload, out int start, out int total) =>
        Check(cosmic_save_layout(count,payload,out start,out total));

    internal static SaveLoad Load(string root, in Target target, Guid game, CancellationToken cancellation)
    {
        using var job = new Job(cancellation);
        Check(cosmic_save_read(root,in target,job.Value,out var summary,out var image),cancellation);
        if (image == 0) return default;
        try
        {
            cancellation.ThrowIfCancellationRequested();
            Layout(summary.Records,summary.Payload,out int start,out int total);
            var buffer = GC.AllocateUninitializedArray<byte>(total);
            var rows = GC.AllocateUninitializedArray<SaveRow>(summary.Records);
            fixed (SaveRow* records = rows)
            fixed (byte* bytes = buffer)
                Check(cosmic_save_copy(image,records,rows.Length,bytes + start,summary.Payload));
            cancellation.ThrowIfCancellationRequested();
            return new(summary.Revision,new SaveSnapshot(game,summary.Tick,rows,buffer,start,total));
        }
        finally { cosmic_save_close(image); }
    }

    internal static SaveReceipt Commit(string root, in Target target, in SaveRevision expected,
                                        ulong tick, ReadOnlySpan<SaveRow> records, Span<byte> storage,
                                        CancellationToken cancellation)
    {
        using var job = new Job(cancellation);
        Receipt receipt;
        fixed (SaveRow* rows = records)
        fixed (byte* buffer = storage)
            Check(cosmic_save_commit(root,in target,job.Value,in expected,tick,
                                     rows,records.Length,buffer,storage.Length,out receipt),cancellation);
        // Once the native publish succeeds, cancellation must not hide it.
        return new(receipt.Revision,receipt.SyncPending != 0,receipt.CleanupPending != 0);
    }

    [LibraryImport(Library)] private static partial uint cosmic_save_api();
    [LibraryImport(Library)] private static partial nint cosmic_save_error();
    [LibraryImport(Library)] private static partial int cosmic_save_job(out nint job);
    [LibraryImport(Library)] private static partial void cosmic_save_end(nint job);
    [LibraryImport(Library)] private static partial void cosmic_save_cancel(nint job);
    [LibraryImport(Library)] private static partial int cosmic_save_layout(int count,int payload,out int start,out int total);
    [LibraryImport(Library,StringMarshalling=StringMarshalling.Utf8)]
    private static partial int cosmic_save_read(string root,in Target target,nint job,out Summary summary,out nint image);
    [LibraryImport(Library)]
    private static partial int cosmic_save_copy(nint image,SaveRow* rows,int count,byte* buffer,int payload);
    [LibraryImport(Library)] private static partial void cosmic_save_close(nint image);
    [LibraryImport(Library,StringMarshalling=StringMarshalling.Utf8)]
    private static partial int cosmic_save_commit(string root,in Target target,nint job,in SaveRevision expected,
        ulong tick,SaveRow* rows,int count,byte* buffer,int total,out Receipt receipt);
}
