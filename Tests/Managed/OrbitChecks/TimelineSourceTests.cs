using System.Numerics;
using System.Security.Cryptography;
using System.Text.Json;
using System.Text.Json.Nodes;
using Avalonia;
using Avalonia.Controls;
using Avalonia.Input;
using Avalonia.VisualTree;
using Cosmic.Studio.Motion;
using Cosmic.Studio;
using Cosmic.TestAssets;
using Cosmic.Tools;

namespace Cosmic.OrbitChecks;

internal static partial class Checks
{
    private static class TimelineSourceTests
    {
        private static string NewFolder(string output)
        {
            if (Path.Exists(output)) throw new IOException("Choose a new test directory.");
            return Directory.CreateDirectory(output).FullName;
        }

        internal static int Run(string output)
        {
            NewFolder(output);
            string At(string name)=>Path.Combine(output,name);
            var game=GameStarter.Find("empty").Create(At("Project"),"Independent timelines",default).GetAwaiter().GetResult();
            using var scripts=new ScriptSource(game.AssemblyPath,deferred:true);
            using var p=scripts.Open(game.Scene,null,game.Assets,game.Id,game.Cache);
            var tools=new SceneTools(p,game.Saves,null,p.Actions,null,scripts);
            string Stamp()=>tools.Status().Revision;
            CharacterInfo Import(string name,string path)
            {
                using var draft=game.PrepareModel(tools,Stamp(),name,new(path,0)).GetAwaiter().GetResult();
                draft.Accept(draft.Review.Digest).GetAwaiter().GetResult();
                return p.Character ?? throw new Exception("No animation directory after import.");
            }
            static void Reject(Action change,string issue)
            {
                try {change();}
                catch (Exception ex) when (ex is InvalidDataException or InvalidOperationException) { return; }
                throw new Exception(issue);
            }
            static BoneTracks Keys(string skeleton,int node)=>new(skeleton,
                [new(node,[new(0,new(new Vector3(16,1,0),Quaternion.Identity,Vector3.One),Ease.Linear)])]);
            static Take RoundTrip(Take take)=>JsonSerializer.Deserialize<Take>(
                JsonSerializer.Serialize(take,Take.Format),Take.Format)!;
            var plain=Take.New("Platform",null);
            plain.Validate(null);
            var first=Import("First",CharacterFixture.Write(At("Source")));
            var saved=Take.New("Solo",first) with {Pose=Keys(first.Sources[0].SkeletonDigest,0)};
            saved.Validate(first);
            var legacy=saved with {SourceMesh=0};
            string json=JsonSerializer.Serialize(legacy,Take.Format);
            Require(!json.Contains("SourceMesh") && saved.SourceMesh==first.Mesh,"Legacy timeline JSON changed.");
            var combined=Import("Second",CharacterFixture.Write(At("Second")));
            var a=combined.Sources[0];
            var b=combined.Sources[1];
            ulong left=combined.Parts[a.FirstPart].Mesh,right=combined.Parts[b.FirstPart].Mesh;
            Require(a.Clips==3 && b.Clips==3 && a.SkeletonDigest==b.SkeletonDigest,"Expected identical source skeletons.");
            plain.Validate(combined);
            foreach (var original in new[]{saved,legacy,legacy with {States=[new(0,-1,0,0,false)]}})
            {
                var old=RoundTrip(original);
                old.Validate(combined);
                Require(old.Match(combined,left)==a,"A saved take lost its actor after a second import.");
                Reject(()=>old.Match(combined,right),"Identical skeletons were treated as the same model.");
            }
            Require(Take.New("Untargeted",combined).States is [{Clip:-1}],"An untargeted draft guessed a model.");
            var second=Take.New("Second actor",combined,right);
            Require(second.States is [{Clip:3}] && second.SourceMesh==right && second.Match(combined,right)==b,
                "The second actor defaulted to the first model.");
            Require((second with {SourceMesh=0}).BindForPublish(combined,null,0).SourceMesh==right &&
                legacy.BindForPublish(combined,legacy,left).SourceMesh==0,
                "Source inference changed legacy controller compatibility.");
            Reject(()=>second.BindForPublish(combined,saved,right),"Retargeted an existing controller while publishing.");
            var unbound=Take.New("Untargeted",combined);
            Reject(()=>unbound.BindForPublish(combined,null,0),"Published a new ambiguous animation without a target.");
            Require(unbound.BindForPublish(combined,null,right).SourceMesh==right,"An unbound rest state lost its target.");
            var keyed=RoundTrip(second with {Pose=Keys(b.SkeletonDigest,b.FirstNode)});
            keyed.Validate(combined);
            (keyed with {SourceMesh=0}).Validate(combined);
            Reject(()=>(saved with {States=[new(0,a.FirstClip,0,0,true),new(60,b.FirstClip,0,0,true)]}).Validate(combined),
                "Cross-model clip transition was accepted.");
            Reject(()=>(second with {SourceMesh=ulong.MaxValue}).Validate(combined),"Missing source was accepted.");
            Reject(()=>(second with {Pose=Keys(a.SkeletonDigest,a.FirstNode)}).Validate(combined),"Another model's joint was accepted.");
            Reject(()=>(second with {Pose=Keys(b.SkeletonDigest,b.FirstNode-1)}).Validate(combined),"The synthetic scene root was editable.");
            Reject(()=>(second with {Pose=Keys(new string('F',64),b.FirstNode)}).Validate(combined),"Changed skeleton was accepted.");
            var rest=second with {States=[new(0,-1,0,0,false)]};
            Reject(()=>rest.Match(combined,left),"A rest-only take lost its source.");
            Require(TakeLibrary.Schedule(rest)!=TakeLibrary.Schedule(rest with {SourceMesh=left}),
                "A saved rest pose could be restored on a different model.");
            var page=AnimationQuery.Read(p,_=>true,Stamp(),Stamp(),null,0,32,0);
            Require(page.Parts.Length==2 && page.Parts[0].Source==a && page.Parts[1].Source==b,
                "Inspection did not identify which clips belong to each model.");
            using (var sampler=new SkeletonSampler(p,b))
            {
                Require(sampler.Names.Length==2 && Enumerable.Range(0,2).All(i=>b.ContainsNode(sampler.Node(i))),
                    "Skeleton picker exposed another model's joints.");
                var basePose=sampler.Sample(second.Cursor(0),Matrix4x4.Identity);
                var posed=sampler.Sample(keyed.Cursor(60),Matrix4x4.Identity);
                Require(Vector3.Distance(basePose[0],posed[0])>.2f,"A source-specific pose did not move the selected model.");
            }
            var clipsOnly=Import("Ensemble",CharacterFixture.Ensemble(At("Ensemble")));
            var c=clipsOnly.Sources[2];
            ulong child=clipsOnly.Parts.Skip(c.FirstPart).First(part=>part.ParentMesh!=0).Mesh;
            var attached=Take.New("Attachment",clipsOnly,child);
            Require(attached.SourceMesh==clipsOnly.Parts[c.FirstPart].Mesh && attached.Match(clipsOnly,child)==c &&
                attached.States.Single().Clip==c.FirstClip,"An attached mesh was not associated with its model.");
            var still=CharacterFixture.Write(At("Still"));
            var data=JsonNode.Parse(File.ReadAllText(still))!.AsObject();
            data.Remove("animations");
            File.WriteAllText(still,data.ToJsonString());
            var final=Import("Still",still);
            var last=final.Sources[^1];
            var staticSkin=Take.New("Static skin",final,final.Parts[last.FirstPart].Mesh);
            Require(last.Clips==0 && staticSkin.States is [{Clip:-1,Loop:false}],"A rig with no clips borrowed another clip.");
            staticSkin.Validate(final);
            keyed.Validate(final);
            legacy.Validate(final);
            Console.WriteLine("Passed timeline source, legacy, pose, attachment and static skin checks.");

            // Exercise the real generator and direct script assignment as well
            // as the editor's normal attachment review.
            var bytes=JsonSerializer.SerializeToUtf8Bytes(keyed,Take.Format);
            string hash=Convert.ToHexString(SHA256.HashData(bytes));
            string asset=Path.Combine(game.Root,TimelineCode.PathTo(keyed.Id,hash));
            Directory.CreateDirectory(Path.GetDirectoryName(asset)!);
            File.WriteAllBytes(asset,bytes);
            string code=TakeLibrary.Code(keyed,hash);
            game.Generate(keyed.Type,null,code,default,()=>{});
            game.VerifyTimelines(final,default);
            var build=game.Start(tools).GetAwaiter().GetResult();
            Require(build.Succeeded,build.Issue+" "+build.Output);
            ulong Place(uint index,ulong mesh)
            {
                var instances=tools.PlaceModel(game,Stamp(),index,p.ModelAt(index).Id,[new()],default)
                    .GetAwaiter().GetResult().Instances;
                return Enumerable.Range(0,checked((int)instances.Stride)).Select(i=>instances.FirstId+(ulong)i)
                    .Single(id=>p.Find(id).Mesh?.Asset==mesh);
            }
            ulong other=Place(0,left),actor=Place(1,right);
            tools.Scripts(Stamp(),actor.ToString(),[keyed.Script.ToString()]);
            p.Play(p.State.Revision);
            p.Advance(p.State.Revision,15);
            Require(p.TryReadAnimation(p.State.Revision,actor,out var sample) && sample.Animation==keyed.Cursor(15),
                "Generated playback did not keep the chosen model.");
            p.Stop(p.State.Revision);
            tools.Scripts(Stamp(),other.ToString(),[keyed.Script.ToString()]);
            try {p.Play(p.State.Revision);throw new Exception("Assigned the controller to an unrelated mesh.");}
            catch (Exception ex) when (!p.State.Playing && ex.ToString().Contains("different animated model")) {}
            Console.WriteLine("Passed generated timeline playback and wrong-model attachment checks.");
            return 0;
        }

        internal static int Editor(string output)
        {
            NewFolder(output);
            string At(string name)=>Path.Combine(output,name);
            var project=GameStarter.Find("empty").Create(At("Project"),"Animated models in Studio",default)
                .GetAwaiter().GetResult();
            var first=CharacterFixture.Write(At("Source"));
            var second=At("Other actor.glb");
            AnimatedBinary(first,second,-.75f);
            return Program.Launch(["--project",project.Root,"--trust-project","--raster","--validation","--cache",
                At("Cache"),"--profile",At("Profile"),"--check",At("Evidence")],async host=>
            {
                var s=host.Session;
                var p=s.Project;
                var pane=host.Timeline;
                var scene=host.Scene;
                var book=new TakeLibrary(s);
                string Stamp()=>s.Tools.Status().Revision;
                string Issues()=>string.Join('\n',s.Activity.Entries().Where(row=>row.State==ActivityState.Failed)
                    .Select(row=>row.Title+" · "+row.Detail));
                async Task Frame()
                {
                    await Until(()=>scene.Failed || scene.Loaded && scene.Displayed==scene.CameraVersion &&
                        scene.Shown.Stamp==p.State.Revision,"The timeline did not render.",120);
                    await Flush();
                    Require(!scene.Failed && scene.Shown.Errors==0,"Invalid timeline rendering. "+Issues());
                }
                async Task<(ulong Root,AnimationTarget Target)> Drop(string path)
                {
                    // Attaching the previous controller advances the scene
                    // revision. A drop uses a pick from the new scene frame.
                    await Frame();
                    await Until(()=>host.ProjectPane.CanImport && scene.Displayed==scene.CameraVersion &&
                        scene.Shown.Stamp==p.State.Revision,"Scene is not ready to place the next model.");
                    uint index=p.Library.Models;
                    var area=scene.Region();
                    await DropFiles(host,scene.Area,new Point(area.Left+(index==0 ? .4 : .65)*area.Width,area.Top+.5*area.Height),
                        DragDropEffects.Copy,path);
                    await Until(()=>!host.ProjectPane.Importing && (p.Library.Models>index || Issues()!=""),
                        "Missing model after drop.",90);
                    Require(p.Library.Models==index+1 && !host.ProjectPane.Reviewing,"Model drop failed. "+Issues());
                    var root=s.Selection.Single();
                    var target=s.AnimatedBranch(root,topLevelOnly:true).Single();
                    await Frame();
                    return (root,target);
                }
                static void Click(Control root,string title)=>PressButton(root.GetVisualDescendants().OfType<Button>()
                    .Single(button=>button.Content as string==title));
                async Task<Window> Edit(Track track)
                {
                    pane.Select(track);
                    pane.Edit();
                    await Until(()=>pane.Editor!=null,"Missing "+track+" key editor.");
                    await Flush();
                    return pane.Editor!;
                }
                async Task Apply(Window dialog)
                {
                    Click(dialog,"Apply");
                    await Until(()=>pane.Editor==null,"The key editor rejected the edit.");
                    await Frame();
                }
                async Task Joint(AnimationTarget target)
                {
                    pane.Seek(0);
                    await Frame();
                    var pose=scene.DisplayedPose;
                    Require(pose!=null && pose.Root.Object==target.Actor && pose.Points.Length==2 &&
                        pose.Parents.Length==2,"The skeleton overlay includes another model's joints.");
                    pane.SelectJoint(0);
                    var editor=await Edit(Track.Joint);
                    var x=editor.GetVisualDescendants().OfType<TextBox>().ElementAt(1);
                    var locale=System.Globalization.CultureInfo.InvariantCulture;
                    x.Text=(float.Parse(x.Text!,locale)+.25f).ToString("R",locale);
                    await Apply(editor);
                    Require(pane.Value.Pose is {} keys && keys.Skeleton==target.Source.SkeletonDigest &&
                        keys.Channels.Length==1 && target.Source.ContainsNode(keys.Channels[0].Node) &&
                        Vector3.Distance(pose!.Points[0],scene.DisplayedPose!.Points[0])>.2f,
                        "The edited joint did not move on the chosen skeleton.");
                }
                async Task<SavedTake> Attach(AnimationTarget target)
                {
                    try {await pane.Publish();}
                    catch (Exception ex) {throw new Exception(s.CompilerOutput,ex);}
                    await pane.Attach(true);
                    Require(p.Find(target.Actor).Scripts.Contains(pane.Value.Script),"The actor did not receive its controller.");
                    return pane.Saved!;
                }
                await Frame();
                host.Invoke("timeline");
                await Flush();
                Require(!pane.Value.Skinned && p.Character==null,"The timeline should start without a rig.");
                var a=await Drop(first);
                host.Invoke("timeline");
                await Flush();
                pane.Target(a.Root);
                Require(pane.Actor==a.Target.Actor && pane.Value.States is [{Clip:0}] && !pane.Dirty,
                    "An initial static timeline did not adopt the first animated model.");
                await Joint(a.Target);
                var solo=await Attach(a.Target);
                Console.WriteLine("Passed first import, edit and attachment in a static project.");
                var b=await Drop(second);
                host.Invoke("timeline");
                await Flush();
                Require(b.Target.Source.FirstClip==3 && b.Target.Source.SkeletonDigest==a.Target.Source.SkeletonDigest,
                    "The second test model did not share the skeleton.");
                try {pane.Target(b.Root);throw new Exception("Retargeted the saved take to another model.");}
                catch (InvalidOperationException failure) when (failure.Message.Contains("animated model")) {}
                try {book.Review(b.Target.Actor,solo,Stamp());throw new Exception("A wrong-model attachment passed review.");}
                catch (InvalidOperationException failure) when (failure.Message.Contains("animated model")) {}
                await pane.Open(solo.Take.Id);
                Require(pane.Actor==0 && pane.Value.Pose?.Skeleton==a.Target.Source.SkeletonDigest,
                    "Opening with another model selected lost the original take or attached it to the wrong actor.");
                pane.Target(a.Root);
                await Frame();
                Require(scene.DisplayedPose is {Points.Length:2} original && original.Root.Object==a.Target.Actor,
                    "The first model's pose did not survive the second import.");
                s.Select(b.Root);
                Click(pane.Root,"New");
                await Until(()=>host.OwnedWindows.Any(w=>w.Title=="New timeline"),"Missing new timeline prompt.");
                await Flush();
                var prompt=host.OwnedWindows.Single(w=>w.Title=="New timeline");
                prompt.GetVisualDescendants().OfType<TextBox>().Single().Text="Other actor";
                Click(prompt,"Create");
                await Until(()=>pane.Value.Name=="Other actor","Failed to create a model-specific take.");
                Require(pane.Actor==b.Target.Actor && pane.Value.States is [{Clip:3}] && !pane.Dirty,
                    "A new timeline used the first model's clip.");
                var clipEditor=await Edit(Track.Clips);
                var choices=clipEditor.GetVisualDescendants().OfType<ComboBox>().Single();
                Require(choices.Items.Count==4 && choices.SelectedIndex==1 && choices.Items[1]!.ToString()!.StartsWith("3 "),
                    "The clip picker did not scope the selected source.");
                choices.SelectedIndex=2;
                await Apply(clipEditor);
                Require(pane.Value.States is [{Clip:4}],"The filtered clip picker wrote a local index.");
                pane.Undo(false);
                Require(pane.Value.States is [{Clip:3}],"Clip edit undo lost the model binding.");
                pane.Undo(true);
                await Joint(b.Target);
                var duet=await Attach(b.Target);
                await s.Save();
                s.Debugger.Begin(continuous:false,reference:true);
                for (int tick=0;tick<=24;++tick)
                {
                    if (tick!=0) s.Tools.Step(Stamp());
                    foreach (var (target,take) in new[]{(a.Target,solo.Take),(b.Target,duet.Take)})
                        Require(p.TryReadAnimation(p.State.Revision,target.Actor,out var active) &&
                            active.Animation==take.Cursor(tick),"Runtime and preview clips diverged at "+tick);
                }
                s.PlayStop();
                s.Select(a.Root);
                scene.FrameSelected();
                await pane.Open(solo.Take.Id);
                await Frame();
                Require(pane.Actor==a.Target.Actor && scene.DisplayedPose is {Points.Length:2},
                    "Reopening an earlier take used a stale skeleton sampler.");
                StudioWindow.Capture(host.Shell,At("Timeline.png"));
                var area=scene.Region();
                var plane=new CameraPlane(scene.Shown.Camera,new((float)area.Center.X,(float)area.Center.Y),
                    (float)area.Height,scene.Settings.Parallel,(float)area.Width);
                var pose=scene.DisplayedPose!;
                Require(pose.Points.All(plane.InRange),"The chosen model was outside its own framed view.");
                var screenPoint=plane.Project(Vector3.Lerp(pose.Points[0],pose.Points[1],.75f));
                var hit=await scene.Probe(scene.UV(new(screenPoint.X,screenPoint.Y)),true);
                Require(hit.Object==a.Target.Actor && hit.Point.HasVertex!=0,"The preview could not pick the posed mesh.");
                Console.WriteLine("Passed filtered clip and bone editors, attachment review, reopen and two live actors.");
                s.Select(b.Root);
                host.Invoke("physics");
                await Flush();
                var form=host.Physics.Form ?? throw new Exception("Missing physics form.");
                var fit=form.Choices["Fit pose"];
                Require(fit.Items.Count==4,"Collision fitting lists clips from another model.");
                fit.SelectedIndex=2;
                Require(form.Pose(true).Sample.Clip==4,"Collision fit lost the selected model's global clip index.");
                host.Physics.Fit(true);
                host.Physics.Revert();
                await Frame();
                Console.WriteLine("Passed source-specific collision pose fitting.");

                // The selected GLB has an authored joint and transition.
                // Insert a new action in the earlier GLTF while an unrelated
                // timeline draft and its undo history remain open.
                s.Select(b.Root);
                host.Invoke("timeline");
                await Flush();
                await pane.Open(duet.Take.Id);
                pane.Target(b.Root);
                await Frame();
                var activeNode=pane.Value.Pose!.Channels.Single().Node;
                pane.Change(pane.Value with {Name="Changed while open"});
                var file=JsonNode.Parse(File.ReadAllText(first))!;
                var actions=file["animations"]!.AsArray();
                var extra=actions[0]!.DeepClone();
                extra["name"]="Another drift";
                actions.Insert(0,extra);
                File.WriteAllText(first,file.ToJsonString());
                var browser=host.ProjectPane;
                browser.Browse(Shelf.Models);
                await browser.ReimportOriginal(browser.Matches.Single(item=>item.Model?.Id==p.ModelAt(0).Id));
                await Frame();
                void VerifyOpen(bool dirty)
                {
                    Require(pane.Dirty==dirty && pane.Value.States is [{Clip:5}] &&
                        pane.Value.Pose?.Channels.Single().Node==activeNode &&
                        pane.Value.Name==(dirty ? "Changed while open" : duet.Take.Name),
                        $"Open after import expected dirty={dirty}, clip=5, node={activeNode}. "+
                        $"Found dirty={pane.Dirty}, clip={pane.Value.States[0].Clip}, "+
                        $"node={pane.Value.Pose?.Channels[0].Node}, take={pane.Value.Name}, "+
                        $"source={p.Character?.Sources[1].FirstClip}, clips={p.Character?.Clips.Count}. "+Issues());
                }
                VerifyOpen(true);
                pane.Undo(false);
                VerifyOpen(false);
                pane.Undo(true);
                VerifyOpen(true);
                pane.Undo(false);
                var mapped=book.Open(duet.Take.Id,s.Token);
                Require(mapped.Take.States is [{Clip:5}] && mapped.Digest==duet.Digest,
                    "Reimport rewrote the controller or its open clip.");
                s.Debugger.Begin(continuous:false,reference:true);
                Require(p.TryReadAnimation(p.State.Revision,b.Target.Actor,out var running) &&
                    running.Animation==mapped.Take.Cursor(0),"Play used a stale clip binding.");
                s.PlayStop();
                await Frame();
                Console.WriteLine("Passed original-file reimport, live draft, undo, redo and generated playback.");
            });
        }
    }
}
