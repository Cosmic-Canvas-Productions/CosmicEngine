using Cosmic.Studio;
using Cosmic.Studio.Motion;
using Cosmic.Tools;
using System.Diagnostics;
using System.Numerics;

namespace Cosmic.OrbitChecks;

internal static partial class Checks
{
    // Attach one cue sheet to the camera, two independent actors and a
    // pooled child. Exercise the exact publish, compile and export paths.
    private static int PooledTimeline(string output)
    {
        if (Path.Exists(output)) throw new IOException("Choose a new timeline output.");
        Directory.CreateDirectory(output);
        var game=GameWorkspace.NewStudioProject(Path.Combine(output,"Signal"),"Signal",false,32,0,camera:true);
        File.WriteAllText(Path.Combine(game.Scripts,"Launcher.cs"),"""
            using Cosmic;
            using System.Numerics;
            [Script(410)]
            public sealed class Launcher : Behaviour,IPlayReady
            {
                [Expose(1)] public ObjectReference Target;
                public void OnReady(ScriptContext item)
                {
                    if (!item.Spawns.TrySpawn(Target,Vector3.Zero,Quaternion.Identity,out _))
                        throw new System.Exception("Spawn failed");
                }
            }
            [Script(411,PoolSize=2)] public sealed class Projectile : Behaviour { }
            """);
        return Program.Launch(["--project",game.Root,"--trust-project","--raster","--cache",
            Path.Combine(output,"Cache"),"--check",Path.Combine(output,"Checks")],async host=>
        {
            var s=host.Session;
            var p=s.Project;
            var pane=host.Timeline;
            string Stamp()=>s.Tools.Status().Revision;
            Require(s.ActiveCode!=null,"Missing startup code. "+s.CompilerOutput);
            p.CreateBatch(p.State.Revision,[
                new("Launcher",Scripts:[410],Fields:[ScriptField.Draft(410,1,1)]),
                new("Projectile",Scripts:[411]),
                new("Tip",ParentIndex:1),
                new("Left wing"),new("Right wing"),
                new("Glider"){Body=BodyDefinition.Dynamic(Collider.Sphere(.25f)) with {LinearDamping=0}}]);
            s.Refresh();
            s.Select(4);
            host.Invoke("timeline");
            await Flush();
            pane.Target(4);
            pane.Change(pane.Value with
            {
                Name="Arrival",Duration=8,Events=[new(0,"Alpha"),new(0,"Beta"),new(2,"Gamma")]
            });
            await pane.Publish();
            foreach (ulong actor in new ulong[]{4,1,5,6})
            {
                pane.Target(actor);
                await pane.Attach(true);
                Require(p.Find(actor).Scripts.SequenceEqual([pane.Value.Script]),"Missing cue sheet for "+actor);
            }
            var cues=pane.Value.Script;
            var handoff=Take.New("Launch",null) with
            {
                Duration=8,Physics=new(BodyMotion.Dynamic,3),Events=[new(4,"Free flight")],
                Roots=[new(0,Vector3.Zero,Vector3.Zero,Vector3.One,Ease.Linear),
                    new(3,new(.15f,0,0),Vector3.Zero,Vector3.One,Ease.Linear)]
            };
            var library=new TakeLibrary(s);
            var saved=library.Publish(handoff,null,Stamp(),s.Token);
            await s.Compile();
            Require(s.Game?.Last?.Succeeded==true,"Physics controller failed to build. "+s.CompilerOutput);
            await pane.Open(saved.Take.Id);
            Require(pane.Value.Physics==handoff.Physics,"Motion control changed after reopening.");
            try {library.Review(5,saved,Stamp());throw new Exception("A body track attached without a body.");}
            catch (InvalidOperationException failure) when (failure.Message.Contains("Dynamic")) { }
            pane.Target(7);
            await pane.Attach(true);
            Require(p.Find(7).Scripts.SequenceEqual([handoff.Script]) && p.Find(5).Scripts.SequenceEqual([cues]),
                "Attaching a physical track changed an unrelated actor.");
            await s.Save();
            s.Debugger.Begin(continuous:false,reference:true);
            for (int tick=0;tick<5;++tick)
            {
                if (tick!=0) s.Tools.Step(Stamp());
                foreach (ulong actor in new ulong[]{1,5,6})
                    Require(p.Observe(p.State.Revision,actor,cues)[1].Integer==(tick<2 ? 2 : 3),
                        "Camera and actor cues diverged at "+tick);
            }
            Require(p.TryReadBody(p.State.Revision,7,out var body) && Math.Abs(body.Position.X-.2f)<.0001f &&
                body.LinearVelocity.Y<0,"The timeline did not release the glider.");
            var events=s.Tools.Logs(limit:32).Records.Select(x=>x.Message).Where(x=>x is "Alpha" or "Beta" or "Gamma").ToArray();
            foreach (var cue in new[]{"Alpha","Beta","Gamma"})
                Require(events.Count(x=>x==cue)==4,"Expected exactly four instances of "+cue+". "+string.Join(" ",events));
            s.PlayStop();
            string target=Path.Combine(output,"Published");
            await s.Game!.Export(s.Tools,Stamp(),null,target,s.Token);
            var options=new ProcessStartInfo(Path.Combine(target,"Play.exe"))
            {
                UseShellExecute=false,CreateNoWindow=true,RedirectStandardOutput=true,RedirectStandardError=true,
                WorkingDirectory=output,ArgumentList={"--frames","8","--verify","--size","320x180","--raster","--mute",
                    "--diagnostics","--no-checkpoints","--pipeline-cache",Path.Combine(output,"PlayerCache")}
            };
            using var child=Process.Start(options)!;
            var standard=child.StandardOutput.ReadToEndAsync();
            var errors=child.StandardError.ReadToEndAsync();
            await child.WaitForExitAsync(s.Token);
            string log=await standard+await errors;
            File.WriteAllText(Path.Combine(output,"Player.log"),log);
            Require(child.ExitCode==0 && log.Contains("Gamma") && log.Contains("Free flight") && log.Contains("frames=8"),"Cue sheet export failed. "+log);
            Console.WriteLine("Camera, actors, physics release and pooled child passed attachment, Play, export and launch.");
        });
    }
}
