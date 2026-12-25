using System.Numerics;
using System.Reflection;
using System.Runtime.CompilerServices;
using System.Runtime.InteropServices;

[assembly: InternalsVisibleTo("Cosmic.Player")]
[assembly: InternalsVisibleTo("Cosmic.Tools")]
[assembly: InternalsVisibleTo("Cosmic.Authoring")]
[assembly: InternalsVisibleTo("Cosmic.Transport")]
[assembly: InternalsVisibleTo("Cosmic.Studio")]

namespace Cosmic;

[AttributeUsage(AttributeTargets.Class, AllowMultiple = false, Inherited = false)]
public sealed class ScriptAttribute(ulong id) : Attribute
{
    public ulong Id { get; } = id;

    // Reserve this many instances of each attached root (including the
    // authored one) at Play. All start dormant. Zero disables pooling.
    public int PoolSize { get; set; }
    /// <summary>Optional ID of an exposed int on the template root. Its authored
    /// override sets this root's reservation. Missing overrides use PoolSize.
    /// Changing the live field never resizes an already running pool.</summary>
    public uint PoolSizeField { get; set; }
    /// <summary>Declare exclusive control of this object's local transform.
    /// This prevents attaching competing motion tracks in either order.</summary>
    public bool ControlsTransform { get; set; }
}

public readonly record struct FixedTime(ulong Tick, double Seconds, double DeltaSeconds)
{
    // The synthesized record methods initialize generic comparers on the
    // first use in a callback. Keep their value semantics and hash layout.
    public bool Equals(FixedTime other) => Tick==other.Tick &&
        Seconds.Equals(other.Seconds) && DeltaSeconds.Equals(other.DeltaSeconds);
    public override int GetHashCode()
    {
        const int factor=-1521134295;
        return unchecked((Tick.GetHashCode()*factor+Seconds.GetHashCode())*factor+DeltaSeconds.GetHashCode());
    }
}
public readonly record struct ScriptType(ulong Id, string Name)
{
    public int PoolSize { get; init; }
    public uint PoolSizeField { get; init; }
    public bool Animated { get; init; }
    public bool ControlsTransform { get; init; }
    public bool Persistent { get; init; }
    public bool TransientWhenPooled { get; init; }
    public bool SavesWithSpawn { get; init; }
}

// One scoped view per callback. The local matrix is writable. World is the
// pose at the beginning of the phase. No script retains a native pointer.
public readonly ref struct ScriptContext
{
    private readonly unsafe ulong* writes;
    private readonly ref readonly Native.Journal journal;
    private readonly uint binding;
    private readonly LogPhase phase;
    private readonly PlayScope scope;
    private readonly Span<Native.Row> rows;
    private readonly Span<Native.RowVisibility> visibility;
    private readonly int index;
    // A ref can escape to a helper for the rest of the callback. Mark it
    // before lending the matrix, including when a caller only reads it.
    [MethodImpl(MethodImplOptions.AggressiveInlining)]
    private unsafe void MarkWrite()
    {
        if (writes!=null) writes[index>>6]|=1UL<<(index&63);
    }

    public ref Matrix4x4 Local
    {
        [MethodImpl(MethodImplOptions.AggressiveInlining)]
        get
        {
            MarkWrite();
            return ref rows[index].Local;
        }
    }
    // This owner's staged choice. A later attachment on the same object
    // sees the current setting. Ancestors are applied only at publication.
    public bool Visible
    {
        get => visibility[index].LocalVisible != 0;
        set
        {
            if (scope.Spawns?.IsRoot(index)==true)
                throw new InvalidOperationException("The pool controls visibility of its root. Hide a child or retire the instance");
            MarkWrite();
            visibility[index].LocalVisible = value ? (byte)1 : (byte)0;
        }
    }
    // Effective visibility is sampled before the whole start or tick batch.
    // Hiding a branch leaves physics, scripts and cameras running.
    public bool VisibleInHierarchy => visibility[index].Hidden == 0;
    public bool VisibleOf(ObjectReference reference) => visibility[ReferenceRow(reference)].Hidden == 0;
    // Native rows keep their world matrices frozen until every callback
    // finishes. Copy a pose only when a game actually asks for it.
    public Matrix4x4 World => rows.IsEmpty ? default : rows[index].World;
    public ulong ObjectId { get; }
    public ulong ScriptId { get; }
    public ulong Generation { get; }
    public FixedTime Time { get; }
    /// <summary>Ask the interactive Player to exit after this simulation step.
    /// The host finishes pending work and normal save-on-exit handling. Studio,
    /// replay and fixed-duration tools keep their own lifetimes.</summary>
    public void RequestExit()=>scope.Window.ExitRequested=true;

    /// <summary>User-selected deterministic seed retained across level changes.</summary>
    public ulong ReplaySeed => scope.Seed;
    /// <summary>The saved game clock at the start of this run, across level changes.</summary>
    public ulong? RestoredTick => scope.RestoredTick;
    /// <summary>Departure tick of this restored ILevelState instance, including after a checkpoint resume.</summary>
    public ulong? LevelDepartureTick=>scope.ResumedComponents?[binding]==true ? scope.LevelDepartureTick : null;
    /// <summary>True at restored startup or a retained level return, except for newly initialized components.</summary>
    public bool IsRestoring=>Time.Tick==0 && !IsPooled && (LevelDepartureTick.HasValue ||
        scope.RestoredTick.HasValue && (scope.Levels?.Origin ?? 0)==0 && scope.NewComponents?[binding]!=true);
    public RestoreReport? Restoration=>scope.Restoration;
    public ulong GameTick => checked((scope.RestoredTick ?? 0) + (scope.Levels?.Origin ?? 0) + Time.Tick);
    public LevelControl Levels => new(scope.Levels,phase);
    /// <summary>Open a declared Assets/Game.data.json target for reading.
    /// Use the same target in the editor and Player. Load data at startup
    /// or at a level boundary and dispose the returned stream.</summary>
    public Stream OpenGameData(string target)=>(scope.DataFiles ??
        throw new InvalidOperationException("The host did not provide a game data root.")).Open(target);
    public SoundControl Sound => new(scope.Sounds,ObjectId,ScriptId);
    /// <summary>Control this attachment's animation from an AnimatedBehaviour callback.</summary>
    public AnimationControl Animation => scope.AnimationBindings?[binding] is AnimatedBehaviour owner
        ? new(owner,GameTick,scope.Character)
        : throw new InvalidOperationException("Attach an AnimatedBehaviour to control animation");
    /// <summary>
    /// Read another actor's current pose. Resolve its reference at startup.
    /// For an attachment, animate in FixedUpdate and read here in AfterFixedUpdate
    /// so the result includes every edit for this tick regardless of object order.
    /// </summary>
    public BonePose BoneOf(ObjectReference reference,int node)
    {
        int row=ReferenceRow(reference);
        if (scope.ActorRows is not { } rowsWithAnimation || row>=rowsWithAnimation.Length || rowsWithAnimation[row] is not { } actor)
            throw new InvalidOperationException("The selected object has no animation controller");
        return new AnimationControl(actor,GameTick,scope.Character).Bone(node);
    }
    // Requests in FixedUpdate and AfterPhysics on the same tick share a
    // checkpoint. A true return means accepted. Poll Checkpoint to learn
    // whether the asynchronous write succeeded.
    public CheckpointStatus Checkpoint => scope.Writer?.Read() ?? default;
    /// <summary>Directory readiness for the selected request slot. Null when requests are disabled.</summary>
    public CheckpointCapacity? CheckpointCapacity=>scope.CheckpointCapacity;
    public bool TryRequestCheckpoint() =>
        phase is LogPhase.FixedUpdate or LogPhase.AfterPhysics && scope.Writer?.TryRequest(GameTick) == true;

    public Vector2 Move { get; } // Horizontal and vertical axes in [-1,1].
    public ButtonState Buttons => Input.Captured ? default : scope.Input.Buttons[0];
    /// <summary>Per-player axes, buttons, pointer motion, text and UI interactions for this tick.</summary>
    public GameInput Input=>new(scope.Input,ObjectId,ScriptId);
    public PhysicsContext Physics => new(scope,phase,binding,ObjectId);
    public GameplayScene Scene => scope.Components!=null ? new(scope,Generation) :
        throw new NotSupportedException("The active native host does not support gameplay scene access");
    public SpawnContext Spawns => new(scope.Spawns,scope.Physics,index,phase,Time.Tick,GameTick,rows);
    /// <summary>True on both dormant and active members of a reserved branch.</summary>
    public bool IsPooled=>scope.Spawns?.Contains((uint)index)==true;

    /// <summary>Apply a saved pose and velocity to this owner's registered body during OnStart.</summary>
    public void RestoreBody(in BodyContinuation state)
    {
        if (phase!=LogPhase.Start || scope.Spawns?.IsRoot(index)==true || scope.Physics==null)
            throw new InvalidOperationException("Restore a registered non-pooled root body in OnStart");
        scope.Physics.RestoreBody(ObjectId,in state,Local);
        Local=state.Transform;
    }

    public void Log(scoped ReadOnlySpan<char> message, LogLevel level = LogLevel.Info) =>
        journal.Write(binding,phase,level,message,0);

    public void Log(scoped ref LogText message, LogLevel level = LogLevel.Info) =>
        message.Emit(in journal,binding,phase,level);

    /// <summary>
    /// Borrow the typed game-wide value for this callback. Registered
    /// level changes carry it forward. A new play starts independently.
    /// </summary>
    public ref T GameState<T>() where T:unmanaged,ISaveState=>ref scope.GameState<T>();

    // One instance of T per level. Resolve it in OnStart and cache
    // the reference in the component to keep lookups out of hot updates.
    // Cosmic disposes shared values after the last component stops.
    public T Shared<T>() where T : class, new() => scope.Get<T>();

    // All reads see the world at the beginning of this phase, regardless
    // of callback order. A reference cannot cross projects or play cycles.
    public ref readonly Matrix4x4 WorldOf(ObjectReference reference) => ref rows[ReferenceRow(reference)].World;

    private int ReferenceRow(ObjectReference reference)
    {
        if (!ReferenceEquals(reference.Identity, scope.Identity) || reference.Row >= rows.Length ||
            reference.Id == 0 || rows[(int)reference.Row].Id != reference.Id)
            throw new InvalidOperationException("Empty or expired object reference");
        return (int)reference.Row;
    }

    internal unsafe ScriptContext(ref Native.Row row, Native.RowVisibility* display, uint ownerRow,
                           ulong generation, FixedTime time, Vector2 move, PlayScope shared,
                           Span<Native.Row> all, ulong scriptId, in Native.Journal journal,
                           uint binding, LogPhase phase, ulong* writeMask=null)
    {
        writes=writeMask;
        visibility = new(display,all.Length);
        index = (int)ownerRow;
        this.journal = ref journal;
        this.binding = binding;
        this.phase = phase;
        scope = shared;
        rows = all;
        ObjectId = row.Id;
        ScriptId = scriptId;
        Generation = generation;
        Time = time;
        Move = new GameInput(shared.Input,row.Id,scriptId).Captured ? default : move;
    }
}

// Shared objects are owned by the dispatcher for one generation only.
// No static state, type registry or links back to a live native session.
internal sealed class WindowRequests { internal bool ExitRequested; }

internal sealed class PlayScope
{
    internal WindowRequests Window=new();
    internal ulong Seed;
    internal readonly InputState Input=new();
    // Independent native modules can issue the same integer generation.
    // Use one managed identity per linked play, shared by every target.
    internal object? Identity { get; private set; }
    internal object ReferenceIdentity() => Identity ??= new object();
    private Dictionary<Type, object>? values;
    private List<IDisposable>? cleanup;
    internal PhysicsWorld? Physics { get; private set; }
    internal LevelHandle? Retirement { get; set; }
    internal LevelActions? Levels { get; set; }
    internal GameDataFiles? DataFiles { get; set; }
    internal PhysicsSettings? AuthoredSettings { get; set; }
    internal SpawnBook? Spawns { get; set; }
    internal Behaviour[]? Components { get; set; }
    internal bool ResetPooledScene { get; set; }
    internal uint TrackedScripts { get; set; }
    internal Behaviour[]? AnimationBindings { get; set; }
    internal AnimatedBehaviour?[]? ActorRows { get; set; }
    internal AnimationTargets? Targets { get; set; }
    internal CharacterInfo? Character { get; set; }
    internal SoundSession? Sounds { get; set; }
    internal ulong? RestoredTick { get; set; }
    internal bool[]? NewComponents { get; set; }
    internal bool[]? ResumedComponents { get; set; }
    internal ulong? LevelDepartureTick { get; set; }
    internal Dispatcher.LevelMemory? Dormant { get; set; }
    internal RestoreReport? Restoration { get; set; }
    internal CheckpointWriter? Writer { get; set; }
    internal CheckpointCapacity? CheckpointCapacity { get; set; }
    internal GameValues? Progress { get; set; }
    internal ref T GameState<T>() where T:unmanaged,ISaveState
    {
        if (Progress==null) throw new InvalidOperationException("No game states are registered");
        return ref Progress.Get<T>();
    }
    internal PhysicsWorld RegisterPhysics() => Physics ??= new PhysicsWorld(ReferenceIdentity(),AuthoredSettings);

    internal T Get<T>() where T : class, new()
    {
        values ??= [];
        if (values.TryGetValue(typeof(T), out var value)) return (T)value;
        var created = new T();
        if (created is IDisposable disposable) (cleanup ??= []).Add(disposable);
        values.Add(typeof(T), created);
        return created;
    }

    internal void Close(ref Exception? failure, in Native.Journal journal)
    {
        int failures = 0;
        if (cleanup != null)
            for (int i = cleanup.Count - 1; i >= 0; --i)
                try { cleanup[i].Dispose(); }
                catch (Exception error)
                {
                    failure ??= error;
                    if (++failures <= Native.Journal.CleanupLimit)
                        journal.Failure(uint.MaxValue,LogPhase.Dispose,error);
                }
        journal.Summarize(LogPhase.Dispose,failures);
        Sounds?.Dispose();
        Sounds = null;
        Physics?.Close(Retirement);
        Physics = null;
        Spawns?.DiscardTargetCaptures();
        Spawns = null;
        Components=null;
        ResetPooledScene=false;
        Levels = null;
        TrackedScripts = 0;
        AnimationBindings = null;
        ActorRows = null;
        Targets=null;
        AuthoredSettings = null;
        RestoredTick = null;
        NewComponents = null;
        ResumedComponents = null;
        LevelDepartureTick = null;
        Dormant = null;
        Restoration = null;
        CheckpointCapacity = null;
        Progress = null;
        cleanup = null;
        values = null;
        Identity = null;
    }
}

public abstract class Behaviour
{
    public virtual void OnStart(ScriptContext context) { }
    public virtual void FixedUpdate(ScriptContext context) { }
    public virtual void OnStop() { }
}

// Optional second pass at tick zero. All OnStart calls have completed.
// Shared session data and this object's local edits are visible. World
// still denotes the start of the phase, before either pass commits.
public interface IPlayReady
{
    void OnReady(ScriptContext context);
}

internal sealed unsafe partial class Dispatcher
{
    private readonly Dictionary<ulong, Registration> types = new(ObjectIdComparer.Instance);
    private readonly HashSet<ulong> localControllers=new(ObjectIdComparer.Instance);
    private readonly HashSet<ulong> transientWhenPooled=new(ObjectIdComparer.Instance);
    private readonly bool measure;
    private readonly bool hasReadyHandlers,hasPhysicsHandlers,hasLateUpdates;
    private Behaviour[] instances = [];
    private readonly PlayScope scope = new();
    internal WindowRequests Window { get=>scope.Window;set=>scope.Window=value; }
    internal GameDataFiles? DataFiles { get=>scope.DataFiles;set=>scope.DataFiles=value; }
    internal TickInput PendingInput;
    private int started;
    private ulong generation;
    private Exception? failure;
    private Exception? cleanupFailure;
    internal long AllocatedBytes { get; private set; }
    internal IReadOnlyList<ScriptType> ScriptTypes { get; } = Array.Empty<ScriptType>();
    internal ulong[] AnimationTypes { get; }=[];
    internal Native.PoolRule[] PoolRules { get; } = [];
    internal GameActions Actions { get; }
    internal bool HasAssembly { get; }
    private readonly SaveRecordMigrationAttribute[] migrations=[];
    internal void UseLevels(LevelActions? controls) => scope.Levels=controls;

    // The first user message may come hundreds of ticks into play.
    // Bind the shared unmanaged logging call once at host startup. It
    // must not require lazy JIT work on the first reporting tick.
    static Dispatcher()
    {
        if (RuntimeFeature.IsDynamicCodeCompiled)
        {
            const BindingFlags flags=BindingFlags.Instance | BindingFlags.NonPublic;
            RuntimeHelpers.PrepareMethod(typeof(Native.Journal)
                .GetMethod(nameof(Native.Journal.Write),flags)!.MethodHandle);
        }
    }

    internal Dispatcher(Assembly? assembly, bool measureAllocations)
    {
        measure = measureAllocations;
        ReplayModule=assembly?.ManifestModule.ModuleVersionId ?? Guid.Empty;
        HasAssembly = assembly!=null;
        Actions = new GameActions(assembly);
        if (assembly == null) return;
        RegisterSounds(0,assembly);
        RequiresGameActionAttribute.Validate(Actions,assembly.GetCustomAttributes<RequiresGameActionAttribute>(),
            assembly.GetName().Name ?? "Game");
        migrations=assembly.GetCustomAttributes<SaveRecordMigrationAttribute>().ToArray();
        SaveRecordMigrationAttribute.Validate(migrations);
        var limits=assembly.GetCustomAttribute<GameStateLimitsAttribute>() ?? new();
        limits.Validate();
        List<GameLayout.Format>? formats=null;
        foreach (var type in ComponentTypes(assembly))
        {
            // Global save records and limits belong to the game. Libraries
            // contribute behaviours without adding unrelated game state.
            if (type.Assembly==assembly && type.IsValueType && type.GetCustomAttribute<GameStateAttribute>() is { } state)
                GameLayout.Register(ref formats,type,state.Id,limits);
            if (type.GetCustomAttribute<ScriptAttribute>() is not { } script) continue;
            RegisterSounds(script.Id,type);
            RequiresGameActionAttribute.Validate(Actions,type.GetCustomAttributes<RequiresGameActionAttribute>(),
                type.FullName ?? type.Name);
            if (script.Id == 0 || !type.IsSubclassOf(typeof(Behaviour)) || type.IsAbstract ||
                type.ContainsGenericParameters || type.GetConstructor(Type.EmptyTypes) == null)
                throw new ArgumentException($"Invalid script component {type.FullName}");
            if (script.PoolSize is <0 or >262144)
                throw new ArgumentException($"PoolSize must be between 0 and 262144 for {type.FullName}");
            if (types.TryGetValue(script.Id,out var duplicate))
                throw new ArgumentException($"Duplicate script asset {script.Id} on {duplicate.Type.AssemblyQualifiedName} and {type.AssemblyQualifiedName}");
            if (type.IsSubclassOf(typeof(AnimatedBehaviour)))
            {
                CheckAnimationType(type,script.PoolSize);
                hasAnimationTypes=true;
            }
            if (typeof(IAnimationTargetListener).IsAssignableFrom(type))
            {
                if (!typeof(AnimatedBehaviour).IsAssignableFrom(type))
                    throw new ArgumentException($"Animation target listeners must derive from AnimatedBehaviour ({type.FullName})");
                if (RuntimeFeature.IsDynamicCodeCompiled)
                    foreach (var target in type.GetInterfaceMap(typeof(IAnimationTargetListener)).TargetMethods)
                        RuntimeHelpers.PrepareMethod(target.MethodHandle);
            }
            if (typeof(IGameUI).IsAssignableFrom(type))
            {
                hasUiTypes=true;
                if (RuntimeFeature.IsDynamicCodeCompiled)
                    foreach (var target in type.GetInterfaceMap(typeof(IGameUI)).TargetMethods)
                        RuntimeHelpers.PrepareMethod(target.MethodHandle);
            }
            hasReadyHandlers |= typeof(IPlayReady).IsAssignableFrom(type);
            hasPhysicsHandlers |= typeof(IAfterPhysics).IsAssignableFrom(type);
            // A standalone game uses a noncollectible script load context.
            // Prepare it under the same rules as an editor reload, before
            // lazy assembly resolution can charge the first fixed tick.
            var update=PrepareFixedUpdate(type);
            if (typeof(IAfterFixedUpdate).IsAssignableFrom(type))
            {
                hasLateUpdates=true;
                // Even a listener with no ordinary update needs a tick.
                if (update==UpdateKind.Passive) update=UpdateKind.Scalar;
                if (RuntimeFeature.IsDynamicCodeCompiled)
                    foreach (var target in type.GetInterfaceMap(typeof(IAfterFixedUpdate)).TargetMethods)
                        RuntimeHelpers.PrepareMethod(target.MethodHandle);
            }
            var observed=RegisterFields(script.Id,type);
            if (script.PoolSizeField!=0)
            {
                if (script.PoolSize==0 || !exposed.TryGetValue((script.Id,script.PoolSizeField),out var field) ||
                    field.Info.Kind!=ScriptFieldKind.Int || field.FieldType!=typeof(int))
                    throw new ArgumentException($"PoolSizeField on {type.FullName} needs PoolSize and an exposed int");
                Validate(script.Id,script.PoolSizeField,ScriptFieldKind.Int,script.PoolSize);
            }
            types.Add(script.Id,new(type,observed,script.PoolSize,script.PoolSizeField,types.Count,update));
            if (script.ControlsTransform) localControllers.Add(script.Id);
            bool transient=typeof(ITransientWhenPooled).IsAssignableFrom(type);
            bool activation=typeof(ISpawnState).IsAssignableFrom(type);
            if (transient && activation)
                throw new ArgumentException($"Choose one pooled persistence policy on {type.FullName}");
            if (transient || activation) transientWhenPooled.Add(script.Id);
            if (RuntimeFeature.IsDynamicCodeCompiled && typeof(ISpawnListener).IsAssignableFrom(type))
                foreach (var target in type.GetInterfaceMap(typeof(ISpawnListener)).TargetMethods)
                    RuntimeHelpers.PrepareMethod(target.MethodHandle);
            // Bind the concrete post-physics method before play, including
            // inherited or explicit implementations in the default context.
            if (RuntimeFeature.IsDynamicCodeCompiled && typeof(IAfterPhysics).IsAssignableFrom(type))
                foreach (var target in type.GetInterfaceMap(typeof(IAfterPhysics)).TargetMethods)
                    RuntimeHelpers.PrepareMethod(target.MethodHandle);
        }
        if (formats!=null) gameLayout=new GameLayout(formats,limits);
        ScriptTypes = Array.AsReadOnly(types.OrderBy(item => item.Key)
            .Select(item => new ScriptType(item.Key, item.Value.Type.FullName ?? item.Value.Type.Name)
                {
                    PoolSize=item.Value.PoolSize, PoolSizeField=item.Value.PoolSizeField,
                    Animated=item.Value.Type.IsSubclassOf(typeof(AnimatedBehaviour)),
                    Persistent=typeof(ISaveState).IsAssignableFrom(item.Value.Type),
                    ControlsTransform=localControllers.Contains(item.Key),
                    TransientWhenPooled=typeof(ITransientWhenPooled).IsAssignableFrom(item.Value.Type),
                    SavesWithSpawn=typeof(ISpawnState).IsAssignableFrom(item.Value.Type)
                }).ToArray());
        if (hasAnimationTypes) AnimationTypes=ScriptTypes.Where(script=>script.Animated).Select(script=>script.Id).ToArray();
        if (ScriptTypes.Any(script=>script.PoolSize!=0))
            PoolRules=ScriptTypes.Where(script=>script.PoolSize!=0)
                .Select(script=>new Native.PoolRule { Script=script.Id,Capacity=(uint)script.PoolSize,
                                                     CapacityField=script.PoolSizeField }).ToArray();
        // Stable save ranks belong to this assembly, independent of which
        // behaviours a scene uses and of reflection enumeration order.
        foreach (var script in ScriptTypes)
            if (typeof(ISaveState).IsAssignableFrom(types[script.Id].Type))
            {
                saveGroups.Add(script.Id,saveGroups.Count);
                HasLevelState|=typeof(ILevelState).IsAssignableFrom(types[script.Id].Type);
            }
    }

    // A game may reference a helper assembly only from
    // FixedUpdate. Resolve the real virtual target here so the first
    // tick does not pay for binding that reference. A same-named
    // overload or a hiding member is not the callback we dispatch.
    private static UpdateKind PrepareFixedUpdate(Type script)
    {
        bool batch=typeof(IFixedBatch).IsAssignableFrom(script);
        const BindingFlags flags = BindingFlags.Instance | BindingFlags.Public | BindingFlags.DeclaredOnly;
        for (Type? type = script; type != null && type != typeof(Behaviour); type = type.BaseType)
            foreach (var method in type.GetMethods(flags))
                if (method.IsVirtual && method.Name == nameof(Behaviour.FixedUpdate) &&
                    method.GetBaseDefinition().DeclaringType == typeof(Behaviour))
                {
                    if (batch)
                        throw new ArgumentException($"A batched script cannot override FixedUpdate ({script.FullName})");
                    if (RuntimeFeature.IsDynamicCodeCompiled) RuntimeHelpers.PrepareMethod(method.MethodHandle);
                    return UpdateKind.Scalar;
                }
        if (!batch) return UpdateKind.Passive;
        if (RuntimeFeature.IsDynamicCodeCompiled)
            foreach (var target in script.GetInterfaceMap(typeof(IFixedBatch)).TargetMethods)
                RuntimeHelpers.PrepareMethod(target.MethodHandle);
        return UpdateKind.Batch;
    }

    // BindState already read each version. Prepare the writer once per
    // bound script type. Nothing from a collectible game is cached beyond
    // its existing dispatcher.
    private void PrepareWriters()
    {
        if (!RuntimeFeature.IsDynamicCodeCompiled) return;
        ulong previous=0;
        foreach (ref readonly var item in saved.AsSpan())
        {
            if (item.Key.Type==previous) continue;
            previous=item.Key.Owner==0 ? 0 : item.Key.Type;
            var map=item.Instance.GetType().GetInterfaceMap(typeof(ISaveState));
            for (int i=0;i<map.InterfaceMethods.Length;++i)
                if (map.InterfaceMethods[i].Name==nameof(ISaveState.WriteState))
                    RuntimeHelpers.PrepareMethod(map.TargetMethods[i].MethodHandle);
        }
    }

    internal void Check(int result, string? nativeError = null)
    {
        // The native callback receives a weak handle. Its synchronous call
        // is evaluated as the argument of this instance method.
        GC.KeepAlive(this);
        var error = failure;
        var cleanup = cleanupFailure;
        failure = null;
        cleanupFailure = null;
        if (error != null) throw new InvalidOperationException($"Script failed: {Native.Journal.Describe(error)}", error);
        if (result != 0 && nativeError != null) throw new InvalidOperationException(nativeError);
        Native.Check(result);
        if (cleanup != null) throw new InvalidOperationException($"Script failed: {Native.Journal.Describe(cleanup)}", cleanup);
    }

    [UnmanagedCallersOnly(CallConvs = [typeof(CallConvCdecl)])]
    internal static int Dispatch(nint context, Native.Call* call)
    {
        Dispatcher? target = null;
        try
        {
            target = (Dispatcher?)GCHandle.FromIntPtr(context).Target;
            if (target == null || call == null || call->Version != Native.Version) return 1;
            if (call->Phase == Native.Committed)
            {
                target.ConfirmCommit(call);
                return 0;
            }
            target.Invoke(call);
            return call->Phase == 1 && (target.ui!=null || target.scope.Writer is { Requested:true })
                ? Native.NotifyCommit : 0;
        }
        catch (Exception error)
        {
            // No managed exception may escape across the ABI. If cleanup
            // also failed, preserve the original exception for the host.
            if (target != null) target.failure ??= error;
            return 1;
        }
    }

    private void PrepareBindings(Native.Call* call,ref uint binding)
    {
        if (call->Spawns!=null) scope.Spawns=new SpawnBook(scope.ReferenceIdentity(),call);
        CheckBindings(call,ref binding);
        scope.Spawns?.Complete(call);
        if (call->ReservedBodies!=0 || call->BodyCount>65536 || call->BodyCount>call->RowCount ||
            (call->BodyCount!=0 && (call->Bodies==null || call->Rows==null)))
            throw new InvalidOperationException("Invalid body startup range");
        scope.AuthoredSettings=call->Physics==null ? null : call->Physics->Read();
        if (call->BodyCount!=0) scope.RegisterPhysics().RegisterAuthored(call);
        instances = new Behaviour[call->BindingCount];
    }

    // Enter the fixed-step dispatcher with optimized code from the first call.
    // Leaving this wrapper tiered still produced a 12,336-byte first-play
    // allocation in the physics workload, even with optimized callbacks.
    [MethodImpl(MethodImplOptions.AggressiveOptimization)]
    private void Invoke(Native.Call* call)
    {
        if (call->Phase == 2)
        {
            // The player publishes only after native shutdown, callback
            // cleanup and optional independent replay all succeed.
            if (CloseRequests() && CaptureOnStop.HasValue &&
                finalStatus.Phase != CheckpointPhase.Failed &&
                (finalStatus.Phase != CheckpointPhase.Saved ||
                 finalStatus.SavedTick != GameTime(call->Tick)))
                CaptureFinal(call->Tick);
            int failures = 0;
            while (started > 0)
            {
                try { instances[--started].OnStop(); }
                catch (Exception error)
                {
                    cleanupFailure ??= error;
                    if (++failures <= Native.Journal.CleanupLimit)
                        call->Journal.Failure((uint)started,LogPhase.Stop,error);
                }
            }
            call->Journal.Summarize(LogPhase.Stop,failures);
            scope.Close(ref cleanupFailure,in call->Journal);
            ReleaseWatches();
            saved = [];
            actors = [];
            ExitUI=ui?.Current.Describe();
            ui = null;
            capacityHint = 0;
            instances = [];
            updateEnds=null;
            lateBindings=[];
            generation = 0;
            return;
        }
        if (call->RowCount != 0 && (call->Rows == null || call->Visibility == null))
            throw new InvalidOperationException("Incomplete script inputs");
        if (call->Phase == 0)
        {
            generation = call->Generation;
            if (call->Start!=null)
            {
                var begin=call->Start;
                if (begin->Rows>call->RowCount || begin->Flags!=0 || (begin->Words!=null && begin->Rows==0))
                    throw new InvalidOperationException("Invalid startup tracking offer");
                begin->Flags=Native.StopHeader | (begin->Words!=null ? Native.StartWrites : 0u);
                if (soundEngine!=null) begin->Flags|=Native.EveryCommit;
            }
            ExitSnapshot = null;
            finalStatus = default;
            finalError = null;
            AllocatedBytes = 0;
            uint binding = uint.MaxValue;
            try
            {
                bool prepared=preparedGeneration!=0;
                if (!prepared) PrepareBindings(call,ref binding);
                else
                {
                    if (preparedGeneration!=generation || instances.Length!=call->BindingCount)
                        throw new InvalidOperationException("Stale prepared bindings");
                    preparedGeneration=0;
                }
                CheckAssets(call,ref binding);
                var batch=prepared ? initializers : null;
                initializers=null;
                uint first = 0;
                Registration? registration=null;
                ulong previous=0;
                for (uint i = 0; i < instances.Length; ++i)
                {
                    binding = i;
                    ref readonly var link = ref call->Bindings[i];
                    if (batch!=null && batch[i] is { } factory) instances[i]=Construct(factory);
                    else
                    {
                        if (registration==null || previous!=link.Script)
                        {
                            registration=types[link.Script];
                            previous=link.Script;
                        }
                        if (!prepared) registration.Observed?.AddSlot(call->Rows[link.Row].Id,(int)i);
                        instances[i] = (Behaviour)Activator.CreateInstance(registration.Type)!;
                    }
                    if (scope.Spawns!=null && types[link.Script] is { PoolSizeField:>0 } marker)
                        exposed[(link.Script,marker.PoolSizeField)].Assign(instances[i],marker.PoolSize);
                    uint count = call->Bindings[i].FieldCount;
                    if (count != 0) BindFields(instances[i], call->Fields + first, count);
                    first += count;
                }
                binding = uint.MaxValue;
                if (instances.Length!=0 && (Native.ScriptOptions.Supported&Native.GameplayCommands)!=0)
                {
                    NativeBindings.Prepare(typeof(Native.Gameplay));
                    scope.ReferenceIdentity();
                    scope.Components=instances;
                }
                if (hasAnimationTypes) BindAnimations(call,ref binding);
                scope.Spawns?.BindRecords(call,instances,scope.Targets);
                if (hasUiTypes) BindUI();
                if (gameLayout!=null) scope.Progress??=new GameValues(gameLayout,null);
                if (soundEngine!=null) StartSound();
                if (saveGroups.Count!=0 || RestoreOnStart!=null || gameLayout!=null || scope.Sounds!=null)
                    BindState(call,ref binding);
                if (actors.Length!=0 && (RestoreOnStart!=null || scope.ResumedComponents!=null)) CheckRestoredAnimation(ref binding);
                if (RequestsOnStart is { } writer)
                {
                    if (SaveRecordCount == 0)
                        throw new InvalidOperationException("Checkpoint requests require at least one persistent script");
                    CheckpointCode.Prepare();
                    PrepareWriters();
                    var capacity=MeasureCheckpoint(writer.Limits);
                    scope.CheckpointCapacity=capacity;
                    RequestBuffer=writer.Prepare(capacity,capacityHint,RequestBuffer);
                }
                else if (CaptureOnStop.HasValue && SaveRecordCount!=0)
                {
                    var capacity=MeasureCheckpoint(FinalCaptureLimits ?? SaveLimits.Default);
                    capacity.RequireMinimum();
                    scope.CheckpointCapacity=capacity;
                }
                scope.Writer = RequestsOnStart;
            }
            catch (Exception error)
            {
                ReleaseWatches();
                call->Journal.Failure(binding,LogPhase.Bind,error);
                throw;
            }
        }
        if (call->Generation != generation || call->BindingCount != instances.Length || call->Phase > 1)
            throw new InvalidOperationException("Stale script binding batch");
        // A corrupt or hand-crafted origin must never let a game that
        // does not inspect its clock publish an unresumable checkpoint.
        if (scope.RestoredTick is { } origin &&
            checked(call->Tick+(scope.Levels?.Origin ?? 0)) >= ulong.MaxValue - origin)
            throw new InvalidOperationException("The saved game clock is exhausted");
        if (call->ReservedProfile != 0 || (call->Metrics == null) != (call->ProfileMode == ProfileMode.Off))
            throw new InvalidOperationException("Invalid profile destination");
        if (call->Phase==0) scope.Input.Reset(Actions);
        else
        {
            scope.Input.Advance(PendingInput,call->Move,call->Buttons,ActiveUI,Actions);
            if (PendingInput.Extended) PendingInput=PendingInput.Continue();
        }
        if (call->Metrics != null) ProfileTick(call);
        else RunCallbacks(call);
        if (call->Phase == 0)
        {
            bool strict=requirePrepared;
            requirePrepared=false;
            if (scope.Physics is { } physics)
            {
                physics.Start(call,scope.Spawns,strict);
                if (hasPhysicsHandlers) physics.PrepareHandlers(instances,scope.Spawns!=null);
            }
            if (hasLateUpdates) PrepareLateUpdates();
            if (hasReadyHandlers)
            {
                NotifyReady(call);
                scope.Physics?.ValidateRoots(call);
            }
            scope.Sounds?.Start();
            scope.Spawns?.CaptureChildren(call);
            scope.Spawns?.Track(call);
            if (ui!=null)
            {
                DrawUI(call);
                ui.Commit();
            }
            if (scope.Spawns==null && scope.Physics==null && call->Updates!=null)
            {
                var offer=call->Updates;
                if (offer->Rows==0 || offer->Rows>call->RowCount || offer->Words!=null ||
                    offer->Enabled!=0 || call->BodyCount!=0)
                    throw new InvalidOperationException("Invalid script write tracking offer");
                scope.TrackedScripts=offer->Rows;
                offer->Enabled=Native.TrackScripts;
            }
            OfferIdleTicks(call);
        }
        if (scope.Targets is {} targets)
        {
            if (targets.Dirty) NotifyTargets(call,targets);
            else scope.Spawns?.DiscardTargetCaptures();
        }
    }

    // Keep readiness work out of ordinary updates. A failure propagates
    // through the existing startup path, stopping every started instance
    // in reverse order and disposing shared resources before returning.
    private void NotifyReady(Native.Call* call)
    {
        var time = new FixedTime(call->Tick, call->Seconds, call->Delta);
        var rows = new Span<Native.Row>(call->Rows, checked((int)call->RowCount));
        ulong* mask=call->Start!=null ? call->Start->Words : null;
        for (int i = 0; i < started; ++i)
        {
            if (instances[i] is not IPlayReady ready) continue;
            var row = call->Bindings[i].Row;
            try
            {
                ready.OnReady(new ScriptContext(ref call->Rows[row], call->Visibility, row, generation, time, call->Move, scope, rows,
                                                call->Bindings[i].Script, in call->Journal, (uint)i, LogPhase.Ready,mask));
            }
            catch (Exception error)
            {
                call->Journal.Failure((uint)i,LogPhase.Ready,error);
                throw;
            }
        }
    }

    // Compile this loop in its optimized form at play start. On large
    // scenes a tier transition inside the loop otherwise allocates on the
    // simulation thread, even when every FixedUpdate is empty.
    [MethodImpl(MethodImplOptions.AggressiveOptimization)]
    private void InvokeBehaviours(Native.Call* call, FixedTime time)
    {
        var rows = new Span<Native.Row>(call->Rows, checked((int)call->RowCount));
        var phase = call->Phase == 0 ? LogPhase.Start : LogPhase.FixedUpdate;
        var book=call->Phase==1 ? scope.Spawns : null;
        if (book!=null) book.Commit(call,scope,instances,time);
        uint writable=call->RowCount;
        ulong* mask=null;
        if (scope.TrackedScripts!=0)
        {
            var changes=call->Updates;
            if (changes==null || changes->Enabled!=Native.TrackScripts || changes->Words==null ||
                changes->Rows!=scope.TrackedScripts || changes->Rows>call->RowCount)
                throw new InvalidOperationException("Invalid script write tracking buffer");
            writable=changes->Rows;
            mask=changes->Words;
        }
        else if (call->Phase==0 && call->Start!=null)
        {
            writable=call->Start->Rows;
            mask=call->Start->Words;
        }
        var ends=call->Phase==1 ? updateEnds : null;
        if (ends is { Length:0 })
        {
            if (call->ProfileMode!=ProfileMode.Scripts) return;
            ends=null;
        }
        int i = book?.Next(0) ?? 0;
        try
        {
            for (; i < instances.Length; i=book?.Next(i+1) ?? i+1)
            {
                if (ends!=null && ends[i]!=0)
                {
                    int end=ends[i];
                    if (instances[i] is IFixedBatch handler)
                    {
                        if (book!=null)
                        {
                            int active=i+1;
                            while (active<end && book.Invoked(active)) ++active;
                            end=active;
                        }
                        InvokeBatch(handler,call,time,writable,mask,i,end,ref i);
                        i=end-1;
                        continue;
                    }
                    if (call->ProfileMode!=ProfileMode.Scripts)
                    {
                        i=end-1;
                        continue;
                    }
                }
                var row = call->Bindings[i].Row;
                if (row >= writable) throw new InvalidOperationException("Invalid script slot");
                var context = new ScriptContext(ref call->Rows[row], call->Visibility, row, generation, time, call->Move, scope, rows,
                                                call->Bindings[i].Script, in call->Journal, (uint)i, phase, mask);
                if (call->Phase == 0)
                {
                    instances[i].OnStart(context);
                    ++started;
                }
                else if (call->ProfileMode == ProfileMode.Scripts)
                {
                    var timer = new ScriptTimer();
                    try { instances[i].FixedUpdate(context); }
                    finally { timer.Record(ref *call->Metrics,context.ObjectId,call->Bindings[i].Script,phase); }
                }
                else instances[i].FixedUpdate(context);
            }
            if (call->Phase==1 && lateBindings.Length!=0)
                InvokeLateUpdates(call,time,rows,writable,mask,book,ref i);
        }
        catch (Exception error)
        {
            call->Journal.Failure((uint)i,phase,error);
            throw;
        }
    }

    [MethodImpl(MethodImplOptions.AggressiveOptimization)]
    private void RunCallbacks(Native.Call* call)
    {
        var before = measure ? GC.GetAllocatedBytesForCurrentThread() : 0;
        var time = new FixedTime(call->Tick, call->Seconds, call->Delta);
        InvokeBehaviours(call,time);
        if (call->Phase == 1)
        {
            if (scope.Physics is { } physics)
            {
                physics.Advance(call);
                physics.Notify(call,scope,time);
            }
            if (ui!=null) DrawUI(call);
            if (measure) AllocatedBytes += GC.GetAllocatedBytesForCurrentThread() - before;
        }
    }
}
