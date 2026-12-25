using System.Numerics;
using System.Text;
using System.Text.Json;
using System.Text.Json.Nodes;
using Avalonia;
using Avalonia.Input;
using Cosmic.Studio;
using Cosmic.TestAssets;
using Cosmic.Tools;
using SkiaSharp;

namespace Cosmic.OrbitChecks;

internal static partial class Checks
{
    // Use the same joint/clip names and source node numbers in different
    // files. A shift in the second clip must never move the first model.
    private static void AnimatedBinary(string gltf,string path,float displacement)
    {
        var model=JsonNode.Parse(File.ReadAllText(gltf))!;
        var bytes=File.ReadAllBytes(Path.Combine(Path.GetDirectoryName(gltf)!,"Sail.bin"));
        BitConverter.TryWriteBytes(bytes.AsSpan(336),16+displacement);
        model["buffers"]![0]!.AsObject().Remove("uri");
        var json=Encoding.UTF8.GetBytes(model.ToJsonString());
        int text=(json.Length+3)&~3;
        using var output=new BinaryWriter(File.Create(path));
        output.Write(0x46546C67);
        output.Write(2);
        output.Write(28+text+bytes.Length);
        output.Write(text);
        output.Write(0x4E4F534A);
        output.Write(json);
        for (int i=json.Length;i<text;i++) output.Write((byte)' ');
        output.Write(bytes.Length);
        output.Write(0x004E4942);
        output.Write(bytes);
    }

    // Apply the same placement stream to a rigid animation and a skin.
    // The local instance IDs intentionally exceed exact float precision.
    private static string PlacedSails(string folder,bool rigid)
    {
        var path=CharacterFixture.Write(folder);
        var source=JsonNode.Parse(File.ReadAllText(path))!;
        var binary=Path.Combine(folder,"Sail.bin");
        using (var stream=new BinaryWriter(File.Open(binary,FileMode.Append)))
        {
            foreach (float x in new[]{-1.8f,0f,1.8f})
            {
                stream.Write(x);
                stream.Write(0f);
                stream.Write(0f);
            }
            foreach (uint value in new[]{51u,0xdeadbeefu,65537u}) stream.Write(value);
        }
        source["buffers"]![0]!["byteLength"]=492;
        var views=source["bufferViews"]!.AsArray();
        var index=views.Count;
        views.Add(new JsonObject{["buffer"]=0,["byteOffset"]=444,["byteLength"]=36});
        views.Add(new JsonObject{["buffer"]=0,["byteOffset"]=480,["byteLength"]=12});
        var accessors=source["accessors"]!.AsArray();
        int slot=accessors.Count;
        accessors.Add(new JsonObject{["bufferView"]=index,["componentType"]=5126,["type"]="VEC3",["count"]=3});
        accessors.Add(new JsonObject{["bufferView"]=index+1,["componentType"]=5125,["type"]="SCALAR",["count"]=3});
        var nodes=source["nodes"]!;
        const string ext="EXT_mesh_gpu_instancing";
        source["extensionsUsed"]=new JsonArray(ext);
        source["extensionsRequired"]=new JsonArray(ext);
        nodes[2]!["extensions"]=new JsonObject{[ext]=new JsonObject{
            ["attributes"]=new JsonObject{["TRANSLATION"]=slot,["_IDENTITY"]=slot+1}}};
        if (rigid)
        {
            source["scenes"]![0]!["nodes"]=new JsonArray(0);
            nodes[0]!["children"]=new JsonArray(1,2);
            nodes[2]!.AsObject().Remove("skin");
            nodes[2]!.AsObject().Remove("translation");
            source.AsObject().Remove("skins");
            source["meshes"]![0]!["primitives"]![0]!["attributes"]=new JsonObject{["POSITION"]=0};
        }
        var target=Path.Combine(folder,rigid ? "Rigid placements.gltf" : "Skinned placements.gltf");
        File.WriteAllText(target,source.ToJsonString());
        return target;
    }

    private static int AnimatedDrop(string output,string? fbx)
    {
        if (Path.Exists(output)) throw new IOException("Choose a new test directory.");
        Directory.CreateDirectory(output);
        string At(string name)=>Path.Combine(output,name);
        var project=GameStarter.Find("empty").Create(At("Project"),"Independent models",default).GetAwaiter().GetResult();
        File.WriteAllText(Path.Combine(project.Scripts,"Independent.cs"),"""
            using Cosmic;
            public static class Playback
            {
                public static void Start(ScriptContext item,int source,ulong tick,bool pause)
                {
                    var clock=item.Animation;
                    var rig=clock.Character!;
                    var mesh=rig.Parts[rig.Sources[source].FirstPart].Mesh;
                    clock.Play(rig.Clip(mesh,"Drift Ω"),false,tick);
                    if (pause) clock.Pause();
                    Verify(item,source);
                }
                public static void Verify(ScriptContext item,int source)
                {
                    var clock=item.Animation;
                    var rig=clock.Character!;
                    var mesh=rig.Parts[rig.Sources[source].FirstPart].Mesh;
                    var pose=clock.Bone(rig.Bone(mesh,"Hinge Ω"));
                    float t=clock.Current.To.Tick/60f;
                    float expected=16+(source==0 ? .25f : -1.25f)*System.Math.Clamp(1-System.Math.Abs(t-1),0,1);
                    if (System.Math.Abs(pose.Model.Translation.X-expected)>.0001f)
                        throw new System.InvalidOperationException("Wrong pose for imported actor "+source);
                }
            }
            [Script(44121)]
            public sealed class East : AnimatedBehaviour
            {
                public override void OnStart(ScriptContext item)=>Playback.Start(item,0,60,true);
                public override void FixedUpdate(ScriptContext item)=>Playback.Verify(item,0);
            }
            [Script(44123)]
            public sealed class PlacedCopies : AnimatedBehaviour
            {
                public override void OnStart(ScriptContext item)
                {
                    var clock=item.Animation;
                    var rig=clock.Character!;
                    var mesh=rig.Parts[rig.Sources[^1].FirstPart].Mesh;
                    clock.Play(rig.Clip(mesh,"Drift Ω"),false,60);
                    clock.Pause();
                }
            }
            [Script(44122)]
            public sealed class West : AnimatedBehaviour
            {
                public override void OnStart(ScriptContext item)=>Playback.Start(item,1,48,false);
                public override void FixedUpdate(ScriptContext item)=>Playback.Verify(item,1);
            }
            """);
        var gltf=CharacterFixture.Write(At("Source"));
        var model=JsonNode.Parse(File.ReadAllText(gltf))!;
        model["nodes"]![0]!["name"]="Hinge Ω";
        File.WriteAllText(gltf,model.ToJsonString());
        var glb=At("Another actor Ω.glb");
        AnimatedBinary(gltf,glb,-.75f);
        var original=Metadata.HashFile(gltf);
        var extra=fbx==null ? null : Metadata.HashFile(fbx);
        return Program.Launch(["--project",project.Root,"--trust-project","--raster","--validation","--cache",
            At("Cache"),"--profile",At("Profile"),"--check",At("Evidence")],async host=>
        {
            var s=host.Session;
            var game=s.Game!;
            var p=s.Project;
            var pane=host.ProjectPane;
            var scene=host.Scene;
            string Issues()=>string.Join('\n',s.Activity.Entries().Where(row=>row.State==ActivityState.Failed)
                .Select(row=>row.Title+" · "+row.Detail));
            CharacterInfo Rig()=>p.Character ?? throw new InvalidDataException("A model lost its rig. "+Issues());
            async Task Frame()
            {
                await Until(()=>scene.Failed || scene.Loaded && scene.Displayed==scene.CameraVersion &&
                    scene.Shown.Stamp==p.State.Revision,"No frame for the imported motion.",120);
                Require(!scene.Failed && scene.Shown.Errors==0,"Animation failed rendering. "+Issues());
                await Flush();
            }
            BrowserItem Item(uint index)
            {
                pane.Browse(Shelf.Models);
                return pane.Matches.Single(x=>x.Model?.Id==p.ModelAt(index).Id);
            }
            async Task<(uint Index,ulong Root,ulong Mesh)> Drop(string path,bool immediate,uint copies=0)
            {
                uint count=p.State.Count,index=p.Library.Models;
                int actors=p.Character?.Sources.Count ?? 0;
                var region=scene.Region();
                var point=immediate ? new Point(region.Left+.55*region.Width,region.Top+.48*region.Height) : new Point(15,15);
                await DropFiles(host,immediate ? scene.Area : pane.Root,point,DragDropEffects.Copy,path);
                await Until(()=>!pane.Importing && (p.Library.Models>index || Issues()!=""),"Animation import timed out.",90);
                Require(p.Library.Models==index+1 && !pane.Reviewing && host.OwnedWindows.Count==0,
                    "Drop did not publish without a dialog. "+Issues());
                Require(game.Animation is not null && Rig().Sources.Count==actors+1,"Missing animation inputs after drop.");
                if (!immediate)
                {
                    Require(p.State.Count==count,"Browser drop changed the scene.");
                    await pane.Activate(Item(index));
                }
                var root=s.Selection.Single();
                var entry=p.ModelAt(index);
                var binding=Rig().Parts[Rig().Sources[^1].FirstPart];
                Require(p.State.Count==count+entry.Objects && (copies==0 ? entry.Meshes : copies)==p.Bounds(p.State.Revision,root).MeshCount,
                    "Incomplete animated hierarchy.");
                await Frame();
                if (actors==0 && immediate)
                {
                    var plane=new CameraPlane(scene.Shown.Camera,new((float)region.Center.X,(float)region.Center.Y),
                        (float)region.Height,scene.Settings.Parallel,(float)region.Width);
                    var box=p.Bounds(p.State.Revision,root);
                    var projected=plane.Project(box.BaseCenter);
                    Require(Vector2.Distance(projected,new((float)point.X,(float)point.Y))<2,
                        $"Visible base {projected} missed the drop point {point}.");
                    var center=plane.Project(box.Center);
                    var hit=await scene.Probe(scene.UV(new(center.X,center.Y)),true);
                    Require(hit.Object!=0 && p.Find(hit.Object).Mesh?.Asset==binding.Mesh &&
                        p.MeshBounds(p.State.Revision,binding.Mesh).Center.X==16,
                        "The offset model was not visible or pickable at placement.");
                    StudioWindow.Capture(host.Shell,At("Placed.png"));
                }
                Console.WriteLine($"Dropped {entry.Name}. Source {actors}, {Rig().Sources[^1].Clips} clips.");
                return (index,root,binding.Mesh);
            }
            Require(pane.CanImport && p.Character==null && game.Animation is null,"Expected an ordinary project.");
            await Frame();
            var a=await Drop(gltf,true);
            var first=Rig().SourceFor(a.Mesh)!;
            var at=p.Find(a.Root).Local.Translation;
            var bounds=p.Bounds(p.State.Revision,a.Root);
            Require(Math.Abs(bounds.Center.X-at.X-16)<.0001f && first.Clips==3 &&
                    Math.Abs(p.CharacterBounds(0,.5).Center.X-16.25f)<.0001f,
                "A character was placed using the unskinned mesh offset.");
            var b=await Drop(glb,false);
            var second=Rig().SourceFor(b.Mesh)!;
            Require(Rig().SourceFor(a.Mesh)==first && first.SkeletonDigest==second.SkeletonDigest &&
                    Rig().Clip(a.Mesh,"Drift Ω")==0 && Rig().Clip(b.Mesh,"Drift Ω")==3 &&
                    Rig().Bone(a.Mesh,"Hinge Ω")==0 && Rig().Bone(b.Mesh,"Hinge Ω")==second.FirstNode &&
                    second.FirstNode>first.Nodes-1 && first.Parts==1 && second.Parts==1,
                "Unrelated actors share clip or bone indices.");
            bool ambiguous=false;
            try { Rig().Clip("Drift Ω"); }
            catch (InvalidOperationException) { ambiguous=true; }
            Require(ambiguous,"An ambiguous clip name resolved to an arbitrary model.");
            void CheckPoses(float offset)
            {
                var rest=p.CharacterBounds();
                var left=p.CharacterBounds(0,.5);
                var right=p.CharacterBounds(3,.5);
                Require(left.Minimum==rest.Minimum && right.Maximum==rest.Maximum &&
                    Math.Abs(left.Maximum.X-rest.Maximum.X-.25f)<.0001f &&
                    Math.Abs(right.Minimum.X-rest.Minimum.X-offset)<.0001f,
                    "The wrong skeleton or a different clip contributed to a pose.");
            }
            CheckPoses(-.75f);
            s.Position(b.Root,-16,0,0);
            scene.FrameSelected();
            await Frame();
            var before=p.Find(b.Root).Local;
            AnimatedBinary(gltf,glb,-1.25f);
            var revised=Metadata.HashFile(glb);
            await pane.ReimportOriginal(Item(b.Index));
            CheckPoses(-1.25f);
            Require(Rig().SourceFor(a.Mesh)==first && Rig().SourceFor(b.Mesh)==second &&
                    p.Find(b.Root).Local==before && p.Find(a.Root).Local.Translation==at,
                "Updating animation keys changed source bindings or placement.");
            await Frame();
            if (fbx!=null)
            {
                var third=await Drop(Path.GetFullPath(fbx),true);
                s.Position(third.Root,0,-1,-3);
                var group=Rig().SourceFor(third.Mesh)!;
                Require(group.FirstClip==6 && group.Clips==2 && group.Joints==7 &&
                    Rig().Clips.Skip(6).Any(c=>c.Name.Contains("Reach")) &&
                    Rig().Clips.Skip(6).Any(c=>c.Name.Contains("Lean")) && Metadata.HashFile(fbx)==extra,
                    "The animated FBX lost a joint or an action.");
            }
            ulong Part(ulong mesh)=>Enumerable.Range(0,(int)p.State.Count).Select(i=>p.At((uint)i))
                .Single(x=>x.Mesh?.Asset==mesh).Id;
            var east=Part(a.Mesh);
            var west=Part(b.Mesh);
            s.Position(a.Root,-17.65f,-1,0);
            s.Position(b.Root,-13.35f,-1,0);
            Require(s.ActiveCode!=null,"Missing playback assembly. "+s.CompilerOutput);
            p.SetScripts(p.State.Revision,east,[44121]);
            p.SetScripts(p.State.Revision,west,[44122]);
            s.Refresh();
            await s.Save();
            s.Debugger.Begin(continuous:false,reference:true);
            for (ulong i=0;i<=12;++i)
            {
                if (i>0) s.Tools.Step(s.Tools.Status().Revision);
                var state=p.State;
                Require(state.GameTick==i && p.TryReadAnimation(state.Revision,east,out var left) &&
                    p.TryReadAnimation(state.Revision,west,out var right) &&
                    left.Animation.Paused && !right.Animation.Paused &&
                    left.Animation.To.Clip==0 && left.Animation.To.Tick==60 &&
                    right.Animation.To.Clip==3 && right.Animation.To.Tick==48+i,
                    "The two clocks did not advance independently at tick "+i+". "+Issues());
            }
            s.PlayStop();
            await Frame();
            await pane.Operations.Reload(s.Token);
            await Frame();
            var saved=ModelSnapshot(p);
            File.WriteAllBytes(At("Saved.json"),saved);
            var fresh=GameWorkspace.OpenForUse(game.Manifest);
            var inspected=ProjectInspection.Inspect(game.Manifest);
            Require(!fresh.CharacterProject && fresh.Animation is not null && inspected.Required.Contains("character"),
                "Opening the ordinary project forgot animation requirements.");
            await ExportModel(s,output,saved);
            using (var scripts=new ScriptSource(Path.Combine(output,"Published","Scripts","Game.dll")))
            using (var cold=scripts.Open(fresh.Scene,null,fresh.Assets,fresh.Id))
            {
                var reopened=ModelSnapshot(cold);
                File.WriteAllBytes(At("Reopened.json"),reopened);
                Require(saved.SequenceEqual(reopened),"Opening the recipe changed an animation pose or binding.");
            }
            Require(Metadata.HashFile(gltf)==original && Metadata.HashFile(glb)==revised &&
                Issues()=="" && (await pane.Operations.Check(s.Token,true)).Length==0,
                "The model import changed an input or failed a source check. "+Issues());
            await VerifyModelPlayer(output,true,s.Token);
            using var frame=SKBitmap.Decode(At("Player.png"));
            Require(frame is { Width:640,Height:360 },"Missing exported playback frame.");
            // With this camera a unit at z=0 spans 110 pixels. The two
            // authored displacements bring both sails to +/-1.4 units.
            // At rest or sharing a controller at least one edge changes.
            for (int side=0;side<2;side++)
            {
                var painted=Enumerable.Range(side*320,320).Where(x=>
                {
                    var color=frame.GetPixel(x,180);
                    return color.Red>color.Green+22 && color.Green>color.Blue+5;
                }).ToArray();
                int center=side==0 ? 165 : 475;
                Require(painted.Length is >=132 and <=150 &&
                    Math.Abs(painted[0]-center+70)<=6 && Math.Abs(painted[^1]-center-70)<=6,
                    $"Wrong Player silhouette on side {side} ({painted.Length} pixels).");
            }
            Console.WriteLine($"Verified {Rig().Sources.Count} live actors with {Rig().Clips.Count} independent clips.");
            // Exercise the same project after its original two-controller
            // export. Keep the existing actor clocks live off camera.
            s.Position(a.Root,-100f,-1,0);
            s.Position(b.Root,100f,-1,0);
            foreach (var rigid in new[]{false,true})
            {
                var stage=Directory.CreateDirectory(At(rigid ? "Rigid" : "Skinned")).FullName;
                var source=PlacedSails(Path.Combine(stage,"Source"),rigid);
                var hash=Metadata.HashFile(source);
                var binding=await Drop(source,rigid,3);
                s.Position(binding.Root,-16.25f,-1,0);
                VisualBounds Measure(CollisionPose? pose=null)=>
                    p.Bounds(p.State.Revision,binding.Root,pose:pose);
                var rest=Measure();
                var clip=Rig().Clip(binding.Mesh,"Drift Ω");
                var middle=Measure(new(clip,.5));
                Require(rest.MeshCount==3 && MathF.Abs(rest.Center.X+.25f)<.0001f &&
                        MathF.Abs(middle.Center.X)<.0001f && MathF.Abs(middle.Minimum.X+2.44f)<.0001f &&
                        MathF.Abs(middle.Maximum.X-2.44f)<.0001f,
                    $"Incorrect placement bounds for {source}. Rest {rest}, sample {middle}");
                var copies=Enumerable.Range(0,(int)p.State.Count).Select(i=>p.At((uint)i))
                    .Where(x=>x.Mesh?.Asset==binding.Mesh).ToArray();
                var owner=copies.Single(x=>x.Parent==binding.Root);
                Require(copies.Length==3 && copies.Count(x=>x.Parent==owner.Id)==2,
                    "The placements lost their shared playback owner");
                p.SetScripts(p.State.Revision,owner.Id,[44123]);
                s.Refresh();
                await s.Save();
                await Frame();
                await pane.Operations.Reload(s.Token);
                await Frame();
                Require(Measure()==rest && Measure(new(clip,.5))==middle && Metadata.HashFile(source)==hash,
                    "An instance moved after reload or the import changed its source");
                await VerifyModelExport(s,stage,ModelSnapshot(p),true);
                using var placed=SKBitmap.Decode(Path.Combine(stage,"Player.png"));
                Require(placed is { Width:640,Height:360 },"Missing exported placement image");
                foreach (int center in new[]{121,320,519})
                {
                    bool Painted(int x)
                    {
                        var color=placed!.GetPixel(x,180);
                        return color.Red>color.Green+22 && color.Green>color.Blue+5;
                    }
                    Require(Painted(center-52) && Painted(center+52) && !Painted(center-86) && !Painted(center+86),
                        $"A copy was missing or displaced around {center} in the exported player for {source}");
                }
                p.SetScripts(p.State.Revision,owner.Id,[]);
                s.Position(binding.Root,200f,-1,0);
                s.Refresh();
                Console.WriteLine($"Verified all three instances of {source}, sampled bounds and published pixels.");
            }
        });
    }
}
