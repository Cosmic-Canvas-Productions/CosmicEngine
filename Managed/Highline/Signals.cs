using Cosmic;
using System.Numerics;
using static System.Numerics.Matrix4x4;

namespace Highline;

[Script(7306)]
public sealed class Signal : Behaviour
{
    [Expose(1,Minimum=1,Maximum=8)] public int Order=1;

    public override void OnStart(ScriptContext item)
    {
        if (!item.Physics.TryGetAuthoredBody(item.ObjectId,out var definition) ||
            definition.Motion!=BodyMotion.Static || (definition.Flags & BodyFlags.Sensor)==0)
            throw new InvalidOperationException("Each signal needs a static sensor");
        item.Shared<Route>().Register(Order,item.ObjectId,item.Local.Translation);
    }
}

[Script(7307)]
public sealed class Token : Behaviour,IPlayReady
{
    [Expose(1)] public ObjectReference Station;
    private Route route=null!;
    private Matrix4x4 rest;
    private int index;
    private float latch;

    public void OnReady(ScriptContext item)
    {
        route=item.Shared<Route>();
        rest=item.Local;
        index=route.Find(Station.Id);
    }

    public override void FixedUpdate(ScriptContext item)
    {
        float dt=(float)item.Time.DeltaSeconds;
        latch=route.Collected>=index ? MathF.Min(1,latch+dt*3.2f) : 0;
        double t=item.Time.Seconds;
        float pulse=(float)Math.Sin(4*t+index);
        var idle=new Vector3(0,.055f*pulse,0);
        float blend=latch*latch*(3-2*latch);
        var toPost=Vector3.Lerp(idle,new(0,.76f,-.686f),blend);
        float angle=(float)Math.Sin(2.5*t)*.61f;
        item.Local=rest*CreateScale(1-.48f*blend)*CreateRotationY(angle*(1-blend)+blend*MathF.Tau)*
            CreateRotationZ(.11f*pulse*(1-blend))*CreateTranslation(toPost);
    }
}

[Script(7308)]
public sealed class Lens : Behaviour,IPlayReady
{
    [Expose(1)] public ObjectReference Station;
    private Route route=null!;
    private Matrix4x4 rest;
    private int index;
    private float angle;

    public void OnReady(ScriptContext item)
    {
        route=item.Shared<Route>();
        rest=item.Local;
        index=route.Find(Station.Id);
    }

    public override void FixedUpdate(ScriptContext item)
    {
        angle=route.Collected>=index ? MathF.Min(MathF.PI,angle+13*(float)item.Time.DeltaSeconds) : 0;
        item.Local=CreateRotationY(angle)*rest;
    }
}

[Script(7309)]
public sealed class Lift : Behaviour,IPlayReady
{
    [Expose(1,Minimum=1.5,Maximum=10)] public float Period=3.12f;
    [Expose(2,Minimum=0,Maximum=1.25)] public float Travel=.59f;
    private BodyHandle carriage;
    private BodyPose rest;
    public override void OnStart(ScriptContext item)
    {
        if (!item.Physics.TryGetAuthoredBody(item.ObjectId,out var definition) ||
            definition.Motion!=BodyMotion.Kinematic || (definition.Flags & (BodyFlags.StartSuspended|BodyFlags.Sensor))!=0)
            throw new InvalidOperationException("The lift needs a kinematic body");
    }

    public void OnReady(ScriptContext item)
    {
        if (!item.Physics.TryGetBody(item.ObjectId,out carriage))
            throw new InvalidOperationException("The lift lost its body");
        rest=item.Physics.Pose(carriage);
    }

    public override void FixedUpdate(ScriptContext item)
    {
        float y=Travel*(float)Math.Sin(item.Time.Seconds*(Math.Tau/Period));
        item.Physics.MoveKinematic(carriage,rest.Position+new Vector3(0,y,0),rest.Rotation);
    }
}

[Script(7310)]
public sealed class WindingWheel : Behaviour
{
    [Expose(1,Minimum=-12,Maximum=12)] public float Rate=.42f;
    private Matrix4x4 rest;
    public override void OnStart(ScriptContext item)=>rest=item.Local;
    public override void FixedUpdate(ScriptContext item)=>
        item.Local=CreateRotationZ((float)((item.Time.Seconds*Rate)%Math.Tau))*rest;
}

[Script(7312)]
public sealed class FinishBoard : Behaviour
{
    private Route route=null!;
    private Matrix4x4 rest;
    private float turn;
    public override void OnStart(ScriptContext item)=>(route,rest)=(item.Shared<Route>(),item.Local);
    public override void FixedUpdate(ScriptContext item)
    {
        turn=route.Complete ? MathF.Min(1,turn+(float)item.Time.DeltaSeconds*2.35f) : 0;
        float angle=MathF.PI*turn*turn*(3-2*turn);
        item.Local=CreateRotationX(angle)*rest;
    }
}
