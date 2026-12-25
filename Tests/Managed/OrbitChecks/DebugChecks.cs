using System.Diagnostics;
using System.Numerics;
using System.Text.Json;
using Avalonia.Controls;
using Avalonia.Input;
using Avalonia.Interactivity;
using Avalonia.VisualTree;
using Cosmic.Studio;
using Cosmic.Tools;
using Cosmic.Tools.Packages;
using Permission=Cosmic.Tools.Packages.Permission;
namespace Cosmic.OrbitChecks;

internal static partial class Checks
{
    private static int DebugChecks(string repo,string output)
    {
        if (Path.Exists(output)) throw new IOException("Use a new Play workspace.");
        Directory.CreateDirectory(output);
        var project=GameWorkspace.NewStudioProject(Path.Combine(output,"Runway"),"Runway",chartDensity:0);
        const string initial="""
            using Cosmic;
            [assembly:GameAction(1,"Jump","Key.Space")]
            [Script(9465)]
            public sealed class Glider : Behaviour,ISaveState
            {
                [Expose(1,Minimum=.125,Maximum=8)] public float Gain=1;
                [Expose(2)] public float Offset=1;
                [Observe(3)] public float Distance;
                [Observe(4)] public int Jumps;
                [Observe(5)] public float Thrust;
                [Observe(6)] public int Edition=1;
                public uint StateVersion=>1;
                public void WriteState(StateWriter writer)
                {
                    writer.Write(Distance);
                    writer.Write(Jumps);
                }
                public void ReadState(ref StateReader reader,uint version,ulong savedTick)
                {
                    Distance=reader.ReadSingle();
                    Jumps=reader.ReadInt32();
                }
                public override void OnStart(ScriptContext ctx)
                {
                    ctx.Local.M41=Distance;
                    ctx.Local.M42=Offset+Jumps*.2f;
                    ctx.Log(ctx.IsRestoring ? "Back in flight" : "Ready for takeoff");
                }
                public override void FixedUpdate(ScriptContext ctx)
                {
                    Thrust=PlayTuning.Sample(ctx,9465,1,Gain);
                    if (ctx.Buttons.Pressed(1)) ++Jumps;
                    Distance+=(Thrust+ctx.Move.X)*.003f;
                    ctx.Local.M41=Distance;
                    ctx.Local.M42=Offset+Jumps*.2f;
                }
            }
            """;
        string path=Path.Combine(project.Scripts,"Glider.cs");
        File.WriteAllText(path,initial);
        string profile=Path.Combine(output,"Profile"),folder=Path.Combine(output,"Evidence");
        var store=new PackageStore(project.Root,profile);
        var plan=store.Add(new("com.cosmic.tuning","*",new(SourceKind.Kit))).GetAwaiter().GetResult();
        store.Apply(plan,plan.Token);
        store.Authorize(store.ReviewExecution("com.cosmic.tuning"),Permission.Runtime);
        return Program.Launch(["--project",project.Root,"--trust-project","--raster","--cache",
            Path.Combine(output,"Cache"),"--check",folder,"--profile",profile,"--validation"],async host=>
        {
            var s=host.Session;
            var p=s.Project;
            var debug=s.Debugger;
            var pane=host.Debugger;
            var steps=new List<object>();
            var timer=Stopwatch.StartNew();
            string Stamp()=>s.Tools.Status().Revision;
            void Pass(string name,object value)
            {
                steps.Add(new{name,value,ms=timer.Elapsed.TotalMilliseconds});
                File.WriteAllText(Path.Combine(folder,"Steps.json"),JsonSerializer.Serialize(steps,Json));
                Console.WriteLine("Passed "+name);
            }
            async Task Capture(string name)
            {
                await Flush();
                StudioWindow.Capture(host.Shell,Path.Combine(folder,name+".png"));
            }
            static async Task<string> Refuse(Func<Task> run,string expected)
            {
                try {await run();}
                catch (Exception ex) when (ex.Message.Contains(expected,StringComparison.OrdinalIgnoreCase)) {return ex.Message;}
                throw new InvalidOperationException("Accepted "+expected);
            }
            void Click(string name)
            {
                var button=pane.Root.GetVisualDescendants().OfType<Button>().Single(x=>x.Content as string==name);
                Require(button.IsEnabled,name+" is disabled.");
                button.RaiseEvent(new RoutedEventArgs(Button.ClickEvent));
            }
            Require(s.ActiveCode!=null,"Missing assembly. "+s.CompilerOutput);
            host.Scene.SetCamera(new(new(4,3,7),new(0,.5f,0),Vector3.UnitY,.87f));
            host.Invoke("scene.camera");
            host.Invoke("scene.light");
            float[] Local(float y,float z,float width=1)=>EditService.Matrix(Matrix4x4.CreateScale(width,.32f,.5f)*
                Matrix4x4.CreateTranslation(0,y,z));
            var items=s.Tools.CreateBatch(Stamp(),[
                new("Runway",Local:EditService.Matrix(Matrix4x4.CreateScale(6,.25f,3)*Matrix4x4.CreateTranslation(0,-.125f,0)),
                    Components:new(new("1",["2"]),null,null)),
                new("Swift",Local:Local(.4f,-.5f),Components:new(new("1",["3"]),null,null),
                    Scripts:["9465"],Fields:[new(1,"9465",Number:1.75f),new(2,"9465",Number:.4f)]),
                new("Kite",Local:Local(.65f,.7f,1.3f),Components:new(new("3",["4"]),null,null),
                    Scripts:["9465"],Fields:[new(1,"9465",Number:1.25f),new(2,"9465",Number:.65f)])]);
            ulong runway=ulong.Parse(items.Ids[0]),swift=ulong.Parse(items.Ids[1]),kite=ulong.Parse(items.Ids[2]);
            s.Refresh();
            s.SelectMany([runway,kite]);
            var savedSelection=s.Selection.ToArray();
            await s.Save();
            var edit=s.Versions.SavedState;
            var original=p.Find(swift).Local;
            s.Tools.SetProfiling(s.Tools.TimingSummary().Capture.Version,"scripts",true);
            s.Refresh();
            ScriptField Field(uint id)=>p.Observe(p.State.Revision,swift,9465).Single(f=>f.Id==id);
            float Gain()=>p.GetScriptFields(swift,9465).Single(f=>f.Id==1).Number;
            var diagnostics=new List<string>();
            s.Feedback+=(message,bad)=>{if (bad) diagnostics.Add(message);};
            host.Invoke("debug");
            await Flush();
            pane.Slot.Text="6";
            await Flush();
            await pane.Inspect();
            Require(pane.Checkpoint?.Version=="empty","Nonempty fresh checkpoint.");
            var version=s.ActiveCode;
            Click("Record Play");
            await Until(()=>p.State.RunTick>=30,"No clock.");
            var streaming=await Refuse(()=>
            {
                lock (s.Tools.Commands)
                    return pane.Write(Stamp());
            },"Pause");
            lock (s.Tools.Commands) s.Player.Stream.Tap(p.State.Revision.Generation,1);
            await Until(()=>p.State.RunTick>=66,"No continuous input.");
            host.Invoke("pause");
            Require(!s.Player.Stream.Running && Field(4).Integer==1,"Missed continuous pulse.");
            var first=p.State.RunTick;
            s.Select(swift);
            s.Tools.Step(Stamp(),9,.5f,0,taps:["Jump"]);
            s.Refresh();
            Require(host.Inspector.Target==swift && Field(4).Integer==2 && p.State.RunTick==first+9,"Manual input.");
            Require(host.Inspector.TuningBoxes.Count==0 && debug.Frozen,"Tuning during recording.");
            host.Invoke("pause");
            await Until(()=>p.State.RunTick>=first+42,"Resume");
            host.Invoke("debug");
            await Flush();
            Click("Finish");
            var trace=debug.Trace!;
            Require(trace!=null && trace.Ticks==(int)p.State.RunTick && !s.Player.Stream.Running,"Recording length");
            Require(trace!.Samples.ToArray().Count(x=>x.Buttons.Pulses!=0)==2 &&
                trace.Samples[(int)first].Move.X==.5f && trace.Samples[(int)first+8].Buttons.Pulses==0,"Duplicated input pulse.");
            var final=p.Find(swift).Local;
            var file=Path.Combine(folder,"Runway.replay");
            await debug.Save(file);
            await Capture("Recording");
            host.Invoke("play");
            Require(!p.State.Playing && s.Selection.SequenceEqual(savedSelection) && s.Versions.SavedState==edit &&
                p.Find(swift).Local==original && !s.Dirty,"Leaked play selection or data.");
            await debug.Load(file);
            var damaged=File.ReadAllBytes(file);
            damaged[damaged.Length/2]^=1;
            var corrupt=Path.Combine(folder,"Broken.replay");
            File.WriteAllBytes(corrupt,damaged);
            try {await debug.Load(corrupt);throw new Exception("Damaged input accepted.");}
            catch (InvalidDataException) {}
            debug.Begin(true,false);
            var control=await Refuse(()=>Task.FromResult(s.Tools.Step(Stamp())),"Replay owns");
            host.Invoke("step");
            Require(p.State.RunTick==1,"Replay Step failed.");
            host.Invoke("pause");
            await Until(()=>debug.ReplayResult!=null,"Replay stalled.");
            Require(debug.ReplayResult!.StartsWith("Matched") && !s.Player.Stream.Running && p.Find(swift).Local==final,
                "Replay diverged "+debug.ReplayResult);
            s.Select(swift);
            host.Invoke("debug");
            await Capture("Replay");
            Pass("Continuous, paused and manual input, clock guard, trace reload, tamper rejection and exact replay",
                new{first,trace.Ticks,trace.ExpectedWorld,debug.ReplayResult,control,streaming,clock=s.Tools.TimingSummary()});
            host.Invoke("play");

            // Exercise the same Play, Step, Save and Open commands across the
            // original nine-minute limit without sleeping through a long game.
            const int longTicks=65536+41;
            debug.Begin(false,false);
            for (int i=0;i<longTicks;i+=1200)
                s.Tools.Step(Stamp(),Math.Min(1200,longTicks-i),i==64800 ? -.25f : .25f,0,
                             taps:i==64800 ? ["Jump"] : null);
            var longTrace=debug.Finish();
            Require(longTrace.Ticks==longTicks && longTrace[65536].Move.X==-.25f &&
                longTrace[64800].Buttons.Pulses!=0 && longTrace[64801].Buttons.Pulses==0,"Truncated Studio recording.");
            var longFile=Path.Combine(folder,"Long flight Ω.creplay");
            await debug.Save(longFile);
            host.Invoke("play");
            await debug.Load(longFile);
            debug.Begin(true,false);
            for (int i=0;i<longTicks;i+=937)
                s.Tools.Replay(Stamp(),Math.Min(937,longTicks-i));
            Require(p.State.RunTick==longTicks && p.WorldDigest(p.State.Revision)==longTrace.ExpectedWorld,
                "Paged Studio replay lost ticks.");
            host.Invoke("play");
            await debug.Load(file);
            Pass("Long .creplay and legacy .replay Studio commands",new{longTicks,longTrace.ExpectedWorld});

            s.Tools.Play(Stamp());
            s.Refresh();
            s.Select(swift);
            s.Tools.Step(Stamp(),12,taps:["Jump"]);
            s.Refresh();
            var tune=debug.Fields(p.Find(swift)).Single();
            var bad=await Refuse(()=>{debug.Tune(Stamp(),tune,9);return Task.CompletedTask;},"finite");
            var entry=host.Inspector.TuningBoxes[tune.Key];
            var prior=Field(5).Number;
            entry.Text="3.25";
            KeyPress(entry,Key.Return);
            Require(Field(5).Number==prior && Gain()==1.75f,"Applied before tick.");
            s.Step();
            Require(Field(5).Number==3.25f && Gain()==1.75f,"Lost tune. "+string.Join(" ",diagnostics));
            await pane.Write(Stamp());
            var info=pane.Checkpoint!;
            Require(info.Tick=="13" && info.Records==2,"Saved wrong tick.");
            string archive=Path.Combine(output,"Runway.save");
            await pane.Backup(archive);
            Require(SaveSnapshot.ReadArchive(project.Id,archive).Tick==13,"Exported a different checkpoint.");
            s.Step();
            using var observer=new DebuggerPane(host);
            observer.Slot.Text="6";
            await Flush();
            await observer.Inspect();
            await observer.Write(Stamp());
            var newer=observer.Checkpoint;
            var stale=await Refuse(()=>pane.Write(Stamp()),"changed");
            host.Invoke("debug");
            pane.Kind.SelectedIndex=(int)CopyKind.Tuning;
            await Flush();
            Click("Capture");
            await Capture("Tuning");
            s.PlayStop();
            Require(Gain()==1.75f && s.Versions.SavedState==edit && s.Selection.SequenceEqual(savedSelection),"Tune leaked.");
            await Flush();
            Click("Apply to scene");
            Require(Gain()==3.25f && p.GetScriptFields(swift,9465).Single(f=>f.Id==2).Number==.4f,"Lost saved sibling override.");
            host.Invoke("undo");
            Require(Gain()==1.75f && !s.Dirty,"Tuning undo.");
            await Refuse(()=>pane.Restore(Stamp()),"changed");
            await pane.Inspect();
            await pane.Restore(Stamp());
            Require(p.State.GameTick==14 && p.State.RunTick==0 && !s.Player.Stream.Running && Field(4).Integer==1,
                "Restored wrong state.");
            s.Step();
            Require(p.State.GameTick==15 && Field(5).Number==1.75f,"Restored transient tuning.");
            s.Select(swift);
            s.Select(kite,true);
            var pose=p.Find(swift).Local;
            var other=p.Find(kite).Local;
            var batch=debug.Collect(Stamp(),s.Selection.ToArray(),CopyKind.Position);
            await Capture("Checkpoint");
            s.PlayStop();
            Require(p.State.CanRedo,"Lost redo history.");
            debug.Apply(batch.Ticket);
            Require(p.Find(swift).Local.Translation==pose.Translation && p.Find(kite).Local.Translation==other.Translation,
                "Did not adopt both poses.");
            host.Invoke("undo");
            Require(!s.Dirty && p.Find(swift).Local==original,"Undo both poses.");
            pane.Profile.Text="guest";
            await Flush();
            await pane.Inspect();
            Require(pane.Checkpoint?.Version=="empty","Switched profiles retained progress.");
            await pane.Restore(Stamp(),archive);
            Require(p.State.GameTick==13 && pane.Checkpoint?.Version=="empty" && !s.Player.Stream.Running,
                "Opening a backup changed the slot before review.");
            await pane.Write(Stamp());
            Require(pane.Checkpoint?.Tick=="13","Failed to commit a reviewed backup.");
            s.PlayStop();
            pane.Profile.Text="";
            await Flush();
            await pane.Inspect();
            Require(pane.Checkpoint?.Version==newer?.Version,"Guest progress replaced the original.");
            s.Tools.Play(Stamp());s.Refresh();s.Step();
            batch=debug.Collect(Stamp(),[swift],CopyKind.Transform);
            s.PlayStop();
            s.Position(kite,1,2,3);
            var staleCapture=await Refuse(()=>{debug.Apply(batch.Ticket);return Task.CompletedTask;},"stale");
            host.Invoke("undo");
            Pass("Runtime inspection, tuning, slot race and restore, explicit grouped adoption and undo",
                new{prior,bad,info,newer,stale,staleCapture});
            s.Edit((t,r)=>t.PatchScriptFields(r,[new(swift.ToString(),"9465",[new(1,Number:3)])]));
            debug.Begin(true);
            await Until(()=>debug.ReplayResult!=null,"Diverged replay stalled.");
            Require(debug.ReplayResult!.StartsWith("Diverged") && p.State.Playing && !s.Player.Stream.Running,
                "A divergent replay must leave the differing frame inspectable.");
            await Refuse(()=>pane.Write(Stamp()),"frozen");
            Pass("Visible replay mismatch on the original assembly",new{s.ActiveCode,debug.ReplayResult});
            s.PlayStop();
            host.Invoke("undo");
            debug.Begin(false,false,true);
            s.Step();
            Require(debug.Frozen && debug.Fields(p.Find(swift)).Length==0,"Reference tuning allowed.");
            s.PlayStop();

            s.PlayStop();
            var generation=p.State.Revision.Generation;
            File.WriteAllText(path,initial.Replace("Edition=1","Edition=2"));
            await Until(()=>!s.Compiling && s.QueuedCode!=null,"Build on save.");
            var queued=s.QueuedCode;
            s.PauseResume();
            s.Step();
            Require(Field(6).Integer==1 && s.ActiveCode==version,"Published before Stop.");
            s.PauseResume();
            var before=p.State.RunTick;
            File.WriteAllText(path,initial+"\ninvalid declaration");
            await Until(()=>!s.Compiling && s.CompileIssue!=null,"Missing save failure.");
            Require(s.QueuedCode==null && s.ActiveCode==version && p.State.RunTick>before &&
                p.State.Revision.Generation==generation,"Clock stopped or queued version retained.");
            s.PauseResume();
            await Capture("Compiler");
            var rejection=s.CompileIssue;
            s.PlayStop();
            await s.Activation;
            Require(s.ActiveCode==version && !p.State.Playing,"Older queued build activated.");
            s.PlayStop();
            File.WriteAllText(path,initial.Replace("Edition=1","Edition=3"));
            await Until(()=>!s.Compiling && s.QueuedCode!=null,"Corrected build.");
            var latest=s.QueuedCode;
            await debug.Restart();
            s.PauseResume();
            s.Step();
            Require(s.ActiveCode==latest && Field(6).Integer==3 && p.State.Playing,"Latest build not active.");
            s.PlayStop();
            Require(!s.Dirty && s.Selection.SequenceEqual(savedSelection) && p.Find(swift).Local==original,
                "Build lost edit scene.");
            Pass("Automatic source builds, broken save supersedes queued, corrected build and explicit restart",
                new{version,queued,rejection,latest,active=s.ActiveCode,diagnostics=diagnostics.Select(x=>x.Split('\n')[0])});
            s.PlayStop();
            File.WriteAllText(path,initial.Replace("Edition=1","Edition=4"));
            await Until(()=>s.Compiling,"Missing source change.");
            s.PlayStop();
            Require(!p.State.Playing,"Compile delayed Stop.");
            await Until(()=>!s.Compiling && s.Activation.IsCompleted,"No post-stop handoff.");
            Require(!p.State.Playing && s.ActiveCode!=latest && s.CompileIssue==null,"Stop lost the in-flight compilation.");
            s.Tools.Play(Stamp());s.Refresh();s.Step();
            Require(Field(6).Integer==4,"Wrong code after in-flight Stop.");
            s.PlayStop();
            var retained=debug.Trace;
            var refused=await Refuse(()=>{debug.Begin(true);return Task.CompletedTask;},"recorded game assembly");
            Require(!p.State.Playing && !debug.Frozen && retained!=null && debug.Trace==retained &&
                debug.ReplayResult?.Contains("still available")==true,"Rejected replay changed the session or lost the recording.");
            await debug.Save(Path.Combine(folder,"Retained.replay"));
            Pass("Stop during compilation and incompatible assembly refusal with recording retained",new{s.ActiveCode,refused});
            var tests=s.Tools.Logs(limit:32);
            Require(tests.Records.Any(x=>x.Message=="Back in flight"),"Missing checkpoint diagnostics.");
            s.Tools.SetProfiling(s.Tools.TimingSummary().Capture.Version,"off");
            Pass("Profile and script diagnostics",new{report=s.Tools.TimingSummary(),tests.Records.Length});
        });
    }
}
