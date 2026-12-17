using ModelContextProtocol.Client;
using ModelContextProtocol.Protocol;
using System.IO;
using System.Security.Cryptography;
using System.Text.Json;

namespace Cosmic.StudioChecks;

internal static partial class Checks
{
    private static async Task Agent(string root,string bin,string output,string game)
    {
        Directory.CreateDirectory(output);
        string script=game=="Switchyard" ? "Switchyard.Game" : game;
        var scene = Path.Combine(root,"Samples","Games",game,"Assets","Game.scene.json");
        bool procedural=game=="Relay" || game=="Orbit";
        if (game=="Orbit") scene=Path.Combine(root,"Samples","Games","Orbit","Observatory.scene.json");
        var assets = procedural ? Path.Combine(root,"Samples","Games","Orbit","Orbit.assets.json") :
            Path.Combine(root,"Samples","Games",game,"Assets","Game.library.json");
        var dll=Path.Combine(bin,script,Cosmic.Tools.GameWorkspace.HostConfiguration,script+".dll");
        var exe=Path.Combine(bin,"Cosmic.Studio",Cosmic.Tools.GameWorkspace.HostConfiguration,"Cosmic.Studio.exe");
        var review=Path.Combine(output,"Review");
        string[] options=["--scene",scene,procedural ? "--catalog" : "--library",assets,
            "--scripts",dll,"--reload-scripts","--save-directory",output,"--validation","--stdio","--check",review,
            "--cache",Path.Combine(Path.GetDirectoryName(output)!,"StudioCache")];
        await AgentProcess("dotnet",[Path.ChangeExtension(exe,".dll"),..options],output,game);
    }

    private static async Task AgentKit(string config,string output,string game)
    {
        var host=JsonSerializer.Deserialize<JsonElement>(File.ReadAllText(config))
            .GetProperty("mcpServers").GetProperty("cosmic");
        var exe=host.GetProperty("command").GetString()!;
        var args=host.GetProperty("args").Deserialize<string[]>()!;
        Require(exe=="dotnet" && args.Length>0 && Path.IsPathFullyQualified(args[0]) &&
            Path.GetFileName(args[0])=="Cosmic.Studio.dll" &&
            args.Contains("--stdio") && args.Contains("--save-directory") && args.Contains("--reload-scripts") &&
            !args.Contains("--check"),"Incorrect generated Studio command");
        Directory.CreateDirectory(output);
        await AgentProcess(exe,[..args,"--validation","--check",Path.Combine(output,"Review")],output,game);
    }

    private static async Task AgentProcess(string exe,string[] options,string output,string game)
    {
        using var cancel=new CancellationTokenSource(TimeSpan.FromSeconds(180));
        var token=cancel.Token;
        await using var client=await McpClient.CreateAsync(new StdioClientTransport(new()
        {
            Name="Studio tests", Command=exe, Arguments=options, StandardErrorLines=Console.Error.WriteLine
        }),cancellationToken:token);
        var names=(await client.ListToolsAsync(cancellationToken:token)).Select(t=>t.Name).ToHashSet();
        foreach (string name in new[]{"studio_status","studio_frame","studio_camera","studio_pick",
            "studio_pause","studio_resume","play_begin","play_step","play_end","scene_select","scene_rename","scene_script_status",
            "scene_undo","scene_save_copy","play_load_level","studio_open_copy","play_logs","play_set_profiling","play_timings","play_timing_summary",
            "play_raycast","play_query_shapes","play_trace","play_set_trace"})
            Require(names.Contains(name),"Missing Studio tool "+name);
        int calls=0;
        async Task<CallToolResult> Send(string name,Dictionary<string,object?>? args=null,bool reject=false)
        {
            Interlocked.Increment(ref calls);
            var result=await client.CallToolAsync(name,args,cancellationToken:token);
            if ((result.IsError==true)!=reject)
                throw new InvalidOperationException(name+" unexpected response "+
                    string.Join(" ",result.Content.OfType<TextContentBlock>().Select(t=>t.Text)));
            return result;
        }
        async Task<JsonElement> Call(string name,Dictionary<string,object?>? args=null) =>
            (await Send(name,args)).StructuredContent!.Value;

        JsonElement status=await Call("studio_status");
        string View() => status.GetProperty("view").GetString()!;
        string Revision() => status.GetProperty("state").GetProperty("revision").GetString()!;
        Dictionary<string,object?> Request() => new(){["revision"]=Revision(),["view"]=View()};
        // A visible sequence of edits is part of the test input. Waiting
        // for each display prevents the UI from coalescing a different
        // subset of revisions between runs, changing the temporal history.
        async Task Display()
        {
            string expected=Revision(), view=View();
            while (!status.GetProperty("displayed").GetBoolean())
            {
                Require(!status.GetProperty("failed").GetBoolean(),"Failed to display "+expected);
                await Task.Delay(12,token);
                status=await Call("studio_status");
                Require(Revision()==expected && View()==view,"Scene or camera changed while waiting for display");
            }
        }
        async Task<JsonElement> Change(string name,Dictionary<string,object?>? args=null)
        {
            args??=[];
            args.Add("revision",Revision());
            var result=await Call(name,args);
            status=await Call("studio_status");
            string? changed=(result.TryGetProperty("state",out var state)?state:result).GetProperty("revision").GetString();
            Require(changed==Revision(),"Display and server revisions differ");
            await Display();
            return result;
        }
        async Task<string> GameState(string file)
        {
            int count=status.GetProperty("state").GetProperty("objectCount").GetInt32(), seen=0;
            using var stream=new MemoryStream();
            using (var json=new Utf8JsonWriter(stream))
            {
                json.WriteStartArray();
                for(int offset=0;offset<count;offset+=32)
                {
                    var page=await Call("scene_list",new(){ ["offset"]=offset,["limit"]=32 });
                    Require(page.GetProperty("state").GetProperty("revision").GetString()==Revision(),
                        "A fixed play moved during inspection");
                    foreach(var item in page.GetProperty("objects").EnumerateArray())
                    {
                        item.WriteTo(json);
                        ++seen;
                    }
                }
                json.WriteEndArray();
            }
            Require(seen==count,"Object page lost a play state");
            var bytes=stream.ToArray();
            await File.WriteAllBytesAsync(Path.Combine(output,file+".json"),bytes,token);
            return Convert.ToHexString(SHA256.HashData(bytes));
        }
        async Task<string> Capture(string? file)
        {
            var result=await Send("studio_frame",Request());
            var metadata=JsonSerializer.Deserialize<JsonElement>(result.Content.OfType<TextContentBlock>().Single().Text);
            Require(metadata.GetProperty("state").GetProperty("revision").GetString()==Revision() &&
                metadata.GetProperty("view").GetString()==View() && metadata.GetProperty("displayed").GetBoolean() &&
                metadata.GetProperty("width").GetInt32()==1280 && metadata.GetProperty("height").GetInt32()==720,
                "Invalid viewport response");
            byte[] png=result.Content.OfType<ImageContentBlock>().Single().DecodedData.ToArray();
            Require(png.Length>1024 && png[0]==137 && png[1]==80 && png[2]==78 && png[3]==71,"Invalid PNG");
            if (file!=null) await File.WriteAllBytesAsync(Path.Combine(output,file+".png"),png,token);
            return Convert.ToHexString(SHA256.HashData(png));
        }
        string initial=await Capture("Initial");
        var pick=Request();
        pick["u"]=.5; pick["v"]=.5;
        var hit=await Call("studio_pick",pick);
        string id=hit.GetProperty("id").GetString()!;
        Require(game!="Relay" || id=="119","Wrong center hit "+id);
        Require(initial==await Capture(null),"Read-only pick changed the visible frame");
        pick["u"]=1;
        await Send("studio_pick",pick,true);
        var stale=Request();
        var camera=Request();
        camera["mode"]="orbit";
        camera["orbit"]=new { eye=new[]{3f,4f,5f},target=new[]{0,0,0},up=new[]{0,1,0},verticalFovRadians=.9f };
        status=await Call("studio_camera",camera);
        await Send("studio_frame",stale,true);
        Require(initial!=await Capture("Orbit"),"New camera did not move");
        camera=Request();
        camera["mode"]="orbit";
        camera["orbit"]=new { eye=new[]{0,0,0},target=new[]{0,0,0},up=new[]{0,1,0},verticalFovRadians=.9f };
        await Send("studio_camera",camera,true);
        camera=Request();
        camera["mode"]="game";
        status=await Call("studio_camera",camera);
        await Display();
        string target=id=="0" ? status.GetProperty("state").GetProperty("selection").GetString()! : id;
        await Change("scene_select",new() { ["id"]=target });
        stale=Request();
        await Change("scene_rename",new() { ["id"]=target,["name"]="Preview \u03a9" });
        await Send("studio_frame",stale,true);
        await Change("scene_undo");
        var saved=await Change("scene_save_copy");
        string copy=saved.GetProperty("file").GetString()!;
        await Change("play_begin");
        await Send("studio_open_copy",new(){ ["revision"]=Revision(),["file"]=copy },true);
        // A conveyor remains still until a shipment is dispatched.
        // Compare both poses and pixels, so temporal noise alone cannot
        // stand in for a game responding to input.
        Dictionary<string,object?> StartStep(int ticks)
        {
            Dictionary<string,object?> step=new() { ["ticks"]=ticks,["horizontal"]=1 };
            if (game=="Switchyard") step["taps"]=new[] { "Dispatch" };
            return step;
        }
        const string configure="play_set_profiling", report="play_timing_summary", samples="play_timings";
        static string Setting(JsonElement settings)=>settings.GetProperty("version").GetString()!;
        var initialCapture=(await Call(report)).GetProperty("capture");
        var initialEngine=await Call("play_trace",new(){ ["limit"]=0 });
        var engineTrace=await Call("play_set_trace",new(){ ["version"]=Setting(initialEngine),["enabled"]=true });
        Require(initialCapture.GetProperty("mode").GetString()=="off","Unexpected continuous recording");
        var profiling=await Call(configure,new(){ ["mode"]="scripts",["version"]=Setting(initialCapture) });
        string initialCursor=profiling.GetProperty("latest").GetString()!;
        var original=await GameState("Start");
        var active=await Change("play_step",StartStep(180));
        Require(active.GetProperty("tick").GetString()=="180","Inspector advanced an agent's paused game");
        var playing=await Capture("Play");
        var steppedObjects=await GameState("Play");
        var measured=await Call(report);
        Require(measured.GetProperty("count").GetInt32()==180 && measured.GetProperty("failed").GetInt32()==0 &&
            measured.GetProperty("capture").GetProperty("state").GetProperty("revision").GetString()==Revision(),
            "Profiled play changed the expected revision or lost a step");
        var costs=await Call(samples,new(){["cursor"]=initialCursor,["limit"]=2});
        var firstTick=costs.GetProperty("records")[0];
        Require(firstTick.GetProperty("tick").GetString()=="1" && costs.GetProperty("more").GetBoolean() &&
            firstTick.GetProperty("managed").GetProperty("slowest").GetProperty("id").GetString()!="0",
            "A timed script lost its identity");
        if (game=="Relay")
        {
            Require(firstTick.GetProperty("managed").GetProperty("solver").GetProperty("bodies").GetInt32()>0,
                "Missing solver activity in the timing record");
            // Use the live marble position. The ray from 1.23 metres above
            // the centre travels 1 metre. A radius 0.125 probe arrives first.
            var live=await Call("play_physics",new(){ ["revision"]=Revision(),["id"]="1" });
            var at=live.GetProperty("bodies")[0].GetProperty("position");
            float[] origin=[at[0].GetSingle(),at[1].GetSingle()+1.23f,at[2].GetSingle()];
            float[] displacement=[0,-2,0];
            var rays=await Call("play_raycast",new(){ ["revision"]=Revision(),
                ["rays"]=new[]{new { origin,displacement,mask=1 }} });
            var collider=new { type="sphere",radius=.125f };
            var shapes=await Call("play_query_shapes",new(){ ["revision"]=Revision(),["limit"]=2,
                ["queries"]=new object[]{new { origin,displacement,collider,mask=1 },
                                        new { origin,displacement,collider,mask=1,ignore="1" }} });
            var ray=rays.GetProperty("results")[0];
            var sweep=shapes.GetProperty("results")[0].GetProperty("hits")[0];
            Require(ray.GetProperty("id").GetString()=="1" && sweep.GetProperty("id").GetString()=="1" &&
                Math.Abs(ray.GetProperty("fraction").GetSingle()-.5f)<.0001f &&
                Math.Abs(sweep.GetProperty("fraction").GetSingle()-.4375f)<.0001f &&
                sweep.GetProperty("normal")[1].GetSingle()>.999f &&
                shapes.GetProperty("results")[1].GetProperty("total").GetInt32()==0 &&
                shapes.GetProperty("state").GetProperty("revision").GetString()==Revision(),
                "Agent probes missed the live marble");
            await File.WriteAllBytesAsync(Path.Combine(output,"Queries.json"),
                JsonSerializer.SerializeToUtf8Bytes(new { live,rays,shapes }),token);
        }
        Require(playing!=initial && original!=steppedObjects,"Stepped scene did not move");
        await Change("play_end");
        await Capture("Stopped");
        var engineStop=await Call("play_set_trace",new(){ ["version"]=Setting(engineTrace),["enabled"]=false });
        var usage=engineStop.GetProperty("memory");
        var device=usage.GetProperty("gpu");
        Require(usage.GetProperty("traceBytes").GetUInt64()>0 && device.GetProperty("activeBytes").GetUInt64()>0 &&
            device.GetProperty("reservedBytes").GetUInt64()>=device.GetProperty("activeBytes").GetUInt64() &&
            device.GetProperty("submission").GetString()!="0" && device.GetProperty("frameLeases").GetUInt64()>0,
            "Studio and agent memory snapshots lost the viewport sample");
        var counters=engineStop.GetProperty("capture").GetProperty("counters").EnumerateArray()
            .ToDictionary(c=>c.GetProperty("kind").GetString()!,c=>ulong.Parse(c.GetProperty("count").GetString()!,
                System.Globalization.CultureInfo.InvariantCulture));
        Require(counters["gameplay"]>=180 && counters["managedAllocation"]>=180 && counters["gpuPass"]>0 &&
            counters["gpuFrame"]>0 && counters["allocatorActive"]>0,"Studio trace missed CPU or viewport measurements");
        Console.Error.WriteLine($"Studio engine trace captured {counters["gpuPass"]} intervals in {counters["gpuFrame"]} submissions");
        await Send("studio_resume",new(){ ["revision"]=Revision() },true);
        await Change("play_begin");
        string initialRevision=Revision();
        async Task<string> Resume()
        {
            status=await Call("studio_resume",new(){ ["revision"]=Revision() });
            Require(status.GetProperty("running").GetBoolean() &&
                status.GetProperty("droppedTicks").GetString()=="0","Failed to take the real-time clock");
            string value=status.GetProperty("run").GetString()!;
            Require(!string.IsNullOrEmpty(value),"Missing run token");
            return value;
        }
        string run=await Resume();
        // A mode change is independent of the fast-changing play revision.
        var phased=await Call(configure,new() { ["mode"]="phases",["version"]=Setting(profiling) });
        await Send(configure,new(){ ["mode"]="off",["version"]=Setting(profiling) },true);
        for (int attempt=0;attempt<200 && Revision()==initialRevision;++attempt)
        {
            await Task.Delay(15,token);
            status=await Call("studio_status");
        }
        Require(Revision()!=initialRevision && status.GetProperty("run").GetString()==run &&
            status.GetProperty("state").GetProperty("tick").GetString()!="0","Continuous mode did not advance");
        await Send("studio_frame",Request(),true);
        await Send("play_load_level",new(){ ["revision"]=Revision(),["file"]=copy },true);
        status=await Call("studio_pause",new(){ ["run"]=run });
        Require(!status.GetProperty("running").GetBoolean(),"Pause failed");
        var pausedRevision=Revision();
        await Task.Delay(40,token);
        status=await Call("studio_status");
        Require(Revision()==pausedRevision,"Real-time clock changed paused revision");
        await Capture(null);
        await Send("studio_resume",new(){ ["revision"]=initialRevision },true);
        string next=await Resume();
        Require(next!=run,"Reused a run token");
        await Send("studio_pause",new(){ ["run"]=run },true);
        status=await Call("studio_pause",new(){ ["run"]=next });
        await Change("play_step",new() { ["ticks"]=1 });
        await Change("play_end");
        await Send("studio_pause",new(){ ["run"]=next },true);
        var lastRun=await Call(report,new() { ["limit"]=1 });
        Require(lastRun.GetProperty("count").GetInt32()==1 &&
            lastRun.GetProperty("worst").GetProperty("mode").GetString()=="phases" &&
            lastRun.GetProperty("worst").GetProperty("generation").GetString()!=firstTick.GetProperty("generation").GetString(),
            "Second play lost its timing record");
        var result=await Call("scene_script_status");
        Require(!result.GetProperty("state").GetProperty("playing").GetBoolean(),"Studio did not stop");

        // A separate client cannot ask the host to browse arbitrary paths,
        // discard edits or replace a file from an unverified source.
        string oldLog=(await Call("play_logs")).GetProperty("next").GetString()!;
        await Send("studio_open_copy",new(){["revision"]=Revision(),["file"]="../"+copy},true);
        await Send("studio_open_copy",new(){["revision"]=Revision(),["file"]=options[0]},true);
        await Change("scene_rename",new(){ ["id"]=target,["name"]="Saved by MCP" });
        Require(status.GetProperty("modified").GetBoolean(),"Unsaved agent edit went unnoticed");
        var alternate=await Change("scene_save_copy");
        string branch=alternate.GetProperty("file").GetString()!;
        // Change once to a differently named level, then switch to an
        // earlier snapshot with identical IDs and a fresh outline counter.
        // The unsaved source and its undo stack must survive both loads.
        const string level="play_load_level";
        string? homeSelection=status.GetProperty("state").GetProperty("selection").GetString();
        await Send(level,new(){ ["revision"]=Revision(),["file"]=copy },true);
        await Change("play_begin");
        string sourceRevision=Revision();
        await Send(level,new(){ ["revision"]=Revision(),["file"]="../"+copy },true);
        await Send(level,new(){ ["revision"]=initialRevision,["file"]=copy },true);
        var loaded=await Change(level,new(){ ["file"]=branch });
        Require(loaded.GetProperty("state").GetProperty("inLevel").GetBoolean() &&
            !loaded.GetProperty("cleanupFailed").GetBoolean() && !status.GetProperty("running").GetBoolean() &&
            !status.GetProperty("filePending").GetBoolean() && status.GetProperty("modified").GetBoolean() &&
            Revision()!=sourceRevision && status.GetProperty("state").GetProperty("tick").GetString()=="0",
            "A transient level replaced the dirty marker, inherited the clock or missed its new revision");
        var named=await Call("scene_get",new(){ ["id"]=target });
        Require(named.GetProperty("objects")[0].GetProperty("name").GetString()=="Saved by MCP",
            "Loaded the wrong copy");
        var beforeLevel=Request();
        string requestedLevel=Revision();
        async Task<CallToolResult> Compete()
        {
            Interlocked.Increment(ref calls);
            return await client.CallToolAsync(level,new Dictionary<string,object?>
                { ["revision"]=requestedLevel,["file"]=copy },cancellationToken:token);
        }
        var competing=await Task.WhenAll(Compete(),Compete());
        Require(competing.Count(x=>x.IsError==true)==1,"Expected exactly one accepted level change");
        status=await Call("studio_status");
        Require(Revision()!=requestedLevel && !status.GetProperty("filePending").GetBoolean() &&
            status.GetProperty("state").GetProperty("inLevel").GetBoolean(),"Concurrent level change missed publication");
        await Display();
        await Send("studio_frame",beforeLevel,true);
        Require(original==await GameState("LevelStart"),"New level diverged before the first tick");
        await Change("play_step",StartStep(180));
        Require(steppedObjects==await GameState("LevelPlay"),"Loaded level changed game state at tick 180");
        var frame=await Capture("LevelPlay");
        Require(playing==frame,"A level transition leaked previous camera or lighting history");
        var back=await Change("play_end");
        Require(!back.TryGetProperty("inLevel",out _) && back.GetProperty("canUndo").GetBoolean() &&
            back.GetProperty("selection").GetString()==homeSelection && status.GetProperty("modified").GetBoolean(),
            "Editor selection or unsaved history did not survive play levels");
        var authored=await Call("scene_get",new(){ ["id"]=target });
        Require(authored.GetProperty("objects")[0].GetProperty("name").GetString()=="Saved by MCP",
            "The play world overwrote the authored object");
        Console.Error.WriteLine($"Studio {game} switched two copies, recovered dirty history and matched level tick 180 {frame}");
        await Send("studio_open_copy",new(){ ["revision"]=Revision(),["file"]=copy },true);
        await Change("scene_undo");
        Require(!status.GetProperty("modified").GetBoolean(),"Undo did not return to the saved version");
        string revision=Revision(),view=View();
        await Send("studio_open_copy",new(){ ["revision"]=initialRevision,["file"]=copy },true);
        if (options[Array.IndexOf(options,"--save-directory")+1]==output)
        {
            // Only touch a fresh generated copy in this test's output folder.
            string scratch=(await Change("scene_save_copy")).GetProperty("file").GetString()!;
            Require(Path.GetFileName(scratch)==scratch && scratch.StartsWith("Cosmic-") &&
                scratch.EndsWith(".scene.json") && Guid.TryParseExact(scratch[7..^11],"N",out _),"Bad copy name");
            string candidate=Path.Combine(output,scratch);
            await File.WriteAllTextAsync(candidate,"{}",token);
            await Send("studio_open_copy",new(){ ["revision"]=Revision(),["file"]=scratch },true);
            status=await Call("studio_status");
            Require(Revision()==revision && View()==view && status.GetProperty("state").GetProperty("canRedo").GetBoolean(),
                "A damaged scene changed the world or its history");
        }
        await Change("studio_open_copy",new(){ ["file"]=branch });
        Require(Revision()!=revision && View()!=view && !status.GetProperty("modified").GetBoolean() &&
            !status.GetProperty("state").GetProperty("canUndo").GetBoolean() &&
            !status.GetProperty("state").GetProperty("canRedo").GetBoolean(),"Scene replacement failed");
        var item=await Call("scene_get",new(){ ["id"]=target });
        Require(item.GetProperty("objects")[0].GetProperty("name").GetString()=="Saved by MCP","Wrong saved edit");
        await Send("play_logs",new(){["cursor"]=oldLog},true);
        await Send("play_trace",new(){ ["cursor"]=engineStop.GetProperty("next").GetString() },true);
        await Send("play_set_trace",new(){ ["version"]=Setting(engineStop),["enabled"]=true },true);
        var resetTrace=(await Call("play_trace")).GetProperty("capture");
        Require(resetTrace.GetProperty("retained").GetInt32()==0 && !resetTrace.GetProperty("enabled").GetBoolean(),"Trace history crossed documents");
        await Send(samples,new(){["cursor"]=initialCursor},true);
        await Send(configure,new(){["mode"]="scripts",["version"]=Setting(phased)},true);
        var reopened=await Call(report);
        Require(reopened.GetProperty("count").GetInt32()==0 &&
            reopened.GetProperty("capture").GetProperty("mode").GetString()=="off",
            "New document inherited recording or timing samples");
        await Send("scene_undo",new(){["revision"]=revision},true);
        Require((await Call("play_logs")).GetProperty("latest").GetString()=="0","Diagnostics crossed documents");
        await Capture("Reopened");

        // Both requests present the same revision. Either completion order
        // is valid, but the edit and the replacement cannot both commit.
        int opened=0,edited=0;
        for (int race=0;race<(game=="Relay"?12:2);race++)
        {
            string start=Revision();
            async Task<bool> Open() => (await client.CallToolAsync("studio_open_copy",
                new Dictionary<string,object?> { ["revision"]=start,["file"]=copy },cancellationToken:token)).IsError!=true;
            async Task<bool> Edit() => (await client.CallToolAsync("scene_rename",
                new Dictionary<string,object?> { ["revision"]=start,["id"]=target,["name"]="Concurrent edit" },
                cancellationToken:token)).IsError!=true;
            var first=race%2==0 ? Open() : Edit();
            var second=race%2==0 ? Edit() : Open();
            calls+=2;
            await Task.WhenAll(first,second);
            Require(first.Result!=second.Result,"Expected exactly one successful document operation");
            status=await Call("studio_status");
            bool won=race%2==0 ? first.Result : second.Result;
            Require(won!=status.GetProperty("modified").GetBoolean(),"Lost the concurrent change");
            if (won) { opened++; await Display(); }
            else
            {
                edited++;
                var name=(await Call("scene_get",new(){["id"]=target})).GetProperty("objects")[0].GetProperty("name");
                Require(name.GetString()=="Concurrent edit","Scene load erased an edit");
                await Change("scene_undo");
            }
        }
        await Change("studio_open_copy",new(){["file"]=copy});
        await Change("play_begin");
        await Change("play_step",StartStep(60));
        await Capture("Intermediate");
        await Change("play_step",new(){ ["ticks"]=120,["horizontal"]=1 });
        var replayed=await Capture("Replay");
        var replayedObjects=await GameState("Replay");
        Require(steppedObjects==replayedObjects,"A reopened document changed gameplay state on tick 180");
        Require(playing==replayed,"Lighting or camera history crossed play worlds at tick 180");
        Console.Error.WriteLine($"Studio {game} tick 180 state={steppedObjects} replay={replayed}");
        await Change("play_end");
        Console.Error.WriteLine($"Studio saved and reopened {game}. Concurrent wins open={opened} edit={edited}");
        Console.Error.WriteLine($"Studio {game} MCP tools={names.Count} calls={calls} center={id} initial={initial} play={playing}");
    }
}
