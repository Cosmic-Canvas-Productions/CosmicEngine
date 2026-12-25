using System.Globalization;
using System.Text.Json;

namespace Cosmic;

[AttributeUsage(AttributeTargets.Assembly)]
public sealed class SaveOnExitAttribute(uint slot = 0) : Attribute
{
    public uint Slot { get; } = slot;
}

// Exported interactive games may opt in to in-play checkpoints, exit
// autosave or both. Combined policies must select the same local slot.
[AttributeUsage(AttributeTargets.Assembly)]
public sealed class SaveOnCheckpointAttribute(uint slot = 0) : Attribute
{
    public uint Slot { get; } = slot;
}

internal sealed record CheckpointInfo(string Game, string Slot, string Version, string Latest, string Selected,
                                      bool Recovered, string? Tick, int Records, int Bytes, bool Writable)
{
    public string? LevelId { get; init; }
    public int GameStates { get; init; }
}
internal sealed record CheckpointWrite(CheckpointInfo Checkpoint, bool SyncPending, bool CleanupPending);

// The host chooses one slot. Gameplay and tool clients never set a path.
internal sealed class CheckpointStore(GameSaveSlot slot, bool writable)
{
    internal bool Writable { get; } = writable;
    internal SaveLimits Limits => slot.Limits;
    internal string DirectoryPath=>slot.DirectoryPath;
    internal Guid GameId=>slot.GameId;
    private int active;

    internal static uint Parse(string value) =>
        uint.TryParse(value,NumberStyles.None,CultureInfo.InvariantCulture,out uint id) &&
        id.ToString(CultureInfo.InvariantCulture) == value ? id :
        throw new ArgumentException("Expected a decimal checkpoint slot");

    internal static RestoreOptions Policy(string? mode,bool trustLegacyClips,bool automatic=false)
    {
        var result=mode switch
        {
            null=>automatic ? RestoreOptions.Compatible : RestoreOptions.Exact,
            "exact"=>RestoreOptions.Exact,
            "compatible"=>RestoreOptions.Compatible,
            "reset-sound"=>RestoreOptions.Compatible | RestoreOptions.ResetSound,
            _=>throw new ArgumentException("Use --checkpoint-restore exact, compatible or reset-sound")
        };
        if (trustLegacyClips) result|=RestoreOptions.TrustLegacyClipOrder;
        return result;
    }

    internal static SaveLimits ParseLimits(string? records,string? bytes)
    {
        static int Value(string? text,int minimum,int maximum,int fallback,string option)
        {
            if (text==null) return fallback;
            if (!int.TryParse(text,NumberStyles.None,CultureInfo.InvariantCulture,out int n) || n<minimum || n>maximum)
                throw new ArgumentException($"Supply {option} between {minimum} and {maximum}");
            return n;
        }
        return new(Value(records,1,SaveLimits.Maximum.MaxRecords,SaveLimits.Default.MaxRecords,"--checkpoint-max-records"),
            Value(bytes,96,SaveLimits.Maximum.MaxBytes,SaveLimits.Default.MaxBytes,"--checkpoint-max-bytes"));
    }

    // Only the local operator can request paths and detached file operations.
    // MCP status and the tool schema deliberately expose neither.
    internal string DescribeLocal(SaveLoad state,string? profile,string? archive)
    {
        var info=JsonSerializer.SerializeToNode(Describe(state))!;
        info["Directory"]=DirectoryPath;
        info["Profile"]=profile;
        info["MaxRecords"]=Limits.MaxRecords;
        info["MaxBytes"]=Limits.MaxBytes;
        if (archive!=null)
        {
            if (state.Snapshot==null) throw new InvalidOperationException("Checkpoint is empty");
            state.Snapshot.WriteArchive(archive);
            info["Archive"]=archive;
        }
        return info.ToJsonString();
    }

    private static string Number(ulong value) => value.ToString(CultureInfo.InvariantCulture);
    private string Version(SaveRevision stamp) => stamp.Latest == 0 ? "empty" :
        $"{slot.GameId:N}.{slot.Slot:x}.{stamp.Latest:x}.{stamp.Selected:x}.{stamp.Digest}";

    internal CheckpointInfo Describe(SaveLoad state) =>
        new(slot.GameId.ToString("D"),Number(slot.Slot),Version(state.Revision),Number(state.Revision.Latest),
            Number(state.Revision.Selected),state.Revision.Recovered,
            state.Snapshot is { } data ? Number(data.Tick) : null,state.Snapshot?.Count ?? 0,
            state.Snapshot?.StoredBytes ?? 0,Writable)
        { LevelId=state.Snapshot?.LevelId is uint level ? Number(level) : null,
          GameStates=state.Snapshot?.GameStateCount ?? 0 };

    internal void Match(SaveLoad state,string version)
    {
        if (Version(state.Revision) != version)
            throw new InvalidOperationException("Checkpoint changed. Inspect the slot before retrying.");
    }

    // Reject overlapping commands instead of accumulating an unbounded
    // queue of pending snapshot buffers. Never hold the scene lock for I/O.
    internal async Task<T> Execute<T>(Func<Task<T>> operation)
    {
        if (Interlocked.CompareExchange(ref active,1,0) != 0)
            throw new InvalidOperationException("A checkpoint operation is already in progress");
        try { return await operation().ConfigureAwait(false); }
        finally { Volatile.Write(ref active,0); }
    }

    internal Task<SaveLoad> Read(CancellationToken cancel) => slot.ReadAsync(cancel);

    internal async Task<CheckpointWrite> Write(SaveRevision expected,SaveSnapshot data,CancellationToken cancel)
    {
        if (!Writable) throw new InvalidOperationException("Writing this checkpoint is disabled");
        var result = await slot.CommitAsync(expected,data,cancel).ConfigureAwait(false);
        return new(Describe(new(result.Revision,data)),result.SyncPending,result.CleanupPending);
    }
}
