using Cosmic;
using System.Numerics;

namespace MarbleRack;

// Attach to the track. Bind the two body roots in the inspector. Their
// authored poses are the sockets to which the marbles return at rest.
[Script(7120)]
public sealed class Rack : Behaviour, IPlayReady, IAfterPhysics
{
    [Expose(1)] public ObjectReference Left;
    [Expose(2)] public ObjectReference Right;
    [Expose(3)] public float Lift = 4.65f;
    [Observe(10)] public int Turns;
    [Observe(11)] public int Stored;
    [Observe(12)] public int Changes;
    [Observe(13)] public Vector3 Moving;

    internal const int TurnTicks = 180;
    private BodyHandle left, right, moving;
    private BodyPose leftSocket, rightSocket;
    private bool fromLeft;

    public override void OnStart(ScriptContext item)
    {
        if (!item.Physics.TryGetAuthoredBody(Left.Id, out var a) || a.Motion != BodyMotion.Dynamic ||
            !item.Physics.TryGetAuthoredBody(Right.Id, out var b) || b.Motion != BodyMotion.Dynamic)
            throw new InvalidOperationException("The rack needs two saved dynamic bodies");
    }

    public void OnReady(ScriptContext item)
    {
        var world = item.Physics;
        if (!world.TryGetBody(Left.Id, out left) || !world.TryGetBody(Right.Id, out right) ||
            left == right || !(Lift is >= 2 and <= 5))
            throw new InvalidOperationException("Bind two different marbles and choose a lift between 2 and 5");
        leftSocket = world.Pose(left);
        rightSocket = world.Pose(right);
        if (!leftSocket.Suspended || !rightSocket.Suspended)
            throw new InvalidOperationException("Set Start suspended on both marbles");
    }

    public override void FixedUpdate(ScriptContext item)
    {
        if ((item.Time.Tick - 1) % TurnTicks != 0) return;
        var world = item.Physics;
        if (item.Time.Tick != 1)
        {
            var socket = fromLeft ? leftSocket : rightSocket;
            world.Suspend(moving, socket.Position, socket.Rotation);
        }
        fromLeft = !fromLeft;
        moving = fromLeft ? left : right;
        world.Resume(moving);
        world.AddImpulse(moving, new Vector3(fromLeft ? 2.2f : -2.2f, Lift, 0));
        ++Turns;
    }

    public void AfterPhysics(ScriptContext item)
    {
        var world = item.Physics;
        Moving = world.Pose(moving).Position;
        Stored = (int)world.Stats.Suspended;
        Changes = (int)world.Stats.MembershipChanges;
    }
}

// The needle has no body. Its children inherit this local rotation.
[Script(7121)]
public sealed class Needle : Behaviour
{
    public override void FixedUpdate(ScriptContext item)
    {
        float turn = (item.Time.Tick % (2 * Rack.TurnTicks)) / (float)Rack.TurnTicks;
        var rotation = Matrix4x4.CreateRotationZ(-1.34f * MathF.Cos(turn * MathF.PI));
        rotation.Translation = item.Local.Translation;
        item.Local = rotation;
    }
}
