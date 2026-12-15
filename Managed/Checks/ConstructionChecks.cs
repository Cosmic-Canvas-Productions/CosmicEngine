using Cosmic;
using static Checks.Program;

namespace Checks;

// Keep the counters outside the behaviour. Reading one must never
// accidentally trigger its static constructor before a level is active.
internal static class AssemblyOrder
{
    internal static int Owner, Initialized, Constructors, Listeners, Starts, Stops, Refuse;
    internal static void RequireOwner() =>
        Check(Owner==Environment.CurrentManagedThreadId,"Behaviour ran on a loading thread");
}

[Script(8043)]
public sealed class Beam : Behaviour,IPlayReady
{
    [Expose(1)] public int Index;
    [Observe(2)] public int Order;
    private readonly int serial;
    static Beam()
    {
        AssemblyOrder.RequireOwner();
        ++AssemblyOrder.Initialized;
    }
    public Beam()
    {
        AssemblyOrder.RequireOwner();
        serial=++AssemblyOrder.Constructors;
        if (serial==AssemblyOrder.Refuse) throw new InvalidOperationException("Beam constructor refused");
    }
    public override void OnStart(ScriptContext item)
    {
        AssemblyOrder.RequireOwner();
        Check(Index==serial && item.ObjectId==(ulong)Index && Index==++AssemblyOrder.Starts,
              "Wrong field, constructor or startup order");
        Order=serial;
        if (serial%3==0 || serial==1) item.Local.M41=serial;
        if (serial%17==0) item.Visible=false;
    }
    public void OnReady(ScriptContext item)
    {
        if (serial%5==0) item.Local.M42=-serial;
        if (serial%23==0) item.Visible=true;
    }
    public override void OnStop() => ++AssemblyOrder.Stops;
}

[Script(8044)]
public sealed class Meter : Behaviour
{
    private readonly int previous;
    public Meter()
    {
        AssemblyOrder.RequireOwner();
        previous=AssemblyOrder.Constructors;
        Check((previous&63)==0,"Lost mixed constructor order");
        ++AssemblyOrder.Listeners;
    }
    public override void OnStart(ScriptContext item)
    {
        Check(previous==(int)item.ObjectId && AssemblyOrder.Starts==previous,"Lost mixed startup order");
        item.Local.M43=previous;
    }
}

internal static partial class LevelChecks
{
    private static string NewBeams(string empty,string root,int count)
    {
        using var edit=new Project(empty,Scripts);
        for (int first=1;first<=count;first+=1024)
        {
            var batch=new NewObject[Math.Min(1024,count-first+1)];
            for (int i=0;i<batch.Length;++i)
            {
                int id=first+i;
                batch[i]=new("Beam",Scripts:id%64==0 ? [8043,8044] : [8043],Fields:[new(8043,1,id)]);
            }
            edit.CreateBatch(edit.State.Revision,batch);
        }
        string path=Path.Combine(root,$"Beam {count}.scene.json");
        edit.SaveNew(edit.State.Revision,path);
        return path;
    }

    private static void ResetConstruction(int refuse=0)
    {
        AssemblyOrder.Owner=Environment.CurrentManagedThreadId;
        AssemblyOrder.Constructors=AssemblyOrder.Listeners=AssemblyOrder.Starts=AssemblyOrder.Stops=0;
        AssemblyOrder.Refuse=refuse;
    }

    private static async Task Construction(string empty,string root)
    {
        int instances=0;
        using var game=new Project(empty,Scripts,true);
        Revision Now()=>game.State.Revision;
        game.Play(Now());
        bool first=true;
        foreach (int count in new[] { 16384,255,256,257,511,512,513,8192 })
        {
            ResetConstruction();
            AssemblyOrder.Owner=0;
            string file=NewBeams(empty,root,count);
            var expected=Now();
            var requests=Enumerable.Range(0,4).Select(_=>game.PrepareLevelAsync(expected,file)).ToArray();
            game.Advance(expected,8);
            var candidates=await Task.WhenAll(requests);
            Check(AssemblyOrder.Initialized==(first ? 0 : 1) && AssemblyOrder.Constructors==0 &&
                  AssemblyOrder.Listeners==0,"A constructor escaped preparation");
            first=false;
            int missing=count>256 ? 257 : count;
            ResetConstruction(missing);
            var same=game.State;
            Reject<InvalidOperationException>(()=>game.ActivateLevel(Now(),candidates[0]),"Beam constructor refused");
            Check(AssemblyOrder.Starts==0 && AssemblyOrder.Stops==0 && AssemblyOrder.Constructors==missing &&
                  same==game.State,"Failed construction started scripts or lost the game");
            var log=new DiagnosticEntry[Project.MaxDiagnosticPage];
            var page=game.ReadDiagnostics(0,log);
            Check(log.Take((int)page.Count).Any(x=>x.Failed && x.ObjectId==(ulong)missing && x.Script==8043 &&
                  x.Phase==LogPhase.Bind && x.Message.Contains("Beam constructor refused")),
                  "Lost constructor diagnostic");
            ResetConstruction();
            var result=game.ActivateLevel(Now(),candidates[1]);
            Check(result.PreviousCleanup==null && result.Solver==LevelSolver.None && AssemblyOrder.Initialized==1 &&
                  AssemblyOrder.Constructors==count && AssemblyOrder.Starts==count && AssemblyOrder.Listeners==count/64,
                  "Incorrect construction count");
            instances+=count+count/64;
            await Task.WhenAll(candidates.Select(item=>item.DisposeAsync().AsTask()));
            var observed=new ScriptField[1];
            for (int id=1;id<=count;++id)
            {
                var item=game.Find((ulong)id);
                Check(item.World.M41==(id%3==0 || id==1 ? id : 0) && item.World.M42==(id%5==0 ? -id : 0) &&
                      item.World.M43==(id%64==0 ? id : 0) && item.VisibleInHierarchy==(id%17!=0 || id%23==0) &&
                      game.ReadObservations(Now(),8043,[(ulong)id],observed)==1 && observed[0].Integer==id,
                      "Lost startup writes or mixed observations");
            }
            game.Advance(Now(),64);
            await using var clear=await game.PrepareLevelAsync(Now(),empty);
            Check(game.ActivateLevel(Now(),clear).PreviousCleanup==null &&
                  AssemblyOrder.Stops==count && game.State.Count==0,"Incorrect shutdown count");
        }
        game.Stop(Now());
        Console.WriteLine($"{instances} constructors, mixed attachment order, fields, visibility, observations, "+
                          "8 attributed failures and 32 concurrent requests passed");
    }
}
