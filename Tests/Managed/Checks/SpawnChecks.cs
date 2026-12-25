using Cosmic;
using System.Numerics;
using static Checks.Program;

namespace Checks;

// One FIFO pool with a linked script child, one unscripted grandchild
// and an external reference. All three are reused for the entire run.
[Script(2850)]
public sealed class Orchard : Behaviour,IPlayReady,IAfterPhysics
{
    [Expose(1)] public ObjectReference Root;
    [Expose(2)] public ObjectReference Leaf;
    [Expose(3)] public int Mode;
    internal static int Fault,Starts,Stops,Appeared,Departed,Steps,After;
    internal static SpawnHandle Previous;
    internal static ObjectReference OldTemplate;
    private readonly SpawnHandle[] handles=new SpawnHandle[3];
    private SpawnHandle expired;

    private void Queue(SpawnContext book,int i)
    {
        var old=handles[i];
        Check(book.Status(old)==SpawnStatus.Invalid &&
              book.TrySpawn(Root,new(8*i+2,1,-1),Quaternion.Identity,out handles[i],(uint)(10+i)),
              "Unable to rent the next instance");
        var item=handles[i];
        Check(item.ObjectId==(i==0 ? 2ul : 3ul*(ulong)i+3) && item.Serial==old.Serial+1 && item!=old &&
              book.Status(item)==SpawnStatus.Queued && !book.TryRetire(item) &&
              !book.TryGetWorld(item,out _) && book.Status(old)==SpawnStatus.Invalid && !book.TryRetire(old),
              "Invalid FIFO order or premature handle reuse");
    }

    public override void OnStart(ScriptContext item)
    {
        if (Mode!=0) item.Physics.Configure(new PhysicsSettings { Gravity=Vector3.Zero,Workers=1 });
        if (Fault==1) item.Spawns.TryRetire(default);
        Check(item.Spawns.Current==default && item.Spawns.Status(Previous)==SpawnStatus.Invalid,
              "Old handle remained valid");
    }

    public void OnReady(ScriptContext item)
    {
        var book=item.Spawns;
        Check(!book.TryGetStats(default,out _) && !book.TryGetStats(Leaf,out _) &&
              !book.TryGetStats(OldTemplate,out _) && !book.TryRetire(Previous) &&
              !book.TrySpawn(Leaf,default,Quaternion.Identity,out _) &&
              book.TryGetStats(Root,out var pool) && pool==new SpawnStats(2,3,0,0,0) &&
              !item.VisibleOf(Leaf) && !item.VisibleOf(Root),"Bad initial membership");
        if (Fault==2) book.TrySpawn(Root,new(float.NaN,0,0),Quaternion.Identity,out _);
        if (Fault==3) book.TrySpawn(Root,default,default,out _);
        for (int i=0;i<handles.Length;++i) Queue(book,i);
        Check(book.TryGetStats(Root,out pool) && pool.Queued==3 && pool.Available==0 &&
            !book.TrySpawn(Root,default,Quaternion.Identity,out var missing) && missing==default,
            "Pool overflow changed the next handle");
        Check(book.Spawn(new(Root,default,Quaternion.Identity),out missing)==new SpawnResult(SpawnFailure.Exhausted,0) &&
              missing==default && book.TryGetStats(Root,out pool) && pool is
              { Exhaustions:2,LastExhaustionTick:0,Available:0,Queued:3 } &&
              book.Spawn(new(Leaf,default,Quaternion.Identity),out _).Failure==SpawnFailure.UnknownTemplate &&
              book.Spawn(new(Root,default,default),out _).Failure==SpawnFailure.InvalidPose,
              "A capacity rejection was confused with invalid input");
        if (Mode!=0)
            Check(item.Physics.Stats is { Suspended:3,Active:0,Bodies:3 },"Pool started in the solver");
        Check(Previous!=handles[0] && book.Status(Previous)==SpawnStatus.Invalid,"Handle crossed projects");
        OldTemplate=Root;
        Previous=handles[0];
    }

    public override void FixedUpdate(ScriptContext item)
    {
        var book=item.Spawns;
        var tick=item.Time.Tick;
        int i=(int)((tick-1)/2%3);
        Check(book.TryGetStats(Root,out var pool) && pool.Queued==0 && pool.Retiring==0 &&
              book.Status(expired)==SpawnStatus.Invalid && !book.TryRetire(expired),
              "Expired lifetime accepted during update");
        if ((tick&1)!=0)
        {
            var handle=handles[i];
            Check(pool.Active==3 && book.Status(handle)==SpawnStatus.Active &&
                  book.TryRetire(handle) && book.Status(handle)==SpawnStatus.Retiring && !book.TryRetire(handle),
                  "Duplicate retirement or missing activation");
            Check(!book.TrySpawn(Root,default,Quaternion.Identity,out _) &&
                  book.TryGetStats(Root,out pool) &&
                  pool==new SpawnStats(2,3,0,2,1) { Exhaustions=3+tick/2,LastExhaustionTick=tick },
                  "Reused a slot on its retiring tick");
            expired=handle;
        }
        else
        {
            int survivor=(i+1)%3;
            Check(pool.Active==2 && pool.Available==1 && book.Status(handles[i])==SpawnStatus.Invalid &&
                  !book.TryGetWorld(handles[i],out _) &&
                  book.TryGetWorld(handles[survivor],out var world) &&
                  Math.Abs(world.M41-(8*survivor+2))<.2f,"World snapshot or free count changed");
            if (Mode==0) Queue(book,i);
        }
    }

    public void AfterPhysics(ScriptContext item)
    {
        var tick=item.Time.Tick;
        bool even=(tick&1)==0;
        var stats=item.Physics.Stats;
        Check(stats.Suspended==(even ? 1u : 0u) && stats.MembershipChanges==(tick==1 ? 3u : 1u),
              "Visibility and physics diverged");
        if (even) Queue(item.Spawns,(int)((tick-1)/2%3));
    }
}

[Script(2851,PoolSize=3)]
public sealed class Fruit : Behaviour,IPlayReady,ISpawnListener,IAfterPhysics
{
    [Expose(1)] public ObjectReference Leaf;
    [Expose(2)] public ObjectReference Source;
    [Expose(3)] public int Mode;
    [Observe(4)] public int Uses;
    [Observe(5)] public int Age;
    [Observe(6)] public bool Live;
    private BodyHandle body;
    private SpawnHandle token;
    internal static ulong LastStart,LastEnd;

    public override void OnStart(ScriptContext item)
    {
        ++Orchard.Starts;
        Check(!item.Visible && !item.VisibleInHierarchy && item.ObjectId+2==Leaf.Id && Source.Id==1 &&
              !item.VisibleOf(Leaf) && item.VisibleOf(Source),"Wrong reference after expansion");
        if (Mode==2)
            body=item.Physics.AddBody(BodyDefinition.Dynamic(Collider.Sphere(.25f)) with
                { Flags=Orchard.Fault==4 ? BodyFlags.StartSuspended : BodyFlags.None,
                  LinearVelocity=Orchard.Fault==4 ? Vector3.UnitX : default });
        if (Orchard.Fault==5) item.Visible=true;
    }

    public void OnReady(ScriptContext item)
    {
        Check(item.Spawns.Current==default && item.Spawns.Tag==0 && item.Spawns.AgeTicks==0 &&
              item.Spawns.StartRotation==Quaternion.Identity,"Queued item visible during OnReady");
        if (Mode!=0)
            Check(item.Physics.TryGetBody(item.ObjectId,out body) && item.Physics.Pose(body).Suspended,
                  "Body did not start suspended");
    }

    public void OnSpawn(ScriptContext item)
    {
        var book=item.Spawns;
        var handle=book.Current;
        Check(!Live && item.Visible && !item.VisibleInHierarchy && !item.VisibleOf(Leaf) &&
              handle.ObjectId==item.ObjectId && book.Status(handle)==SpawnStatus.Active &&
              book.AgeTicks==0 && book.Tag is >=10 and <=12 && book.StartRotation==Quaternion.Identity &&
              !book.TryGetWorld(handle,out _) && book.Status(token)==SpawnStatus.Invalid,
              "Leaked root state on activation");
        token=handle;
        ++Uses;
        ++Orchard.Appeared;
        LastStart=item.ObjectId;
        Live=true;
        Age=0;
        if (Orchard.Fault==6) book.TryRetire(handle);
        if (Orchard.Fault==7) item.Visible=false;
        if (Orchard.Fault==8) throw new InvalidOperationException("Bad activation");
        if (Mode!=0)
        {
            if (Orchard.Fault==9) item.Physics.Resume(body);
            item.Physics.AddImpulse(body,Vector3.UnitX);
        }
        else Check(item.Local.Translation==book.StartPosition,"Wrong visual placement");
    }

    public override void FixedUpdate(ScriptContext item)
    {
        ++Orchard.Steps;
        var book=item.Spawns;
        Check(Live && book.Current==token && book.AgeTicks==(ulong)Age &&
              item.VisibleInHierarchy==(Age!=0) && item.Visible && book.Tag==(item.ObjectId==2 ? 10ul : item.ObjectId/3+9),
              "Inactive, mistimed or misidentified script invocation");
        if (Age!=0)
            Check(book.TryGetWorld(token,out var pose) && pose==item.World &&
                  item.WorldOf(Leaf).M41-pose.M41 is >.9f and <1.1f,"Stale transform in a reused branch");
        ++Age;
    }

    public void AfterPhysics(ScriptContext item)
    {
        ++Orchard.After;
        var pose=item.Physics.Pose(body);
        Check(Live && item.Spawns.Current==token && !pose.Suspended && pose.LinearVelocity.X>.97f &&
              pose.LinearVelocity.X<1.01f && pose.Position.X>item.Spawns.StartPosition.X,
              "Inactive callback or old momentum on resume");
    }

    public void OnDespawn(ScriptContext item)
    {
        Check(Live && !item.Visible && item.VisibleInHierarchy && item.Spawns.Current==token &&
              item.Spawns.Status(token)==SpawnStatus.Retiring && LastEnd==item.ObjectId,
              "Wrong retirement order or lifetime");
        Live=false;
        ++Orchard.Departed;
        if (Orchard.Fault==10) throw new InvalidOperationException("Bad retirement");
    }

    public override void OnStop() => ++Orchard.Stops;
}

[Script(2852)]
public sealed class FruitBranch : Behaviour,IPlayReady,ISpawnListener
{
    [Expose(1)] public ObjectReference Root;
    private bool live;

    public void OnReady(ScriptContext item)
    {
        Check(item.Visible && !item.VisibleInHierarchy && item.ObjectId==Root.Id+1,
              "Wrong child reference or inheritance");
        item.Local.M42=.25f;
        item.Visible=false;
    }

    public void OnSpawn(ScriptContext item)
    {
        Check(!live && item.Spawns.Current.ObjectId==Root.Id && Fruit.LastStart==Root.Id &&
              item.Local.M42==.25f && !item.Visible && !item.VisibleInHierarchy &&
              item.Spawns.TryGetStats(Root,out var pool) && pool.TemplateId==2,
              "Child missed its root activation or did not reset");
        live=true;
        item.Visible=true;
    }

    public override void FixedUpdate(ScriptContext item)
    {
        Check(live && item.Visible && item.Spawns.Current.ObjectId==Root.Id,"Dormant child ran");
        item.Local.M42+=1;
    }

    public void OnDespawn(ScriptContext item)
    {
        Check(live && item.Spawns.Current.ObjectId==Root.Id && item.VisibleInHierarchy &&
              item.Local.M42>.25f,"Child retired without running");
        Fruit.LastEnd=Root.Id;
        live=false;
    }
}

internal static partial class BodyChecks
{
    private static void BuildOrchard(Project game,int mode)
    {
        BodyDefinition? body=mode==1 ? BodyDefinition.Dynamic(Collider.Sphere(.25f)) with
            { Flags=BodyFlags.StartSuspended } : null;
        game.CreateBatch(game.State.Revision,[
            new("Orchard",Scripts:[2850],Fields:[ScriptField.Draft(2850,1,1),ScriptField.Draft(2850,2,3),new(2850,3,mode)]),
            new("Fruit",Scripts:[2851],Fields:[ScriptField.Draft(2851,1,3),ScriptField.Draft(2851,2,0),new(2851,3,mode)])
                { Body=body },
            new("Branch",ParentIndex:1,Local:Matrix4x4.CreateTranslation(1,0,0),Scripts:[2852],
                Fields:[ScriptField.Draft(2852,1,1)]),
            new("Leaf",ParentIndex:2),
            new("Camera",Camera:new(1.05f))
        ]);
    }

    private static void LaunchOrchard(string empty,string root,int mode)
    {
        using var game=new Project(empty,typeof(Orchard).Assembly,true);
        Revision Now()=>game.State.Revision;
        BuildOrchard(game,mode);
        string file=Path.Combine(root,$"Orchard{mode}.scene.json");
        game.SaveNew(Now(),file);
        var original=game.WorldDigest(Now());
        Check(game.State.Count==5 && game.ScriptTypes.Single(t=>t.Id==2851).PoolSize==3,
              "Missing pool declaration");
        int ticks=mode==0 ? 65536 : 4096;
        ulong digest=0;
        var samples=new TickSample[Project.ProfileHistory];
        foreach (var profile in new[]{ProfileMode.Off,ProfileMode.Phases,ProfileMode.Scripts})
        {
            Orchard.Steps=Orchard.After=Orchard.Starts=Orchard.Stops=Orchard.Appeared=Orchard.Departed=0;
            game.SetProfile(Now(),game.ReadProfile(0,[]).Version,profile,true);
            game.Play(Now());
            Check(game.State.Count==11 && !game.Find(2).Visible && !game.Find(10).VisibleInHierarchy &&
                  Orchard.Starts==3 && Orchard.Appeared==0,"Play did not prepare inactive branches");
            game.Advance(Now(),1);
            Check(game.Find(2).Visible && game.Find(7).VisibleInHierarchy && game.Find(11).World.M42==2.25f,
                  "Released a retiring branch one tick early or missed its visual transform");
            game.Advance(Now(),1);
            Check(!game.Find(2).Visible && !game.Find(4).VisibleInHierarchy && game.Find(6).Visible &&
                  Orchard.Steps==5 && Orchard.Departed==1,"Resumed a branch during its retirement tick");
            game.Advance(Now(),1);
            Check(game.Find(4).VisibleInHierarchy && game.Find(4).World.M42==2.25f && Orchard.Appeared==4,
                  "Restored child pose or visibility differed");
            game.Advance(Now(),(uint)(ticks-3));
            ulong value=game.WorldDigest(Now());
            Check((profile==ProfileMode.Off || value==digest) && Orchard.Steps==ticks*5/2 &&
                  Orchard.Appeared==ticks/2+2 && Orchard.Departed==ticks/2 &&
                  Orchard.After==(mode==0 ? 0 : Orchard.Steps),"Profile changed scheduling or activated a dormant script");
            digest=value;
            var recent=game.ReadRecentProfile(samples);
            Check(recent.Count==(profile==ProfileMode.Off ? 0 : Project.ProfileHistory),"Incomplete profiling");
            for (int i=0;i<recent.Count;++i)
            {
                ref readonly var tick=ref samples[i];
                Check(tick.FailedStage==TickStage.Complete && tick.Bindings==7 &&
                      tick.Callbacks.MembershipChanges==(mode==0 ? 0u : 1u) &&
                      tick.Callbacks.Simulated==(mode!=0) && tick.Callbacks.ManagedBytes==0 &&
                      (profile!=ProfileMode.Scripts || tick.Callbacks.SlowObject>0),
                      "Spawn callback metrics disagree with the solver");
            }
            Check(game.ScriptAllocatedBytes==0,
                $"Spawn callback allocated {game.ScriptAllocatedBytes} bytes, mode {mode}, profile {profile}");
            game.Stop(Now());
            Check(Orchard.Stops==3 && game.WorldDigest(Now())==original && game.State.Count==5 &&
                  game.Find(2).Visible && game.Find(3).World.M42==0,"Failed to restore authored branches");
        }
        var replay=InputReplay.Capture(game.Actions,new TickInput[ticks],digest);
        string recording=Path.Combine(root,$"Orchard{mode}.creplay");
        replay.SaveNew(recording);
        using (var independent=new Project(file,typeof(Orchard).Assembly,true,1))
        {
            independent.Play(independent.State.Revision);
            Check(independent.AdvanceReplay(independent.State.Revision,replay)==digest &&
                  independent.ScriptAllocatedBytes==0,"Fresh project replay changed a pooled branch");
            independent.Stop(independent.State.Revision);
        }
        game.Undo(Now());
        Check(game.State.Count==0,"Play entered undo history");
        game.Redo(Now());
        Check(game.State.Count==5 && game.WorldDigest(Now())==original,"Undo lost a prototype");
        Console.WriteLine($"Spawned mode {mode}, {ticks} ticks x 4, world={digest:x16}, zero measured callback bytes");
    }

    private static void FaultOrchard(string empty)
    {
        using var game=new Project(empty,typeof(Orchard).Assembly,true);
        Revision Now()=>game.State.Revision;
        BuildOrchard(game,2);
        ulong authored=game.WorldDigest(Now());
        foreach (var (fault,reason) in new (int,string)[] {
            (1,"Request spawns"),(2,"finite spawn"),(3,"unit rotation"),(4,"suspended root"),
            (5,"controls visibility"),(6,"Request spawns"),(7,"controls visibility"),(8,"Bad activation"),
            (9,"controls membership"),(10,"Bad retirement") })
        {
            Orchard.Fault=fault;
            Reject(()=>{game.Play(Now());game.Advance(Now(),3);},reason);
            Check(!game.State.Playing && game.State.Count==5 && game.WorldDigest(Now())==authored,
                  "Spawn failure leaked changes into the editor");
        }
        Orchard.Fault=0;
        game.Play(Now());
        game.Advance(Now(),6);
        game.Stop(Now());
        Check(game.WorldDigest(Now())==authored,"Unable to recover after a failed pool callback");
        Console.WriteLine("Recovered from 10 invalid requests, body ownership and listener failures");
    }

    internal static async Task SpawnChecks(string directory,string tools)
    {
        var root=Directory.CreateDirectory(Path.Combine(directory,"Spawns-"+Guid.NewGuid().ToString("N"))).FullName;
        var empty=Path.Combine(root,"Empty.scene.json");
        File.WriteAllText(empty,"{\"cosmicScene\":1,\"lastId\":\"0\",\"objects\":[]}");
        for (int i=0;i<=2;++i) LaunchOrchard(empty,root,i);
        FaultOrchard(empty);
        GameplayChecks.Run(root);
        InspectPools(empty);
        InheritedPools(empty);
        MixedListeners(empty);
        await InspectAgent(root,tools);
    }
}
