using Cosmic;
using System.Text.Json;
using System.Numerics;
using static Checks.Program;

namespace Checks;

[Script(2853,PoolSize=129)]
public sealed class RowPool : Behaviour
{
    internal static int Starts;
    public override void OnStart(ScriptContext item) => ++Starts;
    public override void FixedUpdate(ScriptContext item) =>
        throw new InvalidOperationException("Dormant behaviour ran");
}

[Script(2854,PoolSize=1)]
public sealed class SinglePool : Behaviour { }

internal static partial class BodyChecks
{
    private static void InspectPools(string empty)
    {
        using var play=new Project(empty,typeof(Orchard).Assembly,true);
        Revision Now()=>play.State.Revision;
        var rows=new SpawnInstance[130];
        var pools=new SpawnStats[4];
        var sentinel=new SpawnInstance(81,82,83,SpawnStatus.Retiring,84,85,86,Vector3.One,Quaternion.Identity);
        play.CreateBatch(Now(),[
            new("First",Scripts:[2853]),new("Second",Scripts:[2854]),new("Third",Scripts:[2853]),
            new("None"),new("Linked by parent alone",ParentIndex:2)
        ]);
        Reject(()=>play.ReadSpawnPools(Now(),0,pools));
        Reject(()=>play.TryReadSpawn(Now(),1,out _,out _));
        RowPool.Starts=0;
        play.Play(Now());
        var first=Now();
        Check(play.State.Count==389 && RowPool.Starts==258 &&
              play.ReadSpawnPools(first,0,[])==new SpawnPage(0,3) &&
              play.ReadSpawnPools(first,0,pools)==new SpawnPage(3,3) &&
              pools[0]==new SpawnStats(1,129,0,0,0) && pools[1]==new SpawnStats(2,1,0,0,0) &&
              pools[2]==new SpawnStats(3,129,0,0,0) && pools[3]==default,"Bad template ordering or counts");
        Array.Fill(rows,sentinel);
        Check(play.ReadSpawnInstances(first,3,0,rows,out var stats)==new SpawnPage(129,129) &&
              stats==pools[2] && rows[^1]==sentinel && rows[0].RootId==3 && rows[128].RootId==388 &&
              rows[128].Status==SpawnStatus.Dormant && rows[128].Tag==0 && rows[128].Serial==0,
              "Instance rows exceeded the output or exposed an expired lifetime");
        Check(play.TryReadSpawn(first,389,out var item,out var group) && item==rows[128] && group==stats &&
              !play.TryReadSpawn(first,4,out _,out var emptyPool) && emptyPool==default,"Membership lookup failed");
        Check(play.ReadSpawnPools(first,3,pools)==new SpawnPage(0,3) &&
              play.ReadSpawnInstances(first,3,129,rows,out _)==new SpawnPage(0,129),"Terminal page failed");
        Reject(()=>play.ReadSpawnPools(first,4,pools));
        Reject(()=>play.ReadSpawnPools(first,-1,pools));
        Reject(()=>play.ReadSpawnInstances(first,3,130,rows,out _));
        Reject(()=>play.ReadSpawnInstances(first,388,0,rows,out _));
        Reject(()=>play.TryReadSpawn(first,0,out _,out _));
        Reject(()=>play.TryReadSpawn(first,390,out _,out _));
        play.Advance(first,1024);
        var now=Now();
        Reject(()=>play.ReadSpawnPools(first,0,pools));
        Reject(()=>play.ReadSpawnInstances(first,3,0,rows,out _));
        Reject(()=>play.TryReadSpawn(first,4,out _,out _));
        Check(rows[^1]==sentinel && rows[128]==item && play.ScriptAllocatedBytes==0,"A failed page changed its buffer");
        long before=GC.GetAllocatedBytesForCurrentThread();
        for (int i=0;i<4096;++i)
        {
            Check(play.ReadSpawnPools(now,1,pools)==new SpawnPage(2,3) &&
                  play.ReadSpawnInstances(now,3,64,rows,out var summary)==new SpawnPage(65,129) &&
                  play.TryReadSpawn(now,389,out var end,out var context) && end==rows[64] && summary==context,
                  "Live inspection drifted");
        }
        Check(GC.GetAllocatedBytesForCurrentThread()==before,"Live inspection allocated");
        play.Stop(now);
        Check(play.State.Count==5,"Inspector retained play slots");
        Reject(()=>play.TryReadSpawn(now,389,out _,out _));

        play.SetScripts(Now(),5,[2904]);
        RowPool.Starts=0;
        Reject(()=>play.Play(Now()),"ISaveState");
        Check(!play.State.Playing && RowPool.Starts==0,"Persistent member rejection called game code");
        play.Undo(Now());
        play.SetScripts(Now(),1,[2853,2854]);
        Reject(()=>play.Play(Now()),"one pool script");
        play.Undo(Now());
        play.SetScripts(Now(),5,[2854]);
        Reject(()=>play.Play(Now()),"scene root");
        play.Undo(Now());
        play.SetScripts(Now(),1,[]);
        play.SetScripts(Now(),2,[]);
        play.SetScripts(Now(),3,[]);
        play.Play(Now());
        Check(!play.TryReadSpawn(Now(),1,out _,out _) && play.ReadSpawnPools(Now(),0,pools)==default,
              "An empty play retained pools");
        play.Stop(Now());
        Console.WriteLine("Read 4096 pool pages, 266240 instances and 4096 descendants without managed allocations");
    }

    private static async Task InspectAgent(string root,string tools)
    {
        using var timeout=new CancellationTokenSource(TimeSpan.FromSeconds(90));
        await using var agent=await SceneClient.Connect("dotnet",[Path.GetFullPath(tools),"--scene",
            Path.Combine(root,"Orchard1.scene.json"),"--scripts",typeof(Orchard).Assembly.Location,
            "--replay",Path.Combine(root,"Orchard1.creplay"),"--stdio"],timeout.Token,ui:true);
        Dictionary<string,object?> Args()=>new(){ ["revision"]=agent.Revision };
        async Task<JsonElement> Read(string? template=null,string? id=null,int offset=0,int limit=32)
        {
            var args=Args();
            if (template!=null) args["template"]=template;
            if (id!=null) args["objectId"]=id;
            args["offset"]=offset;
            args["limit"]=limit;
            var result=await agent.Call("play_pools",args);
            Check(result.GetProperty("state").GetProperty("revision").GetString()==agent.Revision,
                  "Reading a pool changed the scene");
            return result;
        }
        var scripts=(await agent.Call("scene_script_types")).GetProperty("scripts").EnumerateArray();
        Check(scripts.Any(s=>s.GetProperty("id").GetString()=="1001") &&
            scripts.Single(s=>s.GetProperty("id").GetString()=="2913").GetProperty("poolSizeField").GetUInt32()==17,
            "Private dependency component or reservation metadata missing");
        var metadata=await agent.Call("scene_script_fields",new() { ["script"]="2915" });
        var schema=metadata.GetProperty("schema");
        Check(schema[0].GetProperty("options").GetArrayLength()==3 &&
            schema[1].GetProperty("asset").GetString()=="Material" &&
            schema[9].GetProperty("name").GetString()=="Secondary.Grip.Radius","MCP lost structured script metadata");
        Check(scripts.Single(s=>s.GetProperty("id").GetString()=="2851").GetProperty("poolSize").GetInt32()==3,
              "Missing pool size in script metadata");
        await agent.ExpectFailure("play_pools",Args());
        await agent.Change("play_begin");
        var queued=(await Read()).GetProperty("pools")[0];
        Check(queued.GetProperty("queued").GetInt32()==3 && queued.GetProperty("available").GetInt32()==0,
              "Missed queued instances");
        var start=Args();
        await agent.Change("play_step");
        await agent.ExpectFailure("play_pools",start);
        var page=await Read("2",limit:2);
        var first=page.GetProperty("instances");
        Check(page.GetProperty("total").GetInt32()==3 && page.GetProperty("next").GetInt32()==2 &&
              first.GetArrayLength()==2 && first[0].GetProperty("status").GetString()=="retiring" &&
              first[1].GetProperty("status").GetString()=="active","Bad first instance page");
        page=await Read("2",offset:2);
        var third=page.GetProperty("instances")[0];
        var byLeaf=(await Read(id:"11")).GetProperty("instances")[0];
        Check(JsonElement.DeepEquals(third,byLeaf) && third.GetProperty("root").GetString()=="9" &&
              third.GetProperty("serial").GetString()=="1" && third.GetProperty("tag").GetUInt32()==12 &&
              (await Read(id:"5")).GetProperty("total").GetInt32()==0,"Wrong descendant lookup");
        foreach (var (key,value) in new (string,object)[]{("template","1"),("template","02"),("limit",0),
            ("limit",65),("objectId","0"),("objectId","12"),("offset",2),("offset",-1)})
        {
            var bad=Args();
            bad[key]=value;
            await agent.ExpectFailure("play_pools",bad);
        }
        var conflict=Args();
        conflict["template"]="2";
        conflict["objectId"]="3";
        await agent.ExpectFailure("play_pools",conflict);
        await agent.Change("play_step");
        var next=(await Read(id:"4")).GetProperty("instances")[0];
        Check(next.GetProperty("status").GetString()=="queued" && next.GetProperty("serial").GetString()=="2",
              "Pool lifetime did not advance");
        await agent.Change("play_step");
        Check((await Read(id:"2")).GetProperty("instances")[0].GetProperty("status").GetString()=="active",
              "Reused root unavailable");
        await agent.Change("play_end");
        Check((await agent.Objects()).GetArrayLength()==5,"MCP retained a retired copy");
        await agent.Change("play_begin");
        var replay=await agent.Change("play_replay");
        for (int i=0;i<3 && replay.GetProperty("remaining").GetInt32()>0;++i)
            replay=await agent.Change("play_replay");
        Check(replay.GetProperty("matched").GetBoolean(),"MCP spawn replay diverged");
        await agent.Change("play_end");
        Console.WriteLine($"Pool MCP passed {agent.Calls} calls with live instances, stale reads and replay");
    }
}
