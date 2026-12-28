using System.Numerics;
using System.Text.Json;
using Avalonia.Controls;
using Avalonia.Input;
using Cosmic.Studio;
using Cosmic.Tools;
using SkiaSharp;

namespace Cosmic.OrbitChecks;

internal static partial class Checks
{
    private static int ViewTiming(string output)
    {
        if (Path.Exists(output)) throw new IOException("Choose a fresh view timing fixture folder.");
        Directory.CreateDirectory(output);
        string At(string name)=>Path.Combine(output,name);
        Require(DisplayCadence.Query(null) is {Hertz:null,Automatic:60},"Unknown display looked like a measured 60 Hz mode.");
        foreach (int target in new[]{1,15,24,30,50,59,60,72,90,119,120,144,165,240,1001,int.MaxValue})
        {
            int samples=Math.Min(target,120);
            new ViewOptions(Limit:target).Check(true);
            Require(DisplayCadence.Bucket(120,target)==(ulong)samples &&
                DisplayCadence.Gap(0,120,target)==((ulong)(120-samples),(ulong)(samples-1)) &&
                DisplayCadence.Bucket(ulong.MaxValue,target)>=DisplayCadence.Bucket(ulong.MaxValue-1,target),
                "Incorrect sample count or overflow at "+target);
            int consumed=0;
            ulong previous=0;
            ulong step=DisplayCadence.EveryTick(target) ? 1ul : 2ul;
            for (ulong tick=step;tick<=120;tick+=step)
            {
                if (DisplayCadence.Bucket(tick,target)==DisplayCadence.Bucket(previous,target)) continue;
                Require(DisplayCadence.Gap(previous,tick,target).Missed==0,"A view missed a scheduled opportunity.");
                previous=tick;
                ++consumed;
            }
            Require(consumed==samples,"Tick notification frequency cannot satisfy "+target);
        }
        var workspace=GameWorkspace.NewStudioProject(At("Pulse"),"Pulse",chartDensity:0);
        File.WriteAllText(Path.Combine(workspace.Scripts,"Shift.cs"),"""
            using Cosmic;
            [assembly:GameAction(1,"SwapSides","Key.J")]
            [Script(9469)]
            public sealed class Shift : Behaviour
            {
                public override void FixedUpdate(ScriptContext item)
                {
                    if (item.Buttons.Pressed(1)) item.Local.M41=-item.Local.M41;
                }
            }
            """);
        return Program.Launch(["--project",workspace.Root,"--trust-project","--raster","--profile",At("Profile"),
            "--cache",At("Cache"),"--check",At("Evidence")],async host=>
        {
            var s=host.Session;
            var p=s.Project;
            var scene=host.Scene;
            var game=host.Game;
            RotatingImage();
            var capture=host.Profiler.Capture;
            Require(s.ActiveCode!=null,"Missing timing script. "+s.CompilerOutput);
            scene.SetCamera(new(new(0,1.3f,5.6f),new(0,.62f,0),Vector3.UnitY,.87f));
            host.Invoke("scene.camera");
            host.Invoke("scene.light");
            var creation=s.Tools.CreateBatch(s.Tools.Status().Revision,[new("Marker",
                Local:EditService.Matrix(Matrix4x4.CreateTranslation(1,.62f,0)),
                Components:new(new("1",["2"]),null,null),Scripts:["9469"])]);
            ulong marker=ulong.Parse(creation.Ids.Single());
            s.Refresh();
            game.Configure(game.Settings with {Limit=0,Size=ViewSize.Half});
            scene.Configure(scene.Settings with {Limit=24,Size=ViewSize.Half});
            s.PlayStop();
            host.Dock.Show("scene");
            host.Dock.Float("game");
            await Until(()=>s.Player.Stream.Running && game.Presentations>10 && scene.Presentations>10,"Mixed views did not run.");
            host.Profiler.Toggle();
            Require(capture.Recording,"The live Profiler did not begin recording.");
            int changes=0,outputIndex=0;
            var screens=new List<object>();
            foreach (var screen in host.Screens.All)
            {
                host.Dock.ToDisplay("game",screen);
                var monitor=DisplayCadence.Query(screen);
                int prior=game.Presentations;
                await Until(()=>game.Presentations>=prior+12 && game.Display==monitor &&
                    game.Delivery.Cadence.Device==monitor.Device,"Game did not follow its window.");
                Require(game.FrameLimit==monitor.Automatic && scene.FrameLimit==24 &&
                    (Frequency(screen)<2 || game.Display.Hertz==Frequency(screen)),"Wrong display mode.");
                var route=TopLevel.GetTopLevel(game.Area) as Window;
                route!.Activate();
                game.Area.Focus();
                await Flush();
                Require(game.Area.IsFocused,"Could not focus Game.");
                screens.Add(new{monitor.Device,monitor.Hertz,target=game.FrameLimit,states=game.SampleLimit,
                    scene=scene.Display,sceneTarget=scene.FrameLimit});
                for (int i=0;i<3;i++)
                {
                    var previous=capture.Read();
                    // Pin the first tick that can consume this press. A release
                    // can land in a later batch and compose during the next tap.
                    Revision beforePress;
                    lock (s.Tools.Commands)
                    {
                        beforePress=p.State.Revision;
                        KeyPress(game.Area,Key.J);
                    }
                    game.Area.RaiseEvent(new KeyEventArgs{RoutedEvent=InputElement.KeyUpEvent,Source=game.Area,Key=Key.J});
                    ++changes;
                    int sign=(changes&1)==0 ? 1 : -1;
                    ulong expectedTick=checked(beforePress.Tick+1);
                    bool Composed(WorldView view,FrameSummary prior,FrameSummary current)
                    {
                        var shown=view.Shown.Stamp;
                        if (shown.Generation!=beforePress.Generation || shown.Tick<expectedTick ||
                            current.InputToComposition.Count<=prior.InputToComposition.Count) return false;
                        // InputTick reports the oldest input in a coalesced batch.
                        // Match the state actually drawn by each compositor.
                        long added=current.Samples+current.Dropped-prior.Samples-prior.Dropped;
                        return capture.Recent(view.Game,(int)Math.Min(added,current.Samples)).Any(frame=>
                            frame.Generation==beforePress.Generation && frame.Tick>=expectedTick &&
                            frame.Delivery.Ui is {Drawn:true,InputToCompositionMs:not null});
                    }
                    await Until(()=>
                    {
                        if (p.Find(marker).Local.M41!=sign) return false;
                        var current=capture.Read();
                        return Composed(game,previous.Game,current.Game) && Composed(scene,previous.Scene,current.Scene);
                    },"Input did not advance both rendered views on "+monitor.Description);
                    if (outputIndex==0 && i<2)
                    {
                        using var image=File.Create(At("Frame"+i+".png"));
                        game.SaveImage(image);
                    }
                }
                ++outputIndex;
            }
            int before=game.Presentations;
            game.Configure(game.Settings with {Limit=144});
            await Until(()=>game.Presentations>=before+12,"The custom frame target did not resume.");
            Require(game.Delivery.Limit==144 && game.Delivery.Cadence is {Automatic:false,SamplesPerSecond:120} &&
                game.Delivery.Cadence.DisplayHz==game.Display.Hertz && scene.SampleLimit==24,
                "The requested frame rate, Windows mode and fixed-state availability were conflated.");
            host.Profiler.Toggle();
            var data=capture.Saved!;
            await capture.Save(At("Frames.json"),s.Token);
            var pair=data.Frames.Where(f=>f.Delivery.Ui.InputToCompositionMs!=null).ToArray();
            Require(pair.Length>=changes*2 && pair.All(f=>f.Delivery.Ui is {Drawn:true,InputWaitMs:>=0} u &&
                u.InputTick<=f.Tick && u.InputWaitMs<=u.InputToDrawMs && u.InputToDrawMs<=u.InputToCompositionMs),
                "A draw was paired with a future tick, unprocessed input or a different compositor batch.");
            Require(data.Summary.Scene.LimitedTicks>0 && data.Summary.Game.InputToComposition.Count>=changes,
                "Missing per-view sampling and input distributions.");
            using var left=SKBitmap.Decode(At("Frame0.png"));
            using var right=SKBitmap.Decode(At("Frame1.png"));
            int different=0;
            for (int y=0;y<left.Height;++y)
                for (int x=0;x<left.Width;++x)
                    if (Math.Abs(left.GetPixel(x,y).Red-right.GetPixel(x,y).Red)>30) ++different;
            Require(different>250,"The scripted response was absent from visible game pixels.");
            host.Dock.BringBack();
            host.Dock.Show("profiler");
            s.PlayStop();
            await Flush();
            await Task.Delay(350);
            StudioWindow.Capture(host.Shell,At("Profiler.png"));
            File.WriteAllText(At("Displays.json"),JsonSerializer.Serialize(new{screens,changes,different,
                data.Summary.Game,data.Summary.Scene},Json));
            Console.WriteLine($"Passed {screens.Count} displays, {pair.Length} compositor responses and {different} changed pixels.");
        });
    }
}
