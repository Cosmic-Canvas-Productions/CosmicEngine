using System.Runtime.CompilerServices;
using System.Runtime.InteropServices;

namespace Cosmic;

public readonly record struct SaveLimits(int MaxRecords, int MaxBytes)
{
    public static SaveLimits Default => new(65536, 16 << 20);
    public static SaveLimits Maximum => new(1 << 20, 256 << 20);

    public CheckpointCapacity Measure(int records)
    {
        Validate();
        if ((uint)records>Maximum.MaxRecords) throw new ArgumentOutOfRangeException(nameof(records));
        SaveNative.Layout(records,0,out _,out int fixedBytes);
        return new(records,fixedBytes,this);
    }

    internal void Validate()
    {
        if ((uint)MaxRecords > Maximum.MaxRecords || MaxBytes is < 96 or > (256 << 20))
            throw new ArgumentOutOfRangeException(nameof(SaveLimits));
    }
}

public readonly record struct SaveKey(ulong Type, ulong Owner) : IComparable<SaveKey>
{
    public int CompareTo(SaveKey other) =>
        Type != other.Type ? Type.CompareTo(other.Type) : Owner.CompareTo(other.Owner);
}

public readonly ref struct SaveRecord
{
    public SaveKey Key { get; }
    public uint Version { get; }
    public ReadOnlySpan<byte> Payload { get; }
    public StateReader Open() => new(Payload);

    internal SaveRecord(SaveKey key, uint version, ReadOnlySpan<byte> payload)
    {
        Key = key;
        Version = version;
        Payload = payload;
    }
}

[StructLayout(LayoutKind.Sequential)]
internal readonly struct SaveRow(SaveKey key, uint version, int offset, int length)
{
    internal readonly ulong Type = key.Type, Owner = key.Owner;
    internal readonly uint Version = version;
    internal readonly int Offset = offset, Length = length;
    internal readonly uint Reserved = 0;
    internal SaveKey Key => new(Type,Owner);
}

// Immutable records with space outside the exposed payload for the native
// header, directory and checksum. The same snapshot can be committed again
// without asking any gameplay object to serialize a second time.
public sealed partial class SaveSnapshot
{
    internal readonly SaveRow[] Rows;
    internal readonly byte[] Buffer;
    internal readonly int Start;
    public Guid GameId { get; }
    public ulong Tick { get; }
    /// <summary>The saved gameplay level. Null for a snapshot without a level record.</summary>
    public uint? LevelId=>LevelPosition.Read(this)?.Id;

    /// <summary>Count of run-wide values, excluding the level marker and per-object records.</summary>
    public int GameStateCount
    {
        get
        {
            int total=0;
            foreach (ref readonly var row in Rows.AsSpan())
                if (GameSaveKeys.IsValue(row.Key)) ++total;
            return total;
        }
    }
    public int Count => Rows.Length;
    public int StoredBytes { get; }
    internal int PayloadBytes => Rows.Length == 0 ? 0 : Rows[^1].Offset + Rows[^1].Length;

    internal SaveSnapshot(Guid game, ulong tick, SaveRow[] rows, byte[] buffer, int start, int bytes)
    {
        GameId = game;
        Tick = tick;
        Rows = rows;
        Buffer = buffer;
        Start = start;
        StoredBytes = bytes;
    }

    public SaveRecord this[int index]
    {
        get
        {
            ref readonly var row = ref Rows[index];
            return new SaveRecord(row.Key,row.Version,Buffer.AsSpan(Start + row.Offset,row.Length));
        }
    }

    public bool TryGet(SaveKey key, out SaveRecord record)
    {
        int begin = 0, end = Rows.Length;
        while (begin < end)
        {
            int middle = begin + ((end - begin) >> 1);
            int order = Rows[middle].Key.CompareTo(key);
            if (order < 0) begin = middle + 1;
            else if (order > 0) end = middle;
            else
            {
                record = this[middle];
                return true;
            }
        }
        record = default;
        return false;
    }
}

public delegate void WriteSaveRecord(StateWriter writer);

// Each script instance that participates owns one record. Object and
// script IDs come from the scene. The script owns the payload schema.
public interface ISaveState
{
    uint StateVersion { get; }
    void WriteState(StateWriter writer);
    void ReadState(ref StateReader reader, uint version, ulong savedTick);
}

public sealed partial class SaveBuilder
{
    private readonly Guid game;
    private readonly ulong tick;
    private readonly SaveRow[] rows;
    private readonly SaveBuffer buffer;
    private readonly int start, trailer;
    private int count;
    private bool writing, finished;

    public SaveBuilder(Guid gameId, ulong tick, int records, SaveLimits? limits = null, int payloadHint = 0)
    {
        var bounds = limits ?? SaveLimits.Default;
        bounds.Validate();
        if (gameId == Guid.Empty) throw new ArgumentException("Expected a game identity",nameof(gameId));
        if ((uint)records > bounds.MaxRecords) throw new ArgumentOutOfRangeException(nameof(records));
        SaveNative.Layout(records,0,out start,out int fixedBytes);
        if (fixedBytes > bounds.MaxBytes) throw new ArgumentOutOfRangeException(nameof(records));
        trailer = fixedBytes - start;
        game = gameId;
        this.tick = tick;
        buffer = new SaveBuffer(start,trailer,bounds.MaxBytes,payloadHint) { GameTick=tick };
        rows = new SaveRow[records];
    }

    public void Add(SaveKey key, uint version, WriteSaveRecord write)
    {
        ArgumentNullException.ThrowIfNull(write);
        CheckNext(key,version);
        int mark=buffer.Position;
        writing=true;
        try
        {
            write(new StateWriter(buffer));
            EndRecord(key,version,mark);
        }
        catch
        {
            buffer.Position=mark;
            throw;
        }
        finally { writing=false; }
    }

    internal void AppendLevel(LevelActions level)
    {
        var key=LevelPosition.Key;
        CheckNext(key,GameSaveKeys.LevelVersion);
        int mark=buffer.Position;
        LevelPosition.Write(new StateWriter(buffer),level);
        EndRecord(key,GameSaveKeys.LevelVersion,mark);
    }

    // Only the dispatcher can reach the builder in this path. A script
    // receives a scoped writer, never the builder or a mutable array.
    // The dispatcher discards the entire batch if any record fails.
    [MethodImpl(MethodImplOptions.AggressiveInlining)]
    internal void AppendState(SaveKey key,ISaveState state)
    {
        uint version=state.StateVersion;
        CheckNext(key,version);
        int mark=buffer.Position;
        state.WriteState(new StateWriter(buffer));
        EndRecord(key,version,mark);
    }

    [MethodImpl(MethodImplOptions.AggressiveInlining)]
    private void CheckNext(SaveKey key,uint version)
    {
        if (finished || writing || count == rows.Length) throw new InvalidOperationException("No record can begin");
        if (key.Type == 0 || version == 0 || (count != 0 && rows[count - 1].Key.CompareTo(key) >= 0))
            throw new ArgumentException("Use unique keys in ascending order with nonzero types and versions");
    }

    [MethodImpl(MethodImplOptions.AggressiveInlining)]
    private void EndRecord(SaveKey key,uint version,int mark)
    {
        rows[count++]=new SaveRow(key,version,mark-start,buffer.Position-mark);
    }

    // A public snapshot seals the builder for its entire lifetime. Only
    // a private checkpoint can reuse storage, after the worker finishes.
    internal void BeginPrivate(ulong gameTick)
    {
        if (finished || writing) throw new InvalidOperationException("Cannot restart a sealed or active save");
        count=0;
        buffer.Position=start;
        buffer.GameTick=gameTick;
    }

    internal int PayloadBytes=>buffer.Position-start;

    internal SaveReceipt CommitPrivate(GameSaveSlot slot,in SaveRevision expected,ulong gameTick)
    {
        RequireComplete();
        return slot.CommitPrivate(in expected,game,gameTick,rows,buffer.Data.AsSpan(0,buffer.Position+trailer));
    }

    private void RequireComplete()
    {
        if (finished || writing || count != rows.Length) throw new InvalidOperationException("Incomplete or sealed save");
    }

    public SaveSnapshot Finish()
    {
        RequireComplete();
        var result = new SaveSnapshot(game,tick,rows,buffer.Data,start,buffer.Position + trailer);
        finished = true;
        return result;
    }
}
