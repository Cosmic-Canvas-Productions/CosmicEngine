using Cosmic;
using System.Text.Json;
using static Checks.Program;

namespace Checks;

internal static partial class BodyChecks
{
    private static async Task QueryClient(string tools, string empty, string root)
    {
        var path=Path.Combine(root,"Probe.scene.json");
        using (var game=new Project(empty))
        {
            game.CreateBatch(game.State.Revision,[
                new("Floor",Local:At(0,-.5f)) { Body=BodyDefinition.Static(Collider.Box(new(4,.5f,4))) },
                new("Sensor",Local:At(0,2)) { Body=BodyDefinition.Static(Collider.Box(new(1,.125f,1))) with
                    { Flags=BodyFlags.Sensor,Layer=7 } },
                new("Parked",Local:At(0,3.5f)) { Body=BodyDefinition.Static(Collider.Sphere(.25f)) with
                    { Flags=BodyFlags.StartSuspended } }
            ]);
            game.SaveNew(game.State.Revision,path);
        }

        using var limit=new CancellationTokenSource(TimeSpan.FromSeconds(60));
        await using var client=await SceneClient.Connect("dotnet",[tools,"--scene",path,"--stdio"],limit.Token);
        var origin=new[]{0,5,0};
        var displacement=new[]{0,-8,0};
        var collider=new { type="sphere", radius=.25f };
        var first=new { collider,origin,displacement };
        var sensors=new { collider,origin,displacement,includeSensors=true };
        var ray=new { origin,displacement };
        Task<JsonElement> Shapes(object[] items, int? take=null)
        {
            var args=new Dictionary<string,object?> { ["revision"]=client.Revision,["queries"]=items };
            if (take.HasValue) args["limit"]=take;
            return client.Call("play_query_shapes",args);
        }
        Task<JsonElement> Rays(object[] items) =>
            client.Call("play_raycast",new(){ ["revision"]=client.Revision,["rays"]=items });
        Task BadShapes(object?[] items, int? take=null, string? revision=null)
        {
            var args=new Dictionary<string,object?> { ["revision"]=revision??client.Revision,["queries"]=items };
            if (take.HasValue) args["limit"]=take;
            return client.ExpectFailure("play_query_shapes",args);
        }
        Task BadRays(object?[] items, string? revision=null) =>
            client.ExpectFailure("play_raycast",new(){ ["revision"]=revision??client.Revision,["rays"]=items });
        var walk=new { position=new[]{0,.8f,0},velocity=new[]{3f,-.2f,0},radius=.30f,halfCylinderLength=.5f };
        Task<JsonElement> Moves(object[] items)=>
            client.Call("play_test_moves",new(){ ["revision"]=client.Revision,["moves"]=items });
        Task BadMoves(object?[] items,string? revision=null)=>
            client.ExpectFailure("play_test_moves",new(){ ["revision"]=revision??client.Revision,["moves"]=items });
        Task BadTrace(int ticks=120,int stride=4,float gravity=-18,string? revision=null)=>
            client.ExpectFailure("play_trace_capsule",new(){ ["revision"]=revision??client.Revision,
                ["move"]=walk,["steps"]=ticks,["gravityY"]=gravity,["stride"]=stride });
        static JsonElement Results(JsonElement page) => page.GetProperty("results");
        static JsonElement Hits(JsonElement page, int n) => Results(page)[n].GetProperty("hits");
        static string HitId(JsonElement hit) => hit.GetProperty("id").GetString()!;

        await BadShapes([first]);
        await BadRays([ray]);
        await BadMoves([walk]);
        await BadTrace();
        await client.Change("play_begin");
        string ready=client.Revision;
        var predicted=await Moves([walk,
            new { walk.position,velocity=new[]{0,6f,0},walk.radius,walk.halfCylinderLength },
            new { walk.position,walk.velocity,walk.radius,walk.halfCylinderLength,ignore="1" },
            new { walk.position,walk.velocity,walk.radius,walk.halfCylinderLength,mask=128u }]);
        var choices=Results(predicted);
        Check(predicted.GetProperty("state").GetProperty("revision").GetString()==ready &&
              choices[0].GetProperty("surface").GetString()=="1" && choices[0].GetProperty("support").GetString()=="floor" &&
              Math.Abs(choices[0].GetProperty("position")[0].GetSingle()-.025f)<.0001f &&
              choices[0].GetProperty("normal")[1].GetSingle()>.999f && !choices[0].GetProperty("ceiling").GetBoolean() &&
              choices[1].GetProperty("support").GetString()=="none" && choices[2].GetProperty("surface").GetString()=="0" &&
              choices[3].GetProperty("support").GetString()=="none","Agent movement choices");
        object[] options=Enumerable.Repeat<object>(walk,32).ToArray();
        Check(Results(await Moves(options)).GetArrayLength()==32,"Agent movement capacity");
        var trace=await client.Call("play_trace_capsule",new() { ["revision"]=ready,["move"]=new
            { walk.position,velocity=new[]{0,6f,0},walk.radius,walk.halfCylinderLength },
            ["steps"]=240,["gravityY"]=-18,["stride"]=4 });
        var samples=trace.GetProperty("samples").EnumerateArray().ToArray();
        int peak=trace.GetProperty("peakStep").GetInt32(),landing=trace.GetProperty("landingStep").GetInt32();
        var times=samples.Select(t=>t.GetProperty("step").GetInt32()).ToArray();
        Check(times.Length is >=61 and <=63 && times[0]==1 && times[^1]==240 &&
              times.SequenceEqual(times.Order().Distinct()) && peak is >=39 and <=41 && landing is >=79 and <=83 &&
              times.Contains(peak) && times.Contains(landing) && trace.GetProperty("steps").GetInt32()==240 &&
              trace.GetProperty("state").GetProperty("revision").GetString()==ready &&
              JsonElement.DeepEquals(samples[0].GetProperty("result"),choices[1]) &&
              samples[^1].GetProperty("result").GetProperty("surface").GetString()=="1","Invalid capsule trace");
        var sideways=new { position=new[]{4.8f,-.5f,0},velocity=new[]{3f,0,0},walk.radius,walk.halfCylinderLength,
            up=new[]{1f,0,0},includeDynamic=true,maxHits=512 };
        var sideTrace=await client.Call("play_trace_capsule",new() { ["revision"]=ready,["move"]=sideways,
            ["steps"]=60,["gravity"]=new[]{-18f,0,0},["stride"]=1 });
        Check(sideTrace.GetProperty("peakStep").GetInt32() is >=19 and <=21 &&
              sideTrace.GetProperty("landingStep").GetInt32() is >=38 and <=44 &&
              sideTrace.GetProperty("samples")[59].GetProperty("result").GetProperty("normal")[0].GetSingle()>.99f,
              "Agent sideways trajectory");
        await client.ExpectFailure("play_trace_capsule",new(){ ["revision"]=ready,["move"]=sideways,
            ["gravityY"]=-2,["gravity"]=new[]{-18f,0,0} });
        await BadMoves([new { walk.position,walk.velocity,walk.radius,walk.halfCylinderLength,up=new[]{0,0,0} }]);
        await BadMoves([new { walk.position,walk.velocity,walk.radius,walk.halfCylinderLength,maxHits=4097 }]);
        await BadTrace(0);
        await BadTrace(241);
        await BadTrace(61,1);
        await BadTrace(64,0);
        await BadTrace(gravity:1001);
        await BadMoves([]);
        await BadMoves([..options,walk]);
        await BadMoves([walk,null]);
        await BadMoves([walk,new { walk.position,walk.velocity,walk.radius,walk.halfCylinderLength,stepUp=-1 }]);
        await BadMoves([new { walk.position,walk.velocity,walk.radius,walk.halfCylinderLength,slopeDegrees=90 }]);
        await BadMoves([new { walk.position,walk.velocity,walk.radius,walk.halfCylinderLength,gravity=10 }]);
        await BadMoves([new { walk.position,walk.velocity,walk.radius }]);
        await BadMoves([new { walk.position,velocity=new[]{0,1},walk.radius,walk.halfCylinderLength }]);
        var shapes=await Shapes([
            first,sensors,
            new { collider,origin,displacement,includeSensors=true,ignore="2" },
            new { collider=new { type="capsule",radius=.25f,halfCylinderLength=.75f },origin,displacement },
            new { collider=new { type="box",halfExtents=new[]{.5f,.2f,.25f} },origin=new[]{0,2,0},
                  includeSensors=true,rotation=new[]{0,0,0,1},mask=128 },
            new { collider,origin,displacement,mask=128 }
        ]);
        Check(shapes.GetProperty("state").GetProperty("revision").GetString()==ready &&
              HitId(Hits(shapes,0)[0])=="1" && HitId(Hits(shapes,1)[0])=="2" &&
              HitId(Hits(shapes,2)[0])=="1" &&
              Math.Abs(Hits(shapes,3)[0].GetProperty("fraction").GetSingle()-.5f)<.0001f &&
              Hits(shapes,4)[0].GetProperty("sensor").GetBoolean() &&
              Hits(shapes,4)[0].GetProperty("depth").GetSingle()>.3f &&
              Hits(shapes,5).GetArrayLength()==0,"Agent closest and overlap queries");
        var rays=Results(await Rays([ray,new { origin,displacement,includeSensors=true },
                                    new { origin,displacement,ignore="1" }]));
        Check(HitId(rays[0])=="1" && HitId(rays[1])=="2" && !rays[2].GetProperty("hit").GetBoolean() &&
              HitId(rays[2])=="0" && rays[0].GetProperty("normal")[1].GetSingle()>.999f &&
              Math.Abs(rays[0].GetProperty("point")[1].GetSingle())<.0001f &&
              Math.Abs(rays[0].GetProperty("fraction").GetSingle()-.625f)<.0001f,"Agent raycast");
        foreach (int take in new[] {0,1,2,64})
        {
            var page=await Shapes([sensors,first],take);
            Check(Hits(page,0).GetArrayLength()==Math.Min(2,take) && Results(page)[0].GetProperty("total").GetInt32()==2 &&
                  Results(page)[0].GetProperty("truncated").GetBoolean()==(take<2) &&
                  (take<1 || HitId(Hits(page,0)[0])=="2") && (take<2 || HitId(Hits(page,0)[1])=="1") &&
                  Results(page)[1].GetProperty("total").GetInt32()==1,"Agent query count or truncation");
        }
        var many=Enumerable.Repeat<object>(sensors,64).ToArray();
        var segments=Enumerable.Repeat<object>(ray,128).ToArray();
        Check(Results(await Shapes(many)).GetArrayLength()==64 &&
              Results(await Shapes(many[..16],8)).GetArrayLength()==16 &&
              Results(await Rays(segments)).GetArrayLength()==128,"Agent batch capacity");

        await BadShapes([]);
        await BadShapes([first,null]);
        await BadShapes([..many,first]);
        await BadShapes(many[..17],0);
        await BadShapes(many[..16],9);
        await BadShapes([first],-1);
        await BadShapes([first],65);
        await BadShapes([first,new { origin,collider=new { type="sphere",radius=0 } }],2);
        await BadShapes([new { collider,origin=new[]{0,0} }]);
        await BadShapes([new { origin,collider,rotation=new[]{0,0,0} }]);
        await BadShapes([new { origin,collider,rotation=new[]{0,0,0,0} }]);
        await BadShapes([new { origin,collider,mask=-1 }]);
        await BadShapes([new { origin,collider,ignore="01" }]);
        await BadShapes([new { origin,collider=new { type="box",radius=1 } }]);
        await BadShapes([new { origin,collider,unexpected=true }]);
        await BadRays([]);
        await BadRays([..segments,ray]);
        await BadRays([ray,null]);
        await BadRays([new { origin }]);
        await BadRays([new { origin,displacement=new[]{0,0,0} }]);
        await BadRays([new { origin,displacement,unknown=true }]);
        Check((await client.Refresh()).GetProperty("revision").GetString()==ready,"Query edited the scene");
        await client.Change("play_step",new(){ ["ticks"]=2 });
        await BadMoves([walk],ready);
        await BadTrace(revision:ready);
        await BadRays([ray],ready);
        await BadShapes([first],revision:ready);
        Check(HitId(Hits(await Shapes([first]),0)[0])=="1","New step was unqueryable");
        await client.Change("play_end");
        await BadMoves([walk]);
        await BadRays([ray]);
        await BadShapes([sensors],1);
        Console.WriteLine($"Agent movement, ray and shape filters, prefixes, stale reads and recovery passed in {client.Calls} calls");
    }
}
