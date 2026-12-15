using Cosmic;
using System.Numerics;

[assembly: GameAction(1, "Brake", "Key.Space", "Mouse.Left", "Pad.South")]
[assembly: GameAction(2, "NewLap", "Key.R", "Pad.North")]

namespace Relay;

// The scene sets the order, locations and number of pads. Shared state
// is specific to one play, including when several projects run at once.
internal sealed class Course
{
    internal readonly (ulong Id, Vector3 Center)[] Pads = new (ulong, Vector3)[12];
    internal readonly HashSet<ulong> Gates = [];
    internal int Count, Cleared;
    internal bool HasMarble;

    internal void Register(int number, ulong id, Vector3 center)
    {
        if (Pads[number-1].Id!=0) throw new InvalidOperationException($"Two pads have number {number}");
        Pads[number-1] = (id,center);
        Count = Math.Max(Count,number);
    }

    internal void Check()
    {
        if (!HasMarble || Count<2) throw new InvalidOperationException("Add one marble and at least two pads");
        for (int i=0; i<Count; ++i)
            if (Pads[i].Id==0) throw new InvalidOperationException($"Missing pad {i+1}");
    }
}

// Use a rigid, unscaled root for each collider. Scaled meshes below it
// follow the solver automatically. A mask of 1 accepts only layer zero.
[Script(5201)]
public sealed class Marble : Behaviour, IPlayReady, IAfterPhysics
{
    [Expose(1, Minimum=3, Maximum=30)] public float Drive = 16;
    [Expose(2, Minimum=1, Maximum=8)] public int Workers = 1;
    [Expose(3, Minimum=0, Maximum=1)] public float Bounce = 0.32f;

    [Observe(10)] public int Score;
    [Observe(11)] public int Total;
    [Observe(12)] public Vector3 Target;
    [Observe(13)] public Vector3 Position;
    [Observe(14)] public Vector3 Velocity;
    [Observe(15)] public bool Complete;
    [Observe(16)] public int LapTicks;
    [Observe(17)] public int GateHits;

    private BodyHandle marble;
    private Course course = null!;
    private ulong start;

    public override void OnStart(ScriptContext item)
    {
        course = item.Shared<Course>();
        if (course.HasMarble) throw new InvalidOperationException("Only one marble can run the course");
        course.HasMarble = true;
        item.Physics.Configure(new PhysicsSettings { Workers=(uint)Workers, Substeps=2 });
        marble = item.Physics.AddBody(BodyDefinition.Dynamic(Collider.Sphere(0.23f)) with
        {
            Flags=BodyFlags.Continuous, Mask=6, Friction=0.75f, Restitution=Bounce,
            LinearDamping=0.3f, AngularDamping=0.4f
        });
    }

    public void OnReady(ScriptContext item)
    {
        course.Check();
        Total = course.Count;
        Position = item.Physics.Pose(marble).Position;
        Target = course.Pads[0].Center;
        item.Log($"Course ready with {Total} pads");
    }

    public override void FixedUpdate(ScriptContext item)
    {
        if (item.Buttons.Pressed(2))
        {
            Complete = false;
            start = 0;
            Score = course.Cleared = LapTicks = GateHits = 0;
            Target = course.Pads[0].Center;
            item.Log("Lap cleared");
        }

        // Braking applies drag to the rolling body. Never write its pose.
        var move = item.Move;
        if (move.LengthSquared()>1) move = Vector2.Normalize(move);
        if (start==0 && move!=Vector2.Zero) start = item.Time.Tick;
        bool brake = Complete || item.Buttons.Down(1);
        Vector3 drive = brake ? default : new Vector3(move.X,0,-move.Y)*Drive;
        var velocity = item.Physics.Pose(marble).LinearVelocity;
        var force = drive-(brake ? 24 : 3.2f)*new Vector3(velocity.X,0,velocity.Z);
        if (force.LengthSquared()>1e-6f) item.Physics.AddForce(marble,force);
    }

    public void AfterPhysics(ScriptContext item)
    {
        var world = item.Physics;
        var pose = world.Pose(marble);
        Position = pose.Position;
        Velocity = pose.LinearVelocity;
        if (start==0 || Complete) return;
        LapTicks = (int)Math.Min(int.MaxValue,item.Time.Tick-start+1);
        foreach (ref readonly var contact in world.Contacts)
        {
            if (contact.Transition!=ContactTransition.Added) continue;
            if (contact.First!=item.ObjectId && contact.Second!=item.ObjectId) continue;
            ulong other = contact.First==item.ObjectId ? contact.Second : contact.First;
            if (course.Gates.Contains(other)) ++GateHits;
            if (!contact.Sensor || other!=course.Pads[Score].Id) continue;
            course.Cleared = ++Score;
            item.Log($"Pad {Score} of {Total} at {LapTicks} ticks");
            if (Score==Total)
            {
                Complete = true;
                item.Log($"Lap complete in {LapTicks} ticks");
                break;
            }
            Target = course.Pads[Score].Center;
        }
    }
}

[Script(5202)]
public sealed class Rail : Behaviour
{
    [Expose(1)] public Vector3 Size = Vector3.One;

    public override void OnStart(ScriptContext item) =>
        item.Physics.AddBody(BodyDefinition.Static(Collider.Box(Size*0.5f)) with { Layer=1, Mask=1 });
}

[Script(5203)]
public sealed class Pad : Behaviour, IPlayReady
{
    [Expose(1, Minimum=1, Maximum=12)] public int Order = 1;
    private Course course = null!;

    public override void OnStart(ScriptContext item)
    {
        course = item.Shared<Course>();
        course.Register(Order,item.ObjectId,item.Local.Translation);
        item.Physics.AddBody(BodyDefinition.Static(Collider.Sphere(0.27f)) with
        {
            Flags=BodyFlags.Sensor, Layer=2, Mask=1
        });
    }

    public void OnReady(ScriptContext item) => course.Check();
}

// Each completed pad lifts a turquoise inlay through the surface.
// The rotating light leads the player to the next sensor.
[Script(5204)]
public sealed class Lamp : Behaviour
{
    [Expose(1, Minimum=0, Maximum=12)] public int Order;
    private Course course = null!;
    private float height;

    public override void OnStart(ScriptContext item)
    {
        course = item.Shared<Course>();
        height = item.Local.M42;
    }

    public override void FixedUpdate(ScriptContext item)
    {
        if (Order!=0)
        {
            float goal = course.Cleared>=Order ? height+0.07f : height;
            item.Local.M42 += (goal-item.Local.M42)*0.22f;
            return;
        }
        if (course.Cleared==course.Count)
        {
            item.Local.M42 = -2;
            return;
        }
        var center = course.Pads[course.Cleared].Center;
        item.Local = Matrix4x4.CreateRotationY((float)(item.Time.Seconds*1.6));
        item.Local.Translation = new Vector3(center.X,0.07f+0.03f*MathF.Sin((float)(item.Time.Seconds*7)),center.Z);
    }
}

[Script(5205)]
public sealed class Gate : Behaviour
{
    [Expose(1, Minimum=0.5, Maximum=12)] public float Period = 4;
    [Expose(2, Minimum=0, Maximum=1)] public float Offset;
    private BodyHandle gate;
    private Vector3 rest;
    private Quaternion rotation;

    public override void OnStart(ScriptContext item)
    {
        item.Shared<Course>().Gates.Add(item.ObjectId);
        rest = item.Local.Translation;
        rotation = Quaternion.CreateFromRotationMatrix(item.Local);
        gate = item.Physics.AddBody(BodyDefinition.Kinematic(Collider.Box(new(0.115f,0.19f,0.36f))) with
        {
            Layer=1, Mask=1, Restitution=0.48f
        });
    }

    public override void FixedUpdate(ScriptContext item)
    {
        float z = 0.93f*(float)Math.Sin(Math.Tau*(item.Time.Seconds/Period+Offset));
        item.Physics.MoveKinematic(gate,rest+new Vector3(0,0,z),rotation);
    }
}
