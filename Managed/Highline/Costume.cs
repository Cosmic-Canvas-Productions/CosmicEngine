using Cosmic;
using System.Numerics;
using static System.MathF;
using static System.Numerics.Matrix4x4;

namespace Highline;

// Child meshes only. Keep the physics root upright during every animation.
[Script(7302)]
public sealed class Jacket : Behaviour
{
    private Route route=null!;
    private Matrix4x4 rest;
    public override void OnStart(ScriptContext item)=>(route,rest)=(item.Shared<Route>(),item.Local);
    public override void FixedUpdate(ScriptContext item)
    {
        float run=route.Running;
        float hop=float.Lerp(Abs(Sin(route.Stride))*.029f*run,.03f,route.Flight);
        float lean=float.Lerp(run*.108f,-.068f,route.Flight);
        float yaw=route.Turn;
        if (route.Complete)
        {
            yaw=.28f*(float)System.Math.Sin(item.Time.Seconds*5);
            hop+=.114f*Abs((float)System.Math.Sin(item.Time.Seconds*7));
        }
        item.Local=rest*CreateRotationX(lean)*CreateRotationY(yaw)*CreateTranslation(0,hop,0);
    }
}

[Script(7303)]
public sealed class Helmet : Behaviour
{
    private Route route=null!;
    private Matrix4x4 rest;
    public override void OnStart(ScriptContext item)=>(route,rest)=(item.Shared<Route>(),item.Local);
    public override void FixedUpdate(ScriptContext item)
    {
        float breathe=(float)System.Math.Sin(item.Time.Seconds*2);
        float pitch=float.Lerp(-.075f,Math.Clamp(-route.Motor.Vertical*.042f,-.21f,.197f),route.Flight);
        item.Local=CreateRotationX(pitch)*CreateRotationZ(.041f*breathe)*
            CreateRotationY(-route.Turn*.354f)*rest*CreateTranslation(0,breathe*.011f,0);
    }
}

[Script(7304)]
public sealed class Glove : Behaviour
{
    private Route route=null!;
    private Matrix4x4 rest;
    private float side;
    public override void OnStart(ScriptContext item)
    {
        (route,rest)=(item.Shared<Route>(),item.Local);
        side=Sign(rest.M41);
    }
    public override void FixedUpdate(ScriptContext item)
    {
        float spread=route.Complete ? 2.25f : float.Lerp(.115f,1.09f,route.Flight);
        float swing=Sin(route.Stride)*side*route.Running*(1-route.Flight);
        item.Local=CreateRotationX(.75f*swing)*CreateRotationZ(side*spread)*rest;
    }
}

[Script(7305)]
public sealed class Boot : Behaviour
{
    private Route route=null!;
    private Matrix4x4 rest;
    private float side;
    public override void OnStart(ScriptContext item)
    {
        (route,rest)=(item.Shared<Route>(),item.Local);
        side=Sign(rest.M41);
    }
    public override void FixedUpdate(ScriptContext item)
    {
        float phase=route.Stride;
        float swing=float.Lerp(-Sin(phase)*route.Running,.59f,route.Flight);
        float lift=float.Lerp(.086f*Max(0,Cos(phase)*side)*route.Running,.049f,route.Flight);
        item.Local=CreateRotationX(.754f*swing*side)*rest*CreateTranslation(0,lift,0);
    }
}

[Script(7311)]
public sealed class FollowCamera : Behaviour,IPlayReady,IAfterPhysics
{
    [Expose(1,Minimum=2,Maximum=24)] public float Response=12;
    [Expose(2,Minimum=0,Maximum=2)] public float Lead=1.37f;
    private Route route=null!;
    private BodyHandle courier;
    private Vector3 origin, offset;
    private float ahead, facing;

    public void OnReady(ScriptContext item)
    {
        route=item.Shared<Route>();
        if (route.Owner==0 || !item.Physics.TryGetBody(route.Owner,out courier))
            throw new InvalidOperationException("The follow camera needs a courier");
        origin=item.Physics.Pose(courier).Position;
        ahead=facing=Lead;
        offset=item.Local.Translation-origin-new Vector3(ahead,0,0);
    }

    public void AfterPhysics(ScriptContext item)
    {
        var pose=item.Physics.Pose(courier);
        float dt=(float)item.Time.DeltaSeconds;
        if (Abs(pose.LinearVelocity.X)>.48f) facing=CopySign(Lead,pose.LinearVelocity.X);
        if (route.Complete) facing=0;
        ahead=float.Lerp(ahead,facing,1-Exp(-dt*5.5f));
        var center=pose.Position;
        center.Z=origin.Z+.21f*(center.Z-origin.Z);
        center.Y=Max(center.Y,origin.Y-.87f);
        if (route.ResetView || pose.Suspended) ahead=facing=Lead;
        var target=center+offset+new Vector3(ahead,0,0);
        float blend=route.ResetView || pose.Suspended ? 1 : 1-Exp(-dt*Response);
        item.Local.Translation=Vector3.Lerp(item.Local.Translation,target,blend);
    }
}
