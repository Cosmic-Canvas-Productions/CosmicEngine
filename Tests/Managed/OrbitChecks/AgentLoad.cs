using System.Diagnostics;
using System.Numerics;
using System.Reflection;
using System.Text.Json;
using System.Text.Json.Nodes;
using Avalonia.Threading;
using Avalonia.VisualTree;
using Cosmic.Studio;
using Cosmic.Tools;

namespace Cosmic.OrbitChecks;

internal static partial class Checks
{
    private static float[] ActorPose(Matrix4x4 m)=>[m.M11,m.M12,m.M13,m.M14,m.M21,m.M22,m.M23,m.M24,
        m.M31,m.M32,m.M33,m.M34,m.M41,m.M42,m.M43,m.M44];
    private static float[] Lens(Vector3 eye,Vector3 target)
    {
        Require(Matrix4x4.Invert(Matrix4x4.CreateLookAt(eye,target,Vector3.UnitY),out var camera),"Invalid camera");
        return ActorPose(camera);
    }
    private static async Task<JsonElement> AgentModel(AgentDriver a,string file,string name,object[] placements)
    {
        var incoming=await a.Call("model_incoming");
        Require(incoming.GetProperty("files").EnumerateArray().Any(f=>f.GetString()==file),"Missing offered art.");
        var revision=await a.Revision();
        await a.Call("model_review",new{revision,file="../"+file,name},true);
        var review=await a.Call("model_review",new{revision,file,name});
        a.Save(name+"Review",review);
        var id=StringOf(review,"id");
        await a.Call("model_import",new{revision,id,digest="stale"},true);
        Require(await a.Revision()==revision,"Stale model was imported.");
        review=await a.Call("model_review",new{revision,file,name});
        id=StringOf(review,"id");
        var imported=await a.Call("model_import",new{revision,id,digest=StringOf(review,"digest")});
        a.Save(name+"Import",imported);
        Require(!imported.GetProperty("review").GetBoolean(),"Post-import review required.");
        uint index=imported.GetProperty("index").GetUInt32();
        var before=(await a.State()).GetProperty("objectCount").GetUInt32();
        var placed=await a.Call("model_instantiate",new{revision=await a.Revision(),index,id,placements});
        a.Save(name+"Instances",placed);
        var add=placed.GetProperty("stride").GetUInt32()*placements.Length;
        Require(add>placements.Length && (await a.State()).GetProperty("objectCount").GetUInt32()==before+add,"Instance count differs.");
        var undone=await a.Call("scene_undo",new{revision=await a.Revision()});
        Require(undone.GetProperty("objectCount").GetUInt32()==before,"Instanced group undo failed.");
        await a.Call("scene_redo",new{revision=await a.Revision()});
        return placed;
    }
    private static async Task<string> AgentSurface(AgentDriver a,string name)
    {
        var template=await a.Call("studio_material_template",new{name});
        string revision=StringOf(template,"revision");
        var graph=JsonNode.Parse(StringOf(template,"graph"))!;
        graph["nodes"]![2]!["inputs"]![0]=3;
        await a.Call("studio_publish_material",new{revision,digest="absent",graph=graph.ToJsonString()},true);
        Require(revision==await a.Revision(),"Invalid graph mutated scene.");
        graph["nodes"]![2]!["inputs"]![0]=1;
        graph["nodes"]![1]!["tint"]="#1b3749";
        graph["nodes"]![2]!["value"]=12;
        graph["nodes"]![4]!["value"]=.16;
        var publish=await a.Call("studio_publish_material",new{revision,digest="absent",graph=graph.ToJsonString()});
        a.Save("PublishedGraph",publish);
        string material=publish.GetProperty("materials")[0].GetString()!;
        var source=await a.Call("studio_material",new{material});
        Require(StringOf(source,"graph")==StringOf(publish,"graph"),"Graph round trip changed source.");
        var next=JsonNode.Parse(StringOf(source,"graph"))!;
        next["nodes"]![0]!["tint"]="#407f88";
        await a.Call("studio_publish_material",new{revision=await a.Revision(),digest="stale",graph=next.ToJsonString()},true);
        var update=await a.Call("studio_publish_material",new{revision=await a.Revision(),digest=StringOf(source,"digest"),
            graph=next.ToJsonString()});
        a.Save("RevisedGraph",update);
        Require(update.GetProperty("materials")[0].GetString()==material &&
            StringOf(source,"digest")!=StringOf(update,"digest"),"Published ID lost or digest unchanged.");
        return material;
    }
    private static async Task<string> AgentTake(AgentDriver a,string name)
    {
        var blank=await a.Call("studio_timeline_template",new{name});
        var doc=JsonNode.Parse(StringOf(blank,"timeline"))!;
        doc["Loop"]=true;
        doc["Duration"]=480;
        object Key(int tick,float y,float angle)=>new{Tick=tick,Position=new{X=0,Y=y,Z=0},Rotation=new{X=0,Y=angle,Z=0},
            Scale=new{X=1,Y=1,Z=1},Ease="Smooth"};
        doc["Roots"]=JsonSerializer.SerializeToNode(new[]{Key(0,0,0),Key(240,.4f,180),Key(480,0,360)});
        doc["Events"]=JsonSerializer.SerializeToNode(new[]{new{Tick=480,Name="Zenith"}});
        var revision=await a.Revision();
        await a.Call("studio_publish_timeline",new{revision,digest="absent",timeline=doc.ToJsonString()},true);
        doc["Events"]![0]!["Tick"]=240;
        var saved=await a.Call("studio_publish_timeline",new{revision,digest="absent",timeline=doc.ToJsonString()});
        a.Save("SavedTake",saved);
        string timeline=StringOf(saved,"id");
        var reopened=await a.Call("studio_timeline",new{timeline});
        Require(StringOf(reopened,"timeline")==StringOf(saved,"timeline") &&
            (await a.Call("studio_timelines")).GetProperty("timelines").EnumerateArray().Any(t=>StringOf(t,"id")==timeline),
            "Take failed to round trip.");
        await a.Call("studio_publish_timeline",new{revision,digest="stale",timeline=doc.ToJsonString()},true);
        return timeline;
    }
    private static async Task AgentAttachTake(AgentDriver a,string timeline,string id)
    {
        var revision=await a.Revision();
        var review=await a.Call("studio_review_timeline",new{revision,id,timeline});
        a.Save("Controller",review);
        var digest=StringOf(review,"digest");
        await a.Call("studio_attach_timeline",new{revision,id,timeline,digest,remove=new[]{"123"}},true);
        await a.Call("studio_attach_timeline",new{revision,id,timeline,digest,remove=review.GetProperty("remove")});
    }
    private static async Task<int> AgentLoad(string repo,string output)
    {
        if (Path.Exists(output)) throw new IOException("Use a new sustained load folder.");
        Directory.CreateDirectory(output);
        string At(string name)=>Path.Combine(output,name);
        var game=GameWorkspace.NewStudioProject(At("Harbour"),"Harbour",true,512,0);
        Directory.CreateDirectory(game.Incoming);
        File.Copy(Path.Combine(repo,"out","Phase3","External","Lantern","Lantern.glb"),Path.Combine(game.Incoming,"Lantern.glb"));
        using var limit=new CancellationTokenSource(TimeSpan.FromMinutes(6));
        var cancel=limit.Token;
        await using var a=await AgentDriver.Connect("dotnet",[Assembly.GetExecutingAssembly().Location,"--load-host",output,
            "--project",game.Root,"--trust-project","--raster","--cache",Path.Combine(repo,"out","Phase3","Cache"),
            "--stdio","--profile",At("Profile"),"--validation","--check",At("Evidence"),"--allow-project-save",
            "--allow-project-authoring","--allow-material-writes","--allow-model-imports"],output,cancel);
        try
        {
            await Until(()=>File.Exists(At("Ready")),"Host initialization",90);
            a.Save("Tools",await a.Tools());
            Require((await a.State()).GetProperty("objectCount").GetUInt32()==0,"Expected empty Studio project.");
            var material=await AgentSurface(a,"Harbour tiles");
            Console.Error.WriteLine("Passed graph creation, cycle, digest guards and update");
            var actors=await a.Call("scene_create_batch",new{revision=await a.Revision(),objects=new object[]{
                new{name="Lens",local=Lens(new(0,2.4f,6),new(0,.82f,-2)),
                    components=new{mesh=(object?)null,camera=new{verticalFovRadians=.91f},light=(object?)null}},
                new{name="Warm pool",local=ActorPose(Matrix4x4.CreateTranslation(0,3,2)),
                    components=new{mesh=(object?)null,camera=(object?)null,light=new{intensity=new[]{58,46,24},range=14,radius=.14}}},
                new{name="Pier",local=ActorPose(Matrix4x4.CreateScale(7,.35f,22)*Matrix4x4.CreateTranslation(0,-.175f,-4)),
                    components=new{mesh=new{asset="1",materials=new[]{material}},camera=(object?)null,light=(object?)null}},
                new{name="Beacon",local=ActorPose(Matrix4x4.CreateTranslation(0,.91f,0)),importedMesh="1"}
            }});
            var beacon=actors.GetProperty("ids")[3].GetString()!;
            var placements=Enumerable.Range(0,32).Select(i=>(object)new{name="Light "+i,local=ActorPose(
                Matrix4x4.CreateScale(.1f)*Matrix4x4.CreateRotationY(i%2==0?0:MathF.PI)*
                Matrix4x4.CreateTranslation(i%2==0?-2.4f:2.4f,0,2-i/2*1.1f))}).ToArray();
            await AgentModel(a,"Lantern.glb","Lantern",placements);
            Console.Error.WriteLine("Passed GLB import, 32 instances, undo, redo");
            string take=await AgentTake(a,"Beacon turn");
            var source=await a.Call("studio_project");
            var build=await a.Call("studio_build_scripts",new{revision=await a.Revision(),sources=StringOf(source,"sources")});
            a.Save("Build",build);
            Require(build.GetProperty("succeeded").GetBoolean(),"Take compilation failed.");
            await AgentAttachTake(a,take,beacon);
            await a.Call("studio_save",new{revision=await a.Revision()});
            Console.Error.WriteLine("Passed timeline validation, publication, attachment and save");
            await a.Call("studio_replay",new{revision=await a.Revision(),action="record"});
            await a.Call("play_step",new{revision=await a.Revision(),ticks=180});
            await a.Call("studio_replay",new{revision=await a.Revision(),action="finish"});
            await a.Call("play_end",new{revision=await a.Revision()});
            await a.Call("studio_replay",new{revision=await a.Revision(),action="replay"});
            var replay=await a.Call("play_replay",new{revision=await a.Revision()});
            a.Save("Replay",replay);
            Require(replay.GetProperty("matched").GetBoolean(),"Replay diverged.");
            await a.Call("play_end",new{revision=await a.Revision()});
            await a.Call("play_begin",new{revision=await a.Revision()});
            var clock=await a.Call("studio_resume",new{revision=await a.Revision()});
            Console.Error.WriteLine("Passed record and replay. Starting baseline then sustained traffic");
            await Until(()=>File.Exists(At("Traffic")),"Baseline",70);
            var reads=new List<double>();
            long start=Stopwatch.GetTimestamp();
            int batches=0;
            while (!File.Exists(At("Stop")))
            {
                for (int j=0;j<6;j++)
                {
                    long sent=Stopwatch.GetTimestamp();
                    var state=await a.State();
                    reads.Add(Stopwatch.GetElapsedTime(sent).TotalMilliseconds);
                    Require(state.GetProperty("playing").GetBoolean(),"Play interrupted by traffic.");
                }
                batches++;
                await Task.Delay(45,cancel);
            }
            var duration=Stopwatch.GetElapsedTime(start).TotalSeconds;
            a.Save("ClientLoad",new{duration,batches,perSecond=reads.Count/duration,latencyMs=Pace.Times(reads)});
            var after=await a.Call("studio_pause",new{run=StringOf(clock,"run")});
            a.Save("Paused",after);
            await a.Call("play_end",new{revision=await a.Revision()});
            await Until(()=>File.Exists(At("Done")),"Load report",45);
            Require(reads.Count>600 && File.Exists(At("Sustained.json")),"Missing sustained load measurements.");
            Console.Error.WriteLine("Passed sustained reads and continuous Play.");
            return 0;
        }
        catch (Exception ex) {File.WriteAllText(At("Failure.txt"),ex.ToString());throw;}
    }

    private static async Task WatchAgentLoad(StudioWindow host,string output)
    {
        var game=host.Game;
        var s=host.Session;
        string At(string name)=>Path.Combine(output,name);
        void Send(string name)=>File.WriteAllText(At(name),"Ready");
        try
        {
            Send("Ready");
            await Until(()=>s.Player.Stream.Running,"Continuous clock",110);
            game.Configure(game.Settings with {Statistics=true});
            host.Dock.Show("game");
            void WriteProgress(string stage)
            {
                var state=s.Project.State;
                File.AppendAllText(At("Pulse.log"),$"{DateTime.UtcNow:O} {stage} window {host.WindowState} active {host.IsActive} "+
                    $"attached {game.Area.IsAttachedToVisualTree()} visible {game.Area.IsEffectivelyVisible} {game.Area.Bounds} "+
                    $"game {game.Presentations} scene {host.Scene.Presentations} requests {host.Queue.Allocations} "+
                    $"fail {game.Failed} running {s.Player.Stream.Running} play {state.Playing} current {state.RunTick} UI {s.State.RunTick}"+
                    Environment.NewLine);
            }
            WriteProgress("show");
            for (int i=0;i<5 && game.Presentations<=40 && !game.Failed;i++)
            {
                await Task.Delay(1000);
                WriteProgress("progress");
            }
            try {await Until(()=>game.Presentations>40 || game.Failed,"Game presentation",25);}
            catch {WriteProgress("timeout");throw;}
            Require(!game.Failed,"Game presentation failed.");
            StudioWindow.Capture(host.Shell,At("Running.png"));
            await Task.Delay(1000);
            using var process=Process.GetCurrentProcess();
            async Task Measure(string name,int milliseconds,bool traffic)
            {
                var pace=new Pace();
                int notifications=s.Activity.Publications;
                process.Refresh();
                var cpu=process.TotalProcessorTime;
                var working=process.WorkingSet64;
                long allocated=GC.GetTotalAllocatedBytes(true);
                long retained=GC.GetTotalMemory(false);
                var tick=s.Project.State.RunTick;
                var dropped=s.Player.Stream.DroppedFor(s.Project.State.Revision);
                var delays=new List<double>();
                var start=Stopwatch.GetTimestamp();
                game.Presented+=pace.Record;
                if (traffic) Send("Traffic");
                await Task.Run(async ()=>
                {
                    while (Stopwatch.GetElapsedTime(start).TotalMilliseconds<milliseconds)
                    {
                        await Task.Delay(16);
                        long sent=Stopwatch.GetTimestamp();
                        await Dispatcher.UIThread.InvokeAsync(()=>delays.Add(Stopwatch.GetElapsedTime(sent).TotalMilliseconds),
                            DispatcherPriority.Input);
                    }
                });
                game.Presented-=pace.Record;
                double seconds=Stopwatch.GetElapsedTime(start).TotalSeconds;
                var ticks=s.Project.State.RunTick-tick;
                process.Refresh();
                var report=new{seconds,ticks,tickRate=ticks/seconds,frames=pace.Data,dispatcherInputMs=Pace.Times(delays),
                    dropped=s.Player.Stream.DroppedFor(s.Project.State.Revision)-dropped,notifications=s.Activity.Publications-notifications,
                    cpuSeconds=(process.TotalProcessorTime-cpu).TotalSeconds,allocated=GC.GetTotalAllocatedBytes(true)-allocated,
                    managedDelta=GC.GetTotalMemory(false)-retained,workingDelta=process.WorkingSet64-working,working=process.WorkingSet64};
                File.WriteAllText(At(name+".json"),JsonSerializer.Serialize(report,Json));
                Require(pace.Count>100 && ticks/seconds>110 && !game.Failed,"Continuous rendering or simulation stalled.");
            }
            await Measure("Baseline",7000,false);
            await Measure("Sustained",20000,true);
            Send("Stop");
            await Until(()=>!s.Project.State.Playing,"Stop",20);
            Send("Done");
        }
        catch(Exception e) {File.WriteAllText(At("HostFailure.txt"),e.ToString());throw;}
    }
}
