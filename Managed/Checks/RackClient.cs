using System.Text.Json;
using static Checks.Program;

namespace Checks;

// Drive the configuration emitted by the shipped project launcher.
internal static class RackClient
{
    internal static async Task Run(string path)
    {
        var config=JsonSerializer.Deserialize<JsonElement>(await File.ReadAllTextAsync(path))
            .GetProperty("mcpServers").GetProperty("cosmic");
        var args=config.GetProperty("args").EnumerateArray().Select(p=>p.GetString()!).ToArray();
        Check(config.GetProperty("command").GetString()=="dotnet" && args.Length==8 && args[1]=="--scene" &&
            args[3]=="--catalog" && args[5]=="--scripts" && args[7]=="--stdio" &&
            Path.GetFileName(args[0])=="Cosmic.Tools.dll" && Path.GetFileName(args[6])=="Game.dll" &&
            new[]{0,2,4,6}.All(i=>Path.IsPathFullyQualified(args[i]) && File.Exists(args[i])),
            "A rack client received unexpected permissions or paths");
        using var limit=new CancellationTokenSource(TimeSpan.FromMinutes(2));
        await using var agent=await SceneClient.Connect("dotnet",args,limit.Token);
        var objects=await agent.Objects();
        string Id(string name) => objects.EnumerateArray().Single(o=>o.GetProperty("name").GetString()==name)
            .GetProperty("id").GetString()!;
        string control=Id("Marble rack"), left=Id("Ivory marble"), right=Id("Sea glass marble");
        async Task Lift(float? amount)
        {
            object change=amount is float speed
                ? new { id=control,script="7120",values=new[] { new {field=3,number=speed} } }
                : new { id=control,script="7120",reset=new[] {3} };
            await agent.Change("scene_patch_script_fields",new() { ["changes"]=new[]{change} });
            var fields=await agent.Call("scene_script_fields",new(){ ["id"]=control, ["script"]="7120" });
            var values=fields.GetProperty("values");
            Check(fields.GetProperty("state").GetProperty("revision").GetString()==agent.Revision &&
                values.GetArrayLength()==(amount.HasValue ? 3 : 2) &&
                values[0].GetProperty("target").GetString()==left &&
                values[1].GetProperty("target").GetString()==right,
                "A single-field patch changed the marble bindings");
        }
        async Task<float> Flight()
        {
            await agent.Change("play_begin");
            float height=0;
            int last=0;
            foreach (int tick in new[] {1,56,180,181,236,360,361})
            {
                var old=agent.Revision;
                await agent.Change("play_step",new(){ ["ticks"]=tick-last });
                last=tick;
                if (tick==181) await agent.ExpectFailure("play_physics",new(){ ["revision"]=old });
                var state=await agent.Call("play_physics",new(){ ["revision"]=agent.Revision });
                var stats=state.GetProperty("stats");
                var watch=await agent.Watch(control,"7120");
                int turn=(tick-1)/180+1;
                int changes=tick==1 ? 1 : tick%180==1 ? 2 : 0;
                Check(stats.GetProperty("bodies").GetInt32()==3 &&
                    stats.GetProperty("suspended").GetInt32()==1 &&
                    stats.GetProperty("membershipChanges").GetInt32()==changes &&
                    watch["Stored"].GetProperty("integer").GetInt32()==1 &&
                    watch["Changes"].GetProperty("integer").GetInt32()==changes &&
                    watch["Turns"].GetProperty("integer").GetInt32()==turn,"Unexpected rack membership");
                var moving=watch["Moving"].GetProperty("vector");
                foreach (string id in new[]{left,right})
                {
                    bool inPlay=(turn%2==1)==(id==left);
                    var pose=state.GetProperty("bodies").EnumerateArray().Single(p=>p.GetProperty("id").GetString()==id);
                    Check(pose.GetProperty("suspended").GetBoolean()!=inPlay,"The wrong marble is stored");
                    var position=pose.GetProperty("position");
                    if (inPlay)
                    {
                        for (int i=0; i<3; ++i)
                            Check(position[i].GetSingle()==moving[i].GetSingle(),"Script reading diverged from solver");
                    }
                    else Check(position[0].GetSingle()==(id==left ? -1.86f : 1.86f) &&
                        !pose.GetProperty("active").GetBoolean() &&
                        pose.GetProperty("linearVelocity").EnumerateArray().All(x=>x.GetSingle()==0) &&
                        pose.GetProperty("angularVelocity").EnumerateArray().All(x=>x.GetSingle()==0),
                        "The stored marble retained velocity or left its socket");
                }
                if (tick==56) height=moving[1].GetSingle();
                if (tick==236) Check(height==moving[1].GetSingle(),"Second flight height changed");
            }
            await agent.Change("play_end");
            return height;
        }

        float first=await Flight();
        await Lift(3);
        float changed=await Flight();
        await agent.Change("scene_undo");
        Check(changed<first-.5f && await Flight()==first,"Lift edit or undo did not reach gameplay");
        await Lift(3);
        await Lift(null);
        Check(await Flight()==first,"Reset did not restore the script initializer");
        await Lift(6);
        await agent.ExpectFailure("play_begin",new(){ ["revision"]=agent.Revision });
        Check(!(await agent.Refresh()).GetProperty("playing").GetBoolean(),"Failed start left the rack in play");
        await agent.Change("scene_undo");
        Check(await Flight()==first,"Rejected launch corrupted the rack");
        Console.WriteLine(FormattableString.Invariant(
            $"Marble Rack MCP calls={agent.Calls}, tick 56 height={first:F5}, edited={changed:F5}, undo, reset and failed start recovered"));
    }
}
