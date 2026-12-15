using Cosmic;
using System.Numerics;
using System.Text.Json;
using static Checks.Program;

namespace Checks;

internal static partial class BodyChecks
{
    private static async Task BoundsChecks(string empty,string root,string tools)
    {
        const string definition="""
            {"cosmicAssets":2,
             "meshes":[{"id":"7","name":"Panel","source":"panel","slots":1,"bounds":[-0.5,-0.5,-0.5,0.5,0.5,0.5]}],
             "materials":[{"id":"1","name":"Iron","source":"metal"}]}
            """;
        string scene=Path.Combine(root,"Panels.scene.json"), catalog=Path.Combine(root,"Assets.json");
        File.WriteAllText(catalog,definition);
        var origin=At(10,4);
        var panel=new MeshComponent(7,[1]);
        using (var game=new Project(empty,catalogFile:catalog))
        {
            var start=game.State.Revision;
            game.CreateBatch(start,[
                new("Hinge",Local:origin),
                new("Left",ParentIndex:0,Local:Matrix4x4.CreateScale(-2,1,4),Mesh:panel),
                new("Right",ParentIndex:0,Local:At(3,0),Mesh:panel),
                new("Oversized",Local:Matrix4x4.CreateScale(30000),Mesh:panel),
                new("Distant",Local:At(99999.98f,0),Mesh:panel),
                new("Trim",ParentIndex:4,Local:At(.023f,0),Mesh:panel)
            ]);
            var stable=game.State;
            var stamp=stable.Revision;
            Reject(()=>game.Bounds(start,1),"stale");
            Reject(()=>game.Bounds(stamp,0));
            Reject(()=>game.Bounds(stamp,1,frame:Matrix4x4.CreateScale(-1)));
            Check(game.Bounds(stamp,1,false) is { ObjectCount:1,HasGeometry:false } &&
                game.FitBox(stamp,1,false).Fit==null && game.FitBox(stamp,4,recenter:true).Fit==null,
                "Invalid empty or oversized suggestion");
            var measurement=game.FitBox(stamp,1,frame:origin,recenter:true);
            var expected=new BoxFit(At(11.25f,4),new(1.25f,0,0),new(2.25f,.5f,2));
            Check(measurement.Bounds==new VisualBounds(new(-1,-.5f,-2),new(3.5f,.5f,2),3,2) &&
                measurement.Fit==expected &&
                game.FitBox(stamp,1,frame:origin).Fit==new BoxFit(origin,Vector3.Zero,new(3.5f,.5f,2)),
                "Recenter or fixed-pivot bounds are incorrect");
            var far=game.FitBox(stamp,5,frame:game.Find(5).World,recenter:true);
            var fitted=far.Fit!.Value;
            var enclosing=game.Bounds(stamp,5,frame:fitted.Pivot);
            Check(fitted.HalfExtents.X>=MathF.Max(enclosing.Maximum.X,-enclosing.Minimum.X) &&
                fitted.HalfExtents.X>(far.Bounds.Maximum.X-far.Bounds.Minimum.X)*.5f,
                "Rounded world center left a mesh outside the box");
            Check(game.State==stable,"Reading a fit mutated the scene");
            game.SaveNew(stamp,scene);
            for (int i=0;i<32;i++)
            {
                var axes=At(10+i,4);
                var single=game.Bounds(stamp,2,false,axes);
                var both=game.Bounds(stamp,1,true,axes);
                Check(!game.Bounds(stamp,1,false,axes).HasGeometry &&
                    game.Bounds(stamp,2,false,axes)==single && game.Bounds(stamp,1,true,axes)==both &&
                    single==new VisualBounds(new(-1-i,-.5f,-2),new(1-i,.5f,2),1,1) &&
                    both==new VisualBounds(new(-1-i,-.5f,-2),new(3.5f-i,.5f,2),3,2),
                    "A repeated bounds query reused another frame, branch or target");
            }
            game.Transform(stamp,3,1,At(10,0));
            Reject(()=>game.Bounds(stamp,1,frame:origin),"stale");
            var moved=game.State.Revision;
            Check(game.Bounds(moved,1,frame:origin).Maximum.X==10.5f,"A transform reused a stale range");
            game.SetComponents(moved,3,null,null,null);
            Check(game.Bounds(game.State.Revision,1,frame:origin).Maximum.X==1,"Removing a mesh left a stale range");
            game.Undo(game.State.Revision);
            Check(game.Bounds(game.State.Revision,1,frame:origin).Maximum.X==10.5f,"Undo lost the changed mesh");
            game.Undo(game.State.Revision);
            stamp=game.State.Revision;
            Check(game.FitBox(stamp,1,frame:origin,recenter:true)==measurement,"Undo did not reproduce the original fit");
            File.WriteAllText(catalog,definition.Replace("-0.5,-0.5,-0.5","-3,-0.5,-0.5"));
            game.ReloadAssets(stamp);
            stamp=game.State.Revision;
            Check(game.Bounds(stamp,1,frame:origin).Maximum.X==6,
                "Replacing dimensions while preserving IDs kept the old result");
            File.WriteAllText(catalog,definition.Replace("Assets\":2","Assets\":1")
                .Replace(",\"bounds\":[-0.5,-0.5,-0.5,0.5,0.5,0.5]",""));
            game.ReloadAssets(stamp);
            Reject(()=>game.Bounds(game.State.Revision,1),"bounds");
            File.WriteAllText(catalog,definition);
            game.ReloadAssets(game.State.Revision);
            Check(game.FitBox(game.State.Revision,1,frame:origin,recenter:true)==measurement,
                "Restored catalog did not restore the fit");
        }

        using var limit=new CancellationTokenSource(TimeSpan.FromSeconds(60));
        await using var agent=await SceneClient.Connect("dotnet",[tools,"--scene",scene,"--catalog",catalog,"--stdio"],limit.Token);
        var startToken=agent.Revision;
        Task<JsonElement> Query(string id,bool branch=true) => agent.Call("scene_bounds",
            new(){["revision"]=agent.Revision,["id"]=id,["recenter"]=true,["descendants"]=branch});
        var emptyRead=await Query("1",false);
        Check(emptyRead.GetProperty("meshes").GetInt32()==0 &&
            (!emptyRead.TryGetProperty("box",out var none) || none.ValueKind==JsonValueKind.Null),
            "Empty group returned a collider");
        await agent.ExpectFailure("scene_bounds",new(){["revision"]=startToken,["id"]="07"});
        await agent.ExpectFailure("scene_bounds",new(){["revision"]=startToken,["id"]="1",["frame"]=new[]{0,0}});
        var result=await Query("1");
        var suggestion=result.GetProperty("box");
        Check(result.GetProperty("objects").GetInt32()==3 && result.GetProperty("meshes").GetInt32()==2 &&
            result.GetProperty("minimum")[0].GetSingle()==9 && result.GetProperty("maximum")[0].GetSingle()==13.5f &&
            suggestion.GetProperty("pivot")[12].GetSingle()==11.25f &&
            suggestion.GetProperty("collider").GetProperty("halfExtents")[0].GetSingle()==2.25f,
            "MCP bounds differ from the managed API");
        var change=await agent.Change("scene_group",new()
        {
            ["name"]="Dynamic panel",["members"]=new[]{"1"},["pivot"]=suggestion.GetProperty("pivot"),
            ["body"]=new {motion="dynamic",collider=suggestion.GetProperty("collider")}
        });
        string id=change.GetProperty("selection").GetString()!;
        await agent.ExpectFailure("scene_bounds",new(){["revision"]=startToken,["id"]="1"});
        var grouped=await Query(id);
        var fixedRead=await agent.Call("scene_bounds",new()
        {
            ["id"]=id,["revision"]=agent.Revision,["frame"]=suggestion.GetProperty("pivot")
        });
        Check(grouped.GetProperty("objects").GetInt32()==4 &&
            fixedRead.GetProperty("minimum")[0].GetSingle()==-2.25f &&
            fixedRead.GetProperty("maximum")[0].GetSingle()==2.25f,"Incorrect proposed frame");
        await agent.Change("play_begin");
        string first=agent.Revision;
        await agent.Change("play_step",new(){["ticks"]=30});
        await agent.ExpectFailure("scene_bounds",new(){["revision"]=first,["id"]=id});
        Check((await Query(id)).GetProperty("minimum")[1].GetSingle()<3.4f,"Bounds did not follow simulation");
        await agent.Change("play_end");
        Check((await Query(id)).GetProperty("minimum")[1].GetSingle()==3.5f,"Authored bounds not restored");
        await agent.Change("scene_undo");
        Check((await Query("1")).GetProperty("box").GetRawText()==suggestion.GetRawText(),"Undone bounds drifted");
        Console.WriteLine($"Bounds, catalog replacement, physics grouping and motion passed in {agent.Calls} MCP calls");
    }
}
