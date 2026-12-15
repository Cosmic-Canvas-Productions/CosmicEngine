using System.Numerics;
using System.Runtime.InteropServices;

namespace Cosmic;

public readonly record struct BodyEdit(ulong ObjectId, BodyDefinition? Body);

// Keep one nullable reference on each inspected or newly created object.
// Ordinary transforms do not need space for eighty bytes of physics data.
internal sealed record StoredBody(BodyDefinition Value);

internal static unsafe partial class Native
{
    internal const uint BodySource = 0x80000000u;

    [StructLayout(LayoutKind.Sequential)]
    internal struct RigidBody
    {
        public BodyMotion Motion;
        public uint Shape;
        public BodyFlags Flags;
        public uint Layer, Mask;
        public Vector3 Size, Linear, Angular;
        public float Mass, Friction, Restitution, LinearDamping, AngularDamping, GravityFactor;

        internal static RigidBody Pack(in BodyDefinition value) => new()
        {
            Motion=value.Motion, Shape=value.Shape.Kind, Flags=value.Flags, Layer=value.Layer, Mask=value.Mask,
            Size=value.Shape.Size, Linear=value.LinearVelocity, Angular=value.AngularVelocity,
            Mass=value.Mass, Friction=value.Friction, Restitution=value.Restitution,
            LinearDamping=value.LinearDamping, AngularDamping=value.AngularDamping, GravityFactor=value.GravityFactor
        };

        internal readonly BodyDefinition Read()
        {
            var shape = (ColliderKind)Shape switch
            {
                ColliderKind.Box => Collider.Box(Size),
                ColliderKind.Sphere => Collider.Sphere(Size.X),
                ColliderKind.Capsule => Collider.Capsule(Size.X,Size.Y),
                _ => throw new InvalidOperationException("Unknown collider type")
            };
            var body = Motion switch
            {
                BodyMotion.Static => BodyDefinition.Static(shape),
                BodyMotion.Kinematic => BodyDefinition.Kinematic(shape),
                BodyMotion.Dynamic => BodyDefinition.Dynamic(shape,Mass),
                _ => throw new InvalidOperationException("Unknown body motion")
            };
            return body with
            {
                Flags=Flags, Layer=Layer, Mask=Mask, LinearVelocity=Linear, AngularVelocity=Angular,
                Friction=Friction, Restitution=Restitution, LinearDamping=LinearDamping,
                AngularDamping=AngularDamping, GravityFactor=GravityFactor
            };
        }
    }

    [StructLayout(LayoutKind.Sequential)]
    internal struct InitialBody
    {
        public uint Row, Reserved;
        public RigidBody Settings;
    }

    [StructLayout(LayoutKind.Sequential)]
    internal struct BodyChange
    {
        public ulong Object;
        public uint Present, Reserved;
        public RigidBody Settings;
        internal static BodyChange Pack(ulong id, BodyDefinition? value) => value is BodyDefinition body ?
            new() { Object=id, Present=1, Settings=RigidBody.Pack(in body) } : new() { Object=id };
    }

    [LibraryImport(Library)]
    internal static partial int cosmic_set_bodies(RuntimeHandle owner, Revision stamp, BodyChange* items, uint count);
}

public sealed unsafe partial class Project
{
    // Null removes the authored body. The solver is only needed on Play.
    public void SetBody(Revision expected, ulong id, BodyDefinition? body)
    {
        var item = Native.BodyChange.Pack(id,body);
        lock (gate) Native.Check(Native.cosmic_set_bodies(owner,expected,&item,1));
    }

    // One edit and one undo for the entire batch, including removal.
    public void SetBodies(Revision expected, ReadOnlySpan<BodyEdit> changes)
    {
        if (changes.Length is < 1 or > 1024) throw new ArgumentOutOfRangeException(nameof(changes));
        if (changes.Length==1) { SetBody(expected,changes[0].ObjectId,changes[0].Body); return; }
        using var buffer = new CommandBuffer<Native.BodyChange>(changes.Length);
        var items=buffer.Data;
        for (int i=0; i<items.Length; ++i)
            items[i]=Native.BodyChange.Pack(changes[i].ObjectId,changes[i].Body);
        lock (gate)
        {
            fixed (Native.BodyChange* rows=items)
                Native.Check(Native.cosmic_set_bodies(owner,expected,rows,(uint)items.Length));
        }
    }

    private PhysicsWorld? LivePhysics(Revision expected)
    {
        var state=State;
        if (!state.Playing || state.Revision!=expected)
            throw new InvalidOperationException("Supply the current play revision to inspect physics");
        return dispatcher.LivePhysics;
    }

    // Read completed, published simulation state only. No handle or borrowed
    // span can escape the command gate. A play may have no physics world.
    public PhysicsStats? PhysicsStatus(Revision expected)
    {
        lock (ScriptGate) return LivePhysics(expected)?.Stats;
    }

    public bool TryReadBody(Revision expected, ulong id, out BodyPose pose)
    {
        lock (ScriptGate)
        {
            if (LivePhysics(expected) is { } world && world.Find(id,out var body))
            {
                pose=world.Pose(body);
                return true;
            }
            pose=default;
            return false;
        }
    }

    public int CopyBodyPoses(Revision expected, int offset, Span<BodyPose> destination)
    {
        lock (ScriptGate)
        {
            var world=LivePhysics(expected);
            return CopyPage<BodyPose>(world==null ? [] : world.Poses,offset,destination);
        }
    }

    public int CopyContacts(Revision expected, int offset, Span<Contact> destination)
    {
        lock (ScriptGate)
        {
            var world=LivePhysics(expected);
            return CopyPage<Contact>(world==null ? [] : world.Contacts,offset,destination);
        }
    }

    private static int CopyPage<T>(ReadOnlySpan<T> source, int offset, Span<T> destination) where T : unmanaged
    {
        if ((uint)offset>(uint)source.Length) throw new ArgumentOutOfRangeException(nameof(offset));
        int count=Math.Min(source.Length-offset,destination.Length);
        source.Slice(offset,count).CopyTo(destination);
        return count;
    }
}

internal sealed unsafe partial class Dispatcher
{
    internal PhysicsWorld? LivePhysics => scope.Physics is { Open:true } world ? world : null;
}
