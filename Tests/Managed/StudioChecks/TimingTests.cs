using Cosmic.Tools;
using Cosmic.Studio;
using ModelContextProtocol.Client;
using ModelContextProtocol.Protocol;
using ModelContextProtocol.Server;
using System.IO;
using System.Text.Json;
using System.Windows;
using System.Windows.Controls.Primitives;

namespace Cosmic.StudioChecks;

internal static partial class Checks
{
    // One hidden WPF session in this test assembly. The additional tool
    // drives the local controls only here. It never ships with the editor.
    private sealed record PanelReading(int Count,bool Held,ulong Sequence,ulong Tick,ulong Peak,ulong Median,
        ulong P99,int Late,int Failures,ulong ManagedBytes,string Mode,string Help);
    private sealed class TimingControls(TimingForm form,SceneTools tools,Project project,string output)
    {
        private readonly EngineTraceForm engine=new(tools);

        [McpServerTool(Name="test_engine_panel",UseStructuredContent=true)]
        public async Task<EngineTracePage> InspectEngine(string action) =>
            await engine.Dispatcher.InvokeAsync(()=>UseEngine(action)).Task.Unwrap();

        private async Task<EngineTracePage> UseEngine(string action)
        {
            switch (action)
            {
                case "start":
                    Press(engine.Refresh);
                    Require(!engine.Displayed.Capture.Enabled && !engine.Save.IsEnabled,"Expected empty engine history");
                    Require(engine.Displayed.Memory.TraceBytes==0 && engine.MemoryInfo.Text.Contains("Tracked CPU") &&
                        engine.MemoryInfo.ToolTip is string hint && hint.Contains("Command scratch"),
                        "Studio memory accounting missing before recording");
                    Press(engine.Toggle);
                    Require(engine.Displayed.Capture.Enabled,"Could not start engine trace");
                    Require(engine.Displayed.Memory.TraceBytes>0,"Trace storage was not reflected in the Studio panel");
                    break;
                case "inspect":
                    Press(engine.Refresh);
                    Require(engine.Displayed.Capture.Events.Length==64 && !engine.Save.IsEnabled && engine.Previous.IsEnabled,
                        "Could not read the latest live events");
                    var tail=engine.Displayed.Next;
                    Press(engine.Previous);
                    Require(engine.Displayed.More && engine.Displayed.Next!=tail,"Wrong previous page");
                    Press(engine.Next);
                    Require(engine.Displayed.Next==tail,"Could not page forward again");
                    Press(engine.First);
                    var first=engine.Selected!;
                    Require(first.Sequence=="1" && engine.Detail.Text.Contains("#1 ") &&
                        engine.Origin.Text.Contains(engine.Displayed.Capture.Session),"The first event was not visible");
                    EditorPicture(output,engine,"EngineTrace",1024,634);
                    EditorPicture(output,engine,"CompactTrace",865,496);
                    Require(engine.Body.ScrollableHeight<1 && engine.Body.ScrollableWidth<1 &&
                        engine.Toggle.ActualWidth>=120 && engine.Events.ActualWidth>534,"Clipped engine trace controls");
                    break;
                case "stale":
                    Press(engine.Clear);
                    Require(!engine.Toggle.IsEnabled && !engine.Save.IsEnabled && engine.Mode.Text=="Refresh required",
                        "Stale UI cleared a newer recording");
                    Press(engine.Refresh);
                    break;
                case "save":
                    Require(engine.Save.IsEnabled,"Stopped engine trace could not be saved");
                    string path=Path.Combine(output,"Engine trace Ω.json");
                    await engine.SaveNew(path);
                    bool rejected=false;
                    try { await engine.SaveNew(path); }
                    catch (IOException) { rejected=true; }
                    Require(rejected,"Overwrote an existing trace");
                    var saved=JsonSerializer.Deserialize<EngineTrace>(File.ReadAllBytes(path),JsonSerializerOptions.Web)!;
                    Require(saved.Events.Length==engine.Displayed.Capture.Retained &&
                        saved.Events[^1]==engine.Displayed.Capture.Events[^1] && saved.Next==saved.Latest,
                        "Saved trace missed a page");
                    Press(engine.Clear);
                    break;
                default: throw new ArgumentException("Unknown trace test");
            }
            return engine.Displayed;
        }

        private void Pulse()
        {
            lock (tools.Commands) form.Collect(project.ReadProfile(0,[]));
            form.Display();
        }

        private void Capture(string name,int width=945,int height=682)
        {
            EditorPicture(output,form,name,width,height);
            Require(form.Body.ScrollableHeight<1 && form.Body.ScrollableWidth<1 &&
                form.Chart.ActualWidth>730 && form.Chart.ActualHeight>=105 &&
                form.WorkDetail.ActualWidth>245 && form.Scale.ActualWidth>132 &&
                form.Scope.ActualWidth>=165 && (form.Count==0 || form.Cost.ActualWidth>=32),
                $"Clipped profiler controls at {width} x {height}. Scroll={form.Body.ScrollableWidth} x {form.Body.ScrollableHeight} "+
                $"Plot={form.Chart.ActualWidth} x {form.Chart.ActualHeight} Details={form.WorkDetail.ActualWidth}");
        }

        private static void Press(ButtonBase button)
        {
            Require(button.IsEnabled,"Profiler action was disabled");
            button.RaiseEvent(new RoutedEventArgs(ButtonBase.ClickEvent));
        }

        [McpServerTool(Name="test_timing_panel",UseStructuredContent=true)]
        public async Task<PanelReading> Interact(string operation) =>
            await form.Dispatcher.InvokeAsync(()=>ApplyFile(operation)).Task.Unwrap();

        private async Task<PanelReading> ApplyFile(string operation)
        {
            string path=Path.Combine(output,"Relay ticks Ω.csv");
            if (operation=="save")
            {
                var copy=form.CopyCapture();
                await Task.Run(()=>copy.SaveNew(path));
                return Apply("poll");
            }
            if (operation=="load")
            {
                await form.OpenCapture(path);
                Require(form.FromFile && form.CaptureTools.Visibility==Visibility.Collapsed &&
                    form.TraceName.Text=="Relay ticks Ω.csv","Local capture controls were not isolated");
                form.Fit.IsChecked=true;
                Press(form.Fit);
                Capture("FromFile");
                string invalid=Path.Combine(output,"Damaged.csv");
                using (var stream=new FileStream(invalid,FileMode.CreateNew,FileAccess.Write)) stream.WriteByte(0);
                bool rejected=false;
                try { await form.OpenCapture(invalid); }
                catch (InvalidDataException) { rejected=true; }
                Require(rejected && form.FromFile && form.TraceName.Text=="Relay ticks Ω.csv",
                    "An unreadable file replaced the displayed history");
                return Apply("poll");
            }
            if (operation=="back")
            {
                form.FollowProject();
                Require(!form.FromFile && form.CaptureTools.Visibility==Visibility.Visible,
                    "Closing a trace did not restore live controls");
                return Apply("poll");
            }
            return Apply(operation);
        }

        private PanelReading Apply(string op)
        {
            switch (op)
            {
                case "open":
                    Pulse();
                    Require(form.Off.IsChecked==true && form.Count==0 && !form.Hold.IsEnabled,
                        "New session was already measuring");
                    Capture("Empty");
                    break;
                case "scripts":
                    Press(form.Scripts);
                    Require(form.Scripts.IsChecked==true,"Could not enable script measurements");
                    break;
                case "stale":
                    Press(form.Clear);
                    Require(form.Help.Text.Contains("stale",StringComparison.OrdinalIgnoreCase) &&
                        form.Phases.IsChecked==true && form.Count>0,"A competing clear dropped the captured ticks");
                    break;
                case "inspect":
                    Pulse();
                    Capture("Peak");
                    Require(form.Stats.Worst.Sequence==form.Inspected.Sequence && !form.Held &&
                        form.Inspected.Callbacks is { Measured:true,Simulated:true,Bodies:>0,SlowObject:>0 } &&
                        form.SlowDetail.Text.Contains('#') && form.SolverDetail.Text.Contains("active"),
                        "Missing timing detail in Studio");
                    form.Inspect(0);
                    Press(form.Next);
                    Require(form.Inspected.Sequence==2 && form.Held && form.Previous.IsEnabled,
                        "Selecting the next tick failed");
                    Press(form.Previous);
                    Capture("Held",841,627);
                    var sample=form.Inspected;
                    var full=form.Stats;
                    Require(form.Chart.AboveScale==0 && form.Fit.IsEnabled,"Peak view cut an outlier");
                    form.Fit.IsChecked=true;
                    Press(form.Fit);
                    Require(form.Held && form.Inspected.Sequence==sample.Sequence &&
                        form.Stats.P99Ns==full.P99Ns && form.Stats.Worst.TotalNs==full.Worst.TotalNs &&
                        form.Chart.AboveScale<=2,"Scaling lost the held selection or changed observations");
                    Capture("Detail",841,627);
                    form.Fit.IsChecked=false;
                    Press(form.Fit);
                    Require(form.Chart.AboveScale==0 && form.Held,"Restoring the scale cleared the held tick");
                    break;
                case "resume":
                    form.Hold.IsChecked=false;
                    Press(form.Hold);
                    Require(!form.Held,"Could not resume the chart");
                    break;
                case "window":
                    form.Range.SelectedIndex=0;
                    Require(form.Count==128,"Wrong length for a short timing window");
                    Press(form.Latest);
                    Require(form.Held && !form.Next.IsEnabled && form.Inspected.Tick>0,
                        "Last tick in window was inaccessible");
                    break;
                case "full":
                    form.Range.SelectedIndex=2;
                    Capture("Full");
                    Require(form.Count==2048 && form.Chart.Columns<form.Count &&
                        form.Chart.Columns>500,"Could not fit a full history in the editor");
                    var rows=new TickSample[Project.ProfileHistory];
                    Require(project.ReadRecentProfile(rows).Count==rows.Length,"Not enough profile records");
                    int visible=form.Chart.Columns;
                    for (int i=0;i<visible;i++)
                    {
                        int index=form.Chart.IndexAt(form.Chart.X(i));
                        int from=i*rows.Length/visible,to=(i+1)*rows.Length/visible;
                        int peak=from;
                        for (int j=from+1;j<to;j++) if (rows[j].TotalNs>rows[peak].TotalNs) peak=j;
                        Require(index==peak,"Lost a peak in a dense timeline");
                    }
                    Press(form.Worst);
                    Require(form.Held && form.Inspected.Sequence==form.Stats.Worst.Sequence,"Lost the maximum");
                    break;
                case "off": Press(form.Off); break;
                case "clear": Press(form.Clear); break;
                case "poll": Pulse(); break;
                default: throw new InvalidOperationException("Unknown test command");
            }
            string mode=form.FromFile ? "file" : form.Off.IsChecked==true ? "off" :
                form.Scripts.IsChecked==true ? "scripts" : "phases";
            var stats=form.Stats;
            return new(form.Count,form.Held,form.Inspected.Sequence,form.Inspected.Tick,
                stats.Worst.Sequence,stats.MedianNs,stats.P99Ns,stats.OverBudget,stats.Failed,stats.ManagedBytes,
                mode,form.Help.Text);
        }
    }

    private static int TimingHost(string root,string bin,string output,string cache)
    {
        string path=Path.Combine(bin,"Relay",Cosmic.Tools.GameWorkspace.HostConfiguration,"Relay.dll");
        string scene=Path.Combine(root,"Samples","Games","Relay","Assets","Game.scene.json");
        string catalog=Path.Combine(root,"Samples","Games","Orbit","Orbit.assets.json");
        using var source=new ScriptSource(path);
        using var project=source.Open(scene,catalog,null);
        var tools=new SceneTools(project,null,null,project.Actions,null,source);
        var options=new Options(scene,catalog,null,path,false,null,null,cache,output,true,true,false);
        var app=new Application { ShutdownMode=ShutdownMode.OnExplicitShutdown };
        using var shell=new Shell(options,project,tools,periodicUpdates:false);
        var form=shell.CreateTiming();
        var controls=new TimingControls(form,tools,project,output);
        var method=typeof(TimingControls).GetMethod(nameof(TimingControls.Interact))!;
        var engineMethod=typeof(TimingControls).GetMethod(nameof(TimingControls.InspectEngine))!;
        var ui=app.Dispatcher;
        using var timeout=new CancellationTokenSource(TimeSpan.FromMinutes(2));
        Exception? failure=null;
        shell.Failed+=error=>{ failure=error; app.Shutdown(1); };
        var service=Task.Run(async ()=>
        {
            try { await tools.Serve(true,timeout.Token,[McpServerTool.Create(method,controls),McpServerTool.Create(engineMethod,controls)]); }
            catch (Exception e) { failure=e; }
            finally { _=ui.InvokeAsync(()=>app.Shutdown()); }
        });
        int status=app.Run();
        timeout.Cancel();
        if (!service.Wait(TimeSpan.FromSeconds(10))) throw new TimeoutException("Profile host shutdown");
        if (failure!=null) throw failure;
        return status;
    }

    private static async Task TimingStudio(string root,string bin,string output,string cache)
    {
        if (Directory.Exists(output)) throw new IOException("Choose a fresh profiler test directory");
        Directory.CreateDirectory(output);
        using var limit=new CancellationTokenSource(TimeSpan.FromMinutes(2));
        var cancel=limit.Token;
        int calls=0;
        var trace=new List<string>();
        await using var agent=await McpClient.CreateAsync(new StdioClientTransport(new()
        {
            Name="Studio fixed profiler",Command="dotnet",Arguments=[typeof(Checks).Assembly.Location,
                "--timing-host",root,bin,output,cache],StandardErrorLines=Console.Error.WriteLine
        }),cancellationToken:cancel);
        async Task<JsonElement> Call(string name,Dictionary<string,object?>? args=null,bool reject=false)
        {
            ++calls;
            var reply=await agent.CallToolAsync(name,args,cancellationToken:cancel);
            if ((reply.IsError==true)!=reject)
                throw new InvalidOperationException(name+" failed. "+
                    string.Join(" ",reply.Content.OfType<TextContentBlock>().Select(t=>t.Text)));
            if (reject) return default;
            var data=reply.StructuredContent!.Value;
            trace.Add(JsonSerializer.Serialize(new{ name,args,data }));
            return data;
        }
        async Task<PanelReading> UI(string operation)=>
            (await Call("test_timing_panel",new(){ ["operation"]=operation }))
            .Deserialize<PanelReading>(JsonSerializerOptions.Web)!;
        static string Read(JsonElement data,string key)=>data.GetProperty(key).GetString()!;
        static string Revision(JsonElement state)=>Read(state,"revision");
        static string Version(JsonElement data)=>Read(data.GetProperty("capture"),"version");
        static void Agree(PanelReading screen,JsonElement result)
        {
            Require(screen.Count==result.GetProperty("count").GetInt32() &&
                screen.Median==result.GetProperty("medianNs").GetUInt64() &&
                screen.P99==result.GetProperty("p99Ns").GetUInt64() &&
                screen.Late==result.GetProperty("overBudget").GetInt32() &&
                screen.Failures==result.GetProperty("failed").GetInt32() &&
                screen.ManagedBytes==result.GetProperty("managedBytes").GetUInt64() &&
                screen.Peak.ToString(System.Globalization.CultureInfo.InvariantCulture)==Read(result.GetProperty("worst"),"sequence") &&
                screen.Mode==Read(result.GetProperty("capture"),"mode"),"Studio and MCP disagreed about the same tick range");
        }
        const string report="play_timing_summary",set="play_set_profiling";
        var first=await UI("open");
        var state=await Call("scene_status");
        Task<JsonElement> Engine(string action)=>Call("test_engine_panel",new(){ ["action"]=action });
        var idleTrace=await Call("play_trace");
        var armedTrace=await Engine("start");
        await Call("play_set_trace",new(){ ["version"]=Read(idleTrace,"version"),["enabled"]=false },true);
        var empty=await Call(report);
        Require(first is { Count:0,Mode:"off" } && (await UI("scripts")).Mode=="scripts","Unexpected starting capture mode");
        await Call(set,new(){ ["mode"]="phases",["version"]=Version(empty) },true);
        Require(Revision(state)==Revision(await Call("scene_status")),"Enabling capture changed the scene");
        var play=await Call("play_begin",new(){ ["revision"]=Revision(state) });
        async Task Step(int ticks,float x=0,float y=0)
        {
            play=await Call("play_step",new(){ ["revision"]=Revision(play),["ticks"]=ticks,
                ["horizontal"]=x,["vertical"]=y });
        }
        await Step(120,.6f,.2f);
        await Step(120,-.3f,.6f);
        var inspected=await Engine("inspect");
        var shared=await Call("play_trace",new(){ ["limit"]=64 });
        Require(inspected.GetRawText()==shared.GetRawText() && Revision(shared.GetProperty("state"))==Revision(play),
            "The Studio page and MCP result differ");
        var stoppedEngine=await Call("play_set_trace",new(){ ["version"]=Read(armedTrace,"version"),["enabled"]=false });
        var refreshed=await Engine("stale");
        Require(Read(stoppedEngine,"version")==Read(refreshed,"version") &&
            refreshed.GetProperty("capture").GetProperty("retained").GetInt32()>=480,"Stale clear lost the recording");
        await Engine("save");
        var clearedEngine=await Call("play_trace");
        Require(clearedEngine.GetProperty("capture").GetProperty("retained").GetInt32()==0 &&
            Revision(clearedEngine.GetProperty("state"))==Revision(play),"Studio clear changed game state");
        Console.WriteLine("Studio and MCP engine pages agreed. Stale clear rejected. Stopped trace saved without overwrite.");
        var summary=await Call(report);
        var held=await UI("inspect");
        Agree(held,summary);
        Require(held is { Sequence:1,Tick:1,Held:true,Count:240 },"Could not hold the first tick in Studio");
        var sample=(await Call("play_timings",new(){["limit"]=1})).GetProperty("records")[0];
        var managed=sample.GetProperty("managed");
        Require(managed.GetProperty("solver").GetProperty("bodies").GetInt32()>0 &&
            Read(managed.GetProperty("slowest"),"id")!="0" &&
            managed.GetProperty("physicsNs").GetUInt64()>0,"Agent did not receive simulation metrics");
        Require(await UI("save")==held,"Saving a frozen chart changed the selection");
        await Step(300,.8f,-.2f);
        Require(await UI("poll")==held && Read(play,"tick")=="540","Holding one view changed the clock or its selection");
        var live=await UI("resume");
        Agree(live,await Call(report,new(){["limit"]=512}));
        Require(live is { Held:false,Count:512 },"Resuming the timeline missed recent samples");
        var remote=await Call(set,new(){ ["mode"]="phases",["version"]=Version(summary) });
        var raced=await UI("stale");
        Require(raced.Mode=="phases" && raced.Count==512 &&
            Read(remote,"version")==Version(await Call(report)),"Stale local controls overrode remote settings");
        var recorded=await UI("load");
        Require(recorded.Mode=="file" && recorded.Count==held.Count && recorded.Peak==held.Peak &&
            recorded.Median==held.Median && recorded.P99==held.P99,"Reading a trace changed its distribution");
        await Step(1120);
        await Step(700);
        Require(await UI("poll")==recorded,"A remote play overwrote a local trace");
        var tracked=await UI("back");
        Require(tracked.Count==512 && tracked.Mode=="phases","Returning to live data changed capture settings");
        Agree(tracked,await Call(report,new(){["limit"]=512}));
        var tail=await UI("window");
        Agree(tail,await Call(report,new(){["limit"]=128}));
        Require(tail.Tick==2360 && tail.Held && tail.Mode=="phases","Bad tick at the end of the range");
        var full=await UI("full");
        var wrapped=await Call(report);
        Agree(full,wrapped);
        var page=await Call("play_timings",new(){["limit"]=1});
        Require(Read(page,"missed")=="312" && Read(page.GetProperty("records")[0],"tick")=="313",
            "Incorrect wrap in the shared history");
        var stopped=await Call("play_end",new(){["revision"]=Revision(play)});
        var off=await UI("off");
        Agree(off,await Call(report));
        Require(off.Count==2048 && off.Mode=="off","Stopping or disabling capture lost the timing history");
        var later=await Call("play_begin",new(){["revision"]=Revision(stopped)});
        play=later;
        await Step(20);
        Require((await UI("poll")).Count==2048 && Read((await Call(report)).GetProperty("capture"),"latest")==
            Read(wrapped.GetProperty("capture"),"latest"),"Disabled profiler recorded further ticks");
        await Call("play_end",new(){["revision"]=Revision(play)});
        Require((await UI("clear")).Count==0 && (await Call(report)).GetProperty("count").GetInt32()==0 &&
            Read(await Call("play_timings"),"missed")=="2360","Clear did not propagate to the other reader");
        await File.WriteAllLinesAsync(Path.Combine(output,"Session.jsonl"),trace,cancel);
        Console.WriteLine($"Studio and MCP profiler agreed. Calls={calls}, measured=2360, disabled=20, wrapped=312, stale=4.");
    }
}
