using System.Numerics;
using System.Text.Json.Nodes;
using Avalonia.Automation;
using Avalonia.Controls;
using Avalonia.Input;
using Avalonia.Interactivity;
using Avalonia.VisualTree;
using Cosmic.Studio;
using Cosmic.Tools;

namespace Cosmic.OrbitChecks;

internal static partial class Checks
{
    private static int LightingTests(string repo,string output,string mode)
    {
        if (mode=="import") return ImportedLighting(repo,output);
        string[] flags=mode switch {"raster"=>["--raster"],"auto" or "legacy"=>[],
            _=>throw new ArgumentException("Use raster, auto, legacy or import")};
        string assets=Path.Combine(repo,"Samples/Games/Meridian/Assets");
        var swatches=new DisplayHistogram();
        swatches.Measure([0xff000000,0xffffffff,0xffff0000,0xff00ff00,0xff0000ff],5,1,new(9,9,0,0),1);
        Require(swatches.Samples==5 && swatches.Red[127]==2 && swatches.Red[0]==3 && swatches.Blue[127]==2 &&
            swatches.Green[127]==2 && swatches.Black==1 && swatches.White==1 && swatches.Luma.Sum()==5 && swatches.Peak==3,
            "Histogram failed the five-color exposure chart");
        swatches.Measure([0xff800010],1,1,new(7,8,.5f,1),2);
        Require(swatches.Samples==1 && swatches.Red[64]==1 && swatches.Blue[8]==1 && swatches.Green[0]==1 &&
            swatches.Black==0 && swatches.White==0 && swatches.Peak==1 && swatches.Exposure.Target==8,
            "Exposure histogram mixed frames or channels");
        if (Path.Exists(output)) throw new IOException("Choose a new lighting test directory.");
        Directory.CreateDirectory(output);
        string folder=Path.Combine(output,"Studio");
        string library=Path.Combine(assets,"Game.library.json");
        if (mode=="legacy")
        {
            // Exercise a pre-chart library without changing the shipped content.
            var recipe=JsonNode.Parse(File.ReadAllText(library))!.AsObject();
            recipe["chartDensity"]=0;
            string source=Path.Combine(output,"Source");
            Directory.CreateDirectory(source);
            foreach (string file in Directory.EnumerateFiles(Path.Combine(assets,"Source")))
                File.Copy(file,Path.Combine(source,Path.GetFileName(file)));
            library=Path.Combine(output,"Game.library.json");
            File.WriteAllText(library,recipe.ToJsonString());
        }
        return Program.Launch(["--scene",Path.Combine(assets,"Game.scene.json"),
            "--library",library,"--save-directory",output,
            "--cache",Path.Combine(repo,"out/Phase3/Cache"),"--check",folder,"--validation",..flags],async host=>
        {
            var s=host.Session;
            var p=s.Project;
            var pane=host.Lighting;
            var failures=new List<string>();
            s.Feedback+=(message,error)=>{if (error) failures.Add(message);};
            void Click(Button b)=>b.RaiseEvent(new RoutedEventArgs(Button.ClickEvent,b));
            SceneLighting Read()=>s.Tools.Lighting(s.Tools.Status().Revision).Settings;
            async Task Frame(WorldView view,string name)
            {
                await Until(()=>view.Failed || view.Settled,"Missing lighting frame "+name,90);
                await Flush();
                Require(!view.Failed,"Failed to draw "+name);
                StudioWindow.Capture(host.Shell,Path.Combine(folder,name+".png"));
                using var image=File.Create(Path.Combine(folder,name+".screen.png"));
                view.SaveImage(image);
                Console.WriteLine("Captured "+name);
            }
            async Task Focus(WorldView view,string label)
            {
                var lighting=Read();
                await Until(()=>pane.Reading==view.Histogram && pane.Reading.Updated==view.LastPresented,
                    "No current exposure measurement for "+label,10);
                var chart=view.Histogram;
                var meter=chart.Exposure;
                Require(chart.Samples is >100 and <=9216 && chart.Red.Sum()==chart.Samples &&
                    chart.Green.Sum()==chart.Samples && chart.Blue.Sum()==chart.Samples &&
                    chart.Luma.Sum()==chart.Samples && chart.Peak>0 &&
                    meter.Compensation==lighting.Compensation && (lighting.Metering==MeterMode.Manual ?
                        meter.Automatic==0 && meter.Ev100==lighting.Ev100 && meter.Target==meter.Ev100 :
                        meter.Automatic==1 && meter.Ev100>=lighting.MinEV && meter.Ev100<=lighting.MaxEV &&
                        meter.Target>=lighting.MinEV && meter.Target<=lighting.MaxEV),
                    "Exposure readout disagrees with "+label);
                Console.WriteLine($"{label} exposure {meter.Ev100:F2} EV100, target {meter.Target:F2}, bias {meter.Compensation:F2}, {chart.Samples} samples");
                var revision=p.State.Revision;
                var selection=s.Selection.ToArray();
                var mouse=new Mouse(view.Area,MouseButton.Left);
                var rect=view.Region();
                var point=new Avalonia.Point(rect.X+rect.Width*.31,rect.Y+rect.Height*.53);
                Click(pane.PickFocus);
                Require(view.PickingFocus,"Focus did not arm in "+label);
                mouse.Down(point);
                KeyPress(view.Area,Key.Escape);
                mouse.Up(point);
                Require(!view.PickingFocus && p.State.Revision==revision,"Cancelled focus picked a surface");
                Click(pane.PickFocus);
                mouse.Down(point);
                mouse.Up(point);
                await Until(()=>view.Failed || !view.PickingFocus,"Focus readback did not finish in "+label,30);
                Require(!view.Failed && view.LastPick is {Object:>0},"Focus missed the instrument in "+label);
                var hit=view.LastPick!.Value;
                var camera=view.Shown.Camera;
                var forward=Vector3.Normalize(camera.Target-camera.Eye);
                var offset=hit.Point.World-camera.Eye;
                float depth=Vector3.Dot(offset,forward);
                Require(Math.Abs(depth-hit.Point.Depth)<.001f && offset.Length()>depth+.001f &&
                    Read()==(lighting with {FocusDistance=hit.Point.Depth}) && pane.Value==Read() &&
                    p.State.Revision!=revision && s.Selection.SequenceEqual(selection),
                    "Focus used radial distance, changed selection or altered unrelated camera settings");
                Console.WriteLine($"{label} focus {hit.Point.Depth:F4} m, ray length {offset.Length():F4} m");
                await Frame(view,label+"Focused");
                host.Invoke("undo");
                Require(Read()==lighting && s.Selection.SequenceEqual(selection),"Focus did not undo as one edit");
                await Frame(view,label+"Unfocused");
            }
            host.Invoke("lighting");
            await Flush();
            await Frame(host.Scene,"Initial");
            var defaults=Read();
            Require(!s.Dirty && !pane.Authored && pane.Value==defaults && defaults.SunLux==2400 &&
                defaults.Ev100==9 && defaults.ToneMap==DisplayCurve.ACES,"Unauthored daylight changed");
            if (mode=="auto" && host.Scene.CanPathTrace)
            {
                var scene=host.Scene;
                scene.TraceStill(8);
                await Frame(scene,"SceneTrace");
                var original=scene.Shown.Camera;
                Require(scene.PathSamples==8 && !s.Dirty,"Still preview changed the scene");
                Require(scene.HasComparison,"The matched Scene image was not retained");
                var before=Path.Combine(folder,"BeforeProbe.exr");
                var after=Path.Combine(folder,"AfterProbe.exr");
                int shown=scene.Presentations;
                await scene.SaveReference(before);
                Click(scene.CompareStill);
                var oldSelection=p.State.Selection;
                s.Select(oldSelection==1 ? 0UL : 1UL);
                await Frame(scene,"SelectionChanged");
                Require(scene.Comparing && scene.HasComparison && scene.Presentations==shown &&
                    scene.Shown.Stamp==p.State.Revision && scene.PathSamples==8 && !s.Dirty,
                    "Selecting an object replaced a settled still");
                var probe=await scene.Probe(new(.5f,.5f));
                Require(probe.Stamp==scene.Shown.Stamp && scene.Settled && scene.Presentations==shown &&
                    scene.PathSamples==8 && scene.HasComparison,"Inspection replaced the displayed still");
                await scene.SaveReference(after);
                Require(File.ReadAllBytes(before).SequenceEqual(File.ReadAllBytes(after)),
                    "Inspection changed the linear still");
                s.Select(oldSelection);
                await Frame(scene,"SelectionRestored");
                Require(scene.Comparing && scene.Presentations==shown &&
                    scene.Shown.Stamp==p.State.Revision && scene.PathSamples==8,
                    "Restoring the selection replaced a settled still");
                Click(scene.CompareStill);
                Console.WriteLine("Kept the displayed pair and exact linear still through selection and inspection");
                // Switch back as soon as the worker has been assigned this
                // display. Do not edit the returning camera to trigger a draw.
                int lent=host.Queue.Transfers;
                int devices=host.Queue.Allocations;
                host.Dock.Show("game");
                host.Game.SetCamera(null);
                await Until(()=>host.Queue.Transfers>lent || host.Game.Failed,"Missing still display transfer",30);
                Require(!host.Game.Failed,"Failed to switch away from the traced view");
                host.Dock.Show("scene");
                await Flush();
                await Frame(scene,"ReturnedTrace");
                var returned=Path.Combine(folder,"ReturnedTrace.exr");
                await scene.SaveReference(returned);
                Require(scene.PathSamples==8 && scene.HasComparison && scene.Shown.Camera==original &&
                    !s.Dirty && File.ReadAllBytes(before).SequenceEqual(File.ReadAllBytes(returned)),
                    "A round trip through Game changed the Scene still");
                Require(host.Queue.Allocations==devices && host.Queue.Transfers==lent+2,
                    "Returning to the completed still opened a second renderer");
                Console.WriteLine("Recovered the exact linear still after lending its display to Game");
                Click(scene.CompareStill);
                Require(scene.Comparing,"Scene comparison was unavailable");
                var pan=new Mouse(scene.Area,MouseButton.Middle);
                var center=scene.Region().Center;
                var end=center+new Avalonia.Point(25,11);
                pan.Down(center);
                pan.Move(end);
                await Frame(scene,"PanRealTime");
                Require(scene.PathGoal==8 && scene.PathSamples==0 && !scene.Comparing && !scene.HasComparison &&
                    scene.Shown.Camera!=original && !s.Dirty,"Camera motion retained an old still");
                var released=scene.Shown.Camera;
                pan.Up(end);
                await Frame(scene,"PanCompared");
                Require(scene.PathSamples==8 && scene.HasComparison && scene.Comparing && scene.Shown.Camera==released &&
                    scene.PathGoal==8 && !s.Dirty,"The camera did not resume both sides of the comparison");
                await scene.Probe(new(.31f,.53f),true);
                s.SelectMany([1UL,2UL]);
                await Frame(scene,"MultiSelected");
                Require(scene.Comparing && scene.HasComparison && scene.PathSamples==8 &&
                    scene.Shown.Stamp==p.State.Revision && s.Selection.Count==2,
                    "Multiselect discarded a settled comparison");
                uint? continued=null;
                void Extension(WorldView view)=>continued??=view.PathSamples;
                scene.Presented+=Extension;
                scene.TraceStill(512);
                await Until(()=>scene.PathSamples>8 || scene.Failed,"Scene did not keep tracing",30);
                scene.Presented-=Extension;
                Require(continued is >8,"A probe discarded the first eight samples before extension");
                Console.WriteLine($"Preserved the linear still across inspection, continued at {continued} spp");
                uint? moved=null;
                void Observe(WorldView view)
                {
                    if (view.Displayed==view.CameraVersion) moved??=view.PathSamples;
                }
                scene.Presented+=Observe;
                s.Select(oldSelection);
                scene.SetCamera(original with {Eye=original.Eye+new Vector3(.3f,0,0)});
                await Until(()=>moved!=null || scene.Failed,"No sample after moving the camera",30);
                scene.Presented-=Observe;
                Require(moved==1 && !scene.Comparing && !scene.HasComparison,
                    "Moving the camera did not reset both the path history and comparison");
                scene.TraceStill(0);
                scene.SetCamera(null);
                await Frame(scene,"SceneRestored");
                Require(scene.PathSamples==0 && !s.Dirty,"Camera inspection changed the scene");
            }
            Click(pane.Presets["Golden"]);
            var golden=Read();
            Require(s.Dirty && pane.Authored && golden==pane.Value && golden.SunLux==14000 &&
                golden.ToneMap==DisplayCurve.AgX && golden.Bloom==.06f,"Preset was not a scene edit");
            await Frame(host.Scene,"Golden");
            var tint=pane.Root.GetVisualDescendants().OfType<Button>().Single(c=>AutomationProperties.GetName(c)=="Sun color presets");
            Click(tint);
            await Flush();
            var menu=tint.ContextMenu!;
            Require(menu.IsOpen && menu.Items.Count==8,"The light swatch opened an empty menu");
            var entry=menu.Items.OfType<MenuItem>().Single(c=>AutomationProperties.GetName(c)=="Tungsten · 3200 K");
            entry.RaiseEvent(new RoutedEventArgs(MenuItem.ClickEvent,entry));
            menu.Close();
            var tungsten=LightTint.Parse("3200k");
            Require(Read()==(golden with {SunColor=tungsten}) && Math.Abs(LightTint.Candela(tungsten)-1)<1e-5f &&
                tungsten.X>tungsten.Y && tungsten.Y>tungsten.Z,"A sun color preset changed unrelated values");
            host.Invoke("undo");
            Require(Read()==golden,"Sun temperature did not undo as one edit");
            host.Invoke("undo");
            Require(!s.Dirty && !pane.Authored && Read()==defaults,"Undo did not restore inherited lighting");
            host.Invoke("redo");
            Require(Read()==golden,"Preset redo");
            var slider=pane.Root.GetVisualDescendants().OfType<Slider>().Single(c=>AutomationProperties.GetName(c)=="Elevation ° slider");
            var stamp=p.State.Revision;
            void Scrub()
            {
                slider.Focus();
                KeyPress(slider,Key.Right);
                slider.Value=30;
                slider.Value=55;
                Require(p.State.Revision==stamp && s.LightPreview!=null && pane.Value.SunDirection.Y>.8f &&
                    Read()==golden,"Scrub changed authored data or failed to preview");
            }
            void Release()=>slider.RaiseEvent(new KeyEventArgs{RoutedEvent=InputElement.KeyUpEvent,Source=slider,Key=Key.Right});
            bool traceScrub=mode=="auto" && host.Scene.CanPathTrace;
            if (traceScrub)
            {
                await Frame(host.Scene,"BeforeScrub");
                host.Scene.TraceStill(8);
                await Frame(host.Scene,"BeforeScrubTrace");
            }
            Scrub();
            await Frame(host.Scene,"Preview");
            if (traceScrub) Require(host.Scene.PathGoal==8 && host.Scene.PathSamples==0 && !host.Scene.HasComparison,
                "Lighting drag did not suspend the path-traced still");
            KeyPress(slider,Key.Escape);
            Release();
            Require(p.State.Revision==stamp && s.LightPreview==null && pane.Value==golden,"Escape committed a preview");
            if (traceScrub)
            {
                await Frame(host.Scene,"AfterScrubTrace");
                Require(host.Scene.PathSamples==8 && !host.Scene.Comparing && !host.Scene.HasComparison &&
                    File.ReadAllBytes(Path.Combine(folder,"BeforeScrubTrace.screen.png"))
                    .SequenceEqual(File.ReadAllBytes(Path.Combine(folder,"AfterScrubTrace.screen.png"))),
                    "A cancelled lighting gesture changed the still or opened a split");
                host.Scene.TraceStill(0);
                await Frame(host.Scene,"AfterScrub");
            }
            Scrub();
            Release();
            Require(Read().SunDirection.Y>.8f && s.LightPreview==null,"Drag did not commit");
            host.Invoke("undo");
            Require(Read()==golden,"A single drag produced multiple edits");
            stamp=p.State.Revision;
            Scrub();
            s.Edit((t,r)=>t.SetLighting(r,golden with {Ev100=10}));
            Release();
            Require(s.LightPreview==null && Read()==(golden with {Ev100=10}),"Stale preview won a race");
            host.Invoke("undo");
            Click(pane.Reset);
            Require(!pane.Authored && Read()==defaults,"Clearing the environment left stale settings");
            host.Invoke("undo");
            Require(Read()==golden,"Undo after reset");
            Click(pane.Pages["Camera"]);
            await Flush();
            var input=pane.Root.GetVisualDescendants().OfType<TextBox>().Single(c=>AutomationProperties.GetName(c)=="EV100");
            input.Focus();
            input.Text="10.25";
            KeyPress(input,Key.Return);
            Require(Read().Ev100==10.25f,"Numeric entry failed");
            host.Invoke("undo");
            Require(Read()==golden,"Numeric entry changed other controls");
            await Frame(host.Scene,"BeforeFocus");
            await Focus(host.Scene,"Scene");
            host.Dock.Show("game");
            await Frame(host.Game,"Game");
            string path=Path.Combine(output,"Golden.scene.json");
            await s.Save(path);
            Require(!s.Dirty,"Save left a dirty scene");
            Click(pane.Pages["Sun & sky"]);
            Click(pane.Presets["Dusk"]);
            Require(Read().ToneMap==DisplayCurve.Filmic && s.Dirty,"Second preset failed");
            await Frame(host.Game,"Dusk");
            bool blocked=false;
            try {await s.Open(path);}
            catch (InvalidOperationException) {blocked=true;}
            Require(blocked && Read().ToneMap==DisplayCurve.Filmic,"Opening a file discarded unsaved lighting");
            int beforeOpen=host.Game.Presentations;
            await s.Open(path,discardAt:s.Tools.Status().Revision);
            // Another panel can refresh the session while this exact
            // revision and camera are still rendering on the worker.
            s.Refresh();
            s.Refresh();
            Require(Read()==golden && !s.Dirty && pane.Value==golden,"Reload did not restore scene lighting");
            await Frame(host.Game,"Reopened");
            Console.WriteLine($"Reopen image count {host.Game.Presentations-beforeOpen}");
            Require(host.Game.Presentations==beforeOpen+1,"Duplicate frame on an unchanged document refresh");
            var start=host.Game.Settings;
            int allocations=host.Queue.Allocations;
            Require(start.Quality==RenderQuality.High && !start.Raster,"Unexpected starting preview quality");
            stamp=p.State.Revision;
            foreach (var level in new[]{RenderQuality.Performance,RenderQuality.Balanced,RenderQuality.Ultra,RenderQuality.High})
            {
                host.Game.Configure(start with {Quality=level,Statistics=true});
                await Frame(host.Game,level.ToString());
                var stats=host.Game.Statistics;
                if (mode=="legacy")
                {
                    Console.WriteLine($"Uncharted Game lighting {stats.Lighting}");
                    Require(stats.LightingMode is LightingPath.RayVoxels or LightingPath.RasterVoxels &&
                        stats.Passes.GatherMs==0,"Uncharted Game view lost indirect lighting");
                }
                Require(host.Queue.Allocations==allocations,"Changing the light budget recreated the renderer");
                Console.WriteLine($"{level} worker {host.Game.LastDrawMs:F2} ms, submission {stats.Submission}");
                Require(stats.RasterWidth>0 && stats.RasterHeight>0 && (level==RenderQuality.Performance ?
                    stats.RasterWidth<1280 && stats.RasterHeight<720 : stats.RasterWidth==1280 && stats.RasterHeight==720),
                    "Reported viewport resolution disagrees with quality");
                Require(stats.Timestamps==0 ? stats.GpuMs<0 : stats.GpuMs>0 && stats.Passes.ShadingMs>0 &&
                    Math.Abs(stats.GpuMs-stats.Passes.TotalMs)<.00001,"Missing or double-counted GPU work");
                Require(!s.Dirty && p.State.Revision==stamp && Read()==golden && host.Scene.Settings.Quality==RenderQuality.High,
                    "Game quality changed the scene or Scene view");
            }
            Require(File.ReadAllBytes(Path.Combine(folder,"Reopened.screen.png"))
                .SequenceEqual(File.ReadAllBytes(Path.Combine(folder,"High.screen.png"))),"High failed to restore the saved view");
            Require(!File.ReadAllBytes(Path.Combine(folder,"Performance.screen.png"))
                .SequenceEqual(File.ReadAllBytes(Path.Combine(folder,"High.screen.png"))),"Performance mode failed to change sampling");
            if (mode=="auto")
            {
                // One visible tab at a time. Return to the exact same
                // Game image after the other tab has changed scale and GI.
                host.Game.Configure(start with {Quality=RenderQuality.Performance,Statistics=true});
                await Frame(host.Game,"OutgoingPerformance");
                int transfers=host.Queue.Transfers;
                host.Dock.Show("scene");
                host.Scene.SetCamera(host.Scene.Orbit);
                await Frame(host.Scene,"TransferredHigh");
                host.Dock.Show("game");
                host.Game.SetCamera(null);
                await Frame(host.Game,"ReturnedPerformance");
                Require(host.Queue.Allocations==allocations && host.Queue.Transfers==transfers+2 &&
                    host.Scene.Settings.Quality==RenderQuality.High &&
                    host.Game.Statistics is {RasterWidth:853,RasterHeight:480} &&
                    File.ReadAllBytes(Path.Combine(folder,"ReturnedPerformance.screen.png"))
                        .SequenceEqual(File.ReadAllBytes(Path.Combine(folder,"Performance.screen.png"))),
                    "Switching tabs lost the Performance image, settings or renderer");
                foreach (var (inputScale,width,height) in new[]{
                    (InputScale.FiveSixths,1067,600),(InputScale.ThreeQuarters,960,540),
                    (InputScale.TwoThirds,853,480),(InputScale.Half,640,360),(InputScale.Native,1280,720)})
                {
                    var setting=start with {Resolution=inputScale,Statistics=true};
                    host.Game.Configure(setting);
                    await Frame(host.Game,inputScale.ToString());
                    var stats=host.Game.Statistics;
                    Require(stats.RasterWidth==width && stats.RasterHeight==height &&
                        setting.ScaleLabel(inputScale).EndsWith($"{width} × {height}",StringComparison.Ordinal) &&
                        host.Queue.Allocations==allocations && host.Scene.Settings.Resolution==InputScale.Preset &&
                        !s.Dirty && p.State.Revision==stamp,"Custom render scale leaked or disagreed with the menu");
                }
                Require(File.ReadAllBytes(Path.Combine(folder,"Native.screen.png"))
                    .SequenceEqual(File.ReadAllBytes(Path.Combine(folder,"High.screen.png"))),"Native scale changed High");
                foreach (var (size,quality,width,height) in new[]{
                    (ViewSize.QHD,RenderQuality.High,2560,1440),
                    (ViewSize.UltraHD,RenderQuality.Performance,3840,2160)})
                {
                    host.Game.Configure(start with {Size=size,Quality=quality,Statistics=true});
                    await Frame(host.Game,size.ToString());
                    var stats=host.Game.Statistics;
                    using var file=SkiaSharp.SKCodec.Create(Path.Combine(folder,size+".screen.png"));
                    Require(file.Info.Width==width && file.Info.Height==height && stats.RasterWidth==2560 &&
                        stats.RasterHeight==1440 && host.Queue.Allocations==allocations &&
                        host.Scene.Settings.Size==ViewSize.HD && !s.Dirty && p.State.Revision==stamp,
                        "High-resolution output changed camera, viewport ownership or raster size");
                    Console.WriteLine($"{size} {quality}, GPU {stats.GpuMs:F2} ms, allocated {stats.Allocated} bytes");
                }
                host.Game.Configure(start with {Size=ViewSize.QHD,Resolution=InputScale.TwoThirds,Statistics=true});
                await Frame(host.Game,"ScaledQHD");
                Require(host.Game.Statistics is {RasterWidth:1707,RasterHeight:960} && host.Queue.Allocations==allocations,
                    "Custom scale did not survive an output size change");
                host.Game.Configure(start with {Statistics=true});
                await Frame(host.Game,"BackToHD");
                Require(File.ReadAllBytes(Path.Combine(folder,"BackToHD.screen.png"))
                    .SequenceEqual(File.ReadAllBytes(Path.Combine(folder,"High.screen.png"))),"High-resolution history leaked");
            }
            async Task IsolateSources(string suffix,string full)
            {
                var game=host.Game;
                int created=host.Queue.Allocations;
                var before=Read();
                var revision=p.State.Revision;
                var images=new List<byte[]> {File.ReadAllBytes(Path.Combine(folder,full+".screen.png"))};
                foreach (var group in new[]{LightGroup.Sun,LightGroup.Sky,LightGroup.Local})
                {
                    game.SelectLightGroup(group);
                    string name="Only"+group+suffix;
                    await Frame(game,name);
                    var current=File.ReadAllBytes(Path.Combine(folder,name+".screen.png"));
                    Require(game.LightingGroup==group && host.Scene.LightingGroup==LightGroup.All &&
                        images.All(prior=>!current.SequenceEqual(prior)),"Light group did not isolate "+group);
                    images.Add(current);
                }
                Click(game.RestoreLights);
                await Frame(game,"AllLights"+suffix);
                Require(game.LightingGroup==LightGroup.All && host.Queue.Allocations==created &&
                    p.State.Revision==revision && !s.Dirty && Read()==before &&
                    File.ReadAllBytes(Path.Combine(folder,"AllLights"+suffix+".screen.png")).SequenceEqual(images[0]),
                    "Restoring light groups changed the scene, renderer or image");
            }
            await IsolateSources("","High");
            if (mode=="auto" && host.Game.CanPathTrace)
            {
                var game=host.Game;
                var progress=new List<uint>();
                void Count(WorldView view)=>progress.Add(view.PathSamples);
                game.Presented+=Count;
                game.TraceStill(8);
                await Frame(game,"Reference");
                Require(game.PathSamples==8 && game.Statistics.LightingMode==LightingPath.PathTracing &&
                    progress.Count>=3 && progress[0]==1 && game.Statistics.Passes.IndirectMs==0 &&
                    !s.Dirty && p.State.Revision==stamp,"Did not accumulate a full-resolution Game reference");
                await game.SaveReference(Path.Combine(folder,"Reference.exr"));
                Require(game.PathSamples==8,"Saving an EXR advanced the reference");
                game.TraceStill(32);
                await Frame(game,"Extended");
                game.Presented-=Count;
                Require(game.PathSamples==32 && progress.Zip(progress.Skip(1)).All(pair=>
                    pair.Second>pair.First && pair.Second-pair.First<=4),
                    "Extending a still interrupted the progressive sequence");
                Console.WriteLine("Game samples per pixel "+string.Join(",",progress));
                int presentations=game.Presentations;
                Require(game.HasComparison && !game.Comparing,"Game comparison must be optional");
                Click(game.CompareStill);
                await Flush();
                var grip=game.Area.GetVisualDescendants().OfType<Border>()
                    .Single(c=>AutomationProperties.GetName(c)=="Still comparison divider");
                var mouse=new Mouse(grip,MouseButton.Left);
                double x=grip.Bounds.Width/2, y=grip.Bounds.Height/2;
                mouse.Down(new(x,y));
                mouse.Move(new(x-.08*game.Region().Width,y));
                mouse.Up(new(x-.08*game.Region().Width,y));
                Require(Math.Abs(game.Split-.42)<.001,"Dragging the comparison failed");
                KeyPress(grip,Key.Right);
                Require(Math.Abs(game.Split-.445)<.001,"Keyboard comparison failed");
                KeyPress(grip,Key.Left);
                await Frame(game,"Compare");
                await game.SaveReference(Path.Combine(folder,"Extended.exr"));
                string duplicate=Path.Combine(folder,"Référence 32.exr");
                await game.SaveReference(duplicate);
                Require(File.ReadAllBytes(duplicate).SequenceEqual(File.ReadAllBytes(Path.Combine(folder,"Extended.exr"))),
                    "Repeated EXR export changed the accumulated image");
                Require(game.Comparing && Math.Abs(game.Split-.42)<.001 && game.Presentations==presentations &&
                    File.ReadAllBytes(Path.Combine(folder,"Compare.screen.png"))
                    .SequenceEqual(File.ReadAllBytes(Path.Combine(folder,"Extended.screen.png"))),
                    "The comparison rendered another frame or contaminated the saved PNG");
                Click(game.CompareStill);
                Require(!game.Comparing && game.HasComparison,"Hiding the split lost the comparison");
                Click(game.CompareStill);
                game.TraceStill(512);
                await Until(()=>game.PathSamples>32 || game.Failed,"Missing first batch after extension",30);
                game.TraceStill(0);
                await Frame(game,"AfterTrace");
                var stalePath=Path.Combine(folder,"Stale.exr");
                bool rejected=false;
                try {await game.SaveReference(stalePath);}
                catch (InvalidOperationException) {rejected=true;}
                Require(rejected && !File.Exists(stalePath),"Exported a stale path-traced frame");
                Require(game.PathSamples==0 && !game.Comparing && !game.HasComparison &&
                    !game.Failed && host.Queue.Allocations==allocations &&
                    File.ReadAllBytes(Path.Combine(folder,"AfterTrace.screen.png"))
                    .SequenceEqual(File.ReadAllBytes(Path.Combine(folder,"High.screen.png"))),
                    "Cancelling a still recreated the viewport or lost the saved real-time frame");
                game.Configure(start with {Resolution=InputScale.Half,Statistics=true});
                await Frame(game,"ScaledInput");
                game.TraceStill(8);
                await Frame(game,"FullTrace");
                Require(game.PathSamples==8 && game.Statistics is {RasterWidth:1280,RasterHeight:720} &&
                    File.ReadAllBytes(Path.Combine(folder,"FullTrace.screen.png"))
                    .SequenceEqual(File.ReadAllBytes(Path.Combine(folder,"Reference.screen.png"))),
                    "The real-time scale reduced the resolution of the reference");
                game.TraceStill(0);
                await Frame(game,"ScaledAgain");
                Require(game.Statistics is {RasterWidth:640,RasterHeight:360} &&
                    File.ReadAllBytes(Path.Combine(folder,"ScaledAgain.screen.png"))
                    .SequenceEqual(File.ReadAllBytes(Path.Combine(folder,"Half.screen.png"))),
                    "The path tracer did not restore the real-time resolution");
                game.Configure(start with {Statistics=true});
                await Frame(game,"RestoredScale");
            }
            if (mode=="auto")
            {
                var before=host.Game.Statistics;
                host.Game.Configure(start with {PreferVolume=true,Statistics=true});
                await Frame(host.Game,"Volume");
                var quick=host.Game.Statistics;
                Console.WriteLine($"Volume lighting {quick.Lighting}, GPU {before.GpuMs:F2} -> {quick.GpuMs:F2} ms, " +
                    $"allocated {before.Allocated} -> {quick.Allocated}");
                Require(quick.LightingMode is LightingPath.RayVoxels or LightingPath.RasterVoxels &&
                    quick.Passes.GatherMs==0 && !host.Scene.Settings.PreferVolume &&
                    p.State.Revision==stamp && !s.Dirty,"Volume preference leaked or lost indirect light");
                Require(before.LightingMode!=LightingPath.RayCache ||
                    host.Game.CanPathTrace && quick.LightingMode==LightingPath.RayVoxels,
                    "Volume preview disabled tracing");
            }
            host.Game.Configure(start with {Raster=true,Statistics=true});
            await Frame(host.Game,"Raster");
            Require(!host.Game.CanPathTrace,"Offered a path trace with rays disabled");
            var raster=host.Game.Statistics;
            Require(!s.Dirty && p.State.Revision==stamp && host.Game.Settings.Raster && !host.Scene.Settings.Raster &&
                raster.LightingMode==LightingPath.RasterVoxels && raster.Passes.GatherMs==0,
                "Per-view raster mode did not select voxel lighting or modified the scene");
            host.Game.Configure(start);
            await Frame(host.Game,"Restored");
            Require(File.ReadAllBytes(Path.Combine(folder,"Restored.screen.png"))
                .SequenceEqual(File.ReadAllBytes(Path.Combine(folder,"High.screen.png"))),"Changing the lighting path lost the saved view");
            // Exercise a live resource change on the existing Game camera,
            // followed by a fresh host opening the same authored result.
            var beforeWeather=host.Queue.Allocations;
            Click(pane.Pages["Weather"]);
            await Flush();
            Click(pane.Presets["After rain"]);
            var wet=Read();
            Require(wet.SkyModel==SkyModel.Atmosphere && wet.Metering==MeterMode.Automatic && wet.CloudCoverage>0 &&
                wet.WindZ<0 && wet.FogDensity>0 && wet.Wetness>0 && wet.LocalExposure>0 && wet==pane.Value,
                "Incomplete atmospheric weather preset");
            await Frame(host.Game,"AfterRain");
            Console.WriteLine($"After rain worker {host.Game.LastDrawMs:F2} ms, total {host.Game.LastTotalMs:F2} ms");
            void Enter(string name,string text)
            {
                var field=pane.Root.GetVisualDescendants().OfType<TextBox>()
                    .Single(c=>AutomationProperties.GetName(c)==name);
                Require(field.IsEffectivelyVisible && field.Focus(),"Cannot edit "+name);
                field.Text=text;
                KeyPress(field,Key.Return);
            }
            Enter("Wetness","0");
            await Frame(host.Game,"DrySurfaces");
            Require(Read()==(wet with {Wetness=0}) && !File.ReadAllBytes(Path.Combine(folder,"DrySurfaces.screen.png"))
                .SequenceEqual(File.ReadAllBytes(Path.Combine(folder,"AfterRain.screen.png"))),
                "A wet surface produced the same image as dry material");
            host.Invoke("undo");
            await Frame(host.Game,"RainRestored");
            Require(Read()==wet && File.ReadAllBytes(Path.Combine(folder,"RainRestored.screen.png"))
                .SequenceEqual(File.ReadAllBytes(Path.Combine(folder,"AfterRain.screen.png"))),
                "Restoring scene wetness changed the shot");
            Enter("Base height","-0.05");
            Enter("Center m Z","-1.25");
            Enter("Fog color","#000000");
            Require(Read().FogBase==-.05f && Read().FogCenter.Z==-1.25f && Read().FogColor==default,
                "Fog bounds or absorptive color were clamped");
            host.Invoke("undo");
            Require(Read().FogColor==wet.FogColor,"Fog color undo");
            Click(pane.Pages["Camera"]);
            await Flush();
            Enter("Focus m","4");
            Enter("Radius mm","8");
            Enter("Shutter °","135");
            Enter("Bias EV","-0.35");
            var authored=Read();
            Require(authored.FocusDistance==4 && authored.ApertureRadius==.008f && authored.Shutter==.375f &&
                authored.Compensation==-.35f,"Camera units changed");
            await Frame(host.Game,"Camera");
            Console.WriteLine($"Camera worker {host.Game.LastDrawMs:F2} ms, total {host.Game.LastTotalMs:F2} ms");
            await Focus(host.Game,"Game");
            // Adaptation can lag the target while fog and indirect lighting
            // converge. Pin both limits to verify exactly what reached the GPU.
            const float clamp=10.75f;
            s.Edit((t,r)=>t.SetLighting(r,authored with {MinEV=clamp,MaxEV=clamp}));
            await Frame(host.Game,"MeterClamped");
            Require(host.Game.Histogram.Exposure==new CameraExposure(clamp,clamp,authored.Compensation,1),
                "Exposure readout did not follow a pinned automatic meter");
            host.Invoke("undo");
            await Frame(host.Game,"MeterRestored");
            Require(Read()==authored && host.Game.Histogram.Exposure.Ev100!=clamp,
                "Exposure readout did not follow undo");
            host.Game.Configure(start with {Quality=RenderQuality.Performance,Statistics=true});
            await Frame(host.Game,"WetPerformance");
            host.Game.Configure(start);
            await Frame(host.Game,"WetHigh");
            Require(host.Queue.Allocations==beforeWeather,"Editing weather or quality recreated the viewport");
            Require(File.ReadAllBytes(Path.Combine(folder,"Camera.screen.png"))
                .SequenceEqual(File.ReadAllBytes(Path.Combine(folder,"WetHigh.screen.png"))),"Weather changed on quality restore");
            string weatherPath=Path.Combine(output,"Weather.scene.json");
            await s.Save(weatherPath);
            Click(pane.Pages["Sun & sky"]);
            await Flush();
            Click(pane.Presets["Golden"]);
            Require(Read().SkyModel==SkyModel.Panorama && Read().FogDensity==0 &&
                Read().Metering==MeterMode.Manual,"Panorama preset left weather active");
            await Frame(host.Game,"DryAgain");
            await s.Open(weatherPath,discardAt:s.Tools.Status().Revision);
            Require(!s.Dirty && pane.Value==authored && Read()==authored,"Weather save and reopen");
            Click(pane.Pages["Weather"]);
            await Frame(host.Game,"Weather");
            Require(File.ReadAllBytes(Path.Combine(folder,"WetHigh.screen.png"))
                .SequenceEqual(File.ReadAllBytes(Path.Combine(folder,"Weather.screen.png"))),"Weather changed after reopening");
            if (mode=="auto" && host.Game.CanPathTrace)
            {
                await IsolateSources("Weather","Weather");
                host.Game.TraceStill(8);
                await Frame(host.Game,"ReferenceWeather");
                await host.Game.SaveReference(Path.Combine(folder,"ReferenceWeather.exr"));
                Require(host.Game.PathSamples==8 && Read()==authored && !s.Dirty,
                    "Tracing the weather preview changed camera settings");
                host.Game.SelectLightGroup(LightGroup.Sun);
                await Frame(host.Game,"ReferenceSun");
                Require(host.Game.PathSamples==8 && !host.Game.HasComparison &&
                    !File.ReadAllBytes(Path.Combine(folder,"ReferenceWeather.screen.png"))
                    .SequenceEqual(File.ReadAllBytes(Path.Combine(folder,"ReferenceSun.screen.png"))),
                    "Isolated tracing reused the combined image");
                Click(host.Game.RestoreLights);
                await Frame(host.Game,"ReferenceAll");
                Require(host.Game.PathSamples==8 && Read()==authored && !s.Dirty &&
                    File.ReadAllBytes(Path.Combine(folder,"ReferenceWeather.screen.png"))
                    .SequenceEqual(File.ReadAllBytes(Path.Combine(folder,"ReferenceAll.screen.png"))),
                    "Restoring sources failed to restart the path history");
                host.Game.TraceStill(0);
                await Frame(host.Game,"RestoredWeather");
            }
            await SpotlightAuthoring(host,output,defaults,Frame);
            Require(failures.Count==0,string.Join(", ",failures));
            Console.WriteLine("Passed Studio lighting, live preview, stale and cancelled gestures, history, save and Game view.");
        });
    }
}
