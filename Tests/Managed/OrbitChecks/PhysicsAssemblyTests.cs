using Cosmic.Studio;
using Cosmic.Tools;
using System.Diagnostics;
using System.Numerics;

namespace Cosmic.OrbitChecks;

internal static partial class Checks
{
    // Use real editor controls, file serialization, Play and an independently loaded export.
    // The exported verifier follows object references so the assembly can move to another scene.
    private static int PhysicsAssemblyTests(string output)
    {
        if (Path.Exists(output)) throw new IOException("Choose a new assembly output.");
        Directory.CreateDirectory(output);
        var game=GameWorkspace.NewStudioProject(Path.Combine(output,"Mechanism"),"Mechanism",false,32,0,camera:true);
        File.WriteAllText(Path.Combine(game.Scripts,"Verifier.cs"),"""
            using Cosmic;
            using System.Numerics;
            [Script(499)]
            public sealed class Verifier : Behaviour,IPlayReady,IAfterPhysics
            {
                [Expose(1)] public ObjectReference Floor;
                [Expose(2)] public ObjectReference Chassis;
                [Expose(3)] public ObjectReference Door;
                [Expose(4)] public ObjectReference Cargo;
                [Expose(5)] public ObjectReference Trigger;
                [Expose(6)] public ObjectReference Projectile;
                private BodyHandle door,car;
                public void OnReady(ScriptContext item)
                {
                    var w=item.Physics;
                    if (!w.TryGetBody(Floor.Id,out var ground) || !w.TryGetBody(Chassis.Id,out car) ||
                        !w.TryGetBody(Door.Id,out door) || !w.TryGetBody(Cargo.Id,out var box) ||
                        w.Definition(ground).Shape.Type!=ColliderKind.TriangleMesh ||
                        w.Definition(car).Shape.Parts.Length!=5 || w.Definition(door).Joints.Length!=1 ||
                        w.Definition(door).Joints[0].Other!=ground.ObjectId ||
                        w.Definition(box).Shape.Type!=ColliderKind.ConvexHull ||
                        w.Raycast(new(new(.5f,5,0),new(0,-10,0))).Hit ||
                        w.Raycast(new(new(6,5,0),new(0,-10,0))).ObjectId!=ground.ObjectId ||
                        w.Raycast(new(new(-4.2f,5,.7f),new(0,-10,0))).ObjectId!=car.ObjectId)
                        throw new System.Exception("Missing part, surface or hinge");
                }
                public void AfterPhysics(ScriptContext item)
                {
                    if (item.Time.Tick==1)
                    {
                        int transitions=0;
                        foreach (var hit in item.Physics.Contacts)
                        {
                            if (!hit.Sensor || hit.First!=Trigger.Id || hit.Second!=Projectile.Id) continue;
                            if (hit.Transition!=(transitions==0 ? ContactTransition.Added : ContactTransition.Removed))
                                throw new System.Exception("Out of order sensor crossing");
                            ++transitions;
                        }
                        if (transitions!=2) throw new System.Exception("Lost high-layer sensor crossing");
                    }
                    if (item.Time.Tick!=6) return;
                    var panel=item.Physics.Pose(door);
                    var vehicle=item.Physics.Pose(car);
                    if (System.MathF.Abs(panel.Position.Y-3)>.02f || panel.Rotation.Y<.02f ||
                        System.MathF.Abs(vehicle.Position.Y-.3f)>.02f)
                        throw new System.Exception("Joint or wheel support failed");
                    item.Log("Verified moving assembly");
                }
            }
            """);
        return Program.Launch(["--project",game.Root,"--trust-project","--raster","--cache",
            Path.Combine(output,"Cache"),"--check",Path.Combine(output,"Checks")],async host=>
        {
            var s=host.Session;
            var p=s.Project;
            var pane=host.Physics;
            string Stamp()=>s.Tools.Status().Revision;
            Require(s.ActiveCode!=null,"Missing startup code. "+s.CompilerOutput);
            static Matrix4x4 At(float x,float y,float z=0)=>Matrix4x4.CreateTranslation(x,y,z);
            var road=Collider.TriangleMesh([new(-6,0,-3),new(0,0,-3),new(0,0,3),new(-6,0,3),
                new(1,0,-3),new(7,0,-3),new(7,0,3),new(1,0,3)],[0,2,1,0,3,2,4,6,5,4,7,6]);
            var first=p.CreateBatch(p.State.Revision,[
                new("Track"){Body=BodyDefinition.Static(road)},
                new("Chassis",Local:At(-3,.302f)),
                new("Door",Local:At(1,3,6)),
                new("Cargo",Local:At(3,1),Mesh:new MeshComponent(1,[2])),
                new("Cockpit",ParentIndex:1,Local:Matrix4x4.CreateScale(2,.5f,1.4f)*At(0,.5f),
                    Mesh:new MeshComponent(1,[3])),
                new("Verifier",Scripts:[499],Fields:[ScriptField.Draft(499,1,0),ScriptField.Draft(499,2,1),
                    ScriptField.Draft(499,3,2),ScriptField.Draft(499,4,3),ScriptField.Draft(499,5,6),
                    ScriptField.Draft(499,6,7)]),
                new("Trigger",Local:At(9,1)),
                new("Projectile",Local:At(9,1,-2)) {Body=BodyDefinition.Dynamic(Collider.Sphere(.1f)) with
                    {Layer=30,Mask=1u<<31,LinearVelocity=new(0,0,480),GravityFactor=0,LinearDamping=0}},
                new("Second trigger",Local:At(9,1,20)){Body=BodyDefinition.Static(Collider.Box(new(.5f,.5f,.02f)))
                    with { Layer=31,Mask=1u<<30,Flags=BodyFlags.Sensor|BodyFlags.Continuous }}]);
            ulong car=first+1,panel=first+2,box=first+3;
            s.Refresh();
            s.Select(car);
            host.Invoke("physics");
            await Flush();
            var form=pane.Form!;
            form.Choices["Shape"].SelectedIndex=3;
            form.Choices["Motion"].SelectedIndex=2;
            form.Inputs["Mass · kg"].Text="1400";
            var frame=form.CurrentPart!;
            frame.Inputs["Part half size X"].Text="1";
            frame.Inputs["Part half size Y"].Text=".25";
            frame.Inputs["Part half size Z"].Text=".7";
            frame.Inputs["Center · m Y"].Text=".5";
            foreach (float x in new[]{-1f,1f})
                foreach (float z in new[]{-.7f,.7f})
                    form.AddPart(new(Collider.Sphere(.3f),new(x,0,z)));
            await pane.Apply(true);
            var vehicle=p.Find(car).Body!.Value;
            Require(vehicle.Shape.Parts.Length==5 && vehicle.Shape.Parts[0].Position.Y==.5f &&
                vehicle.Shape.Parts[0].Shape.Size==new Vector3(1,.25f,.7f),"Lost a compound draft.");
            host.Invoke("undo");
            Require(p.Find(car).Body==null && p.Find(first+4).Parent==car,"Body undo changed the visual.");
            host.Invoke("redo");
            Require(p.Find(car).Body==vehicle,"Lost compound on redo.");
            s.Select(panel);
            form=pane.Form!;
            form.Choices["Motion"].SelectedIndex=2;
            form.Inputs["Half size · m X"].Text="1";
            form.Inputs["Half size · m Y"].Text="1";
            form.Inputs["Half size · m Z"].Text=".1";
            form.Inputs["Velocity · m/s Z"].Text="-3";
            form.Inputs["Spin · rad/s Y"].Text="3";
            form.AddJoint(BodyJoint.Hinge(-Vector3.UnitX,Vector3.UnitY,other:first));
            form.CurrentJoint!.Inputs["Minimum"].Text="-.25";
            form.CurrentJoint.Inputs["Maximum"].Text=".75";
            await pane.Apply(true);
            var hinge=p.Find(panel).Body!.Value.Joints.Single();
            Require(hinge.Other==first && hinge.Minimum==-.25f && hinge.Maximum==.75f,"Joint draft did not persist.");
            host.Invoke("undo");
            Require(p.Find(panel).Body==null,"Lost joint undo.");
            host.Invoke("redo");
            s.Select(box);
            pane.Bake(false,CollisionFitKind.TriangleMesh);
            await pane.Apply(true);
            Require(p.Find(box).Body!.Value.Shape.Indices.Length==36,"Expected all box faces.");
            host.Invoke("undo");
            s.Select(box);
            pane.Bake(false,CollisionFitKind.ConvexHull);
            pane.Form!.Choices["Motion"].SelectedIndex=2;
            await pane.Apply(true);
            s.Select(first+6);
            form=pane.Form!;
            form.Options["Sensor"].IsChecked=true;
            form.Options["Continuous"].IsChecked=true;
            form.Inputs["Half size · m Z"].Text=".02";
            form.Choices["Layer"].SelectedIndex=31;
            for (int i=0;i<8;i++) form.Options[i.ToString()].IsChecked=false;
            form.Options["30"].IsChecked=true;
            await pane.Apply(true);
            var trigger=p.Find(first+6).Body!.Value;
            Require(trigger.Layer==31 && trigger.Mask==(1u<<30) &&
                    trigger.Flags==(BodyFlags.Sensor|BodyFlags.Continuous),"Continuous layer edit lost bits.");
            await s.Save();
            pane.ConfigureTrace(new(2,4,1));
            s.Debugger.Begin(continuous:false);
            s.Tools.Step(Stamp());
            var pulse=p.State.Revision;
            var trace=pane.Trace;
            Require(trace.At(pulse) is { Transitions:>=2,Retained:1,BodiesOnPage:2,TotalBodies:7 } &&
                    trace.Coverage is { BurstOmissions:>=1,Skipped:0 } &&
                    trace.Recent(1,pulse)[0].Hit.Transition==ContactTransition.Removed,
                    "Burst omissions were confused with a missed tick or the latest transition was lost.");
            var total=trace.Coverage.Transitions;
            lock (s.Tools.Commands) trace.PageBy(1);
            Require(trace.At(pulse) is { Offset:2 } && trace.Coverage.Transitions==total,
                    "Reading another page duplicated the current contacts.");
            pane.ConfigureTrace(new(3,8,1));
            pane.TraceEnabled=false;
            Require(s.Tools.InspectTick==null,"Snapshot mode kept a tick consumer.");
            s.Tools.Step(Stamp(),4);
            s.Refresh();
            pane.TraceEnabled=true;
            var skipped=p.State.Revision;
            Require(trace.At(skipped) is { SkippedBefore:3 } && trace.Coverage.Skipped==3,
                    "Unobserved ticks were shown as zero contacts.");
            s.Tools.Step(Stamp(),3);
            s.Refresh();
            await Flush();
            Require(trace.At(pulse) is { Transitions:>=2,Retained:0 } &&
                    trace.Coverage is { Evictions:>=1,BurstOmissions:>=2,Skipped:3,Retained:1,Observed:5 } &&
                    trace.Coverage.Transitions==trace.Lost+1 && trace.At(p.State.Revision) is { Transitions:0 },
                    $"Incorrect trace accounting. {trace.Coverage}");
            pane.ConfigureTrace(new(7,2,64));
            Require(trace.At(pulse)==null && trace.Coverage is { PoseEvictions:>0,BodiesOnPage:7,Retained:1 },
                    "Resizing pose retention lost contact history or misreported page coverage.");
            try { pane.ConfigureTrace(new(1024,4096,1));throw new Exception("Invalid trace limits accepted."); }
            catch (ArgumentOutOfRangeException) { }
            Require(trace.Limits==new TraceLimits(7,2,64),"A rejected resize changed trace retention.");
            Require(p.TryReadBodyDefinition(p.State.Revision,car,out var read) && read==vehicle &&
                s.Tools.Logs(limit:32).Records.Any(x=>x.Message=="Verified moving assembly"),
                "Studio failed to run the assembly verifier.");
            s.PlayStop();
            string target=Path.Combine(output,"Published");
            await s.Game!.Export(s.Tools,Stamp(),null,target,s.Token);
            var options=new ProcessStartInfo(Path.Combine(target,"Play.exe"))
            {
                UseShellExecute=false,CreateNoWindow=true,RedirectStandardOutput=true,RedirectStandardError=true,
                WorkingDirectory=output,ArgumentList={"--frames","12","--verify","--size","320x180","--raster","--mute",
                    "--diagnostics","--no-checkpoints","--pipeline-cache",Path.Combine(output,"PlayerCache")}
            };
            using var child=Process.Start(options)!;
            var standard=child.StandardOutput.ReadToEndAsync();
            var errors=child.StandardError.ReadToEndAsync();
            await child.WaitForExitAsync(s.Token);
            string log=await standard+await errors;
            File.WriteAllText(Path.Combine(output,"Player.log"),log);
            Require(child.ExitCode==0 && log.Contains("Verified moving assembly") && log.Contains("frames=12"),
                "Assembly export failed. "+log);
            Console.WriteLine("Compound vehicle, hinge, mesh, hull and swept trigger passed editor, undo, Play and exported launch.");
        });
    }
}
