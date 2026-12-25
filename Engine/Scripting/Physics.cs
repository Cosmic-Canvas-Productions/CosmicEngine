using System.Numerics;
using System.Runtime.InteropServices;

namespace Cosmic;

// Per-play options. The engine supplies the tick duration and the active
// scene. A world exists only when a game registers at least one body.
public readonly record struct PhysicsSettings()
{
    public Vector3 Gravity { get; init; } = new(0,-9.81f,0);
    public uint Workers { get; init; } = 1;      // includes the calling thread
    public uint Substeps { get; init; } = 1;
    public uint MaxPairs { get; init; } = 4096;
    public uint MaxConstraints { get; init; } = 2048;
    public uint MaxContactEvents { get; init; } = 1024;
    public uint ScratchBytes { get; init; } = 4 << 20;
    public int MaxCommands { get; init; } = 4096;
}

public enum BodyMotion : uint { Static, Kinematic, Dynamic }

[Flags]
public enum BodyFlags : uint
{
    None=0, Sensor=1, Continuous=2, NeverSleep=4, LockRotation=8, StartSuspended=16
}

public enum ColliderKind : uint { Box=1, Sphere=2, Capsule=3, Compound=4, ConvexHull=5, TriangleMesh=6 }

public readonly partial record struct Collider
{
    private readonly Contents? data;
    internal uint Kind { get; }
    public ColliderKind Type => (ColliderKind)Kind;
    // Box half extents, sphere radius in X, or capsule radius in X
    // and half cylinder length in Y. Unused dimensions are zero.
    public Vector3 Size { get; }
    private Collider(uint kind, Vector3 size) { Kind = kind; Size = size; }

    public static Collider Box(Vector3 halfExtents) => new(1,halfExtents);
    public static Collider Sphere(float radius) => new(2,new Vector3(radius,0,0));
    // The local Y axis joins the centres of the two hemispheres.
    public static Collider Capsule(float radius, float halfCylinderLength) =>
        new(3,new Vector3(radius,halfCylinderLength,0));
}

// All dimensions are in metres. The rigid root supplies the centre and
// orientation. Place any visual scale on a child mesh.
public readonly partial record struct BodyDefinition
{
    private JointSet? Constraints { get; init; }
    public Collider Shape { get; init; }
    public BodyMotion Motion { get; }
    public float Mass { get; }
    public BodyFlags Flags { get; init; }
    public uint Layer { get; init; }
    public uint Mask { get; init; } = 255;
    public float Friction { get; init; } = 0.5f;
    public float Restitution { get; init; }
    public float LinearDamping { get; init; } = 0.05f;
    public float AngularDamping { get; init; } = 0.05f;
    public float GravityFactor { get; init; } = 1;
    public Vector3 LinearVelocity { get; init; }
    public Vector3 AngularVelocity { get; init; }

    private BodyDefinition(Collider shape, BodyMotion motion, float mass)
    {
        Shape = shape;
        Motion = motion;
        Mass = mass;
    }

    public static BodyDefinition Static(Collider shape) => new(shape,BodyMotion.Static,0);
    public static BodyDefinition Kinematic(Collider shape) => new(shape,BodyMotion.Kinematic,0);
    public static BodyDefinition Dynamic(Collider shape, float mass = 1) => new(shape,BodyMotion.Dynamic,mass);
}

// A handle retains only a small session identity. It cannot keep the
// native world, a project, a script assembly or another game object alive.
public readonly record struct BodyHandle
{
    internal object? Identity { get; }
    internal int Index { get; }
    public ulong ObjectId { get; }
    /// <summary>Nonzero when the lookup was bound to a particular spawned lifetime.</summary>
    public ulong Activation { get; }
    internal BodyHandle(object identity,int index,ulong id,ulong activation=0)
        =>(Identity,Index,ObjectId,Activation)=(identity,index,id,activation);
}

[StructLayout(LayoutKind.Sequential)]
public readonly struct BodyPose
{
    public readonly ulong ObjectId;
    public readonly Vector3 Position;
    public readonly Quaternion Rotation;
    public readonly Vector3 LinearVelocity;
    public readonly Vector3 AngularVelocity;
    private readonly ushort active, suspended;
    // Sleeping and static bodies still collide. A suspended body keeps
    // its object and handle but is absent from both physics and rays.
    public bool Active => active != 0;
    public bool Suspended => suspended != 0;
}

public enum ContactTransition : uint { Added=1, Removed=2 }

[StructLayout(LayoutKind.Sequential)]
public readonly struct Contact
{
    public readonly ulong First, Second;
    public readonly ContactTransition Transition;
    private readonly uint sensor;
    public readonly Vector3 Normal;     // First toward Second on Added
    public readonly Vector3 Point;      // representative point on Added
    public bool Sensor => sensor != 0;
}

[StructLayout(LayoutKind.Sequential)]
public readonly struct PhysicsRay
{
    public readonly Vector3 Origin, Displacement;
    public readonly ulong Ignore;
    public readonly uint Mask;
    private readonly uint sensors;
    public bool IncludeSensors => sensors != 0;

    public PhysicsRay(Vector3 origin, Vector3 displacement, ulong ignore=0, uint mask=255, bool includeSensors=false)
    {
        Origin = origin;
        Displacement = displacement;
        Ignore = ignore;
        Mask = mask;
        sensors = includeSensors ? 1u : 0u;
    }
}

[StructLayout(LayoutKind.Sequential)]
public readonly struct PhysicsHit
{
    public readonly ulong ObjectId;
    public readonly float Fraction;
    public readonly Vector3 Point, Normal;
    private readonly uint sensor;
    public bool Hit => ObjectId != 0;
    public bool Sensor => sensor != 0;
}

public readonly record struct PhysicsStats(ulong Tick, uint Bodies, uint Active, uint ContactEvents,
                                           uint ScratchPeak, ulong ScratchFallbacks, ulong BufferFallbacks)
{
    public uint Suspended { get; init; }
    public uint MembershipChanges { get; init; }
}

// Runs only after a successful physics step. The new poses and contact
// transitions are readable before publication of this tick's scene.
public interface IAfterPhysics
{
    void AfterPhysics(ScriptContext context);
}

public readonly ref struct PhysicsContext
{
    private readonly PlayScope scope;
    private readonly LogPhase phase;
    private readonly uint binding;
    private readonly ulong id;
    internal PhysicsContext(PlayScope scope, LogPhase phase, uint binding, ulong id)
    {
        this.scope = scope;
        this.phase = phase;
        this.binding = binding;
        this.id = id;
    }

    private PhysicsWorld Starting => phase == LogPhase.Start ? scope.RegisterPhysics()
        : throw new InvalidOperationException("Configure physics and add bodies only in OnStart");
    private PhysicsWorld World => scope.Physics is { Open: true } world ? world
        : throw new InvalidOperationException("Physics requires bodies and is available from OnReady");
    private PhysicsWorld Writable => phase == LogPhase.FixedUpdate ? World
        : throw new InvalidOperationException("Queue physics commands only in FixedUpdate");

    // A saved configuration is available to every script from OnStart.
    // Configure is only for a scene that leaves the choice to game code.
    public bool TryGetAuthoredSettings(out PhysicsSettings settings)
    {
        settings = scope.AuthoredSettings.GetValueOrDefault();
        return scope.AuthoredSettings.HasValue;
    }

    public PhysicsSettings Settings => World.Settings;
    public void Configure(PhysicsSettings settings) => Starting.Configure(settings);
    public BodyHandle AddBody(BodyDefinition definition) => Starting.Register(binding,id,definition);
    // Every OnStart sees the saved components, independent of script order.
    // Once OnReady runs, use Definition(handle) to inspect a registered
    // body regardless of whether an author or a startup script created it.
    public bool TryGetAuthoredBody(ulong objectId, out BodyDefinition definition)
    {
        if (phase!=LogPhase.Start)
            throw new InvalidOperationException("Read authored body definitions only in OnStart");
        if (scope.Physics is { } physics) return physics.FindAuthored(objectId,out definition);
        definition=default;
        return false;
    }

    public bool Available => scope?.Physics is { Open: true };
    /// <summary>Capture the pose and membership. Dynamic bodies also keep their velocities.</summary>
    public BodyContinuation CaptureBody(BodyHandle body)=>World.CaptureBody(body);
    public PhysicsStats Stats => World.Stats;
    // All poses in registration order for the current phase.
    public ReadOnlySpan<BodyPose> Poses => World.Poses;
    public ReadOnlySpan<Contact> Contacts => World.Contacts;
    public BodyPose Pose(BodyHandle body) => World.Pose(body);
    public bool TryGetBody(ulong objectId, out BodyHandle body) =>
        World.Find(objectId,out body,phase==LogPhase.Ready && id==objectId);

    public void AddForce(BodyHandle body, Vector3 force) =>
        Writable.Queue(binding,body,PhysicsOp.Force,force);
    public void AddImpulse(BodyHandle body, Vector3 impulse) =>
        Writable.Queue(binding,body,PhysicsOp.Impulse,impulse);
    /// <summary>Apply a world force in newtons at a world-space point in metres.</summary>
    public void AddForceAt(BodyHandle body,Vector3 force,Vector3 point) =>
        Writable.Queue(binding,body,PhysicsOp.ForceAt,force,new Quaternion(point,0));
    /// <summary>Apply a world impulse in N·s at a world-space point in metres.</summary>
    public void AddImpulseAt(BodyHandle body,Vector3 impulse,Vector3 point) =>
        Writable.Queue(binding,body,PhysicsOp.ImpulseAt,impulse,new Quaternion(point,0));
    public void AddTorque(BodyHandle body, Vector3 torque) =>
        Writable.Queue(binding,body,PhysicsOp.Torque,torque);
    public void AddAngularImpulse(BodyHandle body, Vector3 impulse) =>
        Writable.Queue(binding,body,PhysicsOp.AngularImpulse,impulse);
    public void SetLinearVelocity(BodyHandle body, Vector3 velocity) =>
        Writable.Queue(binding,body,PhysicsOp.LinearVelocity,velocity);
    public void SetAngularVelocity(BodyHandle body, Vector3 velocity) =>
        Writable.Queue(binding,body,PhysicsOp.AngularVelocity,velocity);
    public void MoveKinematic(BodyHandle body, Vector3 position, Quaternion rotation) =>
        Writable.Queue(binding,body,PhysicsOp.KinematicTarget,position,rotation);

    /// <summary>Drive a dynamic body as a kinematic target for this tick. It holds its last
    /// pose until released, suspended or driven again. No change to its authored mass or shape.</summary>
    public void DriveKinematic(BodyHandle body,Vector3 position,Quaternion rotation) =>
        Writable.Queue(binding,body,PhysicsOp.DriveKinematic,position,rotation);

    /// <summary>Release a driven body with its last velocity. Issue any velocity override,
    /// impulse or force after this command in the same fixed tick.</summary>
    public void ReleaseDynamic(BodyHandle body) =>
        Writable.Queue(binding,body,PhysicsOp.ReleaseDynamic,default);

    /// <summary>Whether this dynamic body is driven at the most recent completed physics tick.</summary>
    public bool IsDriven(BodyHandle body) => World.IsDriven(body);
    public BodyMotion RegisteredMotion(BodyHandle body) => World.RegisteredMotion(body);
    public BodyDefinition Definition(BodyHandle body) => World.Definition(body);

    // Queue one membership change before any other command for this
    // body. Both changes reset motion. An impulse or velocity may follow
    // Resume in the same tick. Read the resulting pose in AfterPhysics.
    public void Suspend(BodyHandle body, Vector3 position, Quaternion rotation) =>
        Writable.Queue(binding,body,PhysicsOp.Suspend,position,rotation);
    public void Resume(BodyHandle body, Vector3 position, Quaternion rotation) =>
        Writable.Queue(binding,body,PhysicsOp.Resume,position,rotation);
    public void Suspend(BodyHandle body)
    {
        var pose = Pose(body);
        Suspend(body,pose.Position,pose.Rotation);
    }
    public void Resume(BodyHandle body)
    {
        var pose = Pose(body);
        Resume(body,pose.Position,pose.Rotation);
    }

    // A speculative move against static, kinematic and optionally dynamic solids.
    // Supply the owner's ID to ignore its collider. A kinematic character
    // can then queue MoveKinematic with the chosen position in FixedUpdate.
    public CapsuleResult TestMove(scoped in CapsuleMove move) => World.TestMove(in move);

    // Predict on the last completed world without advancing simulation.
    // The first step matches TestMove. See Project.TraceCapsule.
    public CapsuleTrace TraceCapsule(scoped in CapsuleMove first,float gravityY,scoped Span<CapsuleResult> path) =>
        World.TraceCapsule(in first,new Vector3(0,gravityY,0),path);
    public CapsuleTrace TraceCapsule(scoped in CapsuleMove first,Vector3 gravity,scoped Span<CapsuleResult> path) =>
        World.TraceCapsule(in first,gravity,path);

    public PhysicsHit Raycast(PhysicsRay ray)
    {
        PhysicsHit hit = default;
        World.Raycast(new ReadOnlySpan<PhysicsRay>(in ray),new Span<PhysicsHit>(ref hit));
        return hit;
    }
    public void Raycast(scoped ReadOnlySpan<PhysicsRay> rays, scoped Span<PhysicsHit> hits) =>
        World.Raycast(rays,hits);

    // Query the last completed state, including in OnReady and AfterPhysics.
    // Batched queries share a single native call and write one closest hit
    // per input. A miss clears that destination element.
    public ShapeHit QueryShape(scoped in ShapeQuery query) => World.QueryShape(in query);
    public void QueryShapes(scoped ReadOnlySpan<ShapeQuery> queries, scoped Span<ShapeHit> hits) =>
        World.QueryShapes(queries,hits);

    // Ordered by fraction, deepest initial penetration and then object ID.
    // When the span is short the nearest results are retained.
    public ShapeResults QueryAll(scoped in ShapeQuery query, scoped Span<ShapeHit> hits) =>
        World.QueryAll(in query,hits);
}
