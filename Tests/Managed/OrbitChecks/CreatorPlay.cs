using Avalonia.Controls;
using Avalonia.Input;
using Avalonia.VisualTree;
using Cosmic.Studio;
using Cosmic.Tools;
using System.Diagnostics;
using System.Text.Json;

namespace Cosmic.OrbitChecks;

internal static partial class Checks
{
    private static int ReopenViaStudio(Crossing file)
    {
        file.CheckPin();
        var saved=JsonDocument.Parse(File.ReadAllText(Path.Combine(file.Root,"../Create/Saved.json"))).RootElement;
        string original=StringOf(saved,"hash");
        Require(ProjectProof(file.Root,true)==original,"Stale authored files.");
        int status=Program.Start(["--inspect",file.Root,"--profile",Path.Combine(file.Root,"../Create/Profile"),"--validation",
            "--no-user-packages","--raster"],async start=>
        {
            Require(start.Report is {Ready:true} && start.Report.Objects.Length==saved.GetProperty("count").GetInt32(),"Incorrect project inventory.");
            await Flush();
            StudioWindow.Capture(start.Shell,file.At("Inspect.png"));
            PressButton(start.OpenButton);
            await Until(()=>!start.Busy,"No open response.");
            if (start.Error!=null) throw new Exception(start.Error);
        },async host=>
        {
            try {await TestStudioPlay(host,file,original);}
            catch(Exception e)
            {
                File.WriteAllText(file.At("Failure.txt"),e+"\n"+host.Session.CompilerOutput);
                throw;
            }
        },file.At("Evidence"));
        Require(status==0 && File.Exists(file.At("Export.json")),"Failed to Play or export.");
        return 0;
    }

    private static async Task TestStudioPlay(StudioWindow host,Crossing file,string original)
    {
        var s=host.Session;
        var p=s.Project;
        var game=s.Game!;
        string Stamp()=>s.Tools.Status().Revision;
        var debug=s.Debugger;
        var tape=file.At("Crossing.creplay");
        ScriptField Read(uint field)=>p.Observe(p.State.Revision,4,26841).Single(x=>x.Id==field);
        ulong World()=>p.WorldDigest(p.State.Revision);
        async Task Screen(string name)
        {
            await Until(()=>host.Game.Failed || host.Game.Shown.Stamp==p.State.Revision,"Missing Game image.");
            Require(!host.Game.Failed,"Game delivery failed.");
            await Flush();
            StudioWindow.Capture(host.Shell,file.At(name+".png"));
            using var image=File.Create(file.At(name+"Frame.png"));
            host.Game.SaveImage(image);
        }
        void Step(int ticks,int lane=0,bool tap=false,bool boost=false)
        {
            s.Tools.Step(Stamp(),ticks,lane,taps:tap ? ["Launch"] : null,held:boost ? ["Launch"] : null);
            s.Refresh();
        }
        Require(s.Ready && !s.Dirty && p.State.Count==file.Parts.Count+4+file.Lanterns.Count*6 &&
            p.Find(4).Body?.Motion==BodyMotion.Dynamic && p.Find(3).Parent!=0 && p.Find(1).Scripts.Length==1 &&
            p.Find(10).Scripts.Contains(26842UL) && s.Tools.AudioStatus(Stamp()).Total==9,"Incomplete reopened game.");
        file.Pass("Reopen in the installed editor",new{game.Id,s.ActiveCode,p.State.Count,game.Last?.Succeeded});
        host.Dock.Show("game");host.Dock.Show("inspector");
        s.Select(4);
        var before=s.Versions.SavedState;
        long start=Stopwatch.GetTimestamp();
        debug.Begin(continuous:false);
        double play=Stopwatch.GetElapsedTime(start).TotalMilliseconds;
        Require(p.ReadUI(p.State.Revision)?.Buttons==1,"Missing Launch action.");
        await Screen("Start");
        file.Pass("Play entry",new{play,firstImageMs=Stopwatch.GetElapsedTime(start).TotalMilliseconds});
        for (int i=0;i<file.Lanes.Length;i++)
        {
            Step(i==0 ? 160 : 180,file.Lanes[i],tap:i==0);
            bool grounded=Math.Abs(Read(12).Vector.Y-.5f)<.025f;
            file.Pass("Bell "+(i+1),new{tick=p.State.RunTick,position=ActorPose(p.Find(4).Local),score=Read(10).Integer,grounded});
            Require(grounded && Read(10).Integer==i+1,"The player missed the intended lane or lost the road.");
            if (i==1) await Screen("Racing");
        }
        Step(140);
        var trace=debug.Finish();
        Require(trace.Ticks==1200 && Read(11).Boolean && Read(10).Integer==6 && Read(13).Integer is >1060 and <1200,
            "Incomplete crossing.");
        await debug.Save(tape);
        // Keep the Studio recording intact for identity and replay checks.
        // Compare its logical inputs with those published by the stdio client.
        file.Route(trace.Samples.ToArray(),trace.ExpectedWorld);
        var sound=s.Tools.AudioStatus(Stamp());
        var victory=World();
        var ui=p.ReadUI(p.State.Revision)!.Value;
        Require(sound.Mix is {Peak:>.02f,Clipped:"0",Started:"8"} && trace.ExpectedWorld==victory,
            "Missing clean sound or world recording. "+sound.Mix);
        await Screen("Win");
        file.Pass("Golden run",new{world=victory.ToString("x16"),trace.Ticks,score=Read(10).Integer,time=Read(13).Integer,
            hash=ui.Hash.ToString("x16"),ui.Commands,sound.Mix});
        Step(2,tap:true);
        Step(950,boost:true);
        Require(Read(11).Boolean && Read(10).Integer==2 && Read(13).Integer<900,"Restart, boost or misses failed.");
        await Screen("Retry");
        s.PlayStop();
        Require(!s.Dirty && s.Versions.SavedState==before && ProjectProof(game.Root,true)==original,"Play modified authored data.");
        await debug.Load(tape);
        debug.Begin(replay:true,continuous:true);
        await Until(()=>debug.ReplayResult!=null,"Replay did not finish.");
        var replay=s.Tools.AudioStatus(Stamp());
        Require(debug.ReplayResult!.StartsWith("Matched") && World()==victory && replay.Mix?.Hash==sound.Mix?.Hash &&
            p.ReadUI(p.State.Revision)?.Hash==ui.Hash,"World, audio or UI divergence in replay.");
        await Screen("Replay");
        file.Pass("Real-time replay and grouped undo retained",new{debug.ReplayResult,replay.Mix,s.Dirty});
        s.PlayStop();
        // Exercise the same controls a creator uses in real time. Keep
        // this independent of the exactly timed MCP comparison recording.
        host.Invoke("debug");
        await Flush();
        Button RecordButton(string title)=>host.Debugger.Root.GetVisualDescendants().OfType<Button>()
            .Single(button=>button.Content as string==title);
        var frameStart=host.Game.Presentations;
        PressButton(RecordButton("Record Play"));
        await Until(()=>debug.Recording && s.Player.Stream.Running && host.Game.Presentations>frameStart+3,
            "The debugger did not begin live recording.");
        host.Game.Area.Focus();
        await Until(()=>host.Game.Capturing,"The Game panel did not capture input.",5);
        var inputs=new List<object>();
        void Send(Key key,bool down)
        {
            var args=new KeyEventArgs{RoutedEvent=down ? InputElement.KeyDownEvent : InputElement.KeyUpEvent,
                Source=host.Game.Area,Key=key};
            host.Game.Area.RaiseEvent(args);
            Require(args.Handled && host.Game.Capturing,"Game missed "+key);
            inputs.Add(new{tick=p.State.RunTick,key=key.ToString(),down});
        }
        ulong began=p.State.RunTick;
        Task At(int tick)=>Until(()=>p.State.RunTick>=began+(ulong)tick,"Real-time input stalled at "+tick,8);
        Send(Key.Space,true);
        await At(4);
        Send(Key.Space,false);
        await At(160);
        Send(Key.A,true);
        await At(340);
        Send(Key.A,false);
        Send(Key.D,true);
        await At(700);
        Send(Key.D,false);
        Send(Key.Left,true);
        await At(880);
        Send(Key.Left,false);
        await At(1200);
        ulong dropped=s.Player.Stream.Dropped;
        host.Game.Area.RaiseEvent(new KeyEventArgs{RoutedEvent=InputElement.KeyDownEvent,Source=host.Game.Area,
            Key=Key.Escape,KeyModifiers=KeyModifiers.Shift});
        Require(!host.Game.Capturing,"Shift+Esc left Game input captured.");
        host.Invoke("debug");
        PressButton(RecordButton("Finish"));
        Require(!debug.Recording && !s.Player.Stream.Running && debug.Trace!=null,"The live trace did not finish.");
        var keys=debug.Trace!;
        var liveMix=s.Tools.AudioStatus(Stamp()).Mix;
        var liveHud=p.ReadUI(p.State.Revision)!.Value;
        var played=new{keys.Ticks,world=World().ToString("x16"),hud=liveHud.Hash.ToString("x16"),
            mix=liveMix?.Hash,bells=Read(10).Integer,finished=Read(11).Boolean,time=Read(13).Integer,
            dropped,inputs,frames=host.Game.Presentations-frameStart};
        file.Save("Keyboard",played);
        await debug.Save(file.At("Keyboard.creplay"));
        // A saved layout can put the debugger and Game in the same group.
        // Reveal the paused Game before waiting for its final image.
        host.Dock.Show("game");
        await Screen("Keyboard");
        Require(played.bells==6 && played.finished && liveMix is {Clipped:"0",Started:"8"} &&
            keys.ExpectedWorld==World() && dropped==0,"Live keyboard crossing diverged. "+JsonSerializer.Serialize(played));
        file.Pass("Live keyboard crossing",played);
        PressButton(host.Play);
        Require(!p.State.Playing && !s.Dirty && s.Versions.SavedState==before && ProjectProof(game.Root,true)==original,
            "Stop after keyboard play changed authored content.");
        host.Invoke("profiles");
        var panel=host.Builds;
        await Until(()=>panel.File!=null && !panel.Busy,"No Windows profile.");
        panel.Audio.IsChecked=panel.Saved.IsChecked=true;
        await panel.Apply();
        await panel.Review();
        var plan=panel.Plan;
        Require(plan is {Problem:null,Profile.Name:"Windows",Modified:false} && plan.AudioHash==sound.FileHash,
            plan?.Problem ?? "Failed to verify export inputs.");
        file.Save("Plan",plan!);
        await Flush();
        StudioWindow.Capture(host.Shell,file.At("Build.png"));
        await panel.Export();
        var built=Directory.GetFiles(Path.Combine(game.Root,"Builds"),"Play.exe",SearchOption.AllDirectories).Single();
        file.Save("Export",new{game.Id,player=built,profile=plan!.Profile!.Name,plan.AudioHash,plan.SettingsDigest,plan.Sources,
            world=victory.ToString("x16"),hud=ui.Hash.ToString("x16"),sound.Mix,recording=tape});
        file.Pass("Published standalone Windows player",new{built});
    }
}
