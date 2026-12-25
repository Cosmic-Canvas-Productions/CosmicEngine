using System.Numerics;
using System.Reflection;
using System.Runtime.CompilerServices;
using System.Runtime.InteropServices;
using Solver = Cosmic.PhysicsNative;

namespace Cosmic;

// Exactly one owner per play. No script receives a native world or body
// pointer. A slot retains the managed registration order across the native
// solver's stable-ID sort. The host serializes reads with script dispatch.
internal sealed unsafe partial class PhysicsWorld(object identity, PhysicsSettings? saved) : IDisposable
{
    private readonly record struct Registration(uint Binding, ulong Id, BodyDefinition Definition);
    private struct Slot
    {
        public uint Row, Binding;
        public BodyMotion Motion;
        public BodyFlags Flags;
        public int Guard;
        public bool Pooled,Driven;
    }
    private struct Guard
    {
        public uint Row, Binding;
        public Matrix4x4 Published;
    }

    // The first physics tick must not pay the JIT cost of crossing these
    // dispatch boundaries. Prepare the entry points once, without simulating
    // a frame or invoking game code. Games without physics skip this work.
    static PhysicsWorld()
    {
        if (!RuntimeFeature.IsDynamicCodeCompiled) return;
        const BindingFlags flags=BindingFlags.Instance | BindingFlags.NonPublic;
        RuntimeHelpers.PrepareMethod(typeof(PhysicsWorld).GetMethod(nameof(Advance),flags)!.MethodHandle);
        RuntimeHelpers.PrepareMethod(typeof(PhysicsWorld).GetMethod(nameof(Notify),flags)!.MethodHandle);
        RuntimeHelpers.PrepareMethod(typeof(PhysicsWorld).GetMethod(nameof(ValidateRoots),flags)!.MethodHandle);
    }

    private PhysicsHandle world = new();
    private SpawnBook? population;
    private LevelHandle? reservation;
    internal bool Prepared => reservation!=null;
    internal LevelSolver Activation { get; private set; }
    private readonly bool sceneOwned = saved.HasValue;
    private PhysicsSettings settings = saved ?? new();
    internal PhysicsSettings Settings => settings;
    private bool configured;
    private readonly Dictionary<ulong,int> byId = new(ObjectIdComparer.Instance);
    private List<Registration>? pending = [];
    private List<Registration>? registered;
    private Slot[] slots = [];
    private BodyPose[] poses = [];
    private uint[] updated = [];
    private uint trackedRows,trackingMode;
    private int[]? guardByRow;
    private Guard[] guards = [];
    private int guardCount;
    private Contact[] contacts = [];
    private Solver.Command[] commands = [];
    private uint[] issuers = [];
    private int commandCount;
    internal uint Queued => (uint)commandCount;
    private Solver.Frame frame;
    private float deltaSeconds;

    internal bool Open => pending==null && !world.IsInvalid && !world.IsClosed;
    internal PhysicsStats Stats => new(frame.Stamp.Tick,frame.Bodies,frame.Active,frame.Events,frame.ScratchPeak,
                                        frame.ScratchFallbacks,frame.BufferFallbacks)
    { Suspended=frame.Suspended, MembershipChanges=frame.MembershipChanges };
    internal ReadOnlySpan<BodyPose> Poses => poses;
    internal ReadOnlySpan<Contact> Contacts => contacts.AsSpan(0,(int)frame.Events);
    public void Dispose() => world.Dispose();

    internal void Close(LevelHandle? retirement)
    {
        if (reservation!=null) return; // still owned by the level
        if (retirement==null || !Open) Dispose();
        else retirement.Retain(world);
    }

    internal void Configure(PhysicsSettings options)
    {
        if (sceneOwned)
            throw new InvalidOperationException("The scene supplies physics settings. Remove them or skip Configure in OnStart");
        if (configured) throw new InvalidOperationException("Set physics settings only once per play");
        if (options.MaxCommands is < 1 or > PhysicsLimits.Commands)
            throw new ArgumentOutOfRangeException(nameof(options),"MaxCommands must be between 1 and 524288");
        if (options.MaxContactEvents is < 1 or > PhysicsLimits.ContactEvents)
            throw new ArgumentOutOfRangeException(nameof(options),"MaxContactEvents must be between 1 and 1048576");
        configured = true;
        settings = options;
    }

    internal BodyHandle Register(uint binding, ulong id, BodyDefinition definition)
    {
        if (pending==null) throw new InvalidOperationException("Physics registration has ended");
        if (pending.Count>=PhysicsLimits.Bodies)
            throw new PhysicsCapacityException("Physics body limit reached. The 65536 slots include reserved and suspended bodies.",
                new(PhysicsBudget.Bodies,0,PhysicsLimits.Bodies,(uint)pending.Count+1),id);
        int slot = pending.Count;
        if (!byId.TryAdd(id,slot)) throw new InvalidOperationException("An object can have only one physics body");
        pending.Add(new(binding,id,definition));
        return new(identity,slot,id);
    }

    // Register the authored part first so that every OnStart sees the
    // same occupancy. A script can add a body to a different object or
    // configure the single shared solver. Poses are available in OnReady.
    internal void RegisterAuthored(Native.Call* call)
    {
        int count=checked((int)call->BodyCount);
        pending!.EnsureCapacity(count);
        byId.EnsureCapacity(count);
        ulong previous=0;
        for (int i=0; i<count; ++i)
        {
            ref readonly var initial=ref call->Bodies[i];
            uint row=initial.Row;
            if (initial.Reserved!=0 || row>=call->RowCount || row>=Native.BodySource ||
                call->Rows[row].Id<=previous)
                throw new InvalidOperationException("Invalid or unordered authored body");
            previous=call->Rows[row].Id;
            Register(Native.BodySource|row,previous,initial.Settings.Read());
        }
    }

    internal bool FindAuthored(ulong id, out BodyDefinition definition)
    {
        if (pending!=null && byId.TryGetValue(id,out int slot))
        {
            var item=pending[slot];
            if ((item.Binding&Native.BodySource)!=0)
            {
                definition=item.Definition;
                return true;
            }
        }
        definition=default;
        return false;
    }

    internal bool Find(ulong id,out BodyHandle body,bool registration=false)
    {
        if (byId.TryGetValue(id,out int slot))
        {
            // A component may cache its own registration in OnReady. A
            // gameplay lookup always expires with the current activation.
            ulong serial=0;
            if (!registration && (uint)slot<slots.Length && slots[slot].Pooled)
            {
                serial=population!.Current((int)slots[slot].Row).Serial;
                if (serial==0) { body=default; return false; }
            }
            body = new(identity,slot,id,serial);
            return true;
        }
        body = default;
        return false;
    }

    [MethodImpl(MethodImplOptions.AggressiveInlining)]
    private int Resolve(BodyHandle body)
    {
        if (!ReferenceEquals(identity,body.Identity) || (uint)body.Index >= poses.Length ||
            poses[body.Index].ObjectId != body.ObjectId ||
            body.Activation!=0 && population!.Current((int)slots[body.Index].Row).Serial!=body.Activation)
            throw new InvalidOperationException("Empty or expired physics body handle");
        return body.Index;
    }

    internal BodyPose Pose(BodyHandle body) => poses[Resolve(body)];
    internal bool IsDriven(BodyHandle body) => slots[Resolve(body)].Driven;
    internal BodyMotion RegisteredMotion(BodyHandle body) => slots[Resolve(body)].Motion;
    internal BodyDefinition Definition(BodyHandle body) => registered![Resolve(body)].Definition;

    // A rigid pose must round-trip through a unit quaternion. Decomposing
    // and dropping scale would silently change the visual or its collider.
    internal static Quaternion Orientation(in Matrix4x4 local)
    {
        var rotation = Quaternion.Normalize(Quaternion.CreateFromRotationMatrix(local));
        var matrix = Matrix4x4.CreateFromQuaternion(rotation);
        matrix.Translation = local.Translation;
        var error = matrix-local;
        var values = MemoryMarshal.CreateReadOnlySpan(ref error.M11,16);
        foreach (float value in values)
            if (!(MathF.Abs(value)<=0.00001f))
                throw new InvalidOperationException("A physics root needs a finite rigid pose. Scale the child mesh");
        return rotation;
    }

    // The prospective solver is never visible to OnStart. Pending
    // registrations remain authoritative until every owner has started.
    // The only game callback after adoption at tick zero is OnReady.
    internal void Prepare(Native.Call* call,SpawnBook? spawns,LevelHandle level,CancellationToken cancel)
    {
        uint binding=uint.MaxValue;
        try
        {
            Build(call,spawns,ref binding,cancel);
            level.Hold(world);
            reservation=level;
        }
        catch
        {
            world.Dispose();
            throw;
        }
    }

    internal bool Matches(Native.Call* call,ref uint binding)
    {
        if (configured || restored!=null || pending?.Count!=slots.Length) return false;
        // Body definitions cannot be replaced. Scripts may add bodies
        // or move their own root in OnStart. Read guards only for
        // scripted roots and preserve even signed zero in the input.
        for (int i=0;i<guardCount;++i)
        {
            ref var guard=ref guards[i];
            if (guard.Row>=call->RowCount) throw new InvalidOperationException("Stale prepared physics row");
            var before=MemoryMarshal.AsBytes(MemoryMarshal.CreateReadOnlySpan(ref guard.Published,1));
            var after=MemoryMarshal.AsBytes(MemoryMarshal.CreateReadOnlySpan(ref call->Rows[guard.Row].Local,1));
            if (!before.SequenceEqual(after))
            {
                binding=guard.Binding;
                return false;
            }
        }
        return true;
    }

    internal void Start(Native.Call* call,SpawnBook? spawns,bool requirePrepared)
    {
        uint binding=uint.MaxValue;
        try
        {
            if (reservation is { } level && Matches(call,ref binding))
            {
                var offer=call->Updates;
                if ((offer==null)!=(trackedRows==0) ||
                    (offer!=null && (offer->Rows!=trackedRows || offer->Enabled!=0 || offer->Words!=null)))
                    throw new InvalidOperationException("Stale prepared physics tracking range");
                level.ReleaseIncoming();
                reservation=null;
                Activation=LevelSolver.Prepared;
            }
            else
            {
                if (requirePrepared)
                    throw new InvalidOperationException("OnStart requires a new physics world. The level requires prepared physics");
                bool replace=reservation!=null;
                if (replace)
                {
                    // Destroy the unused solver before allocating another.
                    // Never hold three complete solvers for a single change.
                    reservation!.ReleaseIncoming();
                    reservation=null;
                    world.Dispose();
                    world=new PhysicsHandle();
                }
                Build(call,spawns,ref binding,default);
                Activation=replace ? LevelSolver.Rebuilt : LevelSolver.Started;
            }
            // The immutable registration list also supplies live inspection,
            // including script-created bodies and currently parked pool slots.
            registered=pending;
            pending=null;
            restored=null;
            if (call->Updates!=null) call->Updates->Enabled=Native.TrackBodies;
        }
        catch (Exception error)
        {
            if (error is PhysicsException failure && byId.TryGetValue(failure.ObjectId,out int slot) &&
                (uint)slot<slots.Length) binding=slots[slot].Binding;
            call->Journal.Failure(binding,LogPhase.Physics,error);
            throw;
        }
    }

    private void Build(Native.Call* call,SpawnBook? spawns,ref uint binding,CancellationToken cancel)
    {
        if (pending is not { Count: > 0 })
            throw new InvalidOperationException("Physics settings require a body");
        cancel.ThrowIfCancellationRequested();
        guardCount=0;
        guardByRow=null;
        trackedRows=trackingMode=0;
        var updates = call->Updates;
        if (updates!=null)
        {
            if (updates->Rows==0 || updates->Rows>call->RowCount || updates->Enabled!=0 || updates->Words!=null)
                throw new InvalidOperationException("Invalid physics row range");
            trackedRows = updates->Rows;
            trackingMode = spawns==null ? Native.TrackBodies : Native.TrackPools;
        }
        Solver.Prepare();
        var options = new Solver.Settings
        {
            Version=Solver.Version, Workers=settings.Workers, Steps=settings.Substeps, Pairs=settings.MaxPairs,
            Constraints=settings.MaxConstraints, Events=settings.MaxContactEvents, Scratch=settings.ScratchBytes,
            Delta=(float)call->Delta, Gravity=settings.Gravity
        };
        deltaSeconds=options.Delta;
        using var pins=new Native.BodyPins(long.MaxValue);
        var definitions = new Solver.Body[pending.Count];
        population=spawns;
        var original=slots;
        slots = new Slot[definitions.Length];
        poses = new BodyPose[definitions.Length];
        for (int i=0; i<definitions.Length; ++i)
        {
            if ((i&255)==0) cancel.ThrowIfCancellationRequested();
            var item = pending[i];
            binding = item.Binding;
            // The native scene already enforces parentless authored
            // roots on import, creation, body edits and transform edits.
            uint row=binding&~Native.BodySource;
            if ((binding&Native.BodySource)==0)
            {
                if (binding>=call->BindingCount) throw new InvalidOperationException("Unknown body source");
                ref readonly var source = ref call->Bindings[binding];
                if (source.Parented!=0)
                    throw new InvalidOperationException("A physics body must be a scene root. Attach visuals below it");
                row=source.Row;
            }
            if (row>=call->RowCount || (trackedRows!=0 && row>=trackedRows) || call->Rows[row].Id!=item.Id)
                throw new InvalidOperationException("Body owner changed during startup");
            var local = call->Rows[row].Local;
            var definition = item.Definition;
            const BodyFlags restoreDriven=(BodyFlags)(1u<<24);
            if ((definition.Flags&restoreDriven)!=0) throw new InvalidOperationException("Reserved physics flag");
            bool driven=false;
            var reference=local;
            if (restored!=null && restored.TryGetValue(item.Id,out var saved))
            {
                var prior=saved.State;
                reference=saved.Reference;
                driven=prior.Driven;
                if (local!=prior.Transform) throw new InvalidOperationException("Another script moved a restored physics body");
                definition=definition with { LinearVelocity=prior.LinearVelocity,AngularVelocity=prior.AngularVelocity,
                    Flags=prior.Suspended ? definition.Flags|BodyFlags.StartSuspended : definition.Flags&~BodyFlags.StartSuspended };
            }
            // OnStart can only append to the prepared prefix. Suspend a pool
            // in solver storage without mutating its authored definition.
            bool pooled=i<original.Length ? original[i].Pooled : spawns?.SetBody(row,i,definition) ?? false;
            if (pooled) definition=definition with { Flags=definition.Flags|BodyFlags.StartSuspended,
                LinearVelocity=default,AngularVelocity=default };
            slots[i] = new Slot
            {
                Row=row, Binding=binding, Motion=definition.Motion, Flags=definition.Flags, Guard=-1, Pooled=pooled, Driven=driven
            };
            definitions[i] = new Solver.Body
            {
                ObjectId=item.Id, Motion=definition.Motion, Shape=definition.Shape.Kind, Flags=driven ? definition.Flags|restoreDriven : definition.Flags,
                Layer=definition.Layer, Mask=definition.Mask, Size=definition.Shape.Size, Position=local.Translation,
                Rotation=Orientation(in local), Linear=definition.LinearVelocity, Angular=definition.AngularVelocity,
                Mass=definition.Mass, Friction=definition.Friction, Restitution=definition.Restitution,
                LinearDamping=definition.LinearDamping, AngularDamping=definition.AngularDamping,
                GravityFactor=definition.GravityFactor,Geometry=pins.Pack(definition),
                ReferencePosition=reference.Translation,ReferenceRotation=Orientation(in reference)
            };
        }
        // A script can write only its own Local. Keep one ownership
        // guard per scripted body, including authored roots with a
        // script on them. Object references provide read-only world
        // matrices and do not give their owners a transform writer.
        guards = new Guard[Math.Min(definitions.Length,checked((int)call->BindingCount))];
        for (int i=0; i<call->BindingCount; ++i)
        {
            if ((i&255)==0) cancel.ThrowIfCancellationRequested();
            var row=call->Bindings[i].Row;
            if (row>=call->RowCount) throw new InvalidOperationException("Invalid body script row");
            if (!byId.TryGetValue(call->Rows[row].Id,out int owner)) continue;
            ref var slot=ref slots[owner];
            if (slot.Guard>=0) continue;
            slot.Guard=guardCount;
            guards[guardCount++]=new Guard
            {
                Row=row, Binding=slot.Binding, Published=call->Rows[row].Local
            };
        }
        if (trackingMode==Native.TrackPools && guardCount>=64 && guardCount*4>=trackedRows)
        {
            guardByRow=new int[trackedRows];
            for (int i=0;i<guardCount;++i) guardByRow[guards[i].Row]=i+1;
        }
        updated = new uint[definitions.Length];
        binding = uint.MaxValue;
        cancel.ThrowIfCancellationRequested();
        fixed (Solver.Body* bodies = definitions)
        {
            Solver.Check(Solver.cosmic_physics_open(&options,bodies,(uint)definitions.Length,out var handle,out frame));
            world.Adopt(handle);
        }
        if (world.IsClosed || world.IsInvalid || frame.Bodies!=poses.Length || frame.Stamp.World==0 || frame.Stamp.Tick!=0)
            throw new InvalidOperationException("Invalid physics initialization");
        cancel.ThrowIfCancellationRequested();
        commands = new Solver.Command[settings.MaxCommands];
        issuers = new uint[settings.MaxCommands];
        contacts = new Contact[settings.MaxContactEvents];
        fixed (BodyPose* output = poses)
            Solver.Check(Solver.cosmic_physics_poses(world,frame.Stamp,output,(uint)poses.Length));
        for (int i=0; i<poses.Length; ++i)
        {
            if (poses[i].ObjectId!=definitions[i].ObjectId)
                throw new InvalidOperationException("Physics initialization changed scene identity");
        }
    }

    private readonly record struct Handler(int Index, IAfterPhysics Listener);
    private Handler[] handlers = [];

    // Handlers are ordered by script binding. Keep a static mask for
    // sizeable pooled sets. Skip entire words of dormant listeners without
    // having to maintain another mutable list on every spawn and retirement.
    private ulong[]? listeners;

    internal void PrepareHandlers(Behaviour[] components,bool pooled)
    {
        List<Handler>? found = null;
        for (int i=0; i<components.Length; ++i)
            if (components[i] is IAfterPhysics handler) (found ??= []).Add(new(i,handler));
        if (found==null) return;
        handlers=found.ToArray();
        if (!pooled || handlers.Length<64 || handlers.Length<components.Length/16) return;
        listeners=new ulong[(components.Length+63)/64];
        foreach (ref readonly var handler in handlers.AsSpan())
            listeners[handler.Index>>6]|=1UL<<(handler.Index&63);
    }

    private struct LiveHandlers(ulong[] mask,SpawnBook spawns)
    {
        private int word,first;
        private ulong registered,remaining;

        // 'first' is the index of the lowest registered bit in the compact
        // handler array. Count preceding listeners, not preceding scripts.
        [MethodImpl(MethodImplOptions.AggressiveInlining)]
        public int Next()
        {
            while (remaining==0)
            {
                if (word==mask.Length) return int.MaxValue;
                first+=BitOperations.PopCount(registered);
                registered=mask[word];
                remaining=registered & spawns.ActiveWord(word++);
            }
            int bit=BitOperations.TrailingZeroCount(remaining);
            remaining&=remaining-1;
            return first+BitOperations.PopCount(registered & ((1UL<<bit)-1));
        }
    }

    [MethodImpl(MethodImplOptions.AggressiveOptimization)]
    internal void Notify(Native.Call* call, PlayScope shared, FixedTime time)
    {
        if (handlers.Length==0) return;
        var rows = new Span<Native.Row>(call->Rows,(int)call->RowCount);
        var book=shared.Spawns;
        var active=listeners==null ? default : new LiveHandlers(listeners,book!);
        for (int i=listeners==null ? 0 : active.Next(); i<handlers.Length; i=listeners==null ? i+1 : active.Next())
        {
            ref readonly var handler=ref handlers[i];
            if (listeners==null && book!=null && !book.Invoked(handler.Index)) continue;
            var row = call->Bindings[handler.Index].Row;
            try
            {
                var item = new ScriptContext(ref call->Rows[row],call->Visibility,row,call->Generation,time,
                    call->Move,shared,rows,call->Bindings[handler.Index].Script,in call->Journal,(uint)handler.Index,LogPhase.AfterPhysics);
                if (call->ProfileMode == ProfileMode.Scripts)
                {
                    var timer = new ScriptTimer();
                    try { handler.Listener.AfterPhysics(item); }
                    finally
                    {
                        timer.Record(ref *call->Metrics,item.ObjectId,call->Bindings[handler.Index].Script,
                                     LogPhase.AfterPhysics);
                    }
                }
                else handler.Listener.AfterPhysics(item);
            }
            catch (Exception error)
            {
                call->Journal.Failure((uint)handler.Index,LogPhase.AfterPhysics,error);
                throw;
            }
        }
        ValidateRoots(call);
    }

    private static bool Within(Vector3 value, float maximum) =>
        MathF.Abs(value.X)<=maximum && MathF.Abs(value.Y)<=maximum && MathF.Abs(value.Z)<=maximum;

    // Mirror body::speed so the offending script gets the error before
    // the command queue is submitted to the solver.
    internal static bool WithinSpeed(Vector3 value, float limit)
    {
        if (Within(value,limit*.5f)) return true;
        if (!Within(value,limit)) return false;
        double x=(double)value.X*value.X, y=(double)value.Y*value.Y, z=(double)value.Z*value.Z;
        if (x<y) (x,y)=(y,x);
        if (y<z) (y,z)=(z,y);
        if (x<y) (x,y)=(y,x);
        return z<=((double)limit*limit-x)-y;
    }

    internal void Queue(uint issuer, BodyHandle body, PhysicsOp op, Vector3 value,
                        Quaternion rotation = default,bool fromPool=false)
    {
        int index = Resolve(body);
        ref readonly var slot = ref slots[index];
        if (commandCount==commands.Length)
            throw new PhysicsCapacityException($"Physics command buffer full at tick {frame.Stamp.Tick+1}. "+
                $"Increase MaxCommands above {commands.Length} or issue fewer commands.",
                new(PhysicsBudget.Commands,frame.Stamp.Tick+1,(uint)commands.Length,(uint)commandCount+1),
                body.ObjectId,(uint)commandCount);
        if (op is PhysicsOp.Suspend or PhysicsOp.Resume)
        {
            if (slot.Pooled!=fromPool)
                throw new InvalidOperationException("A pool controls membership of its own physics bodies");
            if (!Within(value,100000) || rotation.LengthSquared() is not (>=0.999f and <=1.001f))
                throw new InvalidOperationException("Suspend and Resume require a valid position and unit rotation");
        }
        else if (op is PhysicsOp.KinematicTarget or PhysicsOp.DriveKinematic)
        {
            var required=op==PhysicsOp.DriveKinematic ? BodyMotion.Dynamic : BodyMotion.Kinematic;
            if (slot.Motion!=required || !Within(value,100000) ||
                rotation.LengthSquared() is not (>=0.999f and <=1.001f))
                throw new InvalidOperationException($"{op} requires a {required} body and a valid target pose");
        }
        else
        {
            if (slot.Motion!=BodyMotion.Dynamic)
                throw new InvalidOperationException("Only dynamic bodies accept forces, impulses or velocities");
            if ((slot.Flags & BodyFlags.LockRotation)!=0 &&
                op is PhysicsOp.Torque or PhysicsOp.AngularImpulse or PhysicsOp.AngularVelocity)
                throw new InvalidOperationException("This body's rotation is locked");
            if (op is PhysicsOp.ForceAt or PhysicsOp.ImpulseAt &&
                !Within(new Vector3(rotation.X,rotation.Y,rotation.Z),100000))
                throw new ArgumentOutOfRangeException("point","Invalid world application point");
            if (op switch
            {
                PhysicsOp.LinearVelocity => !WithinSpeed(value,1000),
                PhysicsOp.AngularVelocity => !WithinSpeed(value,200),
                _ => !Within(value,1e8f)
            })
                throw new ArgumentOutOfRangeException(nameof(value),"Invalid force, impulse or velocity");
        }
        issuers[commandCount] = issuer;
        commands[commandCount++] = new Solver.Command { Index=(uint)index, Op=op, Vector=value, Rotation=rotation };
    }

    internal void Raycast(ReadOnlySpan<PhysicsRay> rays, Span<PhysicsHit> output)
    {
        if (rays.Length>output.Length) throw new ArgumentException("Supply one hit per ray",nameof(output));
        fixed (PhysicsRay* input = rays)
        fixed (PhysicsHit* hits = output)
            Solver.Check(Solver.cosmic_physics_rays(world,frame.Stamp,input,(uint)rays.Length,hits,(uint)output.Length));
    }

    internal CapsuleResult TestMove(in CapsuleMove move)
    {
        CapsuleResult result;
        fixed (CapsuleMove* input=&move)
            Solver.Check(Solver.cosmic_physics_test_move(world,frame.Stamp,input,&result));
        return result;
    }

    internal CapsuleTrace TraceCapsule(in CapsuleMove first,Vector3 gravity,Span<CapsuleResult> path)
    {
        if (path.Length is <1 or >CapsuleTrace.Limit)
            throw new ArgumentOutOfRangeException(nameof(path),"Supply space for 1 to 240 steps");
        if (!WithinSpeed(gravity,1000))
            throw new ArgumentOutOfRangeException(nameof(gravity),"Gravity must be within 1000 m/s²");
        // Even a later step can fail, e.g. on reaching a dense group of
        // obstacles or the edge of the world. Publish only a complete path.
        Span<CapsuleResult> results=stackalloc CapsuleResult[path.Length];
        int peak=0,landed=0;
        bool airborne=false;
        var velocity=first.Velocity;
        var at=first.Position;
        var up=Vector3.Normalize(first.Up);
        float highest=0;
        for (int i=0;i<results.Length;++i)
        {
            var move=first.WithMotion(at,velocity);
            ref var result=ref results[i];
            result=TestMove(in move);
            at=result.Position;
            // A resting contact can push a capsule up by a fraction of a
            // micrometre. Keep the start as the peak for that correction.
            float height=Vector3.Dot(at-first.Position,up);
            float vertical=Vector3.Dot(velocity,up);
            if (height>highest && height>1e-6f) { peak=i+1; highest=height; }
            bool supported=result.Grounded && vertical<=0;
            if (airborne && supported && landed==0) landed=i+1;
            if (!supported) airborne=true;
            if (supported || result.Ceiling && vertical>0) velocity-=vertical*up;
            velocity+=gravity*deltaSeconds;
        }
        results.CopyTo(path);
        return new(results.Length,peak,landed);
    }

    internal ShapeHit QueryShape(in ShapeQuery query)
    {
        ShapeHit hit=default;
        QueryShapes(new ReadOnlySpan<ShapeQuery>(in query),new Span<ShapeHit>(ref hit));
        return hit;
    }

    internal void QueryShapes(ReadOnlySpan<ShapeQuery> queries, Span<ShapeHit> output)
    {
        if (queries.Length>output.Length) throw new ArgumentException("Supply one hit per query",nameof(output));
        fixed (ShapeQuery* input=queries)
        fixed (ShapeHit* hits=output)
            Solver.Check(Solver.cosmic_physics_query_shapes(world,frame.Stamp,input,(uint)queries.Length,
                                                          hits,(uint)output.Length));
    }

    internal ShapeResults QueryAll(in ShapeQuery query, Span<ShapeHit> output)
    {
        uint total;
        fixed (ShapeQuery* input=&query)
        fixed (ShapeHit* hits=output)
            Solver.Check(Solver.cosmic_physics_query_all(world,frame.Stamp,input,hits,(uint)output.Length,out total));
        return new(Math.Min(output.Length,(int)total),(int)total);
    }

    // Once physics starts it owns the local transform on each body.
    // Reject a competing write instead of silently discarding it.
    // Omit dormant pooled guards on sparse ticks. Every ordinary owner,
    // transitioning branch and live branch is in the script write mask
    // before gameplay code runs. Startup always checks every guard.
    [MethodImpl(MethodImplOptions.AggressiveOptimization)]
    internal void ValidateRoots(Native.Call* call)
    {
        if (guardByRow!=null && call->Phase==1)
        {
            var updates=call->Updates;
            if (updates==null || updates->Enabled!=Native.TrackPools || updates->Rows!=trackedRows ||
                updates->Words==null || trackedRows>call->RowCount)
                throw new InvalidOperationException("Invalid body guard tracking range");
            int words=checked((int)(trackedRows+63)>>6);
            for (int word=0;word<words;++word)
            {
                ulong mask=updates->Words[word];
                while (mask!=0)
                {
                    int row=word*64+BitOperations.TrailingZeroCount(mask);
                    int guard=guardByRow[row]-1;
                    if (guard>=0) CheckRoot(call,in guards[guard]);
                    mask&=mask-1;
                }
            }
        }
        else
            foreach (ref readonly var slot in guards.AsSpan(0,guardCount))
                CheckRoot(call,in slot);
    }

    [MethodImpl(MethodImplOptions.AggressiveInlining)]
    private static void CheckRoot(Native.Call* call,in Guard slot)
    {
        if (call->Rows[slot.Row].Local==slot.Published) return;
        var failure=new InvalidOperationException("Only physics can move a body after OnStart");
        call->Journal.Failure(slot.Binding,LogPhase.Physics,failure);
        throw failure;
    }

    [MethodImpl(MethodImplOptions.AggressiveOptimization)]
    internal void Advance(Native.Call* call)
    {
        ValidateRoots(call);
        try
        {
            var updates = call->Updates;
            if (updates==null ? trackedRows!=0 :
                trackedRows==0 || updates->Rows!=trackedRows || trackedRows>call->RowCount ||
                updates->Enabled!=trackingMode || updates->Words==null)
                throw new InvalidOperationException("Physics row range changed during play");
            var words = updates==null ? null : updates->Words;
            var previous = frame.Stamp;
            if (previous.Tick+1!=call->Tick)
                throw new InvalidOperationException("Physics lost synchronization with the simulation tick");
            uint count;
            fixed (Solver.Command* input = commands)
            fixed (BodyPose* output = poses)
            fixed (uint* changed = updated)
                Solver.Check(Solver.cosmic_physics_step_delta(world,previous,input,(uint)commandCount,
                    output,changed,(uint)poses.Length,out count,out frame));
            // A rejected native batch cannot advance controller ownership.
            foreach (ref readonly var command in commands.AsSpan(0,commandCount))
            {
                if (command.Op is PhysicsOp.DriveKinematic or PhysicsOp.RestoreDrive) slots[command.Index].Driven=true;
                else if (command.Op is PhysicsOp.Suspend or PhysicsOp.ReleaseDynamic) slots[command.Index].Driven=false;
            }
            commandCount = 0;
            if (frame.Stamp.World!=previous.World || frame.Stamp.Tick!=call->Tick ||
                frame.Bodies!=poses.Length || frame.Events>contacts.Length || count>updated.Length)
                throw new InvalidOperationException("Physics returned an inconsistent frame");
            if (frame.Events!=0)
            {
                fixed (Contact* events = contacts)
                    Solver.Check(Solver.cosmic_physics_contacts(world,frame.Stamp,events,(uint)contacts.Length));
            }

            // Publish sleep transitions and parked poses, including a
            // static or sleeping body changing membership without waking.
            foreach (uint i in updated.AsSpan(0,(int)count))
            {
                ref readonly var slot = ref slots[i];
                ref readonly var pose = ref poses[i];
                var matrix = Matrix4x4.CreateFromQuaternion(pose.Rotation);
                matrix.Translation = pose.Position;
                call->Rows[slot.Row].Local = matrix;
                // Body indices and script rows have distinct orders. Only
                // publish the row bound to this owner at startup.
                if (words!=null) words[slot.Row>>6] |= 1UL<<(int)(slot.Row&63);
                if (slot.Guard>=0) guards[slot.Guard].Published = matrix;
            }
        }
        catch (Exception error)
        {
            uint binding = uint.MaxValue;
            if (error is PhysicsException failure)
            {
                if (failure.Command<commandCount) binding = issuers[failure.Command];
                else if (byId.TryGetValue(failure.ObjectId,out int slot)) binding = slots[slot].Binding;
            }
            call->Journal.Failure(binding,LogPhase.Physics,error);
            throw;
        }
    }
}
