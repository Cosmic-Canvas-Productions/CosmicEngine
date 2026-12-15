using System.Runtime.CompilerServices;

namespace Cosmic;

public sealed unsafe partial class Project
{
    // An empty ID permits ordinary play, but cannot claim a save namespace.
    public Guid GameId { get; }

    // The local fixed clock starts at zero on every Play. This origin
    // remains available for paused inspection across successful restores.
    public ulong? RestoredTick
    {
        get { lock (gate) return dispatcher.RestoredTick; }
    }

    public int SaveParticipants
    {
        get { lock (gate) return dispatcher.SaveParticipants; }
    }

    // Restore into a new generation only. The existing native startup
    // transaction tears down all provisional instances on any failure.
    public void Play(Revision expected, SaveSnapshot restore)
    {
        ArgumentNullException.ThrowIfNull(restore);
        PlayWithProgress(expected,restore,null);
    }

    // Capture only committed state, between script batches. The result
    // owns no script instances, native pointers or locks on the project.
    public SaveSnapshot CaptureState(Revision expected, SaveLimits? limits = null)
    {
        lock (ScriptGate)
        {
            var state = State;
            if (!state.Playing || state.Revision != expected)
                throw new InvalidOperationException("Capture requires the current play revision");
            if (journey is { Waiting:true })
                throw new InvalidOperationException("Finish entering the next level before saving");
            return dispatcher.Capture(GameId,expected.Tick,limits);
        }
    }
}

internal sealed unsafe partial class Dispatcher
{
    private readonly Dictionary<ulong,int> saveGroups = [];
    private StateBinding[] saved = [];
    private int capacityHint;
    internal SaveSnapshot? RestoreOnStart { get; set; }
    internal Guid? CaptureOnStop { get; set; }
    internal SaveSnapshot? ExitSnapshot { get; private set; }

    private void CaptureFinal(ulong tick)
    {
        if (CaptureOnStop is not { } game || failure != null || SaveRecordCount == 0 || started != instances.Length) return;
        try { ExitSnapshot = Capture(game,tick); }
        catch (Exception error) { failure = error; }
    }
    internal int SaveParticipants => saved.Length;
    internal int SaveRecordCount => saved.Length+(scope.Levels==null ? 0 : 1);
    internal ulong GameTime(ulong tick)=>checked((scope.RestoredTick ?? 0)+(scope.Levels?.Origin ?? 0)+tick);
    internal void ContinueGame(Dispatcher previous)
    {
        scope.RestoredTick=previous.RestoredTick;
        scope.Character=previous.scope.Character;
        outgoingSound=previous.ActiveSound;
        if (gameLayout!=null) scope.Progress=new GameValues(gameLayout,previous.scope.Progress ??
            throw new InvalidOperationException("Missing current game values"));
    }
    internal ulong? RestoredTick => scope.RestoredTick;

    private readonly record struct StateBinding(SaveKey Key, uint Binding, ISaveState Instance);

    private void BindState(Native.Call* call, ref uint binding)
    {
        // The native host binds in ascending object ID order and preserves
        // attachment order on a given object. A stable scatter by script ID
        // gives canonical (type, owner) order without sorting all instances.
        Span<int> next = saveGroups.Count <= 128 ? stackalloc int[saveGroups.Count] : new int[saveGroups.Count];
        next.Clear();
        int count = 0;
        if (saveGroups.Count != 0)
        {
            for (int i = 0; i < instances.Length; ++i)
            {
                if (instances[i] is not ISaveState) continue;
                ++next[saveGroups[call->Bindings[i].Script]];
                ++count;
            }
        }
        int componentCount=count;
        if (scope.Sounds!=null) ++count;
        count+=scope.Progress?.Cells.Length ?? 0;
        var restore=RestoreOnStart;
        int offsetInSave=restore!=null && LevelPosition.Present(restore) ? 1 : 0;
        if (restore!=null && restore.Tick==ulong.MaxValue)
            throw new InvalidDataException("The saved game clock is exhausted");
        if (restore!=null && (count+offsetInSave==0 || count+offsetInSave!=restore.Count))
            throw new InvalidDataException("Save and scene have different sets of persistent scripts");
        if (count==0)
        {
            if (restore!=null) scope.RestoredTick=restore.Tick;
            return;
        }
        int offset = 0;
        for (int group = 0; group < next.Length; ++group)
        {
            int size = next[group];
            next[group] = offset;
            offset += size;
        }
        saved = new StateBinding[count];
        for (uint i = 0; i < instances.Length; ++i)
        {
            if (instances[i] is not ISaveState script) continue;
            binding = i;
            ref readonly var target = ref call->Bindings[i];
            if (target.Row >= call->RowCount) throw new InvalidOperationException("Invalid save binding");
            var key = new SaveKey(target.Script,call->Rows[target.Row].Id);
            saved[next[saveGroups[target.Script]]++] = new StateBinding(key,i,script);
        }
        if (scope.Sounds is { } sound) BindSound(componentCount++,sound);
        if (scope.Progress is { } progress) MergeGameState(componentCount,progress);
        // Verify the whole directory and all declared versions before
        // asking the first script to deserialize a value.
        for (int i = 0; i < count; ++i)
        {
            ref readonly var participant = ref saved[i];
            binding = participant.Binding;
            if (i != 0 && saved[i - 1].Key.CompareTo(participant.Key) >= 0)
                throw new InvalidDataException("Duplicate or unordered persistent script identity");
            uint version = participant.Instance.StateVersion;
            if (version == 0) throw new InvalidOperationException("StateVersion must be positive");
            if (restore == null) continue;
            var record = restore[i+offsetInSave];
            if (record.Key != participant.Key)
                throw new InvalidDataException("A saved script or owner no longer matches the scene");
            if (record.Version > version)
                throw new InvalidDataException("A saved script uses a newer schema");
        }
        if (restore != null)
        {
            for (int i = 0; i < count; ++i)
            {
                ref readonly var participant = ref saved[i];
                binding = participant.Binding;
                var record = restore[i+offsetInSave];
                var reader = record.Open();
                participant.Instance.ReadState(ref reader,record.Version,restore.Tick);
                reader.RequireEnd();
            }
            // The archive gives a reliable first size estimate for this
            // session. A schema upgrade can still grow or shrink a record.
            capacityHint = restore.PayloadBytes;
            scope.RestoredTick = restore.Tick;
        }
        binding = uint.MaxValue;
    }

    internal SaveSnapshot Capture(Guid game, ulong tick, SaveLimits? limits = null)
    {
        if (game == Guid.Empty) throw new InvalidOperationException("Configure the project's game identity before saving");
        if (SaveRecordCount == 0 || generation == 0 || started != instances.Length)
            throw new InvalidOperationException("The running scene has no active persistent scripts");
        var bounds = limits ?? SaveLimits.Default;
        bounds.Validate();
        SaveNative.Layout(SaveRecordCount,0,out _,out int fixedBytes);
        if (fixedBytes > bounds.MaxBytes || SaveRecordCount > bounds.MaxRecords)
            throw new InvalidOperationException("Save directory exceeds the configured limits");
        var hint = Math.Min(capacityHint,bounds.MaxBytes - fixedBytes);
        ulong current = GameTime(tick);
        var builder = new SaveBuilder(game,current,SaveRecordCount,bounds,hint);
        WriteRecords(builder);
        return builder.Finish();
    }

    [MethodImpl(MethodImplOptions.AggressiveOptimization)]
    internal void WriteRecords(SaveBuilder builder)
    {
        if (scope.Levels is { } levels) builder.AppendLevel(levels);
        var bindings=saved.AsSpan();
        int i=0;
        try
        {
            for (;i<bindings.Length;++i)
            {
                ref readonly var item=ref bindings[i];
                builder.AppendState(item.Key,item.Instance);
            }
        }
        catch (Exception error)
        {
            var key=bindings[i].Key;
            if (key==SoundSession.Key) throw new InvalidOperationException(
                $"Cannot save audio. {Native.Journal.Describe(error)}",error);
            if (key.Owner==0) throw new InvalidOperationException(
                $"Cannot save game state {key.Type-1}. {Native.Journal.Describe(error)}",error);
            throw new InvalidOperationException(
                $"Cannot save script {key.Type} on object {key.Owner}. {Native.Journal.Describe(error)}",error);
        }
        capacityHint=builder.PayloadBytes;
    }
}
