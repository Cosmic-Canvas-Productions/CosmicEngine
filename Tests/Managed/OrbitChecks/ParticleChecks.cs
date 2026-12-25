using Cosmic.Studio;
using Cosmic.Tools;
using SkiaSharp;
using System.Diagnostics;
using System.Numerics;
using System.Text.Json;

namespace Cosmic.OrbitChecks;

internal static partial class Checks
{
    // Begin with an empty project and no imported meshes. The same saved
    // emitter and C# controls must work on both desktop hosts and headless.
    private static int ParticleChecks(string output)
    {
        if (Path.Exists(output)) throw new IOException("Choose a fresh particle output folder.");
        Directory.CreateDirectory(output);
        var game=GameWorkspace.NewStudioProject(Path.Combine(output,"Game"),"Beacon",false,256,0);
        File.WriteAllText(Path.Combine(game.Scripts,"Signals.cs"),"""
            using Cosmic;
            [Script(3208)]
            public sealed class Signals : Behaviour
            {
                [Expose(1)] public ObjectReference Main;
                [Expose(2)] public ObjectReference Secondary;
                public override void FixedUpdate(ScriptContext item)
                {
                    if (item.Time.Tick>8) return;
                    var jet=item.Scene.Get(Main.Id);
                    var other=item.Scene.Get(Secondary.Id);
                    if (jet.Particles is not { } state || state.Emitter.Seed!=4000000007u)
                        throw new System.Exception("Lost authored particles");
                    switch (item.Time.Tick)
                    {
                        case 1:
                            int count=0;
                            foreach (var active in item.Scene.Query(SceneParts.Particles|SceneParts.Visible))
                                if (active.Id==Main.Id) count++;
                            if (count!=1 || state.Age!=0 || state.Emitter.Additive)
                                throw new System.Exception("Wrong authored particle state");
                            jet.PauseParticles();
                            other.SetParticles(state.Emitter);
                            other.StopParticles();
                            break;
                        case 2:
                            if (state.Playback!=ParticlePlayback.Paused || state.Age!=1 ||
                                other.Particles is not { Playback:ParticlePlayback.Stopped, Age:0 })
                                throw new System.Exception("Lost staged pause or stop");
                            jet.PlayParticles();
                            other.RestartParticles();
                            break;
                        case 3:
                            if (state.Age!=1 || state.Playback!=ParticlePlayback.Playing ||
                                other.Particles is not { Playback:ParticlePlayback.Playing, Age:0 })
                                throw new System.Exception("Resume reset the clock");
                            other.ClearParticles();
                            jet.SetParticles(state.Emitter with {Drag=.75f});
                            break;
                        case 4:
                            if (other.Particles!=null || state.Age!=2 || state.Emitter.Drag!=.75f)
                                throw new System.Exception("Update changed particle clock or object identity");
                            jet.RestartParticles();
                            break;
                        case 5:
                            if (state.Age!=0) throw new System.Exception("Wrong restart tick");
                            jet.SetParticleState(state with {Age=360});
                            break;
                        case 6:
                            if (state.Age!=360) throw new System.Exception("Particle seek failed");
                            jet.StopParticles();
                            break;
                        case 7:
                            if (state.Playback!=ParticlePlayback.Stopped || state.Age!=0)
                                throw new System.Exception("Stop retained the active field");
                            jet.RestartParticles();
                            break;
                        case 8:
                            if (state.Playback!=ParticlePlayback.Playing || state.Age!=0)
                                throw new System.Exception("Final particle failed to restart");
                            item.Log("Verified GPU particle controls");
                            break;
                    }
                }
            }
            """);

        return Program.Launch(["--project",game.Root,"--trust-project","--raster","--cache",
            Path.Combine(output,"Cache"),"--check",Path.Combine(output,"Studio")],async host=>
        {
            var s=host.Session;
            var p=s.Project;
            string Stamp()=>s.Tools.Status().Revision;
            Require(s.Ready && s.ActiveCode!=null,"Missing startup code. "+s.CompilerOutput);
            ulong first=p.CreateBatch(p.State.Revision,[
                new("Lens",Local:Matrix4x4.CreateTranslation(0,0,4),Camera:new(1)),
                new("Glow",ParentIndex:4,Local:Matrix4x4.CreateTranslation(-.5f,0,0)),
                new("Runtime only"),
                new("Controller",Scripts:[3208],Fields:[ScriptField.Draft(3208,1,1),ScriptField.Draft(3208,2,2)]),
                new("Vessel",Local:Matrix4x4.CreateTranslation(.5f,0,0))]);
            ulong owner=first+1;
            s.Refresh();
            s.Edits.Component(Stamp(),owner,"Particles");
            var before=p.State.Revision;
            var seed=p.ReadParticles(before,owner) ?? throw new Exception("The Inspector failed to add particles");
            Require(seed==new ParticleState(new ParticleEmitter()),"Defaults changed at the native boundary");
            var draft=new ParticleWindow(seed,state=>p.CheckParticles(before,owner,state),
                state=>s.PreviewParticles(new(before,owner,state)),state=>p.SetParticles(before,owner,
                    state.Emitter,state.Playback,state.Age));
            draft.Show();
            await Flush();
            draft.Numbers["Lifetime"].Text="0";
            draft.Accept();
            Require(p.State.Revision==before && !string.IsNullOrEmpty(draft.Message.Text),"Invalid lifetime edited the scene");
            draft.Numbers["Rate"].Text="0";
            draft.Numbers["Burst"].Text="1";
            draft.Numbers["Lifetime"].Text="120";
            draft.Numbers["Seed"].Text="4000000007";
            draft.Numbers["End opacity"].Text="1";
            draft.Numbers["Start radius"].Text=draft.Numbers["End radius"].Text=".28";
            draft.Numbers["Velocity spread"].Text="0";
            draft.Velocity.Axis[1].Text=draft.Acceleration.Axis[1].Text="0";
            for (int i=0;i<3;i++) draft.StartRgb.Axis[i].Text=draft.EndRgb.Axis[i].Text=i==1 ? "5" : "0";
            draft.Additive.IsChecked=false;
            draft.Restart();
            await Task.Delay(130);
            draft.Seek();
            Require(s.EmitterPreview?.State.Emitter.Seed==4000000007 && p.State.Revision==before,
                "Preview failed or changed the project");
            StudioWindow.Capture((Avalonia.Controls.Control)draft.Content!,Path.Combine(output,"Emitter.png"));
            var initial=draft.Read();
            draft.Accept();
            s.PreviewParticles(null);
            Require(initial.Emitter.Capacity==1 && p.ReadParticles(p.State.Revision,owner)==initial,"Settings changed across the editor ABI");
            p.Undo(p.State.Revision);
            Require(p.ReadParticles(p.State.Revision,owner)==seed,"A draft field escaped undo");
            p.Redo(p.State.Revision);
            s.Refresh();
            // The editor's digest-bound prefab comparison and missing
            // member restore use a different path from native placement.
            var saved=new ParticleState(initial.Emitter with {
                Extent=new(.7f,.2f,.15f),Velocity=new(-2,.4f,1),Acceleration=new(0,0,-1),
                Color=new(2,3,.75f,.2f),Drag=.5f,Spread=1.5f
            },ParticlePlayback.Paused,4294967347);
            ulong proof=p.CreateBatch(p.State.Revision,[
                new("Signal"),new("Emitter",ParentIndex:0) {Particles=saved}]);
            Require(p.Find(proof).Particles==null && p.Find(proof+1).Particles==saved,
                "Sparse emitter creation lost settings or attached to the wrong row");
            s.Refresh();
            var prefab=await s.Game!.SavePrefab(s.Tools,Stamp(),proof,"Signal","new",s.Token);
            var placed=await s.Game.PlacePrefab(s.Tools,Stamp(),prefab.Asset.Name,prefab.Asset.Digest,[new()],s.Token);
            ulong root=placed.Instances.RootAt(0),childId=root+1;
            s.Refresh();
            await s.Save();
            await s.Open(game.Scene,discardAt:Stamp());
            p=s.Project;
            var baseline=s.Placements.Origin(root) ?? throw new Exception("Lost saved particle prefab placement");
            Require(p.Find(childId).Particles==saved && s.Placements.Compare(baseline).Length==0,
                "A saved emitter differs from the original placement");
            p.SetParticles(p.State.Revision,childId,null);
            s.Refresh();
            s.Placements.Compare(baseline).Single(change=>change.Kind=="GPU particles").Restore!();
            Require(p.Find(childId).Particles==saved,"Selective particle restore changed the saved settings");
            p.Erase(p.State.Revision,childId);
            s.Refresh();
            s.Placements.Compare(baseline).Single(change=>change.Kind=="Object").Restore!();
            Require(p.Find(childId).Particles==saved && p.Find(childId).Parent==root,
                "Restoring a missing prefab child lost its emitter");
            p.Erase(p.State.Revision,root);
            p.Erase(p.State.Revision,proof);
            s.Refresh();

            var lighting=s.Tools.Lighting(Stamp()).Settings with {
                SunLux=0,SkyLux=.01f,Ev100=0,Metering=MeterMode.Manual,Bloom=0,Vignette=0 };
            s.Edit((t,r)=>t.SetLighting(r,lighting));
            await s.Save();
            using (var cold=new Project(game.Scene,libraryFile:game.Assets))
                Require(cold.ReadParticles(cold.State.Revision,owner)==initial,"A cold project lost the authored emitter");
            ProjectInspection.Inspect(game.Manifest);

            const int w=320,h=180;
            static bool Green(SKColor pixel)=>pixel.Green>Math.Max(pixel.Red,pixel.Blue)+50;
            var settings=new ViewOptions(Raster:true);
            using (var display=new Display(s.Options with {Validation=true},settings.Style))
            {
                DisplayRequest request=new(w,h,DisplayRequest.Game|DisplayRequest.Snapshot,1);
                var pixels=new uint[w*h];
                SKColor Center()
                {
                    var frame=display.Draw(request,pixels);
                    Require(frame is {HasCamera:1,Errors:0},"Particle camera or validation failure. "+frame);
                    return new(pixels[h/2*w+w/2]);
                }
                display.Sync(p,request);
                Require(Green(Center()),"An emitter without any mesh failed to render");
                p.Select(p.State.Revision,first+4);
                display.Sync(p,request,gesture:new(p.State.Revision,first+4,Matrix4x4.CreateTranslation(2,0,0)));
                Require(!Green(Center()),"An emitter stayed behind its dragged parent");
                display.Sync(p,request);
                Require(Green(Center()),"Cancelling a parent gesture moved the saved emitter");
                var preview=initial with {Emitter=initial.Emitter with {Color=new(5,0,0,1)}};
                display.PreviewParticles(new(p.State.Revision,owner,preview));
                var red=Center();
                Require(red.Red>red.Green+50 && p.ReadParticles(p.State.Revision,owner)==initial,
                    "Preview did not remain scoped to one camera publication");
                display.Sync(p,request);
                display.Exclude([owner]);
                Require(!Green(Center()),"Filtered particle remained visible");
                display.Sync(p,request);
                Require(Green(Center()),"The next frame retained preview settings or filters");
                s.Debugger.Begin(continuous:false);
                s.Tools.Step(Stamp(),8);
                s.Refresh();
                Require(p.ReadParticles(p.State.Revision,owner) is {Age:1,Emitter.Drag:.75f},
                    "The script failed to preserve the effect");
                display.Sync(p,request);
                Require(Green(Center()),"The Game camera missed the restarted emitter");
                s.PlayStop();
            }
            Require(p.ReadParticles(p.State.Revision,owner)==initial,"Stopping Play changed the authored emitter");
            string folder=Path.Combine(output,"Published");
            await s.Game!.Export(s.Tools,Stamp(),null,folder,s.Token);
            using var scene=JsonDocument.Parse(File.ReadAllBytes(Path.Combine(folder,"Assets","Game.scene.json")));
            Require(scene.RootElement.GetProperty("cosmicScene").GetInt32()==8,"Export dropped the particle schema");
            string capture=Path.Combine(output,"Player.png");
            var run=new ProcessStartInfo(Path.Combine(folder,"Play.exe")) {
                UseShellExecute=false,CreateNoWindow=true,RedirectStandardOutput=true,RedirectStandardError=true,
                WorkingDirectory=output,ArgumentList={"--frames","8","--verify","--size","320x180","--rays","off",
                    "--mute","--validation","--diagnostics","--no-checkpoints","--capture",capture,
                    "--pipeline-cache",Path.Combine(output,"PlayerCache")} };
            using var child=Process.Start(run)!;
            var standard=child.StandardOutput.ReadToEndAsync();
            var errors=child.StandardError.ReadToEndAsync();
            await child.WaitForExitAsync(s.Token);
            string log=await standard+await errors;
            File.WriteAllText(Path.Combine(output,"Player.log"),log);
            Require(child.ExitCode==0 && log.Contains("Verified GPU particle controls") &&
                log.Contains("Validation errors: 0") && log.Contains("Headless replay matched"),"Game launch failed. "+log);
            using var image=SKBitmap.Decode(capture);
            Require(Green(image.GetPixel(w/2,h/2)),"Installed game did not display the scripted emitter");
            Console.WriteLine("Passed GPU emitter authoring, preview, undo, playback, export and installed replay.");
        });
    }
}
