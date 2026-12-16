using Cosmic;
using System.Numerics;
using System.Text.Json;
using static Checks.Program;

namespace Checks;

// One parent, one independently controlled child, one unbound descendant.
// Every update samples the same effective state, irrespective of script order.
[Script(2840)]
public sealed class DisplayProbe : Behaviour,IPlayReady
{
    [Expose(1)] public ObjectReference Target;
    [Observe(2)] public bool Leaf;
    [Observe(3)] public int Ticks;
    private static ObjectReference previous;
    internal static int Expired;

    internal static bool Parent(ulong tick) => (tick&1)!=0;
    internal static bool Child(ulong tick) => (tick&2)==0;

    public override void OnStart(ScriptContext item)
    {
        Check(item.Visible && item.VisibleInHierarchy && item.VisibleOf(Target),"Dirty startup visibility");
        if (item.ObjectId==1)
        {
            if (previous.IsSet)
            {
                try { _=item.VisibleOf(previous); }
                catch (InvalidOperationException) { ++Expired; }
            }
            previous=Target;
        }
        item.Visible=false;
    }

    public void OnReady(ScriptContext item)
    {
        Check(item.Visible==(item.ObjectId==1) && item.VisibleInHierarchy && item.VisibleOf(Target),
              "A staged change affected a startup snapshot");
        item.Visible=item.ObjectId==2;
    }

    public override void FixedUpdate(ScriptContext item)
    {
        var tick=item.Time.Tick;
        bool root=item.ObjectId==1;
        bool parent=Parent(tick-1),child=Child(tick-1);
        Check(item.Visible==(root ? parent : child) && item.VisibleInHierarchy==(parent && (root || child)),
              "A hidden branch lost its local state");
        item.Visible=root ? Parent(tick) : Child(tick);
        Leaf=item.VisibleOf(Target);
        Check(Leaf==(parent && child) && item.WorldOf(Target)==Matrix4x4.Identity,"Read-only visibility drift");
        ++Ticks;
    }
}

[Script(2841)]
public sealed class DisplayOrder : Behaviour,IPlayReady
{
    [Expose(1)] public bool Fail;
    public override void OnStart(ScriptContext item)
    {
        Check(!item.Visible && item.VisibleInHierarchy,"Missing earlier owner edit");
        item.Visible=true;
    }
    public void OnReady(ScriptContext item) =>
        Check(!item.Visible && item.VisibleInHierarchy,"Missing readiness edit");

    public override void FixedUpdate(ScriptContext item)
    {
        Check(item.Visible==DisplayProbe.Parent(item.Time.Tick) &&
              item.VisibleInHierarchy==DisplayProbe.Parent(item.Time.Tick-1),"Owner order changed");
        if (Fail && item.Time.Tick==2) item.Local.M44=0;
    }
}

internal static class VisibilityChecks
{
    // Four stationary identities. Only the local and inherited flags vary.
    private static ulong Digest(uint root,uint child,uint leaf)
    {
        ulong hash=14695981039346656037;
        void Mix(uint word) => hash=unchecked((hash^word)*1099511628211);
        foreach (var flags in new uint[]{root,child,leaf,0})
        {
            for (int i=0;i<16;++i) Mix(i%5==0 ? 0x3f800000u : 0u);
            if (flags!=0) Mix(0x56495300u|flags);
        }
        return hash;
    }

    private static void Inspect(Project game,uint tick)
    {
        var state=game.State;
        var parent=DisplayProbe.Parent(tick);
        var child=DisplayProbe.Child(tick);
        var local=game.Find(2);
        Check(state.Playing && state.Revision.Tick==tick && game.Find(1).Visible==parent &&
              local.Visible==child && local.VisibleInHierarchy==(parent && child) &&
              game.At(2).Visible && game.Find(3).VisibleInHierarchy==(parent && child) &&
              game.Find(4).VisibleInHierarchy,"Committed visibility");
        var expected=Digest(parent?0u:1u,(child?0u:1u)|(parent?0u:2u),parent && child?0u:2u);
        Check(game.WorldDigest(state.Revision)==expected,"Unexpected visibility digest");
        var values=new ScriptField[4];
        Check(game.ReadObservations(state.Revision,2840,[1,2],values)==4 &&
              values[1].Integer==tick && values[3].Integer==tick,"A hidden component stopped running");
    }

    private static void Local(string empty,string file,string replay)
    {
        using var game=new Project(empty,typeof(DisplayProbe).Assembly,true);
        Revision Now() => game.State.Revision;
        game.CreateBatch(Now(),[
            new("Stand",Scripts:[2840,2841],Fields:[ScriptField.Draft(2840,1,2)]),
            new("Neck",ParentIndex:0,Scripts:[2840],Fields:[ScriptField.Draft(2840,1,2)]),
            new("Bulb",ParentIndex:1,Light:new(new(10,10,10),2,.05f)),
            new("Camera",Camera:new(1.05f))
        ]);
        game.SaveNew(Now(),file);
        var authored=Digest(0,0,0);
        Check(game.WorldDigest(Now())==authored,"Edit digest changed");
        var expired=DisplayProbe.Expired;
        game.Play(Now());
        Inspect(game,0);
        for (uint tick=1;tick<=4;++tick)
        {
            game.Advance(Now(),1);
            Inspect(game,tick);
        }
        var input=InputReplay.Capture(game.Actions,new TickInput[4],game.WorldDigest(Now()));
        input.SaveNew(replay);
        game.Advance(Now(),65532);
        Inspect(game,65536);
        Check(game.ScriptAllocatedBytes==0,"Visibility callback allocated");
        game.Stop(Now());
        Check(game.WorldDigest(Now())==authored && game.Find(3).VisibleInHierarchy,"Stop leaked a hidden branch");
        game.Undo(Now());
        Check(game.State.Count==0,"Runtime changes entered undo history");
        game.Redo(Now());
        game.Play(Now());
        Check(game.AdvanceReplay(Now(),input)==Digest(1,2,2) && DisplayProbe.Expired==expired+1,
              "Play lifetime or recorded visibility");
        game.Stop(Now());
        game.SetScriptFields(Now(),1,2841,[new(2841,1,true)]);
        game.Play(Now());
        bool rejected=false;
        try { game.Advance(Now(),2); }
        catch (InvalidOperationException) { rejected=true; }
        Check(rejected && !game.State.Playing && game.WorldDigest(Now())==authored &&
              game.Find(1).Visible && game.Find(3).VisibleInHierarchy,"Bad pose left a partial display edit");
    }

    internal static async Task Run(string empty,string root,string tools)
    {
        string file=Path.Combine(root,"Lamp.scene.json");
        string replay=Path.Combine(root,"Lamp.creplay");
        Local(empty,file,replay);
        using var limit=new CancellationTokenSource(TimeSpan.FromSeconds(60));
        await using var agent=await SceneClient.Connect("dotnet",[Path.GetFullPath(tools),"--scene",file,
            "--scripts",typeof(DisplayProbe).Assembly.Location,"--replay",replay,"--stdio"],limit.Token,ui:true);
        async Task<JsonElement> Get() =>
            (await agent.Call("scene_get",new(){ ["id"]="3" })).GetProperty("objects")[0];
        await agent.Change("play_begin");
        var rows=await agent.Objects();
        Check(!rows[0].GetProperty("visible").GetBoolean() && rows[1].GetProperty("visible").GetBoolean() &&
              !rows[1].GetProperty("visibleInHierarchy").GetBoolean() &&
              !(await Get()).GetProperty("visibleInHierarchy").GetBoolean(),"MCP lost hidden ancestors");
        string prior=agent.Revision;
        await agent.Change("play_step",new(){ ["ticks"]=1 });
        Check((await Get()).GetProperty("visibleInHierarchy").GetBoolean(),"MCP missed an appearance");
        Dictionary<string,object?> Request(string revision) =>
            new(){ ["revision"]=revision,["script"]="2840",["ids"]=new[]{"2","1"} };
        await agent.ExpectFailure("play_observe_batch",Request(prior));
        var samples=(await agent.Call("play_observe_batch",Request(agent.Revision))).GetProperty("rows");
        foreach (var sample in samples.EnumerateArray())
        {
            var values=sample.GetProperty("values");
            Check(!values[0].GetProperty("boolean").GetBoolean() && values[1].GetProperty("integer").GetInt32()==1,
                  "Script snapshot disagreed with the prior committed tick");
        }
        await agent.Change("play_end");
        await agent.Change("play_begin");
        var result=await agent.Change("play_replay");
        Check(result.GetProperty("matched").GetBoolean() && !(await Get()).GetProperty("visibleInHierarchy").GetBoolean(),
              "MCP replay lost display state");
        await agent.Change("play_end");
        Check((await Get()).GetProperty("visibleInHierarchy").GetBoolean(),"MCP left a branch hidden");
        Console.WriteLine($"Branch visibility passed 65536 ticks, zero callback bytes, undo, replay, rollback and {agent.Calls} MCP requests");
    }
}
