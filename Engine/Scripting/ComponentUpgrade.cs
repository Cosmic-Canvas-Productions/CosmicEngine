namespace Cosmic;

/// <summary>
/// Convert one component directly to the target schema. Read the entire
/// old payload. The writer is bounded and scoped to the current record.
/// Keep converters deterministic and free of external side effects.
/// </summary>
public delegate void UpgradeComponent(SaveKey key, uint version, ulong tick,
                                      ref StateReader input, StateWriter output);

/// <summary>One direct conversion for versions in [MinimumVersion, CurrentVersion).</summary>
public readonly record struct ComponentUpgrade(ulong Script, uint MinimumVersion, uint CurrentVersion,
                                               UpgradeComponent Convert);

public readonly record struct SaveUpgrade(SaveSnapshot Snapshot, int ChangedRecords);

public sealed partial class SaveSnapshot
{
    /// <summary>
    /// Build a detached candidate without starting a game or writing a slot.
    /// Preserve identity, game time, directory order, run-wide state and all
    /// untargeted payloads. Validate against the destination project before
    /// committing with the slot revision that was read. The input and result
    /// must each fit the supplied limits. Cancellation never publishes data.
    /// </summary>
    public SaveUpgrade UpgradeComponents(Guid expectedGame, ReadOnlySpan<ComponentUpgrade> upgrades,
                                         SaveLimits? limits=null, CancellationToken cancellation=default)
    {
        if (GameId!=expectedGame) throw new ArgumentException("Snapshot belongs to another game",nameof(expectedGame));
        var bounds=limits ?? SaveLimits.Default;
        bounds.Validate();
        if (Count>bounds.MaxRecords || StoredBytes>bounds.MaxBytes)
            throw new InvalidDataException("Source save exceeds the upgrade limits");
        if (upgrades.Length>SaveLimits.Maximum.MaxRecords)
            throw new ArgumentOutOfRangeException(nameof(upgrades));
        cancellation.ThrowIfCancellationRequested();
        if (upgrades.IsEmpty) return new(this,0);

        // Copy the plan before any user callback can modify its source.
        var rules=new Dictionary<ulong,ComponentUpgrade>(upgrades.Length,ObjectIdComparer.Instance);
        foreach (ref readonly var rule in upgrades)
        {
            cancellation.ThrowIfCancellationRequested();
            if (rule.Script==0 || rule.MinimumVersion==0 || rule.MinimumVersion>=rule.CurrentVersion ||
                rule.Convert==null || !rules.TryAdd(rule.Script,rule))
                throw new ArgumentException("Use one valid forward upgrade per script",nameof(upgrades));
        }

        // Check the entire directory before calling the first converter.
        // Owner zero is reserved for level, game-wide and engine records.
        int changes=0;
        for (int i=0;i<Rows.Length;++i)
        {
            if ((i&255)==0) cancellation.ThrowIfCancellationRequested();
            ref readonly var row=ref Rows[i];
            if (row.Owner==0 || !rules.TryGetValue(row.Type,out var rule)) continue;
            if (row.Version<rule.MinimumVersion || row.Version>rule.CurrentVersion)
                throw new InvalidDataException($"Unsupported version {row.Version} for script {row.Type} on object {row.Owner}");
            if (row.Version!=rule.CurrentVersion) ++changes;
        }
        cancellation.ThrowIfCancellationRequested();
        if (changes==0) return new(this,0);

        // The builder is private to this operation and discarded on any
        // error. The source can still be inspected, replayed or committed.
        // A common upgrade widens a counter or adds one object ID. Leave
        // space for one 64-bit value per changed row, capped by the actual
        // remaining budget. Larger changes still use checked buffer growth.
        int extra=Math.Min(bounds.MaxBytes-StoredBytes,changes*sizeof(ulong));
        var output=new SaveBuilder(GameId,Tick,Count,bounds,PayloadBytes+extra);
        for (int i=0;i<Rows.Length;++i)
        {
            cancellation.ThrowIfCancellationRequested();
            var record=this[i];
            if (record.Key.Owner!=0 && rules.TryGetValue(record.Key.Type,out var rule) &&
                record.Version!=rule.CurrentVersion)
                output.AppendConverted(record,rule);
            else output.AppendUnchanged(record);
        }
        cancellation.ThrowIfCancellationRequested();
        return new(output.Finish().ForRestore(Options),changes);
    }
}

public sealed partial class SaveBuilder
{
    internal void AppendUnchanged(SaveRecord source)
    {
        CheckNext(source.Key,source.Version);
        int mark=buffer.Position;
        new StateWriter(buffer).WriteBytes(source.Payload);
        EndRecord(source.Key,source.Version,mark);
    }

    internal void AppendConverted(SaveRecord source, in ComponentUpgrade rule)
    {
        CheckNext(source.Key,rule.CurrentVersion);
        int mark=buffer.Position;
        var input=source.Open();
        rule.Convert(source.Key,source.Version,tick,ref input,new StateWriter(buffer));
        input.RequireEnd();
        EndRecord(source.Key,rule.CurrentVersion,mark);
    }
}
