using System.Diagnostics;
using System.Numerics;
using System.Text.Json;
using Avalonia.Controls;
using Avalonia.Input;
using Avalonia.Interactivity;
using Avalonia.VisualTree;
using Cosmic.Studio;
using Cosmic.Studio.Motion;
using Cosmic.Tools;

namespace Cosmic.OrbitChecks;
internal static partial class Checks
{
    private static int TimelineTests(string repo,string output,string pass)
    {
        string game=Path.Combine(output,"Courier");
        if (pass=="create")
        {
            if (Path.Exists(output)) throw new IOException("Use a new character directory.");
            Directory.CreateDirectory(output);
            var request=CharacterImport.Parse(Path.Combine(repo,"out","Phase3","External","Mica.glb"),
                ["--size","32","--pose-slots","3"]);
            var import=GameWorkspace.FromCharacter(game,"Courier",request).GetAwaiter().GetResult();
            File.WriteAllText(Path.Combine(output,"Import.json"),JsonSerializer.Serialize(import.Character,Json));
        }
        string folder=Path.Combine(output,pass);
        return Program.Launch(["--project",game,"--trust-project","--raster","--cache",
            Path.Combine(output,"Cache"),"--profile",Path.Combine(output,"Profile"),"--check",folder,"--validation"],async host=>
        {
            var s=host.Session;
            var p=s.Project;
            var pane=host.Timeline;
            var book=new TakeLibrary(s);
            var steps=new List<object>();
            string Stamp()=>s.Tools.Status().Revision;
            var timer=Stopwatch.StartNew();
            void Pass(string name,object value)
            {
                steps.Add(new{name,value,ms=timer.Elapsed.TotalMilliseconds});
                File.WriteAllText(Path.Combine(folder,"Steps.json"),JsonSerializer.Serialize(steps,Json));
                Console.WriteLine("Passed "+name);
            }
            async Task Frame(string name,bool audition=true)
            {
                await Until(()=>host.Scene.Failed || host.Scene.Displayed==host.Scene.CameraVersion &&
                    host.Scene.Shown.Stamp==p.State.Revision,"Stale animation frame.");
                await Flush();
                Require(!host.Scene.Failed && (host.Scene.DisplayedPose!=null)==audition,"Invalid viewport pose at "+name);
                StudioWindow.Capture(host.Shell,Path.Combine(folder,name+".png"));
                using var image=File.Create(Path.Combine(folder,name+".screen.png"));
                host.Scene.SaveImage(image);
            }
            Require(p.Character is {Joints:19} rig && rig.Clips.Select(x=>x.Name).SequenceEqual(["Idle","Walk","Wave"]),
                "Missing Mica animations.");
            Require(s.ActiveCode!=null,"Missing startup script. "+s.CompilerOutput);
            s.Select(1);
            host.Invoke("timeline");
            await Flush();
            if (pass=="create")
            {
                s.Tools.SetScriptFields(Stamp(),"1","47001",[new(2,Integer:34)]);
                s.Refresh();
                s.Select(1);
                var revision=p.State.Revision;
                var rest=p.Find(1).Local;
                pane.Target(1);
                pane.Change(pane.Value with
                {
                    Name="Platform greeting",Duration=420,
                    States=[new(0,0,0,0,true),new(60,1,0,24,true),new(180,2,0,36,false),new(380,-1,0,28,false)],
                    Roots=[new(0,Vector3.Zero,Vector3.Zero,Vector3.One,Ease.Smooth),
                        new(60,Vector3.Zero,Vector3.Zero,Vector3.One,Ease.Linear),
                        new(180,new(.15f,0,.24f),new(0,12,0),Vector3.One,Ease.Smooth),
                        new(420,Vector3.Zero,Vector3.Zero,Vector3.One,Ease.Linear)],
                    Events=[new(94,"Heel")]
                });
                var original=pane.Value;
                try {pane.Change(original with {States=[new(0,0,0,0,true),new(5,1,0,21,true),new(20,0,0,0,true)]});
                    throw new Exception("Overlapping blend accepted.");}
                catch (InvalidDataException) {}
                await Frame("Start");
                var start=host.Scene.DisplayedPose!;
                var canvas=pane.Canvas;
                var mouse=new Mouse(canvas,MouseButton.Left);
                mouse.Down(canvas.Position(Track.Events,94));
                mouse.Move(canvas.Position(Track.Events,108));
                mouse.Up(canvas.Position(Track.Events,108));
                Require(pane.Value.Events[0].Tick==108,"The marker did not move to tick 108.");
                pane.Undo(false);
                Require(pane.Value==original,"Marker drag did not undo as one edit.");
                pane.Undo(true);
                pane.Select(Track.Events);
                pane.Seek(223);
                KeyPress(canvas,Key.Enter);
                await Until(()=>pane.Editor!=null,"No key dialog.");
                await Flush();
                var dialog=pane.Editor!;
                var input=dialog.GetVisualDescendants().OfType<TextBox>().Last();
                input.Text="Hello\nWave";
                dialog.GetVisualDescendants().OfType<Button>().Single(x=>x.Content as string=="Apply")
                    .RaiseEvent(new RoutedEventArgs(Button.ClickEvent));
                await Until(()=>pane.Editor==null,"The key dialog stayed open.");
                Require(pane.Value.Events.Length==3 && pane.Value.Events[1].Tick==pane.Value.Events[2].Tick,
                    "The simultaneous events were not committed.");
                pane.Seek(198);
                await Frame("Fade");
                var mid=host.Scene.DisplayedPose!;
                Require(start.Points.Length==19 && mid.Points.Length==19 && mid.Clip!.Value.Weight==.5f &&
                    Vector3.Distance(start.Points[11],mid.Points[11])>.02f &&
                    p.State.Revision==revision && p.Find(1).Local==rest && !p.State.Playing,
                    "Scrubbing mutated the edit scene or failed to sample a blend.");
                var scene=host.Scene;
                var area=scene.Region();
                var plane=new CameraPlane(scene.Shown.Camera,new((float)area.Center.X,(float)area.Center.Y),
                    (float)area.Height,scene.Settings.Parallel,(float)area.Width);
                SurfaceHit skin=default;
                foreach (var joint in mid.Points.Where(plane.InRange))
                {
                    var target=plane.Project(joint);
                    var uv=scene.UV(new(target.X,target.Y));
                    if (!(uv.X>=0 && uv.Y>=0 && uv.X<1 && uv.Y<1)) continue;
                    skin=await scene.Probe(uv,true);
                    if (skin.Object==1) break;
                }
                Require(skin.Object==1 && skin.Point.HasVertex!=0 &&
                    Vector3.Distance(skin.Point.Vertex,skin.Point.World)<.5f,"Missing or unposed nearest character vertex.");
                Pass("Deformed character nearest vertex",skin);
                int displays=host.Queue.Allocations;
                s.Select(0);
                await Frame("Deselected");
                Require(host.Scene.DisplayedPose is {Root.Object:1} pinned && pinned.Clip==mid.Clip &&
                    pinned.Root.Local==mid.Root.Local && pane.Actor==1 && p.State.Selection==0,
                    "Changing selection detached the timeline target.");
                pane.Change(pane.Value with {States=[]});
                await Frame("RootOnly");
                Require(host.Scene.DisplayedPose is {Root.Object:1,Clip:null} root && root.Root.Local==mid.Root.Local,
                    "A root-only take needs no selected handle or bone sample.");
                pane.Undo(false);
                s.Select(1);
                pane.Seek(236);
                await Frame("Wave");
                Require(host.Queue.Allocations==displays && p.Find(1).Local==rest && !p.State.Playing,
                    "Selection rebuilt the display or committed the preview.");
                Pass("Kept the timeline target through deselection, root motion and reselection",new{displays});
                Require(!File.ReadAllBytes(Path.Combine(folder,"Fade.screen.png")).SequenceEqual(
                    File.ReadAllBytes(Path.Combine(folder,"Wave.screen.png"))),"GPU frames were identical.");
                using var sampler=new SkeletonSampler(p);
                var character=p.Character!;
                int selected=Enumerable.Range(0,sampler.Names.Length).First(i=>
                    sampler.Parents[i]>=0 && !character.Bones[sampler.Node(i)].MatrixOnly);
                int node=sampler.Node(selected);
                var before=host.Scene.DisplayedPose!.Points[selected];
                pane.SelectJoint(selected);
                pane.Edit();
                await Until(()=>pane.Editor!=null,"Missing joint dialog.");
                await Flush();
                var editor=pane.Editor!;
                var x=editor.GetVisualDescendants().OfType<TextBox>().ElementAt(1);
                var locale=System.Globalization.CultureInfo.InvariantCulture;
                x.Text=(float.Parse(x.Text!,locale)+.05f).ToString("R",locale);
                editor.GetVisualDescendants().OfType<Button>().Single(b=>b.Content as string=="Apply")
                    .RaiseEvent(new RoutedEventArgs(Button.ClickEvent));
                await Until(()=>pane.Editor==null,"The joint key was rejected.");
                await Frame("Joint");
                Require(pane.JointKeys is [{Tick:0},{Tick:236}] && pane.Value.Pose?.Channels.Length==1 &&
                    Vector3.Distance(before,host.Scene.DisplayedPose!.Points[selected])>.0001f,"The joint key missed the rendered skeleton.");
                var keyed=pane.Value;
                pane.Move(236,248);
                Require(pane.JointKeys[1].Tick==248,"Cannot retime joint.");
                pane.Undo(false);
                Require(pane.Value==keyed,"Joint retime did not undo.");
                try
                {
                    pane.Change(keyed with { Pose=keyed.Pose! with {Skeleton=new string('x',64)} });
                    throw new Exception("Retargeted keyed joints by array position alone.");
                }
                catch (InvalidDataException) {}
                foreach (var pitch in new[]{-1.5707963f,-.5f,.5f,1.5707963f})
                {
                    var q=Quaternion.CreateFromYawPitchRoll(.65f,pitch,-.2f);
                    var angles=TimelinePane.Angles(q)*(MathF.PI/180);
                    Require(MathF.Abs(Quaternion.Dot(q,Quaternion.CreateFromYawPitchRoll(angles.Y,angles.X,angles.Z)))>.99999f,
                        "Joint editor rotation changed at a pole.");
                }
                Pass("Joint keys matched scrubbing, retiming, undo and skeleton identity",new{selected,node});
                var timings=new double[500];
                for(int i=0;i<timings.Length;i++)
                {
                    long startTime=Stopwatch.GetTimestamp();
                    sampler.Sample(pane.Value.Cursor(i%421),Matrix4x4.Identity);
                    timings[i]=Stopwatch.GetElapsedTime(startTime).TotalMicroseconds;
                }
                Array.Sort(timings);
                Pass("Pose audition, bone projection, fade, key drag, undo and event dialog",new{
                    mid.Clip,revision,medianUs=timings[249],p99Us=timings[494],maxUs=timings[^1]});
                try {await pane.Publish();}
                catch (Exception ex) {throw new Exception(s.CompilerOutput,ex);}
                Require(p.Find(1).Scripts.SequenceEqual([47001ul]),"Publication silently changed components.");
                var review=book.Review(1,pane.Saved!,Stamp());
                Require(review.Remove.SequenceEqual([47001ul]),"Controller review omitted the prior script.");
                await pane.Attach(true);
                Require(p.Find(1).Scripts.SequenceEqual([pane.Value.Script]),"Animation controller was not attached.");
                host.Invoke("undo");
                Require(p.Find(1).Scripts.SequenceEqual([47001ul]) && p.GetScriptFields(1,47001).Single().Integer==34,
                    "Replacing an animator lost its settings on Undo.");
                host.Invoke("redo");
                await s.Save();
                Pass("Guarded timeline save, script build, reviewed swap and undo",new{pane.Saved!.Source,pane.Saved.Asset,s.ActiveCode});
            }
            else
            {
                await pane.Open(book.List(s.Token).Single().Value);
                Require(pane.Value.Events.Length==3 && pane.Value.Pose?.Channels.Length==1 &&
                    p.Find(1).Scripts.SequenceEqual([pane.Value.Script]),
                    "Lost timeline revision on reopen.");
                pane.Seek(198);
                await Frame("Reload");
                Pass("Reopened the authored take",new{pane.Value.Script,pane.Value.Name});
            }
            var take=pane.Value;
            var basis=p.Find(1).Local;
            s.Debugger.Begin(continuous:false,reference:true);
            for (int i=0;i<=440;i++)
            {
                if (i>0) s.Tools.Step(Stamp());
                var state=p.State;
                Require(state.GameTick==(ulong)i,"Unexpected fixed clock.");
                Require(p.TryReadAnimation(state.Revision,1,out var playing) &&
                    playing.Animation==take.Cursor(Math.Min(i,420)),
                    $"Tick {i} expected {take.Cursor(Math.Min(i,420))}, received {playing.Animation}.");
                Require(p.Find(1).Local==take.Root(Math.Min(i,420),basis),"Root motion mismatch at "+i);
                var observed=p.Observe(state.Revision,1,take.Script);
                Require(observed[0].Integer==Math.Min(i,420) && observed[1].Integer==(i<108 ? 0 : i<223 ? 1 : 3),
                    "Timeline observation mismatch at "+i);
                if (i==198) {s.Refresh();await Frame("Play",false);}
            }
            var events=s.Tools.Logs(limit:32).Records.Select(log=>log.Message).Where(x=>x is "Heel" or "Hello" or "Wave").ToArray();
            Require(events.SequenceEqual(["Heel","Hello","Wave"]),"Marker dispatch mismatch.");
            s.PlayStop();
            Require(p.Find(1).Local==basis,"Animated root leaked past Stop.");
            Pass("All 441 Play samples matched scrubbed clips, fades, root and observed state",new{events});
            if (pass=="create")
            {
                var old=pane.Saved!;
                var revised=book.Publish(old.Take with {Name="Platform wave"},old,Stamp(),s.Token);
                try {book.Publish(old.Take,old,Stamp(),s.Token);throw new Exception("Stale take accepted.");}
                catch (IOException ex) when (ex.Message.Contains("changed")) {}
                Pass("Stale authoring revision refused",new{revised.Digest});
            }
            else Pass("Standalone animated character",await ExportComparison(host,output,pass));
        });
    }
}
