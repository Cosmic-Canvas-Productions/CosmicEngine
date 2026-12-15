using Cosmic;
using System.Numerics;

namespace Moonwake;

// One authored template plus three copies, prepared by the engine before
// play. SetLinearVelocity follows the engine's resume command on activation.
[Script(7402,PoolSize=4)]
public sealed class Lantern : Behaviour,IPlayReady,ISpawnListener
{
    [Observe(1)] public int Drop;
    [Observe(2)] public int Uses;
    [Observe(3)] public bool Falling;
    [Observe(4)] public Vector3 Launch;

    private Ferry ferry=null!;
    private BodyHandle body;

    public void OnReady(ScriptContext item)
    {
        ferry=item.Shared<Harbor>().Ferry;
        if (ferry==null || !item.Physics.TryGetBody(item.ObjectId,out body) ||
            !item.Physics.Pose(body).Suspended)
            throw new InvalidOperationException("The lantern needs a ferry and a reserved body");
    }

    public void OnSpawn(ScriptContext item)
    {
        if (Falling || item.Spawns.Tag is <1 or >6)
            throw new InvalidOperationException("Unexpected lantern tag or duplicate launch");
        Drop=(int)item.Spawns.Tag;
        Launch=item.Spawns.StartPosition;
        Falling=true;
        if (Uses<int.MaxValue) ++Uses;
        ferry.Arrive(Drop-1,item.Spawns.Current,body);
        item.Physics.SetLinearVelocity(body,new(0,-ferry.Descent,0));
    }

    public void OnDespawn(ScriptContext item)
    {
        ferry.Release(Drop-1,item.Spawns.Current);
        Drop=0;
        Launch=default;
        Falling=false;
    }
}

[Script(7403)]
public sealed class Paper : Behaviour,IPlayReady
{
    private Matrix4x4 rest;
    public void OnReady(ScriptContext item)=>rest=item.Local;

    public override void FixedUpdate(ScriptContext item)
    {
        float age=(float)(item.Spawns.AgeTicks*item.Time.DeltaSeconds);
        float angle=age*6.6f+item.Spawns.Tag;
        float scale=.43f+.57f*Math.Min(1,age*8);
        item.Local=Matrix4x4.CreateScale(scale)*Matrix4x4.CreateRotationZ(.13f*MathF.Sin(angle))*
            Matrix4x4.CreateRotationY(.43f*MathF.Cos(angle*.68f))*rest;
    }
}
