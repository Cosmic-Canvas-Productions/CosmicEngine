using Cosmic;
using System.Numerics;

[assembly: GameAction(1, "Jump", "Key.Space", "Mouse.Left", "Pad.South")]
[assembly: GameAction(2, "Restart", "Key.R", "Pad.North")]

namespace Highline;

internal sealed class Route
{
    internal readonly (ulong Id,Vector3 Position)[] Signals=new (ulong,Vector3)[8];
    internal int Count, Collected;
    internal bool Complete=>Count!=0 && Collected==Count;
    internal ulong Owner;
    internal Vector3 Position;
    internal WalkingMotor Motor;
    internal float Stride, Running, Turn, Flight;
    internal bool ResetView;

    internal void Register(int station,ulong id,Vector3 position)
    {
        if (Signals[station-1].Id!=0) throw new InvalidOperationException($"Repeated signal {station}");
        Signals[station-1]=(id,position);
        Count=Math.Max(station,Count);
    }

    internal int Find(ulong id)
    {
        for (int i=0;i<Count;i++) if (Signals[i].Id==id) return i+1;
        throw new InvalidOperationException($"Expected a signal on object {id}");
    }
}

[Script(7301)]
public sealed class Courier : Behaviour,IPlayReady,IAfterPhysics
{
    [Expose(1,Minimum=1,Maximum=8)] public float RunSpeed=3.8f;
    [Expose(2,Minimum=3,Maximum=10)] public float JumpSpeed=6.4f;
    [Expose(3,Minimum=0,Maximum=.6)] public float StepHeight=.28f;
    [Expose(4,Minimum=1,Maximum=85)] public float MaxSlope=44;
    [Observe(10)] public Vector3 Position;
    [Observe(11)] public bool Grounded;
    [Observe(12)] public int Stars;
    [Observe(13)] public bool Complete;
    [Observe(14)] public int Jumps;
    [Observe(15)] public int Falls;
    [Observe(16)] public Vector3 SupportNormal;
    [Observe(17)] public int TravelTicks;
    [Observe(18)] public Vector3 Velocity;
    [Observe(19)] public Vector3 NextStar;

    private Route route=null!;
    private BodyHandle body;
    private Vector3 home, size;
    private readonly Vector3[] landings=new Vector3[8];
    private bool started;

    public override void OnStart(ScriptContext item)
    {
        route=item.Shared<Route>();
        if (route.Owner!=0) throw new InvalidOperationException("Keep one courier in the scene");
        route.Owner=item.ObjectId;
        if (!item.Physics.TryGetAuthoredBody(item.ObjectId,out var definition) ||
            definition.Motion!=BodyMotion.Kinematic || definition.Shape.Type!=ColliderKind.Capsule ||
            (definition.Flags & (BodyFlags.Sensor|BodyFlags.StartSuspended))!=0)
            throw new InvalidOperationException("Give the courier an active kinematic capsule");
        size=definition.Shape.Size;
    }

    private CapsuleMove Request(Vector3 at,Vector3 velocity)=>
        new(at,velocity,size.X,size.Y,route.Owner,mask:1,slopeDegrees:MaxSlope,stepUp:StepHeight,snapDown:StepHeight);

    public void OnReady(ScriptContext item)
    {
        if (route.Count==0 || !item.Physics.TryGetBody(item.ObjectId,out body))
            throw new InvalidOperationException("Add a courier and at least one signal");
        for (int i=0;i<route.Count;++i)
            if (route.Signals[i].Id==0) throw new InvalidOperationException($"Missing signal {i+1}");
        // A designer may move a signal above a different tread. Resolve
        // the landing from the body surface instead of a fixed height.
        for (int i=0;i<route.Count;++i)
        {
            var floor=item.Physics.Raycast(new PhysicsRay(route.Signals[i].Position,new(0,-3,0),mask:1));
            if (!floor.Hit || floor.Normal.Y<MathF.Cos(MaxSlope*MathF.PI/180))
                throw new InvalidOperationException($"Place signal {i+1} above a walkable surface");
            landings[i]=floor.Point+Vector3.UnitY*(size.X+size.Y);
        }
        var current=item.Physics.Pose(body);
        if (MathF.Abs(current.Rotation.W)<.99999f) throw new InvalidOperationException("Keep the capsule upright and unrotated");
        Position=home=route.Position=current.Position;
        route.Motor.SupportAt(item.Physics.TestMove(Request(home,default)));
        Grounded=route.Motor.Grounded;
        SupportNormal=route.Motor.Normal;
        NextStar=route.Signals[0].Position;
    }

    private Vector3 RestartPoint()=>Stars==0 ? home : landings[Stars-1];

    public override void FixedUpdate(ScriptContext item)
    {
        var world=item.Physics;
        var pose=world.Pose(body);
        route.ResetView=false;
        if (item.Buttons.Pressed(2))
        {
            started=Complete=false;
            Stars=route.Collected=TravelTicks=Jumps=Falls=0;
            NextStar=route.Signals[0].Position;
            route.ResetView=true;
        }
        else if (pose.Position.Y < home.Y-3.1f)
        {
            ++Falls;
            route.ResetView=true;
        }
        if (route.ResetView || pose.Suspended)
        {
            // A respawn crosses a gap in one instant, so it must neither
            // sweep through a beacon nor leave the previous velocity behind.
            route.Motor=default;
            route.Stride=route.Turn=route.Running=route.Flight=0;
            if (pose.Suspended)
            {
                var spawn=RestartPoint();
                route.Motor.SupportAt(world.TestMove(Request(spawn,default)));
                world.Resume(body,spawn,Quaternion.Identity);
            }
            else world.Suspend(body,RestartPoint(),Quaternion.Identity);
            return;
        }

        float dt=(float)item.Time.DeltaSeconds;
        bool pressed=!Complete && item.Buttons.Pressed(1);
        Vector2 input=Complete ? default : item.Move;
        if (input!=default || pressed) started=true;
        ref var motor=ref route.Motor;
        var velocity=motor.Integrate(input,pressed,dt,RunSpeed,JumpSpeed);
        if (motor.Jumped) ++Jumps;
        var result=world.TestMove(Request(pose.Position,velocity));
        motor.SupportAt(result);
        world.MoveKinematic(body,result.Position,Quaternion.Identity);
        float speed=motor.Speed.Length();
        if (motor.Grounded) route.Stride=(route.Stride+speed*dt*6.4f)%MathF.Tau;
        route.Running+=(MathF.Min(1,speed/RunSpeed)-route.Running)*MathF.Min(1,dt*22);
        // Ease the costume across short losses of contact at stair edges.
        // Animation never changes the capsule or the jump windows.
        route.Flight+=((motor.Grounded ? 0f : 1f)-route.Flight)*MathF.Min(1,dt*17);
        float turn=Math.Clamp(motor.Speed.X*.32f,-1.06f,1.06f);
        route.Turn+=(turn-route.Turn)*MathF.Min(1,dt*14);
    }

    public void AfterPhysics(ScriptContext item)
    {
        var pose=item.Physics.Pose(body);
        route.Position=Position=pose.Position;
        Grounded=route.Motor.Grounded;
        SupportNormal=route.Motor.Normal;
        Velocity=pose.LinearVelocity;
        if (!started || Complete) return;
        if (TravelTicks<int.MaxValue) ++TravelTicks;
        foreach (ref readonly var contact in item.Physics.Contacts)
        {
            if (!contact.Sensor || contact.Transition!=ContactTransition.Added) continue;
            ulong target=route.Signals[Stars].Id;
            if (!(contact.First==route.Owner && contact.Second==target ||
                  contact.Second==route.Owner && contact.First==target)) continue;
            route.Collected=++Stars;
            if (route.Complete)
            {
                Complete=true;
                NextStar=default;
                item.Log("All signals lit");
                break;
            }
            NextStar=route.Signals[Stars].Position;
        }
    }
}
