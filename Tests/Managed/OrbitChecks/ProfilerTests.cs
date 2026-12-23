using Cosmic.Tools;
using Cosmic.Studio;
using System.Reflection;
using System.Text.Json;

namespace Cosmic.OrbitChecks;

internal static partial class Checks
{
    private static async Task<int> ProfilerTrial(string repo,string output)
    {
        if (Path.Exists(output)) throw new IOException("Use a new Profiler fixture.");
        Directory.CreateDirectory(output);
        string At(string name)=>Path.Combine(output,name);
        var game=GameWorkspace.NewStudioProject(At("Gallery"),"Gallery");
        using var limit=new CancellationTokenSource(TimeSpan.FromMinutes(3));
        string[] options=[Assembly.GetExecutingAssembly().Location,"--profiler-host",output,"--project",game.Root,
            "--trust-project","--raster","--cache",Path.Combine(repo,"out","Phase3","Cache"),"--validation",
            "--stdio","--mcp-read-only","--no-user-packages","--profile",At("Private"),"--check",At("Evidence")];
        await using var a=await AgentDriver.Connect("dotnet",options,output,limit.Token);
        async Task Wait(string name)
        {
            await Until(()=>File.Exists(At(name)) || File.Exists(At("Failure.txt")),"Waiting for "+name,80);
            if (File.Exists(At("Failure.txt"))) throw new InvalidOperationException(File.ReadAllText(At("Failure.txt")));
        }
        await Wait("Live.ready");
        var live=await a.Call("studio_profile_summary");
        string capture=StringOf(live,"id");
        Require(live.GetProperty("recording").GetBoolean() && StringOf(live,"mode")=="scripts","Expected a live Script trace.");
        var page=await a.Call("studio_profile_frames",new{view="game",capture,limit=9});
        int next=page.GetProperty("next").GetInt32();
        Require(next==9 && page.GetProperty("frames").GetArrayLength()==9 && page.GetProperty("more").GetBoolean(),"First page.");
        await a.Call("studio_profile_frames",new{view="game",capture="old",after=9},true);
        await a.Call("studio_profile_frames",new{view="game",capture,limit=65},true);
        await a.Call("studio_profile_frames",new{view="scene",capture,after=900000},true);
        File.WriteAllText(At("Read.ready"),"OK");
        await Wait("Stopped.ready");
        var stopped=await a.Call("studio_profile_summary");
        var second=await a.Call("studio_profile_frames",new{view="game",capture,after=next,limit=11});
        Require(second.GetProperty("next").GetInt32()==20 && !stopped.GetProperty("recording").GetBoolean(),"Cursor or recording state.");
        a.Save("TracePages",new{live,page,second,stopped});
        File.WriteAllText(At("Complete.ready"),"OK");
        await Wait("Done.ready");
        Console.WriteLine("Passed live Profiler, fixed ring rollover, GPU, UI, file preservation and read-only MCP pages.");
        return 0;
    }
    private static async Task WithProfiler(StudioWindow host,string output)
    {
        string At(string name)=>Path.Combine(output,name);
        try
        {
            var s=host.Session;
            var panel=host.Profiler;
            var capture=panel.Capture;
            host.Scene.SetCamera(new(new(3,2,6),new(0,.2f,0),System.Numerics.Vector3.UnitY,.84f));
            host.Invoke("scene.camera");host.Invoke("scene.light");
            s.Tools.CreateBatch(s.Tools.Status().Revision,[new("Globe",Components:new(new("3",["4"]),null,null)),new("Overlay")]);
            s.Refresh();
            host.Dock.Show("designer");
            var pane=host.Designer;
            pane.Create("Inventory",ScreenLibrary.Starter(true));
            await pane.Action(1,"Equip",["Key.Space","Pad.South"],s.Tools.Status().Revision);
            await pane.Publish(true);
            s.Select(4);
            await pane.Attach(true);
            await s.Save();
            host.Workspaces.Switch("Profiling");
            await Flush();
            var initial=s.Tools.TimingSummary().Capture;
            s.Tools.SetProfiling(initial.Version,"phases");
            s.PlayStop();
            host.Dock.Show("profiler");
            host.Dock.Show("game");
            await Until(()=>s.Project.State.RunTick>=80,"Play failed.");
            s.PauseResume();
            panel.Mode.SelectedIndex=1;
            PressButton(panel.Record);
            Require(capture.Recording && capture.Read().FixedTicks.Count==0,"Leaked earlier tick history.");
            s.PauseResume();
            await Until(()=>capture.Page("game",capture.Id,0,1).More && host.Game.Presentations>100,"No profiled Game frames.");
            File.WriteAllText(At("Live.ready"),"OK");
            await Until(()=>File.Exists(At("Read.ready")),"Client never inspected the capture.");
            await Until(()=>s.Project.State.RunTick>=2300,"No profile rollover.");
            s.PauseResume();
            PressButton(panel.Record);
            var data=capture.Saved!;
            await capture.Save(At("Gallery.json"),default);
            var view=data.Summary.Game;
            Require(data.Summary.TicksMissed>0 && data.Ticks.Length==Project.ProfileHistory &&
                data.Ticks.All(t=>t.Mode=="scripts") && data.Summary.FixedTicks.Capture.Mode=="phases","History rollover or restore.");
            Require(view.Samples>200 && view.Interval.Count>200 && view.Gpu.MedianMs>0 && view.UiCpu.Count>0 && view.UiGpu.Count>0 &&
                data.Frames.Any(f=>f.Renderer.Allocated>0 && f.UI.Instances>0),"Missing GPU or UI statistics.");
            Require(data.Frames.Where(f=>f.Renderer.GpuMs>0).All(f=>
                Math.Abs(f.Renderer.Passes.TotalMs-f.Renderer.GpuMs)<.00001) &&
                data.Frames.Any(f=>f.Renderer.LightingMode==LightingPath.RasterVoxels &&
                    f.Renderer.Passes.ShadingMs>0 && f.Renderer.RasterWidth>0),"Incomplete GPU breakdown");
            var stored=File.ReadAllBytes(At("Gallery.json"));
            try {await capture.Save(At("Gallery.json"),default);throw new Exception("Overwrote profile.");}
            catch(IOException) {}
            Require(stored.SequenceEqual(File.ReadAllBytes(At("Gallery.json"))),"Saved profile was touched.");
            await Flush();
            StudioWindow.Capture(host.Shell,At("Profiler.png"));
            File.WriteAllText(At("Stopped.ready"),"OK");
            await Until(()=>File.Exists(At("Complete.ready")),"No client snapshot.");
            capture.Begin("scripts");
            s.Tools.SetProfiling(s.Tools.TimingSummary().Capture.Version,"off");
            var empty=capture.Stop();
            Require(empty.Ticks.Length==0 && s.Tools.TimingSummary().Capture.Mode=="off","Overwrote profiling client.");
            s.PlayStop();
            File.WriteAllText(At("Done.ready"),"OK");
        }
        catch(Exception e)
        {
            File.WriteAllText(At("Failure.txt"),e.ToString());
            throw;
        }
    }
}
