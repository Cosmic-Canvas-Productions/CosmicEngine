using Cosmic;
using Cosmic.StateChecks;
using System.Globalization;
using System.Text.Json;
using static Checks.Program;

namespace Checks;

internal static partial class LevelChecks
{
    internal static async Task ReadGameValues(string directory,string tools)
    {
        Guid game=Guid.NewGuid();
        string root=Directory.CreateDirectory(Path.Combine(Path.GetFullPath(directory),"Progress-"+game.ToString("N"))).FullName;
        string folder=Directory.CreateDirectory(Path.Combine(root,"Levels")).FullName;
        string scene=Path.Combine(root,"Game.scene.json");
        string script=typeof(Travel).Assembly.Location;
        string blank=Path.Combine(root,"Empty.scene.json");
        File.WriteAllText(blank,"""{"cosmicScene":1,"lastId":"0","objects":[]}""");
        using (var edit=new Project(blank,typeof(Travel).Assembly))
        {
            edit.CreateBatch(edit.State.Revision,[new("Traveller",Scripts:[1,2]),new("Camera",Camera:new(1.05f))]);
            edit.SaveNew(edit.State.Revision,scene);
            File.Copy(scene,Path.Combine(folder,"1.scene.json"));
            File.Copy(scene,Path.Combine(folder,"2.scene.json"));
        }
        using (var edit=new Project(blank))
        {
            edit.CreateBatch(edit.State.Revision,[new("Camera",Camera:new(1.05f))]);
            edit.SaveNew(edit.State.Revision,Path.Combine(folder,"3.scene.json"));
        }
        File.WriteAllText(Path.Combine(root,"Game.levels.json"),"""
            {"cosmicLevels":1,"levels":[{"id":1,"name":"Dawn"},{"id":2,"name":"Dusk"},{"id":3,"name":"Night"}]}
            """);
        string[] options=[Path.GetFullPath(tools),"--scene",scene,"--scripts",script,"--stdio",
            "--game-id",game.ToString("D"),"--checkpoint-directory",root,"--checkpoint-slot","5"];
        using var limit=new CancellationTokenSource(TimeSpan.FromMinutes(2));
        int calls=0,refused=0;
        const string inspect="play_game_state";
        string version;

        static Dictionary<string,object?> Args(string revision,int offset=0,int limit=64)=>
            new(){["revision"]=revision,["offset"]=offset,["limit"]=limit};
        async Task Denied(SceneClient client,Dictionary<string,object?> request)
        {
            await client.ExpectFailure(inspect,request);
            ++refused;
        }
        async Task Read(SceneClient client,int tick,uint level,int points,int visits,ulong coins)
        {
            var revision=client.Revision;
            List<JsonElement> fields=[];
            int offset=0;
            do
            {
                var response=await client.Call(inspect,Args(revision,offset,1));
                var state=response.GetProperty("state");
                var items=response.GetProperty("fields");
                Check(state.GetProperty("revision").GetString()==revision &&
                    state.GetProperty("gameTick").GetString()==tick.ToString(CultureInfo.InvariantCulture) &&
                    state.GetProperty("levelId").GetString()==level.ToString(CultureInfo.InvariantCulture) &&
                    items.GetArrayLength()==1 && response.GetProperty("total").GetInt32()==4,
                    "Unstable game progress page");
                fields.Add(items[0]);
                offset=response.GetProperty("next").GetInt32();
                Check(offset==(fields.Count==4 ? 0 : fields.Count),"Progress pagination skipped a field");
            } while (offset!=0);
            string[] keys=["1:2:Points:int","1:4294967295:Steps:ulong","4294967295:1:Entries:uint","4294967295:3:Coins:ulong"];
            ulong[] expected=[(ulong)points,(ulong)Math.Min(25,tick),(ulong)visits,coins];
            for (int i=0;i<fields.Count;++i)
            {
                string Value(string key)=>fields[i].GetProperty(key).GetString()!;
                Check(string.Join(":",Value("stateId"),Value("fieldId"),Value("name"),Value("kind"))==keys[i] &&
                    Value("stateName").EndsWith(i<2 ? ".Journey" : ".Inventory",StringComparison.Ordinal) &&
                    Value("value")==expected[i].ToString(CultureInfo.InvariantCulture),"Incorrect progress at "+tick);
            }
            Check((await client.Call(inspect,Args(revision,4,256))).GetProperty("fields").GetArrayLength()==0,
                "Empty game value page wrapped");
        }

        async Task History(SceneClient client,int count,int total,int restored,params int[] expected)
        {
            var revision=client.Revision;
            var page=await client.Call("play_levels",new(){["revision"]=revision,["recent"]=count});
            var visits=page.GetProperty("recent");
            Check(page.GetProperty("state").GetProperty("revision").GetString()==revision &&
                page.GetProperty("total").GetString()==total.ToString(CultureInfo.InvariantCulture) &&
                visits.GetArrayLength()==expected.Length,"Incorrect level history page");
            for (int i=0;i<expected.Length;++i)
            {
                var visit=visits[i];
                var timing=visit.GetProperty("timing");
                double Time(string key)=>timing.GetProperty(key+"Milliseconds").GetDouble();
                Check(visit.GetProperty("gameTick").GetString()==expected[i].ToString(CultureInfo.InvariantCulture) &&
                    visit.GetProperty("runTick").GetString()==(expected[i]-restored).ToString(CultureInfo.InvariantCulture) &&
                    timing.GetProperty("workerRan").GetBoolean() &&
                    Math.Abs(Time("beforeWorker")+Time("worker")-Time("preparation"))<.00001 &&
                    Math.Abs(Time("uncovered")+Time("owner")-visit.GetProperty("waitMilliseconds").GetDouble())<=.00011,
                    $"Unbalanced level timing or incorrect order at {expected[i]}. {visit.GetRawText()}");
            }
            if (expected.Length>0) Check(JsonElement.DeepEquals(page.GetProperty("last"),visits[expected.Length-1]),
                "Latest transition differs from the history");
            else if(total>0) Check(page.GetProperty("last").GetProperty("runTick").GetString()=="5",
                "Default history omitted the latest visit");
        }

        await using (var writer=await SceneClient.Connect("dotnet",[..options,"--allow-checkpoint-writes"],
            limit.Token,true,true,false))
        {
            await Denied(writer,Args(writer.Revision));
            await writer.Change("play_begin");
            string old=writer.Revision;
            await Read(writer,0,0,9,1,0);
            foreach (var request in new[]{Args(old,-1),Args(old,5),Args(old,0,0),Args(old,0,257)})
                await Denied(writer,request);
            await writer.Change("play_step",new(){ ["ticks"]=5 });
            await Denied(writer,Args(old));
            await Read(writer,5,1,114,2,10);
            foreach (var request in new[]{(old,1),(writer.Revision,-1),(writer.Revision,33)})
            {
                await writer.ExpectFailure("play_levels",new(){["revision"]=request.Item1,["recent"]=request.Item2});
                ++refused;
            }
            await History(writer,0,1,0);
            await History(writer,32,1,0,5);
            await writer.Change("play_step",new(){ ["ticks"]=3 });
            await Read(writer,8,1,120,2,19);
            var file=(await writer.Call("checkpoint_save",new(){["revision"]=writer.Revision,["version"]="empty"})).GetProperty("checkpoint");
            version=file.GetProperty("version").GetString()!;
            Check(file.GetProperty("levelId").GetString()=="1" && file.GetProperty("gameStates").GetInt32()==2 &&
                file.GetProperty("records").GetInt32()==6 && file.GetProperty("tick").GetString()=="8",
                "The level, its memory, two shared values and two scripts were not counted correctly");
            await writer.Change("play_end");
            await Denied(writer,Args(writer.Revision));
            calls+=writer.Calls;
        }
        await using (var reader=await SceneClient.Connect("dotnet",options,limit.Token,true,true,false))
        {
            await reader.Change("checkpoint_restore",new(){["version"]=version});
            await Read(reader,8,1,120,2,19);
            await History(reader,32,0,8);
            await reader.Change("play_step",new(){ ["ticks"]=6 });
            await Read(reader,14,2,332,3,37);
            await reader.Change("play_step",new(){ ["ticks"]=7 });
            await Read(reader,21,0,353,4,65);
            await reader.Change("play_step",new(){ ["ticks"]=7 });
            await Read(reader,28,3,357,4,73);
            await History(reader,32,3,8,14,21,25);
            await History(reader,2,3,8,21,25);
            await reader.Change("play_end");
            var state=await reader.Call("checkpoint_status");
            Check(state.GetProperty("version").GetString()==version && !state.GetProperty("writable").GetBoolean() &&
                state.GetProperty("gameStates").GetInt32()==2,"Inspection changed the checkpoint");
            calls+=reader.Calls;
        }
        Console.WriteLine($"Game observations passed {calls} MCP calls and {refused} refusals in two sessions, " +
            "with four levels, bounded level timing history, a read-only restore, private field exclusion and exact ordered IDs.");
    }
}
