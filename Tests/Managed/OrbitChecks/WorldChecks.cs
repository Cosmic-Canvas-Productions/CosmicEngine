using System.Diagnostics;
using System.Numerics;
using System.Security.Cryptography;
using System.Text.Json;
using Avalonia.Input;
using Cosmic.Studio;
using Cosmic.Tools;

namespace Cosmic.OrbitChecks;
internal static partial class Checks
{
    private sealed record TowerIds(ulong Camera,ulong Outside,ulong Second,ulong Source,ulong Left,ulong Right,
        ulong Lamp,ulong Head,uint Lane,uint Blank,string StartDigest,string LaneDigest);
    private static int WorldChecks(string repo,string output,string pass)
    {
        string path=Path.Combine(output,"Signal");
        if (pass=="damaged")
        {
            string copy=Path.Combine(output,"DamagedCopy");
            if (Path.Exists(copy)) throw new IOException("Use a new damaged-copy directory.");
            Directory.CreateDirectory(copy);
            foreach (var file in Directory.EnumerateFiles(path,"*",SearchOption.AllDirectories))
            {
                var name=Path.GetRelativePath(path,file);
                if (name.Split(Path.DirectorySeparatorChar)[0]=="Library") continue;
                var target=Path.Combine(copy,name);
                Directory.CreateDirectory(Path.GetDirectoryName(target)!);
                if (name.StartsWith("Settings"+Path.DirectorySeparatorChar+"Placement"))
                    File.WriteAllText(target,"{damaged");
                else File.Copy(file,target);
            }
            path=copy;
        }
        if (pass=="create")
        {
            if (Path.Exists(output)) throw new IOException("Use a fresh world folder.");
            Directory.CreateDirectory(output);
            var game=GameWorkspace.NewStudioProject(path,"Signal",chartDensity:0);
            File.WriteAllText(Path.Combine(game.Scripts,"Beacon.cs"),"""
                using Cosmic;
                [Script(9142)]
                public sealed class Beacon : Behaviour
                {
                    [Expose(1)] public ObjectReference Lamp;
                    [Expose(2)] public ObjectReference Wind;
                    [Expose(3)] public float Gain = 1;
                    public override void FixedUpdate(ScriptContext ctx)
                    {
                        ctx.Local.M43=ctx.WorldOf(Wind).M41*Gain;
                    }
                }
                """);
        }
        var folder=Path.Combine(output,pass);
        return Program.Launch(["--project",path,"--trust-project","--raster","--cache",Path.Combine(repo,"out","Phase3","Cache"),
            "--check",folder,"--validation"],async host=>
        {
            var s=host.Session;
            var game=s.Game!;
            var p=s.Project;
            var prefabs=host.Prefabs;
            var levels=host.Levels;
            var evidence=new List<object>();
            string record=Path.Combine(output,"IDs.json");
            var total=Stopwatch.StartNew();
            void Step(string name,object value)
            {
                evidence.Add(new{name,value,ms=total.Elapsed.TotalMilliseconds});
                File.WriteAllText(Path.Combine(folder,"Steps.json"),JsonSerializer.Serialize(evidence,Json));
                Console.WriteLine("Passed "+name);
            }
            string Stamp()=>s.Tools.Status().Revision;
            string Hash(string file)=>Convert.ToHexString(SHA256.HashData(File.ReadAllBytes(file)));
            async Task Shot(string name,bool frame=false)
            {
                if (frame)
                {
                    host.Dock.Show("scene");
                    await Until(()=>host.Scene.Displayed==host.Scene.CameraVersion && host.Scene.Shown.Stamp==p.State.Revision,
                        "Scene is stale.");
                }
                await Flush();
                StudioWindow.Capture(host.Shell,Path.Combine(folder,name+".png"));
            }
            static float[] Local(float x,float y,float z,float w=1,float h=1,float d=1)=>
                EditService.Matrix(Matrix4x4.CreateScale(w,h,d)*Matrix4x4.CreateTranslation(x,y,z));
            ulong Target(ulong root,uint field)=>p.GetScriptFields(root,9142).Single(f=>f.Id==field).Target;
            float Gain(ulong root)=>p.GetScriptFields(root,9142).Single(f=>f.Id==3).Number;
            void SetGain(ulong root,float gain)
                =>s.Edit((t,r)=>t.PatchScriptFields(r,[new(root.ToString(),"9142",[new(3,Number:gain)])]));
            async Task Load(uint id)
            {
                host.Invoke("levels");
                await Flush();
                levels.List.SelectedItem=levels.List.Items.OfType<LevelsPane.RowData>().Single(x=>x.Id==id);
                await levels.Open();
                Require(!s.Dirty && p.State.EditLevelId==id && !s.State.CanUndo,"Wrong active document.");
            }
            try
            {
                Require(s.ActiveCode!=null && s.Ready && p.ScriptTypes.Any(x=>x.Id==9142),"Game code failed "+s.CompilerOutput);
                if (pass!="create")
                {
                    var ids=JsonSerializer.Deserialize<TowerIds>(File.ReadAllText(record),Json)!;
                    Require(p.GameLevels.Count==2 && !s.Dirty && Hash(game.Scene)==ids.StartDigest && p.State.EditLevelId==0,"Start changed");
                    Require(Gain(ids.Left)==2.25f && Target(ids.Left,2)==ids.Second && Target(ids.Left,1)==ids.Lamp,
                        "Reopen did not restore references.");
                    var origin=s.Placements.Origin(ids.Left)!;
                    if (pass=="damaged")
                    {
                        Require(origin==null && s.Activity.Entries().Any(x=>x.Detail.Contains("Ignored placement metadata")),
                            "Damaged metadata accepted or failed silently.");
                        Step("Damaged metadata ignored",new{ids.StartDigest,target=Target(ids.Left,1),Gain=Gain(ids.Left)});
                        await Load(ids.Lane);
                        var file=s.Document!.FileName;
                        SetGain(ids.Left,3.5f);
                        File.AppendAllText(file,"\n");
                        string competing=Hash(file);
                        try {await s.Save();throw new Exception("Overwrote concurrent level writer");}
                        catch (IOException e) {Step("Conflicting scene writer",e.Message);}
                        Require(s.Dirty && Hash(file)==competing && Gain(ids.Left)==3.5f,"Save failure lost data");
                        string recovered=Path.Combine(folder,"Recovered.scene.json");
                        await s.Save(recovered);
                        Require(s.Dirty && Hash(file)==competing && File.Exists(recovered),"Save copy conflict");
                        await s.Open(recovered,discardAt:Stamp());
                        Require(Gain(ids.Left)==3.5f && Target(ids.Left,1)==ids.Lamp,"Lost the independent scene");
                        Step("Kept current and recovered versions",new{competing,copy=Hash(recovered)});
                        return;
                    }
                    Require(origin!=null && s.Placements.Compare(origin).Length==2,"Lost initial placement");
                    Step("Fresh process and separate profile",new{ids,p.State.Count,origin!.Asset});
                    await Load(ids.Lane);
                    Require(s.SceneTitle=="Harbour" && p.State.EditLevelId==ids.Lane && Hash(s.Document!.FileName)==ids.LaneDigest &&
                        Gain(ids.Left)==1.5f && Gain(ids.Right)==.75f && Target(ids.Left,1)==ids.Lamp &&
                        Target(ids.Right,2)==ids.Second,"Registered level state lost");
                    Require(s.Placements.Origin(ids.Right)!=null,"Copied scene lost placement records.");
                    s.Select(ids.Left);
                    host.Scene.SetCamera(null);
                    await Shot("Harbour",true);
                    s.PlayStop();
                    await Until(()=>p.State.Playing && p.State.Revision.Tick>5,"No simulation in loaded level.");
                    s.PauseResume();
                    Require(p.State.LevelId==ids.Lane && Math.Abs(p.Find(ids.Left).Local.M43-1.5f*p.Find(ids.Second).Local.M41)<.001f,
                        "Playback ignored a remapped script reference.");
                    Step("Registered Play",new{p.State.LevelId,p.State.Revision.Tick,p.Find(ids.Left).Local.M43});
                    s.PlayStop();
                    await Load(ids.Blank);
                    Require(p.State.Count==1 && p.At(0).Camera!=null,"Blank level");
                    await Load(0);
                    Require(Gain(ids.Left)==2.25f && p.Find(ids.Head).Mesh!.Materials[0]==6,"Shared the wrong data across levels");
                    Step("Round trip",new{s.SceneTitle,p.State.Count,p.GameLevels});
                    return;
                }

                Require(p.State.Count==0,"Expected an empty game.");
                var scene=host.Scene;
                scene.SetCamera(new(new(4,4,9),new(0,1.3f,0),Vector3.UnitY,.87f));
                host.Invoke("scene.camera");
                var camera=p.State.Selection;
                Require(camera!=0 && p.Find(camera).Camera!=null,"Camera placement");
                scene.SetCamera(new(new(3.2f,3.8f,8.8f),new(0,1.25f,0),Vector3.UnitY,.87f));
                host.Invoke("scene.align");
                var observed=WorldView.FromObject(p.Find(camera));
                Require(Vector3.Distance(observed.Eye,scene.ActiveCamera!.Value.Eye)<.001f,"Camera alignment");
                host.Invoke("scene.light");
                Step("Camera and light",new{camera,observed.Fov,p.State.Count});
                var items=s.Tools.CreateBatch(Stamp(),[
                    new("East",Local:Local(-.3f,0,0)),
                    new("West",Local:Local(.4f,0,0)),
                    new("Daymark",Local:Local(0,0,0),Scripts:["9142"],Fields:[
                        new(1,"9142",TargetIndex:4),new(2,"9142",TargetIndex:0),new(3,"9142",Number:.75f)]),
                    new("Post",ParentIndex:2,Local:Local(0,.94f,0,.22f,1.88f,.22f),Components:new(new("1",["4"]),null,null)),
                    new("Head",ParentIndex:2,Local:Local(0,2.1f,0,.83f,.83f,.83f),Components:new(new("3",["3"]),null,null)),
                    new("Pier",Local:Local(0,-.12f,0,7,.2f,3),Components:new(new("1",["2"]),null,null))]);
                s.Refresh();
                var targets=items.Ids.Select(ulong.Parse).ToArray();
                var (east,west,source)=(targets[0],targets[1],targets[2]);
                s.SelectMany([east,source,targets[4]]);
                var count=p.State.Count;
                host.Invoke("duplicate");
                Require(p.State.Count==count+4 && s.Selection.Count==2,"Multiple branches did not duplicate together.");
                ulong copiedEast=p.State.Selection;
                ulong copied=s.Selection.Single(x=>x!=copiedEast);
                Require(Target(copied,2)==copiedEast && p.Find(Target(copied,1)).Parent==copied,"Cross branch reference points to source.");
                host.Invoke("undo");
                Require(p.State.Count==count,"Multi-duplicate undo");
                host.Invoke("redo");
                s.SelectMany([east,copiedEast]);
                host.Invoke("delete");
                Require(p.State.Count==count+2 && Target(source,2)==0 && Target(copied,2)==0,"Delete left dangling references");
                host.Invoke("undo");
                Require(Target(source,2)==east && Target(copied,2)==copiedEast,"Undo left dangling references");
                host.Invoke("undo");
                Require(p.State.Count==count,"Undo did not remove the pair");
                Step("Branch transaction",new{count,copied,copiedEast});
                var pose=p.Find(targets[4]).World;
                s.SelectMany([source,west]);
                host.Invoke("group");
                var group=p.State.Selection;
                Require(p.Find(source).Parent==group && p.Find(targets[4]).World==pose,"Grouping moved descendants.");
                s.Parent(Stamp(),[source,west],0);
                Require(p.Find(source).Parent==0 && p.Find(targets[4]).World==pose,"Unparent moved descendants.");
                string before=Stamp();
                try {s.Parent(before,[source],targets[4]);throw new Exception("Cycle accepted");}
                catch (Exception ex) when (ex is InvalidOperationException or ModelContextProtocol.McpException)
                {Require(Stamp()==before,"Cycle damaged the document.");Step("Cycle rejected",ex.Message);}
                host.Invoke("undo");host.Invoke("undo");
                Require(p.State.Count==count && p.Find(source).Parent==0,"Grouping changed original membership.");
                s.Select(source);
                host.Invoke("prefabs");
                await Flush();
                var first=await prefabs.Capture("Channel beacon",false);
                Require(first.Asset.Objects==3 && first.Asset.Inputs.Count==1,"Unexpected capture");
                var editor=new EditorContext(s,s.Token){Published=true};
                SceneEditorChecks.Edit(editor);
                var scattered=await SceneEditorChecks.Scatter(editor,first.Asset.Name,west);
                Require(scattered.Count==2 && p.State.Count==count+6 && s.Placements.Origin(scattered.FirstId)!=null,
                    "SDK placement lost instances or metadata.");
                host.Invoke("undo");
                Require(p.State.Count==count,"Configured SDK placements did not undo together.");
                Step("Editor SDK grouped placement",new{scattered.Count,scattered.Stride});
                s.Select(source);
                await prefabs.Inspect(first.Asset.Name);
                await Until(()=>prefabs.Asset!=null,"Library selection");
                try {await prefabs.Place();throw new Exception("Missing reference accepted");}
                catch (InvalidDataException ex) {Step("Missing reference rejected",ex.Message);}
                var picker=prefabs.Choose(0);
                picker.Search.Text="#"+west;
                await Until(()=>picker.Results.ItemCount==1,"No external target");
                picker.Accept();
                prefabs.Position[0].Text="-2.2";
                prefabs.LabelOverride.Text="Entry";
                prefabs.Spacing[0].Text="4.4";
                prefabs.Copies.Text="2";
                await Shot("Prefabs");
                var added=await prefabs.Place();
                ulong left=added.Instances.RootAt(0),right=added.Instances.RootAt(1);
                var lamp=Target(left,1);
                Require(Target(left,2)==west && Target(right,2)==west && p.Find(lamp).Parent==left &&
                    p.Find(Target(right,1)).Parent==right && p.Find(right).Local.M41==2.2f,"Failed input remap");
                host.Invoke("undo");
                Require(p.State.Count==count,"Placed copies did not undo together.");
                host.Invoke("redo");
                Require(p.State.Count==count+6 && Target(right,2)==west,"Placement redo");
                Step("Placement and undo",new{first.Asset.Id,left,right,lamp,external=west});
                s.Select(left);
                SetGain(left,2.25f);
                s.Edits.Assign(new(lamp,Stamp(),RefKind.Material),new(RefKind.Material,6,"Saffron"));
                var baseline=s.Placements.Origin(lamp) ?? throw new Exception("Missing comparison");
                var changes=s.Placements.Compare(baseline);
                Require(changes.Length==2 && Gain(source)==.75f && Gain(right)==.75f,"Prefab overrides leaked.");
                prefabs.Compare();
                await Shot("Overrides");
                changes.Single(x=>x.Kind.StartsWith("Script")).Restore!();
                Require(Gain(left)==.75f && p.Find(lamp).Mesh!.Materials[0]==6,"Selective revert replaced another field");
                try {changes.Single(x=>x.Kind.StartsWith("Mesh")).Restore!();throw new Exception("Stale revert succeeded.");}
                catch (Exception ex) when (ex.Message.Contains("stale",StringComparison.OrdinalIgnoreCase)) {Step("Stale revert",ex.Message);}
                host.Invoke("undo");
                Require(Gain(left)==2.25f,"Revert undo");
                await prefabs.Load();
                var replacement=await prefabs.Capture("Channel beacon",true);
                Require(replacement.Asset.Id==first.Asset.Id && replacement.Asset.Digest!=first.Asset.Digest,
                    "Replacing must preserve the identity and update the digest.");
                Require(replacement.Backup!=null && Hash(Path.Combine(game.Prefabs,replacement.Backup))==first.Asset.Digest,
                    "Replacement did not retain the exact previous prefab.");
                Require(Gain(right)==.75f,"Replace overwrote existing instance");
                Step("Replace and backup",new{replacement.Asset.Id,replacement.Backup,replacement.Asset.Digest});
                try {await game.PlacePrefab(s.Tools,Stamp(),first.Asset.Name,first.Asset.Digest,[new(Inputs:[west])]);
                    throw new Exception("Obsolete asset accepted.");}
                catch (IOException ex) {Step("Stale prefab",ex.Message);}
                await Shot("Towers",true);
                await s.Save();
                var start=Hash(game.Scene);
                host.Invoke("levels");
                await Flush();
                levels.Name.Text="Port";
                var lane=await levels.Publish(false);
                levels.Name.Text="North";
                var blank=await levels.Publish(true);
                levels.Name.Text="Harbour";
                await levels.Publish(false,lane.Id);
                Require(p.GameLevels.Count==2 && p.State.EditLevelId==0,"Level registry changed active document");
                await Shot("Levels");
                await Load(lane.Id);
                Require(Target(left,1)==lamp && Target(right,2)==west && s.Placements.Origin(left)!=null,"Copied level lost targets.");
                SetGain(left,1.5f);
                string laneFile=s.Document!.FileName;
                var detached=Path.Combine(output,"Detached.scene.json");
                await s.Save(detached);
                Require(s.Dirty && s.Document.FileName==laneFile && File.Exists(detached),"Save As broke the document association");
                await s.Save();
                Require(!s.Dirty && Hash(game.Scene)==start,"Saving level modified Start");
                string laneDigest=Hash(laneFile);
                var prior=Stamp();
                SetGain(left,1.25f);
                try {await s.Open(game.Scene,discardAt:prior);throw new Exception("Stale discard accepted");}
                catch (InvalidOperationException ex) {Step("Discard guard",ex.Message);}
                Require(s.Dirty && Gain(left)==1.25f,"Lost unsaved scene");
                host.Invoke("undo");
                await Load(0);
                Require(Gain(left)==2.25f && Target(left,1)==lamp,"Start modified");
                var references=new TowerIds(camera,east,west,source,left,right,lamp,lamp,lane.Id,blank.Id,start,laneDigest);
                File.WriteAllText(record,JsonSerializer.Serialize(references,Json));
                Step("Registered save and reopen",references);
            }
            catch (Exception e)
            {
                File.WriteAllText(Path.Combine(folder,"Failed.txt"),e.ToString());
                throw;
            }
        });
    }
}
