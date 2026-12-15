using Cosmic;
using System.Numerics;
using static Checks.Program;

namespace Checks;

// One root and one child move on different schedules. Every other
// behaviour reads its inherited state without requesting writable access.
[Script(8031)]
public sealed class ScriptWriter : Behaviour,IPlayReady
{
    [Expose(1)] public ObjectReference Leaf;
    internal static bool Fault;
    internal static float Root(ulong tick)=>8+tick/8;
    internal static float Arm(ulong tick)=>4+tick/5;
    internal static bool Stand(ulong tick)=>(tick&16)==0;
    internal static bool Handle(ulong tick)=>(tick&4)!=0;
    private static void Put(ref Matrix4x4 pose,float value)=>pose.M41=value;

    public void OnReady(ScriptContext item)
    {
        if (item.ObjectId==1) Put(ref item.Local,Root(0));
        if (item.ObjectId==64)
        {
            ref var borrowed=ref item.Local;
            item.Visible=Handle(0);
            Put(ref borrowed,Arm(0));
        }
    }

    public override void FixedUpdate(ScriptContext item)
    {
        ulong now=item.Time.Tick,last=now-1;
        bool under=item.ObjectId>=64;
        Check(item.World.M41==Root(last)+(under ? Arm(last) : 0) &&
            item.VisibleInHierarchy==(Stand(last) && (!under || Handle(last))),"Stale inherited script inputs");
        if (item.ObjectId==1)
        {
            if (Root(now)!=Root(last)) Put(ref item.Local,Root(now));
            if (Stand(now)!=Stand(last)) item.Visible=Stand(now);
            Check(item.WorldOf(Leaf).M41==Root(last)+Arm(last) &&
                  item.VisibleOf(Leaf)==(Stand(last) && Handle(last)),"Stale reference-only leaf");
        }
        else if (item.ObjectId==64)
        {
            if (Arm(now)!=Arm(last)) item.Local.M41=Arm(now);
            if (Handle(now)!=Handle(last)) item.Visible=Handle(now);
        }
        else if (Fault && item.ObjectId==257 && now==40) item.Local.M44=0;
    }
}

[Script(8032)]
public sealed class ScriptReader : Behaviour
{
    public override void FixedUpdate(ScriptContext item)
    {
        ulong now=item.Time.Tick;
        Check(item.ObjectId==64 && item.Local.M41==ScriptWriter.Arm(now) &&
            item.Visible==ScriptWriter.Handle(now),"Later behaviour missed an earlier write");
    }
}

internal static class ScriptWriteChecks
{
    internal static void Run(string empty)
    {
        ulong inspected=0;
        const int steps=1024;
        foreach (int count in new[]{255,256,257,511,512,513,991})
        {
            using var game=new Project(empty,typeof(ScriptWriter).Assembly,true);
            Revision Now()=>game.State.Revision;
            var parts=new NewObject[count+1];
            parts[0]=new("Stand",Scripts:[8031],Fields:[ScriptField.Draft(8031,1,count)]);
            for (int i=1;i<count;++i)
            {
                int parent=i<63 ? 0 : i==63 ? 1 : 63;
                parts[i]=new("Arm",ParentIndex:parent,Scripts:i==63 ? [8031,8032] : [8031]);
            }
            parts[count]=new("Leaf",ParentIndex:63);
            game.CreateBatch(Now(),parts);
            ulong editing=game.WorldDigest(Now());
            if (count==257)
            {
                ScriptWriter.Fault=true;
                game.Play(Now());
                bool failed=false;
                try { game.Advance(Now(),40); }
                catch (InvalidOperationException) { failed=true; }
                finally { ScriptWriter.Fault=false; }
                Check(failed && !game.State.Playing && game.WorldDigest(Now())==editing,
                      "Invalid final row survived a rejected tick");
            }
            ulong? first=null;
            foreach (var mode in new[]{ProfileMode.Off,ProfileMode.Phases,ProfileMode.Scripts})
            {
                if (mode!=ProfileMode.Off) game.SetProfile(Now(),game.ReadProfile(0,[]).Version,mode,true);
                game.Play(Now());
                game.Advance(Now(),steps);
                inspected+=(ulong)count*steps;
                var leaf=game.Find((ulong)count+1);
                ulong world=game.WorldDigest(Now());
                first??=world;
                Check(first==world && game.ScriptAllocatedBytes==0 && leaf.World.M41==ScriptWriter.Root(steps)+ScriptWriter.Arm(steps) &&
                      leaf.VisibleInHierarchy==(ScriptWriter.Stand(steps) && ScriptWriter.Handle(steps)),
                      "Tracking changed the game or allocated in a fixed callback");
                if (mode!=ProfileMode.Off)
                {
                    var history=new TickSample[steps];
                    Check(game.ReadRecentProfile(history).Count==steps,"Missing script timings");
                    for (int i=0;i<steps;++i)
                    {
                        ref readonly var tick=ref history[i];
                        int moves=((i+1)%5==0 ? 1 : 0)+((i+1)%8==0 ? 1 : 0);
                        Check(tick.Tick==(ulong)i+1 && tick.Sparse==(i>0 && count>=256) && tick.Changes==moves &&
                              tick.Bindings==count+1 && tick.Rows==count+1 && tick.Callbacks.ManagedBytes==0,
                              "Wrong write mask, change count or allocation record");
                    }
                }
                game.Stop(Now());
                Check(game.WorldDigest(Now())==editing && game.State.CanUndo,"A script changed the authored scene");
            }
            game.Undo(Now());
            Check(game.State.Count==0,"Creation did not undo after stopping");
        }
        Console.WriteLine($"Verified {inspected} script inputs, ref writes, read-only descendants, rollback, undo and all profiler modes");
    }
}
