using System.Diagnostics;
using System.Numerics;
using System.Text.Json;
using Cosmic.Studio;
using Cosmic.Tools;

namespace Cosmic.OrbitChecks;
internal static partial class Checks
{
    private static int PhysicsTests(string repo,string output,string pass)
    {
        bool relay=pass.StartsWith("relay",StringComparison.Ordinal);
        string game=Path.Combine(output,"Drop");
        if (pass=="create")
        {
            if (Path.Exists(output)) throw new IOException("Use a new physics directory.");
            Directory.CreateDirectory(output);
            GameWorkspace.NewStudioProject(game,"Drop",chartDensity:0);
        }
        string folder=Path.Combine(output,pass);
        string[] input=relay ? ["--scene",Path.Combine(repo,"Samples/Games/Relay/Assets/Game.scene.json"),
            "--catalog",Path.Combine(repo,"Samples/Games/Orbit/Orbit.assets.json"),"--reload-scripts",
            "--scripts",Path.Combine(repo,"out/Managed/bin/Relay/release/Relay.dll")] : ["--project",game,"--trust-project"];
        return Program.Launch([..input,"--raster","--cache",
            Path.Combine(repo,"out","Phase3","Cache"),"--check",folder,"--validation"],async host=>
        {
            var s=host.Session;
            var p=s.Project;
            var pane=host.Physics;
            var steps=new List<object>();
            string Stamp()=>s.Tools.Status().Revision;
            var timer=Stopwatch.StartNew();
            void Pass(string name,object value)
            {
                steps.Add(new{name,value,ms=timer.Elapsed.TotalMilliseconds});
                File.WriteAllText(Path.Combine(folder,"Steps.json"),JsonSerializer.Serialize(steps,Json));
                Console.WriteLine("Passed "+name);
            }
            async Task Frame(string name)
            {
                await Until(()=>host.Scene.Failed || host.Scene.Shown.Stamp==p.State.Revision &&
                    host.Scene.Physics?.Stamp==p.State.Revision,"Missing physics presentation.");
                await Flush();
                Require(!host.Scene.Failed,"Physics view failed.");
                StudioWindow.Capture(host.Shell,Path.Combine(folder,name+".png"));
            }
            host.Invoke("physics");
            await Flush();
            Require(s.Tools.InspectTick!=null,"Missing contact collector.");
            if (relay)
            {
                s.Debugger.Begin(continuous:false);
                var stats=p.PhysicsStatus(p.State.Revision)!.Value;
                var first=s.Tools.Physics(Stamp()).Bodies.First();
                s.Select(ulong.Parse(first.Id));
                s.Tools.Step(Stamp(),78,.25f,.2f,taps:["NewLap"]);
                s.Refresh();
                await Frame("Relay");
                s.PauseResume();
                await Until(()=>p.State.RunTick>=230,"Relay failed to advance.");
                s.PauseResume();
                ulong run=p.State.RunTick;
                s.PlayStop();
                Require(s.Debugger.Trace?.Ticks==(int)run && pane.Trace.Count>0,"Missed Relay input or contacts.");
                int transitions=pane.Trace.Count;
                s.Debugger.Begin(true,false);
                var replay=s.Tools.Replay(Stamp());
                Require(replay.Matched==true && pane.Trace.Count==transitions,"Physics inspection changed the Relay run.");
                s.PlayStop();
                Pass("Relay taps, continuous input, contacts and replay",new{stats.Bodies,run,transitions,replay.World});
                return;
            }
            static Components Render(string mesh,string material)=>new(new(mesh,[material]),null,null);
            static float[] Local(float x,float y,float z,float w=1,float h=1,float d=1)=>
                EditService.Matrix(Matrix4x4.CreateScale(w,h,d)*Matrix4x4.CreateTranslation(x,y,z));
            if (pass=="create")
            {
                host.Scene.SetCamera(new(new(4,3.8f,6),new(0,1.3f,0),Vector3.UnitY,.84f));
                host.Invoke("scene.camera");
                host.Invoke("scene.light");
                s.Tools.CreateBatch(Stamp(),[
                    new("Platform",Local:Local(0,-.125f,0,6,.25f,3.6f),Components:Render("1","2")),
                    new("Ball",Local:Local(-.75f,2.4f,0),Components:Render("3","3")),
                    new("Mirror",Local:Local(.75f,2.4f,0),Components:Render("3","6")),
                    new("Gate",Local:Local(0,1.38f,0)),
                    new("Post",Local:Local(-2,.7f,0))]);
                s.Refresh();
                s.Select(3);
                var visual=p.Find(3);
                Require(pane.Form?.Wrap==true,"Expected scaled visual wrap.");
                pane.Fit(true);
                await Frame("Proposed");
                await pane.Apply(true);
                var floor=p.Find(3).Parent;
                Require(floor!=0 && p.Find(3).World==visual.World && p.Find(floor).Body?.Shape.Size==
                    new Vector3(3,.125f,1.8f),"Failed to preserve fitted floor dimensions.");
                host.Invoke("undo");
                Require(p.Find(3).Parent==0 && p.Find(3).World==visual.World,"Root undo lost visual.");
                host.Invoke("redo");
                s.Select(4);
                s.Select(5,true);
                var sheets=pane.Form!;
                sheets.Choices["Shape"].SelectedIndex=1;
                sheets.Choices["Motion"].SelectedIndex=2;
                sheets.Inputs["Radius · m"].Text=".5";
                sheets.Inputs["Mass · kg"].Text="1.25";
                sheets.Choices["Layer"].SelectedIndex=2;
                sheets.Options["Lock rotation"].IsChecked=true;
                sheets.Options["Continuous"].IsChecked=true;
                sheets.Options["2"].IsChecked=false;
                await Frame("Layers");
                await pane.Apply(true);
                var body=p.Find(4).Body!.Value;
                Require(p.Find(5).Body==body && body.Layer==2 && body.Mask==251 && body.Mass==1.25f &&
                    body.Shape.Type==ColliderKind.Sphere && body.Flags==(BodyFlags.Continuous|BodyFlags.LockRotation),
                    "Batch lost physics fields.");
                host.Invoke("undo");
                Require(p.Find(4).Body==null && p.Find(5).Body==null,"Batch did not undo together.");
                host.Invoke("redo");
                s.Select(6);
                var gate=pane.Form!;
                gate.Inputs["Half size · m X"].Text="1.7";
                gate.Inputs["Half size · m Y"].Text=".045";
                gate.Inputs["Half size · m Z"].Text=".64";
                gate.Options["Sensor"].IsChecked=true;
                gate.Choices["Layer"].SelectedIndex=1;
                await pane.Apply(true);
                s.Select(7);
                pane.Form!.Choices["Shape"].SelectedIndex=2;
                pane.Form.Inputs["Radius · m"].Text=".2";
                pane.Form.Inputs["Half length · m"].Text=".5";
                await pane.Apply(true);
                Require(p.Find(7).Body!.Value.Shape.Type==ColliderKind.Capsule,"Capsule missing.");
                var pending=pane.Form!;
                pending.Inputs["Radius · m"].Text="-";
                s.Position(7,-2.14f,.7f,0);
                s.Select(6);
                Require(pane.Dirty && pane.Form==pending && pending.Inputs["Radius · m"].Text=="-","Draft lost.");
                try {await pane.Apply(true);throw new Exception("Stale collider accepted.");}
                catch (Exception ex) when (ex.Message.Contains("revision",StringComparison.OrdinalIgnoreCase)) {}
                pane.Revert();
                pane.Choose(true);
                pane.Form!.Inputs["Substeps"].Text="2";
                pane.Form.Inputs["Constraints"].Text="2048";
                await pane.Apply(true);
                Require(s.Tools.PhysicsOptions(Stamp()).Settings.Substeps==2,"Lost substeps.");
                await Frame("Solver");
                pane.Choose(false);
                s.Select(4);
                pane.Form!.Inputs["Mass · kg"].Text="-1";
                try {await pane.Apply(true);throw new Exception("Invalid mass accepted.");}
                catch (Exception) when (p.Find(4).Body==body) {}
                Require(pane.Dirty,"Rejected physics draft disappeared.");
                pane.Revert();
                await s.Save();
                Pass("Fit and wrap, grouped body editing, stale draft, solver and invalid mass",new{floor,body.Layer,body.Mask});
            }
            s.Select(4);
            var original=p.Find(4);
            var options=s.Tools.PhysicsOptions(Stamp());
            Require(options.Saved && options.Settings.Substeps==2 && p.Find(6).Body!.Value.Flags.HasFlag(BodyFlags.Sensor),
                "Physics authoring was not saved.");
            s.Debugger.Begin(continuous:false);
            long start=Stopwatch.GetTimestamp();
            s.Tools.Step(Stamp(),82);
            double cost=Stopwatch.GetElapsedTime(start).TotalMilliseconds;
            s.Refresh();
            await Frame("Contact");
            var trace=pane.Trace;
            var marks=trace.Recent(64,p.State.Revision);
            Require(marks.Any(x=>x.Hit.Sensor && x.Hit.Transition==ContactTransition.Added) &&
                marks.Any(x=>!x.Hit.Sensor && x.Hit.Transition==ContactTransition.Added) && trace.Lost==0,
                "Sensor or solid contact was not traced.");
            Require(host.Scene.Physics!.Outlines.Length==5 && host.Scene.Physics.Events.Length>0,"No live physics overlay.");
            s.Tools.Step(Stamp(),240);
            s.Refresh();
            Require(p.TryReadBody(p.State.Revision,4,out var pose) && Math.Abs(pose.Position.Y-.5f)<.03f &&
                !pose.Suspended && pose.AngularVelocity==Vector3.Zero,"Unexpected settled pose.");
            int total=trace.Count;
            s.PlayStop();
            Require(p.Find(4).Local==original.Local,"Stop retained physics state.");
            s.Debugger.Begin(true,false);
            var progress=s.Tools.Replay(Stamp());
            Require(progress.Matched==true && trace.Count==total,"Replay changed contact trace.");
            s.PlayStop();
            host.Dock.Show("inspector");
            Require(s.Tools.InspectTick==null,"Trace remained enabled in hidden pane.");
            s.Debugger.Begin(true,false);
            var untraced=s.Tools.Replay(Stamp());
            Require(untraced.Matched==true && untraced.World==progress.World,"Untraced replay mismatched.");
            s.PlayStop();
            Pass("Sensors and floor contacts across batches, 322-tick replay with tracing on and off",
                new{total,cost,settled=pose.Position.Y,progress.World});
            if (pass!="create") Pass("Standalone contacts",await ExportComparison(host,output,pass,21));
        });
    }
}
