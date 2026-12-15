using Cosmic;
using System.Numerics;
using System.Runtime.InteropServices;
using static Checks.Program;

namespace Checks;

// Change one startup assumption at a time. Compare every pose and
// contact with starting the exact same document as the original scene.
[Script(8042)]
public sealed class DockItem : Behaviour, IPlayReady, IAfterPhysics
{
    [Expose(1)] public int Operation;
    [Expose(2)] public ObjectReference Flag;
    [Observe(3)] public int Updates;
    internal static int Owner,Started,Stopped,Ready;
    internal static Action? DuringStart;
    internal static BodyHandle Previous;
    private BodyHandle body;

    public DockItem()
    {
        Check(Owner==Environment.CurrentManagedThreadId,"Level loader ran a constructor");
    }

    public override void OnStart(ScriptContext item)
    {
        Check(Owner==Environment.CurrentManagedThreadId && !item.Physics.Available,
              "A standby physics world became live before startup");
        bool hasBody=item.Physics.TryGetAuthoredBody(1,out var definition);
        Check(hasBody==(Operation is not (5 or 7)) &&
              (!hasBody || definition.Motion==BodyMotion.Dynamic),"Lost authored physics");
        Check(item.Physics.TryGetAuthoredSettings(out var cfg)==(Operation is 1 or 8) &&
              (Operation!=1 || cfg.Workers==2),"Lost solver options");
        switch (Operation)
        {
            case 2: item.Local.Translation=new(2,6,0); break;
            case 3: item.Local=Matrix4x4.CreateRotationZ(.5f)*item.Local; break;
            case 4: item.Local.M31=BitConverter.UInt32BitsToSingle(BitConverter.SingleToUInt32Bits(item.Local.M31)^0x80000000u); break;
            case 5: case 7: case 10:
                body=item.Physics.AddBody(BodyDefinition.Dynamic(Collider.Sphere(.25f)));
                break;
            case 6: item.Physics.Configure(new PhysicsSettings { Gravity=new(0,-4,0), Workers=2 }); break;
            case 9: item.Local.M11=2; break;
        }
        DuringStart?.Invoke();
        ++Started;
    }

    public void OnReady(ScriptContext item)
    {
        ++Ready;
        Check(item.Physics.Available && item.Physics.Stats.Tick==0 &&
              item.Physics.TryGetBody(1,out var current) && (Operation is not (5 or 7) || current==body),
              "A replacement registration lost its slot");
        Check(item.Physics.TryGetBody(1,out body) && item.Physics.Pose(body).Position==item.Local.Translation,
              "The solver ignored an OnStart pose");
        if (Previous.ObjectId!=0)
        {
            bool refused=false;
            try { item.Physics.Pose(Previous); }
            catch (InvalidOperationException) { refused=true; }
            Check(refused,"Stale body handle reused");
        }
        if (Operation==8) throw new InvalidOperationException("Ready refused the solver");
        Check(Operation!=6 || item.Physics.Settings.Gravity.Y==-4,"OnStart options ignored");
        if (Flag.IsSet)
            Check(item.Spawns.TrySpawn(Flag,new(4,4,0),Quaternion.Identity,out _,1),"Cannot spawn a standby body");
        Previous=body;
    }

    public override void FixedUpdate(ScriptContext item)
    {
        if (item.Time.Tick==1) item.Physics.AddImpulse(body,new(.4f,0,0));
    }

    public void AfterPhysics(ScriptContext item)
    {
        ++Updates;
        Check(item.Physics.Stats.Tick==(ulong)Updates && item.Physics.Pose(body).ObjectId==1,
              "Stale AfterPhysics listener");
    }

    public override void OnStop() => ++Stopped;
}

internal static partial class LevelChecks
{
    private static string Dock(string start,string root,int op)
    {
        using var edit=new Project(start,Scripts);
        var sphere=BodyDefinition.Dynamic(Collider.Sphere(.25f));
        var owner=new NewObject("Probe",Local:Matrix4x4.CreateTranslation(0,4,0),Scripts:[8042],
            Fields:op==7 ? [new(8042,1,op)] : [new(8042,1,op),ScriptField.Draft(8042,2,2)])
        { Body=op is 5 or 7 ? null : sphere };
        if (op==7) edit.CreateBatch(edit.State.Revision,[owner]);
        else edit.CreateBatch(edit.State.Revision,[
            owner,
            new("Floor",Local:Matrix4x4.CreateTranslation(0,-1,0))
            { Body=BodyDefinition.Static(Collider.Box(new(16,1,16))) },
            new("Flag",Scripts:[8041]) { Body=sphere with { Flags=BodyFlags.StartSuspended } },
            new("Child",ParentIndex:2)
        ]);
        if (op is 1 or 8) edit.SetScenePhysics(edit.State.Revision,new PhysicsSettings { Workers=2 });
        string path=Path.Combine(root,$"Dock {op}.scene.json");
        edit.SaveNew(edit.State.Revision,path);
        return path;
    }

    private static void CompareLevel(Project live,Project reference,int op,ref int poses,ref int contacts)
    {
        Span<BodyPose> a=stackalloc BodyPose[6],b=stackalloc BodyPose[6];
        Span<Contact> c=stackalloc Contact[16],d=stackalloc Contact[16];
        int touches=0;
        for (int tick=0;tick<=240;++tick)
        {
            if (tick!=0)
            {
                reference.Advance(reference.State.Revision,1);
                live.Advance(live.State.Revision,1);
            }
            var x=live.State.Revision;
            var y=reference.State.Revision;
            int n=live.CopyBodyPoses(x,0,a);
            int k=live.CopyContacts(x,0,c);
            Check(n==(op==7 ? 1 : 5) && n==reference.CopyBodyPoses(y,0,b) &&
                  MemoryMarshal.AsBytes(a[..n]).SequenceEqual(MemoryMarshal.AsBytes(b[..n])) &&
                  k==reference.CopyContacts(y,0,d) && k<16 &&
                  MemoryMarshal.AsBytes(c[..k]).SequenceEqual(MemoryMarshal.AsBytes(d[..k])) &&
                  live.WorldDigest(x)==reference.WorldDigest(y) && x.Tick==y.Tick &&
                  live.PhysicsStatus(x)?.ContactEvents==(uint)k,"A switched solver diverged from direct play");
            touches+=k;
            poses+=n;
        }
        Check((op==7 || touches>=2) && live.Observe(live.State.Revision,1,8042)[0].Integer==240 &&
              live.ActivePhysicsSettings(live.State.Revision)==reference.ActivePhysicsSettings(reference.State.Revision),
              "Missing contacts, observations or physics settings");
        contacts+=touches;
    }

    private static async Task SolverHandoff(string empty,string root)
    {
        const int probes=10;
        string[] paths=[empty,..Enumerable.Range(1,probes).Select(i=>Dock(empty,root,i))];
        DockItem.Started=DockItem.Stopped=DockItem.Ready=0;
        DockItem.Previous=default;
        using var game=new Project(empty,Scripts,true);
        Revision Now()=>game.State.Revision;
        LevelActivation Install(PreparedLevel level)
        {
            DockItem.Owner=Environment.CurrentManagedThreadId;
            return game.ActivateLevel(Now(),level);
        }
        game.Play(Now());
        byte[] source=File.ReadAllBytes(paths[1]);
        var exact=new LevelBudget { PreparedBodies=5, PreparedWorkers=2, PreparedScratchBytes=4u<<20 };
        foreach (var cap in new[] {exact with { PreparedBodies=4 },exact with { PreparedWorkers=1 },
            exact with { PreparedScratchBytes=(4u<<20)-1 }})
            Reject<InvalidOperationException>(()=>game.PrepareLevel(Now(),source,cap),"physics exceeds");
        Reject<ArgumentOutOfRangeException>(()=>game.PrepareLevel(Now(),source,new() { Physics=(LevelPhysics)77 }));
        Reject<ArgumentOutOfRangeException>(()=>game.PrepareLevel(Now(),source,new() { PreparedBodies=65537 }));
        Check(DockItem.Started==0 && DockItem.Ready==0,"A rejected budget ran callbacks");

        int poses=0,contacts=0,changes=0,rejections=0,rebuilt=0;
        var strict=exact with { Physics=LevelPhysics.RequirePrepared };
        var cold=exact with { Physics=LevelPhysics.AtStartup,PreparedBodies=0,PreparedWorkers=0,PreparedScratchBytes=0 };
        foreach (var policy in new[] { exact,cold,strict })
        for (int op=1;op<=7;++op)
        {
            int before=DockItem.Started;
            var pending=game.PrepareLevelAsync(Now(),paths[op],policy);
            game.Advance(Now(),2);
            await using var loaded=await pending;
            Check(DockItem.Started==before && loaded.HasPreparedPhysics==(op!=7 && policy.Physics!=LevelPhysics.AtStartup),
                  "The loader leaked a callback or built an unexpected solver");
            if (policy==strict && op!=1)
            {
                var old=game.State;
                ulong hash=game.WorldDigest(Now());
                var status=game.PhysicsStatus(Now());
                Reject<InvalidOperationException>(()=>Install(loaded),"requires prepared physics");
                Check(game.State==old && hash==game.WorldDigest(Now()) && status==game.PhysicsStatus(Now()),
                      "An unplanned solver rebuild changed the previous world");
                ++rejections;
                continue;
            }
            var expected=policy==cold || op==7 ? LevelSolver.Started : op==1 ? LevelSolver.Prepared : LevelSolver.Rebuilt;
            var result=Install(loaded);
            Check(result.Solver==expected && result.PreviousCleanup==null,"Wrong physics activation path");
            if (result.Solver==LevelSolver.Rebuilt) ++rebuilt;
            ++changes;
            var release=loaded.DisposeAsync();
            using var reference=new Project(paths[op],Scripts,true);
            DockItem.Owner=Environment.CurrentManagedThreadId;
            reference.Play(reference.State.Revision);
            CompareLevel(game,reference,op,ref poses,ref contacts);
            reference.Stop(reference.State.Revision);
            await release;
        }
        foreach (var (index,message) in new[] { (8,"Ready refused"),(9,"rigid pose"),(10,"only one physics body") })
        {
            await using var loaded=await game.PrepareLevelAsync(Now(),paths[index]);
            var old=game.State;
            var status=game.PhysicsStatus(Now());
            Reject<InvalidOperationException>(()=>Install(loaded),message);
            Check(game.State==old && status==game.PhysicsStatus(Now()),"Solver failure escaped the standby scene");
            game.Advance(Now(),7);
            ++rejections;
        }

        // If a concurrent caller disposes a claimed level the native call
        // still pins the retiring storage. The new solver must outlive it.
        for (int i=0;i<8;++i)
        {
            var next=await Task.WhenAll(Enumerable.Range(0,4)
                .Select(_=>game.PrepareLevelAsync(Now(),paths[1],strict)));
            var first=next[i%next.Length];
            DockItem.DuringStart=()=>Task.Run(first.Dispose).GetAwaiter().GetResult();
            try { Check(Install(first).Solver==LevelSolver.Prepared,"Receiver lost the solver during adoption"); }
            finally { DockItem.DuringStart=null; }
            var closed=next.Select(x=>x.DisposeAsync().AsTask()).ToArray();
            game.Advance(Now(),48);
            Check(game.PhysicsStatus(Now()) is { Tick:48,Bodies:5 } &&
                  game.ActivePhysicsSettings(Now())?.Workers==2,"A discarded level closed the live solver");
            await Task.WhenAll(closed);
        }
        await using var plain=await game.PrepareLevelAsync(Now(),empty,strict);
        Check(!plain.HasPreparedPhysics && Install(plain).Solver==LevelSolver.None &&
              game.PhysicsStatus(Now())==null,"An empty level retained the old solver");
        game.Stop(Now());
        Check(DockItem.Started==DockItem.Stopped && DockItem.Ready>0 && !game.State.Playing && game.State.Count==0,
              "Leaked physics callback lifetime");
        DockItem.Previous=default;
        Console.WriteLine($"{changes} switches matched direct play over {poses} poses and {contacts} contacts, "+
                          $"{rebuilt} solver rebuilds, {rejections} startup rejections, 8 disposal races");
    }
}
