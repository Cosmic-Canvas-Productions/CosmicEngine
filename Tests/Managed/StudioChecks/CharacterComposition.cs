using Cosmic.Studio;
using Cosmic.Tools;
using Cosmic.TestAssets;
using System.IO;
using System.Numerics;
using System.Text.Json.Nodes;

namespace Cosmic.StudioChecks;

internal static partial class Checks
{
    private static async Task CharacterComposition(string root,CancellationToken cancel)
    {
        var first=CharacterFixture.Write(Path.Combine(root,"First"),true);
        var second=CharacterFixture.Ensemble(Path.Combine(root,"Second"));
        var still=CharacterFixture.Write(Path.Combine(root,"Rest"));
        var gltf=JsonNode.Parse(File.ReadAllText(still))!.AsObject();
        gltf.Remove("animations");
        File.WriteAllText(still,gltf.ToJsonString());
        var request=CharacterImport.Parse(first,["--size","32","--scenery"]);
        var game=(await GameWorkspace.FromCharacter(Path.Combine(root,"Cast"),"Cast",request,cancel)).Workspace;
        // Change just the mesh in Play. This component never writes the
        // animation clock, so Performance must follow the published mesh.
        File.WriteAllText(Path.Combine(game.Scripts,"ChangeCostume.cs"),"""
            using Cosmic;
            [Script(47002)]
            public sealed class ChangeCostume : Behaviour
            {
                [Expose(1)] public ObjectReference Other;
                [Expose(2)] public ObjectReference Still;
                [Expose(3)] public ObjectReference Prop;
                [Expose(4)] public bool RestoreCostume;
                private ulong mesh;
                private ulong[] materials=[];
                private int step;
                public override void OnStart(ScriptContext item)
                {
                    var self=item.Scene.Get(item.ObjectId);
                    mesh=self.Mesh;
                    materials=self.Materials.ToArray();
                    if (RestoreCostume && item.IsRestoring)
                    {
                        var replacement=item.Scene.Get(Other.Id);
                        self.SetMesh(replacement.Mesh,replacement.Materials);
                    }
                }
                public override void FixedUpdate(ScriptContext item)
                {
                    var self=item.Scene.Get(item.ObjectId);
                    int tick=step++;
                    if (RestoreCostume && tick>0) return;
                    if (tick==10)
                    {
                        self.ClearMesh();
                        self.SetMesh(mesh,materials);
                        return;
                    }
                    if (tick==6) { self.ClearMesh(); return; }
                    if (tick==8) { self.SetMesh(mesh,materials); return; }
                    ulong next=tick switch { 0=>Other.Id,2=>Still.Id,4=>Prop.Id,_=>0UL };
                    if (next==0) return;
                    var costume=item.Scene.Get(next);
                    self.SetMesh(costume.Mesh,costume.Materials);
                }
            }

            [Script(47003,PoolSize=1,ControlsTransform=true)]
            public sealed class CostumeMember : AnimatedBehaviour, ITransientWhenPooled, IAnimationTargetListener
            {
                public void OnSpawn(ScriptContext item) { }
                public void OnDespawn(ScriptContext item)=>item.Scene.Get(item.ObjectId).ClearMesh();
                public void OnAnimationTargetChanged(AnimationControl animation,ulong target)
                {
                    if (animation.Character?.SourceFor(target) is not {} source)
                        throw new Exception("Retired member received a target change");
                    animation.Play(source.FirstClip);
                }
            }

            [Script(47004)]
            public sealed class CastDirector : Behaviour, IPlayReady
            {
                [Expose(1)] public ObjectReference Member;
                private SpawnHandle handle;
                private void Add(ScriptContext item)
                {
                    if (!item.Spawns.TrySpawn(Member,System.Numerics.Vector3.Zero,
                        System.Numerics.Quaternion.Identity,out handle)) throw new Exception("Missing member");
                }
                public void OnReady(ScriptContext item)=>Add(item);
                public override void FixedUpdate(ScriptContext item)
                {
                    if (item.Time.Tick==2 && !item.Spawns.TryRetire(handle)) throw new Exception("Retire failed");
                    if (item.Time.Tick==4) Add(item);
                }
            }

            [Script(47005,PoolSize=2,ControlsTransform=true)]
            public sealed class SavedMember : AnimatedBehaviour, ISpawnState, IAnimationTargetListener
            {
                [Expose(1)] public ObjectReference Other;
                private bool changed;
                protected override void WriteState(StateWriter writer)=>writer.Write(changed);
                protected override void ReadState(ref StateReader reader,uint version,ulong tick)=>changed=reader.ReadBoolean();
                private void Change(ScriptContext item)
                {
                    changed=true;
                    var costume=item.Scene.Get(Other.Id);
                    item.Scene.Get(item.ObjectId).SetMesh(costume.Mesh,costume.Materials);
                }
                public void OnSpawn(ScriptContext item)
                {
                    if (!item.Spawns.HasRestoredState) changed=false;
                    if (changed) Change(item);
                }
                public void OnDespawn(ScriptContext item) { }
                public override void FixedUpdate(ScriptContext item)
                {
                    if (item.Spawns.AgeTicks==2) Change(item);
                }
                public void OnAnimationTargetChanged(AnimationControl animation,ulong target)
                {
                    var source=animation.Character!.SourceFor(target)!;
                    if (!source.ContainsClip(animation.Current.To.Clip)) animation.Play(source.FirstClip);
                }
            }

            [Script(47006)]
            public sealed class SavedDirector : Behaviour, IPlayReady, IAfterFixedUpdate, ISaveState
            {
                [Expose(1)] public ObjectReference Member;
                private SpawnHandle handle;
                private readonly SpawnSnapshot saved=new(4096,4096);
                public uint StateVersion=>1;
                public void WriteState(StateWriter writer)=>saved.Write(writer);
                public void ReadState(ref StateReader reader,uint version,ulong tick)=>saved.Read(ref reader);
                public void OnReady(ScriptContext item)
                {
                    if (saved.HasValue)
                    {
                        if (!item.Spawns.TryResume(saved,out handle)) throw new Exception("Resume failed");
                        return;
                    }
                    var rotation=System.Numerics.Quaternion.Identity;
                    if (!item.Spawns.TrySpawn(Member,default,rotation,out _) ||
                        !item.Spawns.TrySpawn(Member,default,rotation,out handle)) throw new Exception("Spawn failed");
                }
                public void AfterFixedUpdate(ScriptContext item)
                {
                    if (!item.Spawns.TryCapture(handle,saved)) throw new Exception("Capture failed");
                }
            }
            """);
        var options=Options.Read(["--project",game.Root,"--profile",Path.Combine(root,"Profile"),
            "--trust-project","--stdio","--allow-model-imports"]);
        using var session=new Session(options);
        await session.Start();
        Require(session.StartupIssue==null,session.StartupIssue+" "+session.CompilerOutput);
        var project=session.Project;
        Revision Now()=>project.State.Revision;
        var tools=session.Tools;
        var import=new AssetOperations(session);
        async Task Place(string file,string name,uint index,Matrix4x4 local,string[]? meshes=null)
        {
            var result=await import.Import(new ModelSelection(file,0,meshes),name,_=>Task.FromResult(true),cancel);
            Require(result!=null,"Missing "+name);
            await tools.PlaceModel(game,tools.Status().Revision,index,result!.Model.Id,[new(Local:local)],cancel);
        }
        var placement=Matrix4x4.CreateScale(1.5f,.5f,2)*Matrix4x4.CreateRotationY(.43f)*
            Matrix4x4.CreateTranslation(7,3,-12);
        await Place(second,"Actor",0,placement);
        await Place(still,"Mannequin",1,Matrix4x4.Identity);
        await Place(first,"Prop",2,Matrix4x4.Identity,["Buoy"]);
        var rig=project.Character!;
        Require(rig.Sources.Select(s=>s.Clips).SequenceEqual([3,4,0]),"Unexpected source clip ranges");
        var objects=Enumerable.Range(0,(int)project.State.Count).Select(i=>project.At((uint)i)).ToArray();
        ulong Owner(int source)=>objects.Single(o=>o.Mesh?.Asset==rig.Sources[source].ReferenceAsset).Id;
        ulong original=Owner(0),actor=Owner(1),mannequin=Owner(2);
        // The second model has a skin, a separately bound jacket and a
        // rigid sword. Only this model's drift should move any of them.
        var expected=Vector3.TransformNormal(new(.25f,0,0),placement);
        foreach (var name in new[]{"Body","Jacket","Sword"})
        {
            var part=objects.Single(o=>o.Name==name && rig.SourceFor(project.AnimationTarget(o.Id))==rig.Sources[1]);
            Vector3 Center(int clip)=>project.Bounds(Now(),part.Id,false,pose:new CollisionPose(clip,.5)).Center;
            var rest=project.Bounds(Now(),part.Id,false).Center;
            Require(Vector3.Distance(Center(0),rest)<.0001f &&
                Vector3.Distance(Center(rig.Sources[1].FirstClip),rest+expected)<.0001f,
                "Incorrect transformed animation bounds for "+name);
        }
        project.SetScripts(Now(),actor,[47001]);
        project.SetScriptFields(Now(),actor,47001,[new(47001,1,2)]);
        project.SetScripts(Now(),mannequin,[47001]);
        project.Play(Now());
        AnimationSample Read(ulong id)
        {
            Require(project.TryReadAnimation(Now(),id,out var sample),"Missing controller "+id);
            return sample.Animation;
        }
        void Expect(int a,int b)
        {
            Require(Read(original).To.Clip==a && Read(actor).To.Clip==rig.Sources[1].FirstClip+b &&
                Read(mannequin).Stopped,"The generated controller crossed an animation source boundary");
        }
        void Tap(string name)=>project.Advance(Now(),1,default,project.Actions.Sample(taps:[name]));
        Expect(0,2);
        Tap("PreviousClip");
        Expect(2,1);
        project.Advance(Now(),7);
        var active=Read(actor);
        var save=project.CaptureState(Now());
        project.Stop(Now());
        project.Play(Now(),save);
        Require(active.Fading && Read(actor)==active,"Lost the second actor's blend on restore");
        Expect(2,1);
        project.Advance(Now(),30);
        Tap("NextClip");
        Expect(0,2);
        project.Advance(Now(),30);
        Tap("NextClip");
        Expect(1,3);
        project.Advance(Now(),30);
        Tap("NextClip");
        Expect(2,0);
        project.Advance(Now(),30);
        Tap("PauseClip");
        var paused=Read(actor);
        project.Advance(Now(),5);
        Require(paused.Paused && Read(actor)==paused,"The second actor failed to pause");
        Tap("RestartClip");
        Expect(2,0);
        Require(!Read(actor).Paused && Read(actor).To.Tick==0,"Restart lost the local clip");
        project.Stop(Now());

        var prop=objects.First(o=>o.Mesh!=null && rig.SourceFor(project.AnimationTarget(o.Id))==null);
        project.SetScripts(Now(),original,[47001,47002]);
        project.SetScriptFields(Now(),original,47001,[new(47001,1,1)]);
        void Costume(bool restore)=>project.SetScriptFields(Now(),original,47002,[
            ScriptField.Reference(47002,1,actor),ScriptField.Reference(47002,2,mannequin),
            ScriptField.Reference(47002,3,prop.Id),new(47002,4,restore)]);
        Costume(false);
        project.Play(Now());
        Expect(1,2);
        // Every frame must select the final target, including the first
        // frame after assigning an animated, inactive or empty visual.
        foreach (int clip in new[]{rig.Sources[1].FirstClip+1,-1,-1,-1,1})
        {
            project.Advance(Now(),1);
            Expect(clip,2);
            Require(!Read(original).Fading,"A live mesh replacement blended unrelated clips");
            project.Advance(Now(),1);
            Expect(clip,2);
        }
        project.Advance(Now(),1);
        Require(Read(original).To.Tick==2,"A same-tick clear and restore restarted the actor");
        project.Stop(Now());

        Costume(true);
        project.Play(Now());
        project.Advance(Now(),1);
        Tap("NextClip");
        project.Advance(Now(),7);
        Tap("PauseClip");
        var switched=Read(original);
        var costumeSave=project.CaptureState(Now());
        project.Stop(Now());
        project.Play(Now(),costumeSave);
        Require(switched.Fading && switched.Paused && Read(original)==switched,
            "Restored the original rig's clock before the game reapplied its costume");
        project.Stop(Now());

        ulong pooled=project.CreateBatch(Now(),[
            new NewObject("Member",Scripts:[47003],ImportedMesh:rig.Sources[0].ReferenceAsset)]);
        project.SetScripts(Now(),original,[47001,47004]);
        project.SetScriptFields(Now(),original,47004,[ScriptField.Reference(47004,1,pooled)]);
        project.Play(Now());
        foreach (int clip in new[]{0,0,-1,-1,0})
        {
            project.Advance(Now(),1);
            Require(Read(pooled).To.Clip==clip,"A pooled controller retained retired targets or missed activation");
        }
        project.Stop(Now());

        // The owner samples in AfterFixedUpdate, before the final target
        // callback. Resume the second activation in the first pool slot.
        ulong member=project.CreateBatch(Now(),[
            new NewObject("Saved",Scripts:[47005],ImportedMesh:rig.Sources[0].ReferenceAsset)]);
        project.SetScriptFields(Now(),member,47005,[ScriptField.Reference(47005,1,actor)]);
        project.SetScripts(Now(),original,[47001,47006]);
        project.SetScriptFields(Now(),original,47006,[ScriptField.Reference(47006,1,member)]);
        project.Play(Now());
        var rows=new AnimatedObject[project.AnimationCount];
        project.ReadAnimations(Now(),rows);
        ulong clone=rows.Single(row=>row.ScriptId==47005 && row.ObjectId!=member).ObjectId;
        var comparisons=new List<(SaveSnapshot Save,AnimationSample Expected)>();
        foreach (int clip in new[]{0,rig.Sources[1].FirstClip})
        {
            project.Advance(Now(),1);
            var checkpoint=project.CaptureState(Now());
            project.Advance(Now(),1);
            var sample=Read(clone);
            Require(sample.To.Clip==clip && sample.To.Tick==1,"Unexpected pooled costume or activation clock");
            comparisons.Add((checkpoint,sample));
        }
        project.Stop(Now());
        foreach (var (checkpoint,sample) in comparisons)
        {
            project.Play(Now(),checkpoint);
            project.Advance(Now(),1);
            Require(Read(member)==sample,"A saved pool member missed the final target callback");
            project.Stop(Now());
        }
    }
}
