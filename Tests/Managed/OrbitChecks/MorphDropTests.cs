using Avalonia;
using Avalonia.Input;
using Cosmic.Studio;
using Cosmic.Tools;
using SkiaSharp;

namespace Cosmic.OrbitChecks;

internal static partial class Checks
{
    private static int MorphDrop(string output)
    {
        if (Path.Exists(output)) throw new IOException("Choose a new test directory.");
        Directory.CreateDirectory(output);
        string At(string name)=>Path.Combine(output,name);
        var project=GameStarter.Find("empty").Create(At("Project"),"Shape animation",default).GetAwaiter().GetResult();
        File.WriteAllText(Path.Combine(project.Scripts,"Shapes.cs"),"""
            using Cosmic;
            public static class Playback
            {
                public static void Check(ScriptContext item,int source)
                {
                    var clock=item.Animation;
                    var rig=clock.Character!;
                    var mesh=rig.Parts[rig.Sources[source].FirstPart].Mesh;
                    int node=rig.Bone(mesh,"Canvas");
                    System.Span<float> values=stackalloc float[6];
                    if (rig.MorphTargets(node)!=6 || clock.ReadMorphWeights(node,values)!=6 ||
                        values[0]!=(source==0 ? -1 : 1) || values[5]!=(source==0 ? 2 : -1))
                        throw new System.InvalidOperationException("The selected model lost its animated shape.");
                }
            }

            [Script(44143)]
            public sealed class Wide : AnimatedBehaviour
            {
                public override void OnStart(ScriptContext item)
                {
                    var clock=item.Animation;
                    var rig=clock.Character!;
                    clock.Play(rig.Clip(rig.Mesh,"Spread"),false,60);
                    clock.CrossFade(rig.Clip(rig.Mesh,"Switch"),24,false);
                    clock.CrossFade(rig.Clip(rig.Mesh,"Curve"),24,false);
                    clock.Pause();
                    Playback.Check(item,0);
                }
                public override void FixedUpdate(ScriptContext item)=>Playback.Check(item,0);
            }
            [Script(44144)]
            public sealed class Narrow : AnimatedBehaviour
            {
                public override void OnStart(ScriptContext item)
                {
                    var clock=item.Animation;
                    var rig=clock.Character!;
                    var mesh=rig.Parts[rig.Sources[1].FirstPart].Mesh;
                    clock.Play(rig.Clip(mesh,"Switch"),false,35);
                    Playback.Check(item,1);
                }
                public override void FixedUpdate(ScriptContext item)
                {
                    if (item.GameTick<25) Playback.Check(item,1);
                }
            }
            """);
        var gltf=MorphExamples.Write(At("Skinned"),true,peak:1.5f,properties:true);
        var other=MorphExamples.Write(At("Static matrix"),false,.125f);
        var glb=At("Alias Ω.glb");
        AnimatedBinary(other,glb,0);
        string Stream()=>Path.Combine(At("Skinned"),"Sail.bin");
        var glbHash=Metadata.HashFile(glb);
        var gltfHash=Metadata.HashFile(gltf);
        var original=Metadata.HashFile(Stream());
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
            async Task<(ulong Root,ulong Part,ulong Mesh)> Drop(string path)
            {
                uint index=p.Library.Models;
                var region=scene.Region();
                await DropFiles(host,scene.Area,new Point(region.Center.X,region.Center.Y),DragDropEffects.Copy,path);
                await Until(()=>!pane.Importing && (p.Library.Models>index || Issues()!=""),"Shape import timed out.",90);
                Require(p.Library.Models==index+1 && !pane.Reviewing && host.OwnedWindows.Count==0 &&
                    Rig().Sources.Count==index+1,"An ordinary drop did not publish the shape animation. "+Issues());
                var root=s.Selection.Single();
                var source=Rig().Sources[(int)index];
                var binding=Rig().Parts[source.FirstPart];
                int node=Rig().Bone(binding.Mesh,"Canvas");
                Require(Rig().MorphTargets(node)==6 && Rig().Bones[node].MatrixOnly==(index==1),
                    "A shape node lost its weights or transform.");
                var part=Enumerable.Range(0,(int)p.State.Count).Select(i=>p.At((uint)i)).Single(x=>x.Mesh?.Asset==binding.Mesh);
                await Frame();
                return (root,part.Id,binding.Mesh);
            }
            await Frame();
            var wide=await Drop(gltf);
            void CheckShape(float peak)
            {
                var rest=p.CharacterBounds();
                var pose=p.CharacterBounds(Rig().Clip(wide.Mesh,"Spread"),.5);
                Require(Math.Abs(rest.Minimum.X-(16-.64f+.125f))<.0001f &&
                    Math.Abs(pose.Minimum.X-(15.75f-.64f-.25f*peak))<.0001f &&
                    Math.Abs(pose.Maximum.X-(15.75f+.64f+.25f*peak))<.0001f,
                    "Unexpected rest or animated mesh bounds.");
            }
            CheckShape(1.5f);
            s.Position(wide.Root,-17.07f,-1,0);
            var position=p.Find(wide.Root).Local;
            pane.Browse(Shelf.Models);
            var model=pane.Matches.Single(x=>x.Model?.Id==p.ModelAt(0).Id);
            // Change only a sidecar buffer and retain the user's placement.
            MorphExamples.Write(At("Skinned"),true,properties:true);
            var revision=Metadata.HashFile(Stream());
            Require(gltfHash==Metadata.HashFile(gltf) && original!=revision,"Expected a binary-only source edit.");
            await pane.ReimportOriginal(model);
            CheckShape(2);
            Require(Rig().Parts[0].Mesh==wide.Mesh && p.Find(wide.Root).Local==position,
                "Reimport replaced the actor or changed its placement.");
            await Frame();
            var narrow=await Drop(glb);
            s.Position(narrow.Root,-14.85f,-1,0);
            Require(s.ActiveCode!=null,"Missing playback assembly. "+s.CompilerOutput);
            p.SetScripts(p.State.Revision,wide.Part,[44143]);
            p.SetScripts(p.State.Revision,narrow.Part,[44144]);
            s.Refresh();
            await s.Save();
            s.Debugger.Begin(continuous:false,reference:true);
            for (int i=0;i<12;++i)
            {
                s.Tools.Step(s.Tools.Status().Revision);
                if (i==4) GC.Collect(2,GCCollectionMode.Forced,true,true);
            }
            var play=p.State;
            Require(play.GameTick==12 && p.TryReadAnimation(play.Revision,wide.Part,out var left) &&
                p.TryReadAnimation(play.Revision,narrow.Part,out var right) &&
                left.Animation.FrozenFrom && left.Animation.Paused && right.Animation.To.Tick==47,
                "Morph actors did not keep separate clocks. "+Issues());
            s.PlayStop();
            await Frame();
            await pane.Operations.Reload(s.Token);
            await Frame();
            var saved=ModelSnapshot(p);
            File.WriteAllBytes(At("Saved.json"),saved);
            await ExportModel(s,output,saved);
            using (var scripts=new ScriptSource(Path.Combine(output,"Published","Scripts","Game.dll")))
            using (var cold=scripts.Open(game.Scene,null,game.Assets,game.Id))
            {
                var reopened=ModelSnapshot(cold);
                File.WriteAllBytes(At("Reopened.json"),reopened);
                Require(saved.SequenceEqual(reopened),"Opening the recipe changed an animated shape.");
            }
            Require(Metadata.HashFile(gltf)==gltfHash && Metadata.HashFile(glb)==glbHash &&
                Metadata.HashFile(Stream())==revision && Issues()=="" && (await pane.Operations.Check(s.Token,true)).Length==0,
                "A source file changed during import or reimport. "+Issues());
            await VerifyModelPlayer(output,true,s.Token);
            using var frame=SKBitmap.Decode(At("Player.png"));
            Require(frame is { Width:640,Height:360 },"Missing exported shape frame.");
            // The verification camera sees 110 pixels per world unit at
            // this depth. The wide sail spans 2.28 units and the narrow
            // spans 1.03. At rest both would measure roughly 1.1 units.
            for (int side=0;side<2;++side)
            {
                var painted=Enumerable.Range(side*320,320).Where(x=>
                {
                    var color=frame.GetPixel(x,180);
                    return color.Red>color.Green+22 && color.Green>color.Blue+5;
                }).ToArray();
                int center=side==0 ? 174 : 475;
                int radius=side==0 ? 126 : 57;
                Require(Math.Abs(painted.Length-2*radius)<=10 &&
                    Math.Abs(painted[0]-center+radius)<=6 && Math.Abs(painted[^1]-center-radius)<=6,
                    $"Wrong Player shape on side {side} ({painted.Length} pixels, {painted.FirstOrDefault()} to {painted.LastOrDefault()}).");
                Console.WriteLine($"Shape {side} rendered {painted.Length} colored pixels, from {painted[0]} to {painted[^1]}.");
            }
        });
    }
}
