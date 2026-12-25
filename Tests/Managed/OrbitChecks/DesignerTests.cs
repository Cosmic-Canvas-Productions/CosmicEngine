using System.Diagnostics;
using System.Numerics;
using System.Text.Json;
using System.Xml.Linq;
using Avalonia;
using Vector=Avalonia.Vector;
using Avalonia.Controls;
using Avalonia.Input;
using Avalonia.VisualTree;
using Cosmic.Studio;
using Cosmic.Tools;
using Cosmic.UI;

namespace Cosmic.OrbitChecks;

internal static partial class Checks
{
    private static int DesignerTests(string repo,string output,string pass)
    {
        string game=Path.Combine(output,"Museum");
        void CheckProject()
        {
            var original=File.ReadAllBytes(Path.Combine(repo,"Samples","Starline","Game.csproj"));
            Require(File.ReadAllBytes(Path.Combine(game,"Game.csproj")).AsSpan().SequenceEqual(original),
                "The standard project file must survive creation, publication and reopening unchanged.");
        }
        string Example(string name)=>File.ReadAllText(Path.Combine(repo,"Templates","Inventory",name)).ReplaceLineEndings("\n");
        string behaviorSource=Example("Shop.cs");
        if (pass=="create")
        {
            if (Path.Exists(output)) throw new IOException("Use a new UI workspace.");
            Directory.CreateDirectory(output);
            GameWorkspace.NewStudioProject(game,"Museum",chartDensity:0);
        }
        CheckProject();
        string folder=Path.Combine(output,pass);
        bool tool=pass.StartsWith("tool",StringComparison.Ordinal);
        if (tool)
        {
            string path=Path.Combine(game,"Editor","InventoryTool.cs");
            string template=Path.Combine(repo,"Templates","Editor","InventoryTool.cs");
            if (!File.Exists(path)) File.Copy(template,path);
            Require(File.ReadAllText(path)==File.ReadAllText(template),"Unexpected editor code.");
        }
        string[] tools=tool ? ["--trust-editor-code"] : [];
        return Program.Launch(["--project",game,"--trust-project",..tools,"--raster","--cache",
            Path.Combine(repo,"out","Phase3","Cache"),"--check",folder,"--validation"],async host=>
        {
            var s=host.Session;
            var p=s.Project;
            var pane=host.Designer;
            var preview=pane.Preview;
            var files=s.Game!;
            var steps=new List<object>();
            string Stamp()=>s.Tools.Status().Revision;
            var timer=Stopwatch.StartNew();
            void Pass(string name,object value)
            {
                steps.Add(new{name,value,ms=timer.Elapsed.TotalMilliseconds});
                File.WriteAllText(Path.Combine(folder,"Steps.json"),JsonSerializer.Serialize(steps,Json));
                Console.WriteLine("Passed "+name);
            }
            async Task Frame(string name,bool pixel=false)
            {
                await Flush();
                if (pixel)
                {
                    await Until(()=>preview.Ready || preview.Error!=null,"Missing designer frame.");
                    Require(preview.Error==null,preview.Error ?? "Invalid preview.");
                    using var file=File.Create(Path.Combine(folder,name+".screen.png"));
                    preview.SaveImage(file);
                }
                StudioWindow.Capture(host.Shell,Path.Combine(folder,name+".png"));
            }
            void Shortcut(Key key)=>preview.Handles.RaiseEvent(new KeyEventArgs
            {RoutedEvent=InputElement.KeyDownEvent,Source=preview.Handles,Key=key,KeyModifiers=KeyModifiers.Control});
            var source=Path.Combine(game,"Assets","UI","Inventory.cui");
            var behavior=Path.Combine(game,"Scripts","Shop.cs");
            if (tool)
            {
                var service=host.Extensions;
                Require(service.Publications==1 && service.Tools.Count()==1,"Editor discovery "+service.Diagnostics);
                host.Workspaces.Switch("UI Design");
                const string key="extension.museum.inventory";
                host.Invoke(key);
                await Flush();
                var content=host.Dock.Panels.Single(row=>row.Id==key).Content;
                var panels=content.GetVisualDescendants().OfType<ComponentPanel>().ToArray();
                Require(panels.Length==2 && panels[1].Component.Count==20,"Missing desktop inventory.");
                var button=(Button)panels[0].Children[0];
                string? chosen=null;
                s.Feedback+=(m,_)=>chosen=m;
                button.RaiseEvent(new Avalonia.Interactivity.RoutedEventArgs(Button.ClickEvent));
                await Flush();
                var picker=host.OwnedWindows.OfType<Picker<AssetInfo>>().Single();
                Require(picker.Results.ItemCount>=6,"Expected materials in picker.");
                picker.Results.SelectedIndex=1;
                await Frame("Tool");
                StudioWindow.Capture((Control)picker.Content!,Path.Combine(folder,"AssetPicker.png"));
                KeyPress(picker.Results,Key.Return);
                await Flush();
                Require(chosen?.StartsWith("Material ")==true,"Selection did not reach extension.");
                Pass("Portable inventory in an editor tool with a Studio-only material picker",chosen!);
                return;
            }
            if (pass=="create")
            {
                host.Scene.SetCamera(new(new(2.4f,1.3f,4.2f),new(.6f,.2f,0),Vector3.UnitY,.84f));
                host.Invoke("scene.camera");
                host.Invoke("scene.light");
                s.Tools.CreateBatch(Stamp(),[
                    new("Solar globe",Local:EditService.Matrix(Matrix4x4.CreateScale(1.7f)),Components:new(new("3",["3"]),null,null)),
                    new("Inventory")]);
                s.Refresh();
            }
            host.Workspaces.Switch("UI Design");
            await Flush();
            Require(pane.Root.IsEffectivelyVisible && host.Dock.Find("designer")!=null,"UI Design layout missing.");
            var canvas=preview.Handles;
            var mouse=new Mouse(canvas,MouseButton.Left);
            if (pass.StartsWith("profile",StringComparison.Ordinal))
            {
                pane.Open("Inventory");
                var doc=pane.Document!.Live;
                var surface=new GameSurface(doc.Component);
                surface.Resize(1280,720,22);
                var drawing=new ScreenDrawing(p.Actions);
                double[] compose=new double[500];
                int labels=doc.Component.Index("sun.name");
                var normal=surface.Style(labels);
                var alternate=normal with {Text="Ruby",Ink=0xEEB348FF};
                int commands=0;
                long allocated=0;
                for (int batch=-100;batch<compose.Length;batch++)
                {
                    long bytes=GC.GetAllocatedBytesForCurrentThread();
                    long start=Stopwatch.GetTimestamp();
                    for (int i=0;i<64;i++)
                    {
                        surface.Set(labels,(i&1)==0 ? normal : alternate);
                        drawing.Update(surface,(ulong)i);
                        commands=drawing.Resolve(1920,1080);
                    }
                    double elapsed=Stopwatch.GetElapsedTime(start).TotalMilliseconds;
                    if (batch<0) continue;
                    allocated+=GC.GetAllocatedBytesForCurrentThread()-bytes;
                    compose[batch]=elapsed/64;
                }
                static object Stats(double[] input)
                {
                    var values=input.Order().ToArray();
                    return new{samples=values.Length,medianMs=values[values.Length/2],p99Ms=values[(int)Math.Ceiling(values.Length*.99)-1],maxMs=values[^1]};
                }
                Pass("CPU, change label, draw and resolve",new{allocated,commands,surface.LayoutPasses,drawing.TransferBytes,compose=Stats(compose)});
                preview.Profile=true;
                pane.Display(true,(1920,1080),"");
                var readings=new List<CanvasStatistics>();
                var complete=new TaskCompletionSource(TaskCreationOptions.RunContinuationsAsynchronously);
                void FrameReady()
                {
                    if (!preview.Ready) return;
                    readings.Add(preview.LastStats);
                    if (readings.Count==270) complete.TrySetResult();
                    else Avalonia.Threading.Dispatcher.UIThread.Post(()=>preview.Update(doc.Component,true,(1920,1080),"",(ulong)readings.Count));
                }
                preview.Presented+=FrameReady;
                try
                {
                    await Until(()=>complete.Task.IsCompleted || preview.Error!=null,"GPU timing failed.");
                    Require(preview.Error==null,preview.Error ?? "Unknown timing error.");
                }
                finally {preview.Presented-=FrameReady;}
                var warm=readings.Skip(30).ToArray();
                File.WriteAllText(Path.Combine(folder,"Timings.json"),JsonSerializer.Serialize(readings,Json));
                Pass("1080p inventory",new{cold=readings[0],last=warm[^1],overdrawBound=warm[^1].CoveredPixels/1920/1080,
                    cpu=Stats(warm.Select(q=>q.PrepareMs).ToArray()),gpu=Stats(warm.Select(q=>q.GpuMs).ToArray())});
                Require(allocated==0 && surface.LayoutPasses==1 && commands==52,"Unexpected warm frame cost.");
                Require(warm.All(q=>q.GpuMs>=0 && q.PrepareMs>0 && q.Instances>0 && q.MaskBytes==0 && q.Misses==warm[0].Misses),
                    "Missing timings or unstable cached inventory.");
                return;
            }
            if (pass=="create")
            {
                pane.Create("Badge",ScreenLibrary.Starter(false));
                pane.Add(Kind.Panel,new Point(92,88),"frame");
                await Flush();
                pane.Add(Kind.Label,new Point(132,117),"name");
                await Flush();
                var text=pane.Root.GetVisualDescendants().OfType<TextBox>().Single(x=>x.Name=="text");
                text.Text="Amber";
                await Flush();
                KeyPress(text,Key.Return);
                await Flush();
                var badge=pane.Document!;
                Require(badge.Live.Component.Style(2).Text=="Amber","Inspector did not change label.");
                pane.Change(d=>d.Template("frame","card"));
                pane.Select("screen");
                pane.Change(d=>d.Insert("screen",false,new XElement("Use",new XAttribute("id","copy"),new XAttribute("template","card"))));
                pane.Change(d=>d.Set("copy.name",false,("text","Moon")));
                pane.Change(d=>d.Set("copy.name",true,("text","Emerald")));
                Require(badge.Live.Component.Style(badge.Live.Component.Index("copy.name")).Text=="Moon","Template overwrote instance.");
                pane.Add(Kind.AssetPicker,name:"choose");
                try {badge.Live.Component.Cook("Badge.cui");throw new Exception("Leaked editor control.");}
                catch (InvalidDataException e) {Require(e.Message.Contains("Badge.cui") && e.Message.Contains("choose"),"No element in diagnostic.");}
                pane.Save();
                Pass("Blank layout, palette, inspector, reusable card and editor-only rejection",badge.Text.Length);

                pane.Create("Inventory",ScreenLibrary.Starter(true));
                var draft=pane.Document!;
                string original=File.ReadAllText(source);
                string updated=original.Replace("Instrument inventory","Museum inventory").Replace("<!-- One","<!-- Text editor · One");
                File.WriteAllText(source,updated);
                await Until(()=>draft.Text==updated,"External edit not reloaded.");
                await Flush();
                var backup=draft.LastGood;
                File.WriteAllText(source,updated.Replace("<Panel id=\"stone\"","<Execute id=\"stone\""));
                await Until(()=>draft.Error!=null,"Unknown markup accepted.");
                Require(draft.LastGood==backup && draft.Error!.Contains("Inventory.cui("),"Invalid edit replaced preview.");
                string error=draft.Error!;
                File.WriteAllText(source,updated);
                await Until(()=>draft.Error==null,"Valid edit not accepted.");
                await Flush();
                Pass("External update, invalid source location and last-good preview",error);
                int ix=draft.Live.Component.Index("sun.stone");
                var icon=preview.Region(ix).Area;
                var start=new Point(icon.X+18,icon.Y+18);
                string previous=Stamp();
                mouse.Down(start);
                mouse.Move(start+new Vector(7,4));
                mouse.Up(start+new Vector(7,4));
                Require(draft.Live.Component.Rule(ix).X==7 && draft.Live.Component.Rule(ix).Y==4,"Visual move did not apply.");
                Shortcut(Key.Z);
                Require(draft.Text==updated && Stamp()==previous,"Undo changed unrelated tokens or scene.");
                Shortcut(Key.Y);
                Require(draft.Live.Component.Rule(ix).X==7,"Redo failed.");
                await Flush();
                icon=preview.Region(ix).Area;
                var corner=new Point(icon.Right,icon.Bottom);
                mouse.Down(corner);
                mouse.Move(corner+new Vector(-7,-8));
                mouse.Up(corner+new Vector(-7,-8));
                Require(draft.Live.Component.Rule(ix).Width==41,"Handle resize failed.");
                pane.Undo(false);
                var undo=draft.Text;
                await Flush();
                mouse.Down(start);
                mouse.Move(start+new Vector(25,4));
                KeyPress(canvas,Key.Escape);
                mouse.Up(start+new Vector(25,4));
                Require(undo==draft.Text,"Cancel changed XML.");
                Shortcut(Key.S);
                Require(!draft.Dirty && File.ReadAllText(source).Contains("Text editor · One"),"Visual save changed a comment.");
                Pass("Visual drag, keyboard undo and redo, resize, cancel, document save",new{ix,icon});
                pane.Change(d=>d.Set("sun.name",false,("text","Sunfire")));
                string external=File.ReadAllText(source).Replace("Museum inventory","Outside revision");
                File.WriteAllText(source,external);
                await Until(()=>draft.Conflict!=null,"Conflict not shown.");
                try {pane.Save();throw new Exception("External file replaced.");}
                catch (IOException) {}
                Require(File.ReadAllText(source)==external && draft.Text.Contains("Sunfire"),"Conflict discarded a version.");
                await Frame("Conflict");
                pane.Resolve(draft.Conflict!,draft.Version,true);
                pane.Save();
                pane.SetPart(ScreenPart.Theme);
                pane.Editor.Text=Example("Inventory.ctheme");
                await Flush();
                await Until(()=>draft.Dirty,"Theme source not applied.");
                pane.Save();
                pane.SetPart(ScreenPart.Styles);
                pane.Editor.Text=Example("Inventory.cstyle");
                await Flush();
                await Until(()=>draft.Dirty,"Style source not applied.");
                pane.Save();
                pane.SetPart(ScreenPart.Layout);
                pane.Editor.Text=draft.Text.Replace("id=\"title\"","id=\"title\" style=\"titleStyle\"")
                    .Replace("</UI>","  <String target=\"title\" locale=\"el\" text=\"Συλλογή ορυκτών\" />\n</UI>");
                await Until(()=>draft.Dirty,"Layout source not applied.");
                Require(draft.Error==null,draft.Error ?? "Layout error.");
                await Frame("Source");
                pane.Save();
                pane.ShowCode(false);
                pane.Change(d=>d.Set("sun.name",true,("text","Stone"),("font","Medium")));
                pane.Change(d=>d.Set("inventory",false,("fill","#0C1928")));
                pane.Change(d=>d.Animate("moon.charge",AnimatedValue.Value,.3f,.9f,120,true,true));
                pane.Save();
                pane.Display(false,(1680,720),"el");
                pane.Select("sun.name");
                await Frame("Desktop");
                Require(draft.Live.Component.Style(draft.Live.Component.Index("sun.name")).Text=="Sunfire","Instance lost.");
                Pass("Conflict, three UTF-8 files, localization and animation",draft.Files.Fingerprint);
                try {await pane.Publish(true);throw new Exception("Missing action accepted.");}
                catch (InvalidDataException e) {Require(e.Message.Contains("sun.equip"),"Missing binding not diagnosed.");}
                await pane.Action(1,"Equip",["Key.Space","Pad.South"],Stamp());
                Require(files.Last?.Succeeded==true,s.CompilerOutput ?? "Action failed.");
                await pane.Publish(true);
                Require(files.Last?.Succeeded==true,s.CompilerOutput ?? "Screen publication failed.");
                await File.WriteAllTextAsync(behavior,behaviorSource);
                await s.Compile();
                Require(files.Last?.Succeeded==true,s.CompilerOutput ?? "Custom script build failed.");
                pane.InspectControl("Compass");
                await Frame("Factory");
                Require(preview.Source!.Id(0)=="north","Wrong programmatic component.");
                pane.Open("Inventory");
                await pane.Publish(true);
                Require(File.ReadAllText(behavior)==behaviorSource && !draft.Text.Contains("Purchased"),"Transient data or handwritten source was serialized.");
                s.Select(4);
                await pane.Attach(true);
                Require(p.Find(4).Scripts.Length==1,"Screen not attached.");
                host.Invoke("undo");
                Require(p.Find(4).Scripts.Length==0,"Cannot undo screen attachment.");
                host.Invoke("redo");
                await s.Save();
                Pass("Action validation, trusted C# factory, guarded republish and undoable attachment",p.Find(4).Scripts);
            }
            else pane.Open("Inventory");
            CheckProject();
            var current=pane.Document!;
            Require(current.Live.Component.Rule(current.Live.Component.Index("sun.stone")).X==7 &&
                current.Text.Contains("Museum inventory") && File.ReadAllText(behavior)==behaviorSource,"Edit did not survive reopen.");
            var script=p.Find(4).Scripts.Single();
            var draws=new List<double>();
            pane.Select("sun.name");
            foreach (int width in new[]{1280,1680})
            {
                pane.Display(true,(width,720),"");
                pane.Seek(0);
                await Frame("Native"+width,true);
                draws.Add(preview.LastDrawMs);
                pane.ToggleTest();
                KeyPress(canvas,Key.Tab);
                KeyPress(canvas,Key.Enter);
                Require(preview.Surface!.Next()==current.Live.Component.Index("sun.equip"),"Focus mismatch.");
                pane.ToggleTest();
            }
            pane.Display(true,(1280,720),"el");
            pane.Seek(60);
            await Frame("Greek",true);
            var stage=preview.Stage;
            var probe=new PaintProbe(stage);
            await Flush();
            var beforeSeek=await probe.Read(stage,new(stage.Bounds.Size));
            pane.Seek(0);
            await Until(()=>preview.Ready || preview.Error!=null,"Missing native animation frame.");
            Require(preview.Error==null,preview.Error ?? "Invalid animation frame.");
            await Flush();
            var shown=await probe.Read(stage,new(stage.Bounds.Size));
            stage.InvalidateVisual();
            var reference=await probe.Read(stage,new(stage.Bounds.Size));
            stage.Children.Remove(probe);
            int changed=PixelChanges(beforeSeek,reference),stale=PixelChanges(shown,reference);
            Require(changed>100 && stale==0,$"Native UI seek changed {changed} pixels and left {stale} stale.");
            Pass("Native projection and focus preview",new{draws,preview.Published,changed,stale});
            host.Dock.Show("game");
            s.Debugger.Begin(continuous:false);
            s.Refresh();
            await Until(()=>host.Game.Shown.Stamp==p.State.Revision || host.Game.Failed,"Missing game view.");
            Require(!host.Game.Failed && p.ReadUI(p.State.Revision)?.Buttons==2,"No game overlay.");
            var elements=new UiElement[128];
            p.ReadUIElements(p.State.Revision,1280,720,0,elements);
            int solar=Array.FindIndex(elements,e=>e.Text=="Sunfire");
            int lunar=Array.FindIndex(elements,e=>e.Text=="Moonstone");
            Require(solar>=0 && lunar>=0,"Missing the two initial card names");
            s.Tools.Step(Stamp(),1,taps:["Equip"]);
            s.Refresh();
            await Until(()=>host.Game.Shown.Stamp==p.State.Revision,"Paused game pending.");
            p.ReadUIElements(p.State.Revision,1280,720,0,elements);
            Require(elements[solar].Text=="Purchased" && elements[lunar].Text=="Moonstone" &&
                    p.Observe(p.State.Revision,4,script).Single(v=>v.Id==2).Integer==1,
                "The handwritten event did not update live data.");
            using (var stream=File.Create(Path.Combine(folder,"Play.png"))) host.Game.SaveImage(stream);
            var moon=elements.Single(e=>e.Element=="moon.equip");
            var tap=s.Tools.GameInterface(Stamp(),x:moon.Area.X+6,y:moon.Area.Y+6);
            Require(tap.Control?.Element=="moon.equip" && tap.Click!=null,"Lost the second card hit");
            s.Tools.Step(Stamp(),click:tap.Click);
            p.ReadUIElements(p.State.Revision,1280,720,0,elements);
            Require(elements[solar].Text=="Purchased" && elements[lunar].Text=="Purchased" &&
                    p.Observe(p.State.Revision,4,script).Single(v=>v.Id==2).Integer==2,
                "The second Equip control updated the wrong card.");
            s.PlayStop();
            Require(!File.ReadAllText(source).Contains("Purchased"),"Bound data leaked into layout.");
            Pass("Scripted game event and transient binding",script);
            if (pass=="create")
            {
                var old=File.ReadAllText(source);
                File.WriteAllText(source,old+" ");
                try
                {
                    await host.ExportTo(Path.Combine(output,"Rejected"),s.Token);
                    throw new Exception("Stale cooked content allowed.");
                }
                catch (InvalidDataException e) {Require(e.Message.Contains("Inventory.cui"),"Insufficient stale-source diagnostic.");}
                File.WriteAllText(source,old);
                Pass("Stale export refused",!Path.Exists(Path.Combine(output,"Rejected")));
            }
            else
            {
                var result=await host.ExportTo(Path.Combine(output,"Standalone"),s.Token);
                string[] paths=Directory.GetFiles(result.Directory,"*",SearchOption.AllDirectories);
                Require(!paths.Any(file=>file.Contains("Avalonia") || file.EndsWith(".cui") || file.Contains("Cosmic.Editor")),
                    "Editor files leaked into the player.");
                Pass("Export",result);
            }
        });
    }
}
