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

    /// <summary>Decisions made while restoring the current game. Null after Stop or on a fresh game.</summary>
    public RestoreReport? Restoration
    {
        get { lock (gate) return dispatcher.Restoration; }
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
    internal SaveLimits? FinalCaptureLimits { get; set; }
    internal SaveSnapshot? ExitSnapshot { get; private set; }

    private void CaptureFinal(ulong tick)
    {
        if (CaptureOnStop is not { } game || failure != null || SaveRecordCount == 0 || started != instances.Length) return;
        try { ExitSnapshot = Capture(game,tick,FinalCaptureLimits); }
        catch (Exception error) { failure = error; }
    }
    internal int SaveParticipants => saved.Length;
    internal int SaveRecordCount => saved.Length+(scope.Levels==null ? 0 : 1);
    internal ulong GameTime(ulong tick)=>checked((scope.RestoredTick ?? 0)+(scope.Levels?.Origin ?? 0)+tick);
    internal void ContinueGame(Dispatcher previous)
    {
        scope.RestoredTick=previous.RestoredTick;
        scope.Restoration=previous.Restoration;
        scope.Character=previous.scope.Character;
        outgoingSound=previous.ActiveSound;
        if (previous.scope.Dormant is { } levels && scope.Levels!=null)
            scope.Dormant=levels.Cross(previous,scope.Levels);
        if (gameLayout!=null) scope.Progress=new GameValues(gameLayout,previous.scope.Progress ??
            throw new InvalidOperationException("Missing current game values"));
    }
    internal ulong? RestoredTick => scope.RestoredTick;
    internal RestoreReport? Restoration => scope.Restoration;

    private readonly record struct StateBinding(SaveKey Key, uint Binding, ISaveState Instance);

    internal static void RequireVersion(ISaveState script,SaveKey key,uint version,uint current)
    {
        if (script is ISaveVersionReader versions)
        {
            if (!versions.SupportsStateVersion(version))
                throw new InvalidDataException($"Unsupported schema {version} for saved record ({key.Type}, {key.Owner})");
        }
        else if (version>current)
            throw new InvalidDataException("A saved script uses a newer schema");
    }

    private void BindGlobal(int count,SaveKey key,ISaveState instance)
    {
        int i=count;
        while (i!=0 && saved[i-1].Key.CompareTo(key)>0)
        {
            saved[i]=saved[i-1];
            --i;
        }
        saved[i]=new StateBinding(key,uint.MaxValue,instance);
    }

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
                if (instances[i] is not ISaveState || scope.Spawns?.Contains(call->Bindings[i].Row)==true) continue;
                ++next[saveGroups[call->Bindings[i].Script]];
                ++count;
            }
        }
        int componentCount=count;
        if (scope.Sounds!=null) ++count;
        if (HasLevelState && scope.Levels is { Current: not LevelLibrary.External } levels)
        {
            scope.Dormant??=new LevelMemory(levels,RestoreOnStart?.Options ?? RestoreOptions.Exact,migrations);
            ++count;
        }
        count+=scope.Progress?.Cells.Length ?? 0;
        var migration=RestoreOnStart?.ApplyDeclaredChanges(migrations);
        var restore=migration?.Snapshot;
        int offsetInSave=restore!=null && LevelPosition.Present(restore) ? 1 : 0;
        if (restore!=null && restore.Tick==ulong.MaxValue)
            throw new InvalidDataException("The saved game clock is exhausted");
        var options=restore?.Options ?? RestoreOptions.Exact;
        if (restore!=null && (count+offsetInSave==0 ||
            (options==RestoreOptions.Exact && count+offsetInSave!=restore.Count)))
            throw new InvalidDataException("Save and scene have different sets of persistent scripts");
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
            if (instances[i] is not ISaveState script || scope.Spawns?.Contains(call->Bindings[i].Row)==true) continue;
            binding = i;
            ref readonly var target = ref call->Bindings[i];
            if (target.Row >= call->RowCount) throw new InvalidOperationException("Invalid save binding");
            var key = new SaveKey(target.Script,call->Rows[target.Row].Id);
            saved[next[saveGroups[target.Script]]++] = new StateBinding(key,i,script);
        }
        if (scope.Sounds is { } sound) BindGlobal(componentCount++,GameSaveKeys.Sound,sound);
        if (scope.Dormant is { } dormant) BindGlobal(componentCount++,GameSaveKeys.LevelMemory,dormant);
        if (scope.Progress is { } progress) MergeGameState(componentCount,progress);
        // Merge sorted directories in one pass. Every saved gameplay key must
        // match, even in compatible mode. Resolve intentional moves beforehand.
        // No script may deserialize until all keys and versions are checked.
        int[]? sources=options==RestoreOptions.Exact ? null : new int[count];
        bool reset=(options&RestoreOptions.ResetSound)!=0;
        bool retireMemory=RetireLevelMemory(restore);
        int cursor=offsetInSave, freshComponents=0, freshValues=0, recordsRead=0;
        bool soundInitialized=false,soundDiscarded=false,levelMemoryInitialized=false;
        void SkipRetiredGlobals(SaveSnapshot source)
        {
            if (reset && cursor<source.Count && source[cursor].Key==GameSaveKeys.Sound)
            {
                ++cursor;
                soundDiscarded=true;
            }
            if (retireMemory && cursor<source.Count && source[cursor].Key==GameSaveKeys.LevelMemory) ++cursor;
        }
        for (int i = 0; i < count; ++i)
        {
            ref readonly var participant = ref saved[i];
            binding = participant.Binding;
            if (i != 0 && saved[i - 1].Key.CompareTo(participant.Key) >= 0)
                throw new InvalidDataException("Duplicate or unordered persistent script identity");
            uint version = participant.Instance.StateVersion;
            if (version == 0) throw new InvalidOperationException("StateVersion must be positive");
            if (restore == null) continue;
            SkipRetiredGlobals(restore);
            int order=cursor<restore.Count ? restore[cursor].Key.CompareTo(participant.Key) : 1;
            if (order<0) throw Unmatched(restore[cursor].Key);
            if (order>0)
            {
                if (participant.Key==GameSaveKeys.Sound && (reset || (options&RestoreOptions.InitializeNewSound)!=0))
                    soundInitialized=true;
                else if (GameSaveKeys.IsValue(participant.Key) && (options&RestoreOptions.InitializeNewValues)!=0)
                    ++freshValues;
                else if (participant.Key==GameSaveKeys.LevelMemory && (options&RestoreOptions.InitializeLevelMemory)!=0)
                    levelMemoryInitialized=true;
                else if (GameSaveKeys.IsComponent(participant.Key) && (options&RestoreOptions.InitializeNewComponents)!=0)
                {
                    (scope.NewComponents??=new bool[instances.Length])[binding]=true;
                    ++freshComponents;
                }
                else throw new InvalidDataException($"Missing save record ({participant.Key.Type}, {participant.Key.Owner})");
                sources![i]=-1;
                continue;
            }
            if (sources!=null) sources[i]=cursor;
            var record = restore[cursor++];
            RequireVersion(participant.Instance,record.Key,record.Version,version);
            ++recordsRead;
        }
        if (restore != null)
        {
            SkipRetiredGlobals(restore);
            if (cursor<restore.Count) throw Unmatched(restore[cursor].Key);
            if (soundInitialized) scope.Sounds!.InitializeAt(restore.Tick);
            for (int i = 0; i < count; ++i)
            {
                int source=sources==null ? i+offsetInSave : sources[i];
                ref readonly var participant = ref saved[i];
                binding = participant.Binding;
                if (source<0)
                {
                    if (participant.Instance is INewSaveState fresh) fresh.InitializeState(restore.Tick);
                    continue;
                }
                var record = restore[source];
                var reader = record.Open();
                participant.Instance.ReadState(ref reader,record.Version,restore.Tick);
                reader.RequireEnd();
            }
            // The archive gives a reliable first size estimate for this
            // session. A schema upgrade can still grow or shrink a record.
            capacityHint = restore.PayloadBytes;
            scope.RestoredTick = restore.Tick;
            uint? pending=LevelPosition.Read(restore)?.Preparing;
            int changed=migration!.Value.ChangedRecords+(retireMemory || scope.Dormant?.Changed==true ? 1 : 0);
            scope.Restoration=new(recordsRead,changed,freshComponents,freshValues,soundInitialized,soundDiscarded,
                pending!=scope.Levels?.Pending ? pending : null) { LevelMemoryInitialized=levelMemoryInitialized };
        }
        else scope.Dormant?.Resume(this,ref binding);
        binding = uint.MaxValue;

        static InvalidDataException Unmatched(SaveKey key)=>new(
            $"Saved record ({key.Type}, {key.Owner}) has no matching participant. Remap or retire it explicitly.");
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
