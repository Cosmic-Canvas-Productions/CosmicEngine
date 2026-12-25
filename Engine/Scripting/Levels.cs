using System.Runtime.InteropServices;
using System.Security.Cryptography;

namespace Cosmic;

/// <summary>When to construct a solver for a runtime scene change.</summary>
public enum LevelPhysics
{
    /// <summary>
    /// Build authored bodies on the loader. If OnStart changes the solver
    /// configuration, body set or poses, rebuild on the owner before OnReady.
    /// </summary>
    Prepare,
    /// <summary>Let OnStart finish before constructing any physics state.</summary>
    AtStartup,
    /// <summary>
    /// Reject changes that would require solver construction on the owner.
    /// A world without any bodies can still activate without physics.
    /// </summary>
    RequirePrepared
}

/// <summary>How the incoming level obtained its live physics world.</summary>
public enum LevelSolver { None, Prepared, Rebuilt, Started }

/// <summary>
/// A per-load budget while the previous world can still be running.
/// Graphs and native script tables limit simultaneous requested bytes.
/// Document and actor charges include shared data conservatively.
/// SharedAssetBytes covers shared geometry, pixels and the accounted
/// rig, motion and decoded sound payloads once. Per-pose buffers,
/// physics, thread stacks and graphics allocations have separate lifetimes.
/// </summary>
public sealed record LevelBudget
{
    internal static readonly LevelBudget Default = new();
    public int InputBytes { get; init; } = Project.MaximumSceneBytes;
    public ulong ParserBytes { get; init; } = 384ul<<20;
    public ulong DocumentBytes { get; init; } = 256ul<<20;
    public ulong GraphBytes { get; init; } = 128ul<<20;
    public ulong ReserveBytes { get; init; } = 256ul<<20;
    public ulong ScriptBytes { get; init; } = 256ul<<20;
    public ulong SharedAssetBytes { get; init; } = ulong.MaxValue;
    /// <summary>Maximum declared value bytes in the provisional game state copy.</summary>
    public uint GameStateBytes { get; init; } = GameStateLimitsAttribute.TotalCeiling;
    public uint Objects { get; init; } = 262144;
    public LevelPhysics Physics { get; init; } = LevelPhysics.Prepare;
    // Explicit limits for a second solver while the original still runs.
    // These preflight checks cover the named resources individually.
    public uint PreparedBodies { get; init; } = 65536;
    public uint PreparedWorkers { get; init; } = uint.MaxValue;
    public uint PreparedScratchBytes { get; init; } = uint.MaxValue;
}

/// <summary>Measured usage for one incoming world, including dormant copies.</summary>
[StructLayout(LayoutKind.Sequential)]
public readonly record struct LevelUsage(
    ulong InputBytes, ulong ParserPeak, ulong DocumentBytes, ulong GraphBytes, ulong GraphPeak,
    ulong ReserveBytes, ulong IndexBytes, ulong ScriptPeak, ulong SharedAssetBytes,
    uint Authored, uint Objects, uint Bodies, uint Instances);

/// <summary>
/// A returned result always means the new generation is live. Cleanup
/// failures from the previous world cannot roll back that publication.
/// </summary>
public readonly record struct LevelActivation(Revision Revision,Exception? PreviousCleanup)
{
    public LevelSolver Solver { get; init; }
}

internal sealed class LevelHandle : SceneFileHandle
{
    internal LevelHandle() : base(0) { }
    internal void Attach(nint value) => SetHandle(value);
    // Retain only the native solver handle. Script instances, observations
    // and shared managed state end on the owner thread during OnStop.
    // Until the incoming solver is installed, abandoning a level must
    // also close that solver. The activation P/Invoke pins this handle
    // across the transfer, even if a different thread calls Dispose.
    private PhysicsHandle? prepared;
    internal void Hold(PhysicsHandle physics) => prepared=physics;
    internal void ReleaseIncoming() => prepared=null;
    private PhysicsHandle? retired;
    internal void Retain(PhysicsHandle physics) => retired=physics;
    protected override bool ReleaseHandle()
    {
        prepared?.Dispose();
        prepared=null;
        retired?.Dispose();
        retired=null;
        Native.cosmic_level_close(handle);
        return true;
    }
}

internal static unsafe partial class Native
{
    [StructLayout(LayoutKind.Sequential)]
    internal readonly record struct LevelLimits(
        ulong InputBytes, ulong ParserBytes, ulong DocumentBytes, ulong GraphBytes,
        ulong ReserveBytes, ulong ScriptBytes, ulong SharedAssetBytes, uint Objects, uint Flags);

    [StructLayout(LayoutKind.Sequential)]
    internal struct LevelInputs
    {
        public ulong Generation;
        public Row* Rows;
        public RowVisibility* Visibility;
        public Binding* Bindings;
        public Field* Fields;
        public InitialBody* Bodies;
        public ScenePhysics* Physics;
        public SpawnTable Spawns;
        public uint RowCount, BindingCount, FieldCount, BodyCount, TrackedRows, Reserved;
    }
    [LibraryImport(Library)] internal static partial int cosmic_level_inputs(LevelHandle load, out LevelInputs result);

    [LibraryImport(Library)] internal static partial int cosmic_require_game_view(RuntimeHandle owner, Revision stamp);
    [LibraryImport(Library)] internal static partial int cosmic_level_begin(RuntimeHandle owner, Revision stamp,
        in LevelLimits limits, out nint result);
    [LibraryImport(Library)] internal static partial int cosmic_level_prepare(LevelHandle load, byte* data,
        uint size, ScriptRule* schema, uint count, PoolRule* pools, uint poolCount, out LevelUsage usage);
    [LibraryImport(Library)] internal static partial void cosmic_level_cancel(LevelHandle load);
    [LibraryImport(Library)] internal static partial int cosmic_level_activate(RuntimeHandle owner, Revision stamp,
        LevelHandle load, delegate* unmanaged[Cdecl]<nint,Call*,int> dispatch, nint context, out uint previousFailed);
    [LibraryImport(Library)] internal static partial void cosmic_level_close(nint load);
}

/// <summary>
/// Prepare away from the simulation thread. Activate at most once in the
/// original play generation. After activation this handle retains the
/// previous world's native storage. DisposeAsync releases it on a worker.
/// </summary>
public sealed class PreparedLevel : IDisposable, IAsyncDisposable
{
    internal LevelHandle Handle { get; }
    private Dispatcher? candidate;
    public Revision Origin { get; }
    public LevelUsage Usage { get; }
    public bool HasPreparedPhysics { get; }

    internal PreparedLevel(LevelHandle handle,Dispatcher next,Revision origin,LevelUsage usage)
    {
        Handle=handle;
        candidate=next;
        Origin=origin;
        Usage=usage;
        HasPreparedPhysics=next.HasPreparedPhysics;
    }

    internal Dispatcher Claim() => Interlocked.Exchange(ref candidate,null) ??
        throw new InvalidOperationException("The level was already used or discarded");

    public void Dispose()
    {
        Interlocked.Exchange(ref candidate,null);
        Handle.Dispose();
    }

    public ValueTask DisposeAsync()
    {
        Interlocked.Exchange(ref candidate,null);
        return Handle.IsClosed ? default : new ValueTask(Task.Run(Handle.Dispose));
    }
}

internal sealed unsafe partial class Dispatcher
{
    // Type metadata and cached field accessors belong to this set of
    // scripts. Only the owning Project can use an accessor. A worker
    // borrows immutable schema information and creates separate watch
    // slots. No reflection loading, constructors or behaviour calls.
    private Dispatcher(Dispatcher source)
    {
        measure=source.measure;
        ReplayModule=source.ReplayModule;
        hasReadyHandlers=source.hasReadyHandlers;
        hasPhysicsHandlers=source.hasPhysicsHandlers;
        hasLateUpdates=source.hasLateUpdates;
        hasAnimationTypes=source.hasAnimationTypes;
        hasUiTypes=source.hasUiTypes;
        AnimationTypes=source.AnimationTypes;
        scope.Character=source.scope.Character;
        scope.DataFiles=source.scope.DataFiles;
        soundEngine=source.soundEngine;
        soundRequirements=source.soundRequirements;
        HasAssembly=source.HasAssembly;
        migrations=source.migrations;
        HasLevelState=source.HasLevelState;
        ScriptTypes=source.ScriptTypes;
        Actions=source.Actions;
        PoolRules=source.PoolRules;
        localControllers=source.localControllers;
        transientWhenPooled=source.transientWhenPooled;
        exposed=source.exposed;
        hasAssetSettings=source.hasAssetSettings;
        descriptors=source.descriptors;
        formerFields=source.formerFields;
        formerCount=source.formerCount;
        saveGroups=source.saveGroups;
        gameLayout=source.gameLayout;
        types.EnsureCapacity(source.types.Count);
        foreach (var (id,registration) in source.types)
        {
            if (registration.Observed is { } original)
            {
                var group=new Group(original.Fields);
                (watched ??= []).Add(group);
                types.Add(id,registration with { Observed=group });
            }
            else types.Add(id,registration);
        }
    }

    internal Dispatcher ForLevel() => new(this);

    // Preflight a detached native candidate. This is the only method that
    // sees its borrowed arrays. It returns with no pointers into the level.
    private ulong preparedGeneration;
    private bool requirePrepared;
    internal bool HasPreparedPhysics => scope.Physics?.Prepared==true;
    internal LevelSolver ActiveSolver => scope.Physics?.Activation ?? LevelSolver.None;
    internal void PrepareLevel(LevelHandle handle,in LevelUsage usage,LevelBudget budget,CancellationToken cancel)
    {
        if (scope.Character!=null)
        {
            fixed (ulong* scripts=AnimationTypes)
                Native.Check(Native.cosmic_level_character(handle,scripts,(uint)AnimationTypes.Length));
            cancel.ThrowIfCancellationRequested();
        }
        Native.Check(Native.cosmic_level_inputs(handle,out var input));
        try
        {
            if (input.Generation==0 || input.Reserved!=0 || input.RowCount>usage.Objects ||
                input.TrackedRows>input.RowCount || input.BodyCount!=usage.Bodies ||
                input.Spawns.Count!=usage.Instances ||
                (input.RowCount!=0 && (input.Rows==null || input.Visibility==null)) ||
                (input.BindingCount!=0 && input.Bindings==null))
                throw new InvalidOperationException("Invalid level inputs");
            var updates=new Native.RowUpdates { Rows=input.TrackedRows };
            var call=new Native.Call
            {
                Version=Native.Version, Generation=input.Generation, Delta=1d/120,
                Rows=input.Rows, RowCount=input.RowCount, Visibility=input.Visibility,
                Bindings=input.Bindings, BindingCount=input.BindingCount,
                Fields=input.Fields, FieldCount=input.FieldCount, Physics=input.Physics,
                Bodies=input.Bodies, BodyCount=input.BodyCount,
                Spawns=input.Spawns.Count==0 ? null : &input.Spawns,
                Updates=input.TrackedRows==0 ? null : &updates
            };
            uint binding=uint.MaxValue;
            cancel.ThrowIfCancellationRequested();
            PrepareBindings(&call,ref binding);
            PrepareConstructors(in input,cancel);
            cancel.ThrowIfCancellationRequested();
            requirePrepared=budget.Physics==LevelPhysics.RequirePrepared;
            if (budget.Physics!=LevelPhysics.AtStartup && scope.Physics is { } physics)
            {
                if (input.BodyCount>budget.PreparedBodies || physics.Settings.Workers>budget.PreparedWorkers ||
                    physics.Settings.ScratchBytes>budget.PreparedScratchBytes)
                    throw new InvalidOperationException("Authored physics exceeds the prepared level budget");
                physics.Prepare(&call,scope.Spawns,handle,cancel);
                cancel.ThrowIfCancellationRequested();
            }
            scope.Spawns?.Track(&call);
            LevelCode.Prepare(scope);
            cancel.ThrowIfCancellationRequested();
            preparedGeneration=input.Generation;
        }
        finally { GC.KeepAlive(handle); }
    }

    // Exactly one dispatcher can stop during activation. Retain its solver
    // on either rejection or publication. Both borrow the target only here.
    internal void RetireInto(LevelHandle? target) => scope.Retirement=target;
}

public sealed partial class Project
{
    // Nothing here borrows the Project, the old world's rows or an open
    // file across activation. The schema survives a concurrent Stop.
    private sealed class LevelRequest(LevelHandle handle, Revision expected, LevelBudget budget, Dispatcher template)
    {
        private Dispatcher? definitions=template;

        public async Task<PreparedLevel> Read(string path,string? digest,CancellationToken cancel)
        {
            try
            {
                cancel.ThrowIfCancellationRequested();
                if (digest!=null && (File.GetAttributes(path)&(FileAttributes.ReparsePoint|FileAttributes.Directory))!=0)
                    throw new IOException("Choose a regular scene copy");
                byte[] bytes;
                using (var stream=new FileStream(path,FileMode.Open,FileAccess.Read,FileShare.Read|FileShare.Delete,
                                                       1,FileOptions.Asynchronous|FileOptions.SequentialScan))
                {
                    long size=stream.Length;
                    if (size<1 || size>budget.InputBytes) throw new InvalidDataException("Level file exceeds input limits");
                    bytes=GC.AllocateUninitializedArray<byte>((int)size);
                    await stream.ReadExactlyAsync(bytes,cancel).ConfigureAwait(false);
                    if (stream.Length!=size) throw new IOException("Level file changed during loading");
                }
                // Authenticate the same immutable byte snapshot passed to the parser.
                if (digest!=null && !string.Equals(Convert.ToHexString(SHA256.HashData(bytes)),digest,
                                                    StringComparison.OrdinalIgnoreCase))
                    throw new IOException("The scene copy changed on disk");
                return Prepare(bytes,cancel);
            }
            catch { handle.Dispose(); throw; }
        }

        public unsafe PreparedLevel Prepare(ReadOnlySpan<byte> bytes,CancellationToken cancel)
        {
            try
            {
                cancel.ThrowIfCancellationRequested();
                if (bytes.IsEmpty || bytes.Length>budget.InputBytes) throw new InvalidDataException("Level exceeds input limits");
                var next=definitions!.ForLevel();
                definitions=null;
                var schema=next.DescribeRules();
                using var registration=cancel.UnsafeRegister(
                    static value => Native.cosmic_level_cancel((LevelHandle)value!),handle);
                LevelUsage usage;
                fixed (byte* data=bytes)
                fixed (Native.ScriptRule* rules=schema)
                fixed (Native.PoolRule* pools=next.PoolRules)
                {
                    int result=Native.cosmic_level_prepare(handle,data,(uint)bytes.Length,rules,(uint)schema.Length,
                        pools,(uint)next.PoolRules.Length,out usage);
                    cancel.ThrowIfCancellationRequested();
                    Native.Check(result);
                }
                if (next.SoundBytes!=0)
                    usage=usage with { SharedAssetBytes=checked(usage.SharedAssetBytes+next.SoundBytes) };
                next.PrepareLevel(handle,in usage,budget,cancel);
                return new(handle,next,expected,usage);
            }
            catch { handle.Dispose(); throw; }
        }

        public void Close() => handle.Dispose();
    }

    private LevelRequest BeginLevel(Revision expected,LevelBudget? options,CancellationToken cancel)
    {
        lock (ScriptGate) return BeginLevelLocked(expected,options,cancel);
    }

    private static void ValidateBudget(LevelBudget budget)
    {
        if (budget.InputBytes is <1 or >MaximumSceneBytes || budget.Objects is 0 or >262144)
            throw new ArgumentOutOfRangeException(nameof(budget),"Invalid input or object limit");
        if ((uint)budget.Physics>(uint)LevelPhysics.RequirePrepared || budget.PreparedBodies>65536)
            throw new ArgumentOutOfRangeException(nameof(budget),"Invalid level physics limits");
    }

    private LevelRequest BeginLevelLocked(Revision expected,LevelBudget? options,CancellationToken cancel,
                                         bool initial=false,bool registered=false)
    {
        cancel.ThrowIfCancellationRequested();
        if (journey is { Waiting:true }) throw new InvalidOperationException("A game level is already entering");
        var budget=options ?? LevelBudget.Default;
        ValidateBudget(budget);
        if (dispatcher.GameStateBytes>budget.GameStateBytes)
            throw new InvalidOperationException("Game values exceed the incoming level budget");
        ulong sounds=dispatcher.SoundBytes;
        if (sounds>budget.SharedAssetBytes)
            throw new InvalidOperationException("Decoded sounds exceed the shared assets budget");
        var limits=new Native.LevelLimits((ulong)budget.InputBytes,budget.ParserBytes,budget.DocumentBytes,
            budget.GraphBytes,budget.ReserveBytes,budget.ScriptBytes,budget.SharedAssetBytes-sounds,budget.Objects,
            (library==null ? 0u : 1u)|(initial ? 2u : 0u));
        if (!registered && !initial && (dispatcher.RequestsActive || dispatcher.CaptureOnStop.HasValue))
            throw new InvalidOperationException("A checkpoint writer cannot enter an unregistered level");
        var handle=new LevelHandle();
        var request=new LevelRequest(handle,expected,budget,dispatcher);
        Native.Check(Native.cosmic_level_begin(owner,expected,in limits,out var value));
        handle.Attach(value);
        return request;
    }

    /// <summary>
    /// Begin on the current revision, then read a trusted scene file and
    /// prepare its simulation on a worker. No behaviour runs during loading.
    /// The caller can continue advancing the current world.
    /// </summary>
    public Task<PreparedLevel> PrepareLevelAsync(Revision expected,string file,LevelBudget? budget=null,
                                                 CancellationToken cancellation=default) =>
        PrepareLevelFileAsync(expected,file,null,budget,cancellation);

    internal Task<PreparedLevel> PrepareLevelFileAsync(Revision expected,string file,string? digest,
                                                       LevelBudget? budget,CancellationToken cancellation)
    {
        ArgumentException.ThrowIfNullOrWhiteSpace(file);
        string path=Path.GetFullPath(file);
        var request=BeginLevel(expected,budget,cancellation);
        // Always run the delegate, even after cancellation, to close the
        // detached native request deterministically.
        try { return Task.Run(() => request.Read(path,digest,cancellation)); }
        catch { request.Close(); throw; }
    }

    /// <summary>Prepare from trusted UTF-8 bytes synchronously on the calling thread.</summary>
    public PreparedLevel PrepareLevel(Revision expected,ReadOnlySpan<byte> bytes,LevelBudget? budget=null,
                                      CancellationToken cancellation=default) =>
        BeginLevel(expected,budget,cancellation).Prepare(bytes,cancellation);

    /// <summary>
    /// Use the current stamp, even if ticks have passed during loading.
    /// The incoming world's startup runs before the previous world's
    /// shutdown. A rejected startup leaves the previous simulation alive.
    /// Script statics and external side effects are outside this guarantee.
    /// Stop returns to the original editable scene.
    /// </summary>
    public LevelActivation ActivateLevel(Revision expected,PreparedLevel prepared)
    {
        ArgumentNullException.ThrowIfNull(prepared);
        lock (ScriptGate)
        {
            if (journey is { Waiting:true }) throw new InvalidOperationException("A game level is already entering");
            if (dispatcher.RequestsActive || dispatcher.CaptureOnStop.HasValue)
                throw new InvalidOperationException("A checkpoint writer cannot enter an unregistered level");
            var next=journey?.External();
            var activation=ActivateLevelLocked(expected,prepared,next);
            previousCallbackBytes=0;
            if (next!=null) journey!.Replace(next,activation.Revision);
            return activation;
        }
    }

    private unsafe LevelActivation ActivateLevelLocked(Revision expected,PreparedLevel prepared,LevelActions? controls,
        SaveSnapshot? restore=null)
    {
        var state=State;
        if (state.Playing==(restore!=null) || expected!=state.Revision || expected.Generation!=prepared.Origin.Generation ||
            expected.Edit!=prepared.Origin.Edit)
            throw new InvalidOperationException("Stale level or scene revision");
        var previous=dispatcher;
        var next=prepared.Claim();
        next.ReplaySeed=previous.ReplaySeed;
        next.Window=previous.Window;
        next.UseLevels(controls);
        next.RestoreOnStart=restore;
        if (restore==null && controls is { Current: not LevelLibrary.External })
            next.ContinueGame(previous);
        var provisional=GCHandle.Alloc(next,GCHandleType.Weak);
        try
        {
            next.BeginTransfer(previous,restore!=null);
            previous.RetireInto(prepared.Handle);
            next.RetireInto(prepared.Handle);
            int result=Native.cosmic_level_activate(owner,expected,prepared.Handle,&Dispatcher.Dispatch,
                GCHandle.ToIntPtr(provisional),out uint previousFailed);
            if (result!=0) next.Check(result);
            // No allocation or user code between native publication
            // and installing the matching dispatcher and handle.
            owner.Adopt(ref provisional);
            previousCallbackBytes+=previous.AllocatedBytes;
            dispatcher=next;
            Exception? cleanup=null;
            try { previous.Check((int)previousFailed,"The previous level failed during shutdown"); }
            catch (Exception error) { cleanup=error; }
            return new(State.Revision,cleanup) { Solver=next.ActiveSolver };
        }
        finally
        {
            next.EndTransfer(previous);
            next.RestoreOnStart=null;
            previous.RetireInto(null);
            next.RetireInto(null);
            provisional.Free();
            GC.KeepAlive(previous);
            GC.KeepAlive(next);
        }
    }
}
