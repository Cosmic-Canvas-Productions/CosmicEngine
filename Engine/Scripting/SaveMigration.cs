namespace Cosmic;

/// <summary>Owner zero is the managed game's global namespace. The native container also accepts unrelated schemas.</summary>
public static class GameSaveKeys
{
    public static SaveKey Level=>new(1,0);
    public static SaveKey Sound=>new(2UL+uint.MaxValue,0);
    public static SaveKey LevelMemory=>new(3UL+uint.MaxValue,0);
    public const uint LevelMemoryVersion=2;
    public const uint LevelVersion=1,LevelMagic=0x314C564C,SoundVersion=1,AbsentLevel=uint.MaxValue;
    public const int LevelBytes=20;
    public static SaveKey Value(uint id)=>id!=0 ? new((ulong)id+1,0) :
        throw new ArgumentOutOfRangeException(nameof(id));
    public static bool IsValue(SaveKey key)=>key.Owner==0 && key.Type>1 && key.Type<Sound.Type;
    public static bool IsComponent(SaveKey key)=>key.Owner!=0 && key.Type!=0;
}

/// <summary>Restore permissions apply only to this startup. No permission discards an unmatched gameplay record.</summary>
[Flags]
public enum RestoreOptions
{
    Exact=0,
    InitializeNewComponents=1,
    InitializeNewValues=2,
    InitializeNewSound=4,
    CancelMissingPrefetch=8,
    /// <summary>Resume the game clock with a fresh mixer, even if a different bank was saved.</summary>
    ResetSound=16,
    ApplyDeclaredChanges=32,
    /// <summary>Permit a version-one character track only after confirming the old clip order is unchanged.</summary>
    TrustLegacyClipOrder=64,
    InitializeLevelMemory=128,
    Compatible=InitializeNewComponents | InitializeNewValues | InitializeNewSound | CancelMissingPrefetch |
        ApplyDeclaredChanges | InitializeLevelMemory
}

/// <summary>Declare one version-checked move, or retire the record explicitly with a null destination.</summary>
public readonly record struct SaveRecordChange(SaveKey Source,uint Version,SaveKey? Destination);

/// <summary>
/// Optional startup hook for a newly added persistent component or game value.
/// Called once on the current version's authored defaults when there is no prior record.
/// Throw to reject an incompatible initialization before OnStart runs.
/// </summary>
public interface INewSaveState
{
    void InitializeState(ulong savedTick);
}

/// <summary>
/// Optional explicit schema allowlist for components migrating from non-monotonic legacy versions.
/// The dispatcher checks the entire directory before reading any payload. Use a pure metadata check.
/// </summary>
public interface ISaveVersionReader
{
    bool SupportsStateVersion(uint version);
}

/// <summary>
/// Migrate an old key at a specified schema version to its current identity.
/// Omit both destination arguments to retire it. Component IDs are local to the specified
/// level (zero for Start). Use uint.MaxValue for a game value shared across all levels.
/// </summary>
[AttributeUsage(AttributeTargets.Assembly,AllowMultiple=true)]
public sealed class SaveRecordMigrationAttribute(uint level,ulong type,ulong owner,uint version,
    ulong newType=0,ulong newOwner=0) : Attribute
{
    public uint Level { get; }=level;
    public SaveRecordChange Change { get; }=new(new(type,owner),version,
        newType==0 && newOwner==0 ? null : new(newType,newOwner));

    internal static void Validate(SaveRecordMigrationAttribute[] declarations)
    {
        if (declarations.Length==0) return;
        var matches=new HashSet<(uint,SaveKey,uint)>();
        var sources=new HashSet<(uint,SaveKey)>();
        foreach (var declaration in declarations)
        {
            var change=declaration.Change;
            bool Allowed(SaveKey key)=>declaration.Level==uint.MaxValue ? GameSaveKeys.IsValue(key) :
                GameSaveKeys.IsComponent(key);
            if (!Allowed(change.Source) || change.Version==0 ||
                change.Destination is { } target && !Allowed(target) ||
                !matches.Add((declaration.Level,change.Source,change.Version)))
                throw new ArgumentException("Invalid or duplicate save migration. Use the same namespace and a positive source version");
            sources.Add((declaration.Level,change.Source));
        }
        foreach (var declaration in declarations)
            if (declaration.Change.Destination is { } target && sources.Contains((declaration.Level,target)))
                throw new ArgumentException("Declared migrations must map directly to final identities. A source cannot also be a destination");
    }
}

/// <summary>Startup decisions for the restored generation, excluding the level header.</summary>
public readonly record struct RestoreReport(int RecordsRead,int ChangedRecords,int NewComponents,int NewValues,
    bool SoundInitialized,bool SavedSoundDiscarded,uint? CancelledPrefetch)
{
    public bool LevelMemoryInitialized { get; init; }
}

public sealed partial class SaveSnapshot
{
    /// <summary>Host policy for starting this snapshot. Never serialized or inherited by a new capture.</summary>
    public RestoreOptions Options { get; private init; }

    /// <summary>Return an immutable view with a different startup policy. Slot reads always default to Exact.</summary>
    public SaveSnapshot ForRestore(RestoreOptions options)
    {
        ValidateOptions(options);
        if (options==Options) return this;
        return new SaveSnapshot(GameId,Tick,Rows,Buffer,Start,StoredBytes) { Options=options };
    }

    internal static void ValidateOptions(RestoreOptions options)
    {
        if ((options&~(RestoreOptions.Compatible|RestoreOptions.ResetSound|RestoreOptions.TrustLegacyClipOrder))!=0)
            throw new ArgumentOutOfRangeException(nameof(options));
    }

    internal SaveUpgrade ApplyDeclaredChanges(SaveRecordMigrationAttribute[] declarations)
    {
        if (declarations.Length==0 || (Options&RestoreOptions.ApplyDeclaredChanges)==0) return new(this,0);
        uint level=LevelId ?? 0;
        var matches=new List<SaveRecordChange>();
        foreach (var declaration in declarations)
        {
            var change=declaration.Change;
            if ((declaration.Level==uint.MaxValue || declaration.Level==level) &&
                TryGet(change.Source,out var saved) && saved.Version==change.Version)
                matches.Add(change);
        }
        // Moves cannot increase either the record count or the archive size.
        return ChangeRecords(GameId,matches.ToArray(),SaveLimits.Maximum);
    }

    /// <summary>
    /// Build a detached, canonically ordered candidate. Every move or retirement must identify a
    /// present component or game value at the specified version. Moves retain all payload bytes.
    /// Apply schema converters separately and validate in the destination game before publishing.
    /// </summary>
    public SaveUpgrade ChangeRecords(Guid expectedGame,ReadOnlySpan<SaveRecordChange> changes,
        SaveLimits? limits=null,CancellationToken cancellation=default)
    {
        if (GameId!=expectedGame) throw new ArgumentException("Snapshot belongs to another game",nameof(expectedGame));
        var bounds=limits ?? SaveLimits.Default;
        bounds.Validate();
        cancellation.ThrowIfCancellationRequested();
        if (Count>bounds.MaxRecords || StoredBytes>bounds.MaxBytes)
            throw new InvalidDataException("Source save exceeds the upgrade limits");
        if (changes.IsEmpty) return new(this,0);
        if (changes.Length>Count) throw new ArgumentException("More changes than source records",nameof(changes));

        var plan=new Dictionary<SaveKey,SaveKey?>(changes.Length);
        int retained=Count;
        foreach (ref readonly var change in changes)
        {
            cancellation.ThrowIfCancellationRequested();
            var source=change.Source;
            bool component=GameSaveKeys.IsComponent(source);
            if ((!component && !GameSaveKeys.IsValue(source)) || !plan.TryAdd(source,change.Destination))
                throw new ArgumentException("Use each component or game value key only once",nameof(changes));
            if (!TryGet(source,out var previous) || previous.Version!=change.Version)
                throw new InvalidDataException($"Missing or incompatible save record ({source.Type}, {source.Owner})");
            if (change.Destination is not { } target) { --retained; continue; }
            if (source==target || !(component ? GameSaveKeys.IsComponent(target) : GameSaveKeys.IsValue(target)))
                throw new ArgumentException("Move to a different key in the same record namespace",nameof(changes));
        }

        // Resolve all moves against the original directory. This also permits explicit swaps.
        var ordered=new (SaveKey Key,int Source)[retained];
        int next=0;
        for (int i=0;i<Count;++i)
        {
            if ((i&255)==0) cancellation.ThrowIfCancellationRequested();
            SaveKey key=Rows[i].Key;
            if (plan.TryGetValue(key,out var target))
            {
                if (!target.HasValue) continue;
                key=target.Value;
            }
            ordered[next++]=(key,i);
        }
        Array.Sort(ordered,static (a,b)=>a.Key.CompareTo(b.Key));
        cancellation.ThrowIfCancellationRequested();
        for (int i=1;i<retained;++i)
            if (ordered[i-1].Key==ordered[i].Key)
                throw new InvalidDataException("Two saved records would share the same identity");

        var output=new SaveBuilder(GameId,Tick,retained,bounds,PayloadBytes);
        foreach (var (key,index) in ordered)
        {
            cancellation.ThrowIfCancellationRequested();
            var record=this[index];
            output.AppendUnchanged(new SaveRecord(key,record.Version,record.Payload));
        }
        cancellation.ThrowIfCancellationRequested();
        return new(output.Finish().ForRestore(Options),changes.Length);
    }
}
