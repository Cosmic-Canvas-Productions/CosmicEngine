using Cosmic;
using System.IO;
using System.Numerics;

[assembly: SaveOnCheckpoint(0)]
[assembly: GameAction(1, "Sail", "Key.Space", "Mouse.Left", "Pad.South")]
[assembly: GameAction(2, "Restart", "Key.R", "Pad.North")]

namespace Moonwake;

// One harbor per Play. Every actor joins this session during OnStart.
// Only the ferry persists. Reusable objects have no save records of their own.
internal sealed class Harbor
{
    internal Ferry Ferry=null!;
}

[Script(7401)]
public sealed class Ferry : Behaviour,IPlayReady,IAfterPhysics,ISaveState
{
    [Expose(1)] public ObjectReference Lantern;
    [Expose(2,Minimum=8.5,Maximum=14)] public float Speed=9.6f;
    [Expose(3,Minimum=86,Maximum=130)] public int Interval=96;

    [Observe(10)] public int Wave=1;
    [Observe(11)] public int Caught;
    [Observe(12)] public int Score;
    [Observe(13)] public bool Playing;
    [Observe(14)] public bool Complete;
    [Observe(15)] public int Issued;
    [Observe(16)] public int Settled;
    [Observe(17)] public int Cleared;
    [Observe(18)] public bool Retry;
    [Observe(19)] public float Position;
    [Observe(20)] public float NextX;
    [Observe(21)] public int LitMask;
    [Observe(22)] public int MissMask;

    private const int PerWave=6,Goal=4,Waves=3,Full=(1<<PerWave)-1;
    private const float Lane=1.6f;
    private static ReadOnlySpan<sbyte> Course=>
        [0,-1,-2,0,1,2, 1,2,0,-2,-1,1, 0,-2,1,-1,2,0];
    internal float Descent=>2.85f+.52f*(Wave-1);
    internal float Lean { get; private set; }
    internal float Flash { get; private set; }
    private Vector3 home;
    private BodyHandle ferry;
    private int wait,bank;
    private bool pending;
    private struct Crossing
    {
        internal SpawnHandle Handle;
        internal BodyHandle Body;
    }
    private readonly Crossing[] crossings=new Crossing[PerWave];
    private static int Count(int bits)=>BitOperations.PopCount((uint)bits);

    // Checkpoint one six-bit pattern per completed wave. A mid-wave save
    // restores the last safe departure, never an old solver or spawn handle.
    public uint StateVersion=>1;
    public void WriteState(StateWriter writer)=>writer.Write(bank);
    public void ReadState(ref StateReader reader,uint version,ulong savedTick)
    {
        if (version!=1) throw new InvalidDataException("Unknown Moonwake save version");
        int data=reader.ReadInt32();
        if ((uint)data>=1u<<(PerWave*Waves)) throw new InvalidDataException("Unknown score bits");
        int credited=0;
        for (int i=0;i<Waves;++i)
        {
            int lamps=(data>>(PerWave*i))&Full;
            if (lamps==0) continue;
            if (Count(lamps)<Goal || i!=credited) throw new InvalidDataException("Incomplete wave in save");
            ++credited;
        }
        if (savedTick<(ulong)(credited*PerWave)) throw new InvalidDataException("Invalid checkpoint tick");
        Cleared=credited;
        bank=data;
    }

    private void Save(ScriptContext item)
    {
        pending=item.Checkpoint.Phase==CheckpointPhase.Writing;
        if (!pending) item.TryRequestCheckpoint();
    }

    private void Depart()
    {
        Retry=false;
        Complete=Cleared==Waves;
        Wave=Math.Min(Cleared+1,Waves);
        Score=Count(bank);
        LitMask=Complete ? (bank>>(PerWave*(Waves-1)))&Full : 0;
        MissMask=Complete ? Full^LitMask : 0;
        Caught=Count(LitMask);
        Issued=Settled=Complete ? PerWave : 0;
        Playing=false;
        wait=0;
        NextX=Complete ? 0 : Target(0);
    }

    public override void OnStart(ScriptContext item)
    {
        var harbor=item.Shared<Harbor>();
        if (harbor.Ferry!=null) throw new InvalidOperationException("Keep one ferry in the harbor");
        harbor.Ferry=this;
        if (!item.Physics.TryGetAuthoredBody(item.ObjectId,out var boat) ||
            boat.Motion!=BodyMotion.Kinematic || boat.Shape.Type!=ColliderKind.Box ||
            (boat.Flags&(BodyFlags.Sensor|BodyFlags.StartSuspended))!=BodyFlags.Sensor ||
            !item.Physics.TryGetAuthoredBody(Lantern.Id,out var lamp) ||
            lamp.Motion!=BodyMotion.Dynamic || lamp.Shape.Type!=ColliderKind.Sphere ||
            (lamp.Flags&BodyFlags.StartSuspended)==0 || lamp.LinearDamping!=0 || lamp.GravityFactor!=0 ||
            (boat.Mask & (1u<<(int)lamp.Layer))==0 || (lamp.Mask & (1u<<(int)boat.Layer))==0)
            throw new InvalidOperationException("Connect a kinematic box sensor to the suspended lantern sphere");
        Depart();
    }

    public void OnReady(ScriptContext item)
    {
        if (!item.Physics.TryGetBody(item.ObjectId,out ferry) ||
            !item.Spawns.TryGetStats(Lantern,out var stats) || stats.Available<4)
            throw new InvalidOperationException("Reserve four lanterns for the ferry");
        var pose=item.Physics.Pose(ferry);
        if (Math.Abs(pose.Rotation.W)<.99999f) throw new InvalidOperationException("Keep the ferry upright");
        home=pose.Position;
        Position=home.X;
        NextX=Complete ? 0 : Target(0);
    }

    private float Target(int n)=>home.X+Lane*Course[(Wave-1)*PerWave+n];

    // Tag identifies the drop within this wave. The handle distinguishes
    // repeated uses of the same physical lantern, including after a retry.
    internal void Arrive(int index,SpawnHandle handle,BodyHandle body)
    {
        ref var entry=ref crossings[index];
        if (entry.Handle!=handle || entry.Body.ObjectId!=0 || body.ObjectId!=handle.ObjectId)
            throw new InvalidOperationException("Unexpected lantern activation");
        entry.Body=body;
    }

    internal void Release(int index,SpawnHandle handle)
    {
        ref var entry=ref crossings[index];
        if (entry.Handle!=handle) throw new InvalidOperationException("Unexpected lantern retirement");
        entry=default;
    }

    private void Launch(ScriptContext item)
    {
        float x=Target(Issued);
        var position=new Vector3(x,home.Y+3.33f,home.Z);
        ref var entry=ref crossings[Issued];
        if (entry.Handle.ObjectId!=0 ||
            !item.Spawns.TrySpawn(Lantern,position,Quaternion.Identity,out entry.Handle,(uint)(Issued+1)))
            throw new InvalidOperationException("No lantern ready at the pier");
        ++Issued;
        wait=Interval-12*(Wave-1);
    }

    public override void FixedUpdate(ScriptContext item)
    {
        if (pending) Save(item);
        bool restart=item.Buttons.Pressed(2);
        if (restart)
        {
            foreach (ref var entry in crossings.AsSpan())
                if (entry.Handle.ObjectId!=0 && !item.Spawns.TryRetire(entry.Handle))
                    throw new InvalidOperationException("Could not recall a lantern");
            Cleared=bank=0;
            Depart();
            Lean=Flash=0;
            Save(item);
        }
        else if (!Complete && !Playing && item.Buttons.Pressed(1))
        {
            Depart();
            Playing=true;
        }

        float dt=(float)item.Time.DeltaSeconds;
        Flash=Math.Max(0,Flash-3.1f*dt);
        float input=Complete || restart ? 0 : item.Move.X;
        float x=restart ? home.X : Math.Clamp(Position+input*Speed*dt,home.X-2*Lane,home.X+2*Lane);
        Lean+=(input-Lean)*Math.Min(1,dt*17);
        if (x!=Position) item.Physics.MoveKinematic(ferry,new(x,home.Y,home.Z),Quaternion.Identity);
        if (!Playing || Issued==PerWave) return;
        if (wait==0) Launch(item);
        --wait;
    }

    private static bool CaughtBy(PhysicsContext world,ulong owner,ulong lamp)
    {
        foreach (ref readonly var contact in world.Contacts)
            if (contact.Sensor && contact.Transition==ContactTransition.Added &&
                (contact.First==owner && contact.Second==lamp || contact.Second==owner && contact.First==lamp))
                return true;
        return false;
    }

    public void AfterPhysics(ScriptContext item)
    {
        var physics=item.Physics;
        Position=physics.Pose(ferry).Position.X;
        if (!Playing) return;
        for (int i=0;i<Issued;++i)
        {
            int bit=1<<i;
            if (((LitMask|MissMask)&bit)!=0) continue;
            ref var entry=ref crossings[i];
            if (entry.Body.ObjectId==0) continue; // queued until the next boundary
            bool hit=CaughtBy(physics,ferry.ObjectId,entry.Body.ObjectId);
            if (!hit && physics.Pose(entry.Body).Position.Y>home.Y-.54f) continue;
            if (!item.Spawns.TryRetire(entry.Handle)) throw new InvalidOperationException("Inactive lantern");
            ++Settled;
            if (hit)
            {
                LitMask|=bit;
                ++Caught;
                ++Score;
                Flash=1;
            }
            else MissMask|=bit;
        }
        if (Settled!=PerWave)
        {
            int next=BitOperations.TrailingZeroCount((uint)~(LitMask|MissMask));
            NextX=Target(next);
            return;
        }
        NextX=0;
        Playing=false;
        Retry=Caught<Goal;
        if (Retry) return;
        bank|=LitMask<<(Cleared*PerWave);
        Complete=++Cleared==Waves;
        Save(item);
    }
}
