using System.Numerics;
using System.Security.Cryptography;
using System.Text.Json;
using Avalonia;
using Avalonia.Input;
using Cosmic.Studio;
using Cosmic.TestAssets;
using Cosmic.Tools;

namespace Cosmic.OrbitChecks;

internal static partial class Checks
{
    private static class ControllerTests
    {
        private static (string Camera,string Rig) WriteInputs(string output)
        {
            if (Path.Exists(output)) throw new IOException("Choose a new controller test directory.");
            Directory.CreateDirectory(output);
            var camera=Path.Combine(output,"Camera.gltf");
            File.WriteAllText(camera,"""
                {"asset":{"version":"2.0"},"nodes":[{"name":"Inactive","camera":0,"translation":[0,3,7]}],
                 "scenes":[{"nodes":[0]}],"scene":0,
                 "cameras":[{"type":"perspective","perspective":{"yfov":0.76,"znear":0.1}}]}
                """);
            var rig=Path.Combine(output,"Equipment.fbx");
            using var source=typeof(Checks).Assembly.GetManifestResourceStream("Camera.Rig")!;
            using var target=File.Create(rig);
            source.CopyTo(target);
            return (camera,rig);
        }

        private static string SwitchingLamp(string folder)
        {
            Directory.CreateDirectory(folder);
            using (var stream=new BinaryWriter(File.Create(Path.Combine(folder,"Switch.bin"))))
            {
                foreach (float f in new float[] { 0,1,2, -1,-1,0, 1,-1,0, 0,1,0 }) stream.Write(f);
                stream.Write(new byte[] {0,1,0,0});
            }
            var file=Path.Combine(folder,"Switch.gltf");
            File.WriteAllText(file,"""
                {"asset":{"version":"2.0"},"scene":0,"scenes":[{"nodes":[0,2]}],
                 "extensionsUsed":["KHR_animation_pointer","KHR_node_visibility","KHR_lights_punctual"],
                 "extensions":{"KHR_lights_punctual":{"lights":[{"type":"point","intensity":3},{"type":"point","intensity":2}]}},
                 "nodes":[{"name":"Gate","children":[1],"extensions":{"KHR_node_visibility":{"visible":false}}},
                          {"name":"Front","mesh":0,"extensions":{"KHR_lights_punctual":{"light":0}}},
                          {"name":"Rear","mesh":0,"translation":[0,0,-1],"extensions":{"KHR_lights_punctual":{"light":1}}}],
                 "meshes":[{"name":"Triangle","primitives":[{"attributes":{"POSITION":1},"material":0}]}],
                 "materials":[{"name":"Face"}],
                 "buffers":[{"uri":"Switch.bin","byteLength":52}],
                 "bufferViews":[{"buffer":0,"byteLength":12},{"buffer":0,"byteOffset":12,"byteLength":36},
                                {"buffer":0,"byteOffset":48,"byteLength":3}],
                 "accessors":[{"bufferView":0,"componentType":5126,"count":3,"type":"SCALAR","min":[0],"max":[2]},
                              {"bufferView":1,"componentType":5126,"count":3,"type":"VEC3","min":[-1,-1,0],"max":[1,1,0]},
                              {"bufferView":2,"componentType":5121,"count":3,"type":"SCALAR"}],
                 "animations":[{"name":"Gate","samplers":[{"input":0,"output":2,"interpolation":"STEP"}],
                   "channels":[{"sampler":0,"target":{"path":"pointer","extensions":{"KHR_animation_pointer":{
                     "pointer":"/nodes/0/extensions/KHR_node_visibility/visible"}}}}]}]}
                """);
            return file;
        }

        private static string Lines(string folder)
        {
            Directory.CreateDirectory(folder);
            using (var stream=new BinaryWriter(File.Create(Path.Combine(folder,"Data.bin"))))
            {
                foreach (float f in new float[] { 0,0,0, 0,1,0, .5f,.5f,0, -2,0,0, 2,0,0, 0,1, 8,3,0, 8,4,0 })
                    stream.Write(f);
            }
            // The distant hidden copies would shrink the visible instances
            // to a dot if either a static parent or a rig failed to hide them.
            var file=Path.Combine(folder,"Markers.gltf");
            File.WriteAllText(file,"""
                {"asset":{"version":"2.0"},"scene":0,"scenes":[{"nodes":[0,1,3]}],
                 "extensionsUsed":["EXT_mesh_gpu_instancing","KHR_node_visibility"],
                 "extensionsRequired":["EXT_mesh_gpu_instancing","KHR_node_visibility"],
                 "nodes":[{"translation":[8,3,0],"mesh":0,
                  "extensions":{"EXT_mesh_gpu_instancing":{"attributes":{"TRANSLATION":2}}}},
                  {"name":"Parked","children":[2],"extensions":{"KHR_node_visibility":{"visible":false}}},
                  {"name":"Static","mesh":0,"translation":[-800,3,0]},
                  {"name":"Curtain","children":[4],"extensions":{"KHR_node_visibility":{"visible":false}}},
                  {"name":"Moving","mesh":0,"translation":[800,3,0]}],
                 "meshes":[{"primitives":[{"attributes":{"POSITION":0},"mode":1},{"attributes":{"POSITION":1},"mode":0}]}],
                 "animations":[{"name":"Raise","samplers":[{"input":3,"output":4}],
                   "channels":[{"sampler":0,"target":{"node":0,"path":"translation"}},
                    {"sampler":0,"target":{"node":4,"path":"translation"}}]}],
                 "buffers":[{"uri":"Data.bin","byteLength":92}],
                 "bufferViews":[{"buffer":0,"byteOffset":0,"byteLength":36,"byteStride":12,"target":34962},
                    {"buffer":0,"byteOffset":36,"byteLength":24},{"buffer":0,"byteOffset":60,"byteLength":8},
                    {"buffer":0,"byteOffset":68,"byteLength":24}],
                 "accessors":[{"bufferView":0,"componentType":5126,"count":2,"type":"VEC3","min":[0,0,0],"max":[0,1,0]},
                    {"bufferView":0,"byteOffset":24,"componentType":5126,"count":1,"type":"VEC3","min":[0.5,0.5,0],"max":[0.5,0.5,0]},
                    {"bufferView":1,"componentType":5126,"count":2,"type":"VEC3"},
                    {"bufferView":2,"componentType":5126,"count":2,"type":"SCALAR","min":[0],"max":[1]},
                    {"bufferView":3,"componentType":5126,"count":2,"type":"VEC3"}]}
                """);
            return file;
        }

        private static (string Model,string Motion,string Scene) Cook(GameWorkspace game,string sceneFile,string packed)
        {
            foreach (var name in new[]{"Assets","API","Scripts","Scenes"})
                Directory.CreateDirectory(Path.Combine(packed,name));
            foreach (var name in new[]{"Game.csproj","API/Cosmic.dll"})
                File.Copy(Path.Combine(game.Root,name),Path.Combine(packed,name));
            var model=Path.Combine(packed,"Assets","Game.cpack");
            var motion=Path.Combine(packed,"Assets","Game.crig");
            var scene=Path.Combine(packed,"Assets","Game.scene.json");
            var exe=Path.Combine(AppContext.BaseDirectory,OperatingSystem.IsWindows() ? "CosmicImport.exe" : "CosmicImport");
            using (var importer=System.Diagnostics.Process.Start(new System.Diagnostics.ProcessStartInfo(exe)
            {
                UseShellExecute=false,CreateNoWindow=true,
                ArgumentList={"cook",game.Assets,model,"--workers","1"}
            })!)
            {
                importer.WaitForExit();
                Require(importer.ExitCode==0,"Controller cook failed.");
            }
            File.Copy(sceneFile,scene);
            File.WriteAllText(Path.Combine(packed,"Game.cosmicproject"),JsonSerializer.Serialize(new
            {
                cosmicProject=1,id=game.Id,name="Controller playback",content="character",
                animation=new {slots=0,motionMiB=256,solverMiB=256,uploadMiB=(int?)null,gpuMiB=(int?)null}
            }));
            return (model,motion,scene);
        }

        private static void StageIndexed(SceneTools tools,string folder)
        {
            var assets=Directory.CreateDirectory(Path.Combine(folder,"Assets")).FullName;
            tools.WriteBuild(tools.Status().Revision,folder,true,default,()=>[]);
            foreach (var file in new[]{"Game.scene.json","Game.cpack","Game.crig","Game.cindex"})
                Require(new FileInfo(Path.Combine(assets,file)).Length>0,"Incomplete indexed controller export.");
        }

        // Real source import, project creation, appended drops, generated
        // script, play and save/load without an editor or renderer.
        internal static int Run(string output)
        {
            var files=WriteInputs(output);
            string At(string name)=>Path.Combine(output,name);
            var created=GameWorkspace.FromModel(At("Project"),"Independent camera",
                new(files.Camera,16,16)).GetAwaiter().GetResult();
            var game=created.Workspace;
            using var scripts=new ScriptSource(game.AssemblyPath,deferred:true);
            using var p=scripts.Open(game.Scene,null,game.Assets,game.Id,game.Cache);
            var tools=new SceneTools(p,game.Saves,null,p.Actions,null,scripts);
            string Stamp()=>tools.Status().Revision;
            Require(created.Meshes==0 && created.Materials==0 && p.State.AssetCount==0 && p.Character==null,
                "Static camera-only model acquired geometry.");
            int[] Preview(uint modelIndex,ulong mesh=0)
            {
                using var model=mesh==0 ? p.ReadModelAsync(p.State.Revision,modelIndex).GetAwaiter().GetResult() : null;
                var view=Host.AssetSnapshot(p);
                byte[] image;
                try {image=Host.DrawThumbnail(view,mesh,0,96,0,0,model).Bytes;}
                finally {Host.cosmic_view_release(view);}
                var columns=Enumerable.Range(0,96*96).Where(i=>image[4*i+3]>0).Select(i=>i%96).ToArray();
                Require(columns.Length>0,"No visible content in the model preview.");
                return columns;
            }
            Preview(0);
            uint Import(string name,string path,bool componentsOnly)
            {
                uint index=p.Library.Models;
                using var draft=game.PrepareModel(tools,Stamp(),name,new(path,0)).GetAwaiter().GetResult();
                var review=draft.Review;
                if (componentsOnly)
                    Require(review.FirstMesh==0 && review.FirstMaterial==0 && review.Meshes==0 &&
                        review.Materials==0 && review.Instances==0,"A transform branch acquired drawable resources.");
                draft.Accept(review.Digest).GetAwaiter().GetResult();
                Require(p.Library.Models==index+1,"An accepted model is missing from the catalog.");
                Preview(index);
                return index;
            }
            ulong Place(uint index,ulong target,Vector3 position)
            {
                var group=tools.PlaceModel(game,Stamp(),index,p.ModelAt(index).Id,[],default,position)
                    .GetAwaiter().GetResult().Instances;
                var rows=Enumerable.Range(0,checked((int)group.Stride)).Select(i=>p.Find(group.FirstId+(ulong)i)).ToArray();
                Require(rows.Length==4 && rows.All(r=>r.Mesh==null) && rows[0].World.Translation==position &&
                    !p.Bounds(p.State.Revision,group.FirstId).HasGeometry,"Invalid placement of a camera and light.");
                var root=rows.Single(row=>p.AnimationTarget(row.Id)==target);
                Require(rows.Single(r=>r.Camera?.Settings.Output==CameraOutput.Disabled).Parent==root.Id &&
                    rows.Single(r=>r.Light!=null).Parent==root.Id,"Dropped camera or light lost its transform controller.");
                return root.Id;
            }
            uint equipment=Import("First",files.Rig,true);
            var first=p.Character ?? throw new Exception("No animation directory after camera import.");
            var track=first.TransformTracks.Single();
            var a=first.SourceFor(track.Id)!;
            Require(first.Mesh==0 && first.Joints==0 && first.Parts.Count==0 && !first.Animates(track.Id) &&
                a.ReferenceAsset==track.Id && first.Clip(track.Id,"Fold")==0 && first.Bones[(int)track.RigNode].Name=="Sweep",
                "A transform-only source acquired unrelated mesh metadata.");
            var page=AnimationQuery.Read(p,_=>true,Stamp(),Stamp(),null,0,32,0);
            Require(page.Parts.Length==0 && page.TransformTracks.Single().Source==a,
                "The inspection query returned no animation source for the camera controller.");
            var pose=p.CharacterBounds(0,.5);
            Require(!pose.HasGeometry && Math.Abs(pose.Center.X-1.5f)<.0001f,"Camera controller sample did not move.");
            ulong actor=Place(equipment,track.Id,new(2,1,-1));
            var take=Take.New("Camera sweep",first,track.Id).BindForPublish(first,null,track.Id);
            take.Validate(first);
            Import("Second",CharacterFixture.Write(At("Source")),false);
            uint another=Import("Third",files.Rig,true);
            var final=p.Character!;
            Require(final.Sources.Count==3 && final.TransformTracks.Count==2 && final.Parts.Count==1 &&
                final.SourceFor(track.Id)==a && final.SourceFor(final.Parts[0].Mesh)==final.Sources[1] &&
                final.SourceFor(final.TransformTracks[^1].Id)==final.Sources[2],"A composed model lost its source boundary.");
            ulong other=Place(another,final.TransformTracks[^1].Id,new(-3,4,0));
            using (var original=p.ReadModelAsync(p.State.Revision,equipment).GetAwaiter().GetResult())
            {
                static ulong[] Links(Prefab prefab)
                {
                    using var data=JsonDocument.Parse(prefab.Encode());
                    return data.RootElement.GetProperty("objects").EnumerateArray().Where(o=>o.TryGetProperty("actorMount",out _))
                        .Select(o=>o.GetProperty("actorMount")).Select(m=>ulong.Parse(
                            (m.TryGetProperty("track",out var child) ? child : m.GetProperty("controller")).GetString()!)).ToArray();
                }
                var destination=final.TransformTracks[^1].Id;
                using var mapped=p.RemapPrefab(p.State.Revision,original,[new(AssetKind.TransformTrack,track.Id,destination)]);
                Require(Links(mapped).SequenceEqual([destination,destination,destination]) &&
                    Links(original).SequenceEqual([track.Id,track.Id,track.Id]),"Prefab transfer lost an actor attachment.");
                var copy=p.Instantiate(p.State.Revision,mapped);
                Require(p.AnimationTarget(copy.FirstId+1)==destination,"Retargeted controller resolved an unrelated source.");
                try
                {
                    using var wrong=p.RemapPrefab(p.State.Revision,original,[new(AssetKind.TransformTrack,track.Id,final.Parts[0].Mesh)]);
                    throw new Exception("Retargeted a controller to an unrelated mesh.");
                }
                catch (InvalidOperationException ex) when (ex.Message.Contains("destination transform track")) {}
            }
            take.ResolveBindings(final).Validate(final);
            var bytes=JsonSerializer.SerializeToUtf8Bytes(take,Take.Format);
            string hash=Convert.ToHexString(SHA256.HashData(bytes));
            string asset=Path.Combine(game.Root,TimelineCode.PathTo(take.Id,hash));
            Directory.CreateDirectory(Path.GetDirectoryName(asset)!);
            File.WriteAllBytes(asset,bytes);
            game.Generate(take.Type,null,TakeLibrary.Code(take,hash),default,()=>{});
            game.VerifyTimelines(final,default);
            var build=game.Start(tools).GetAwaiter().GetResult();
            Require(build.Succeeded,build.Issue+" "+build.Output);
            tools.Scripts(Stamp(),actor.ToString(),[take.Script.ToString()]);
            p.SaveNew(p.State.Revision,At("Saved.scene.json"));
            p.Play(p.State.Revision);
            p.Advance(p.State.Revision,15);
            Require(p.TryReadAnimation(p.State.Revision,actor,out var sample) && sample.Animation==take.Cursor(15),
                "Generated camera controller lost its animation track.");
            p.Stop(p.State.Revision);
            using (var cold=Project.OpenCharacter(game.Id,At("Saved.scene.json"),game.Assets,null))
            {
                Require(cold.Character!.Sources.SequenceEqual(final.Sources) && cold.AnimationTarget(actor)==track.Id,
                    "Cold reload changed the controller source or hierarchy.");
            }
            // Exercise the same pair through native loading and managed
            // project inspection. Neither side can lag the current format.
            var packed=At("Packed");
            var (model,motion,scene)=Cook(game,At("Saved.scene.json"),packed);
            var inspected=ProjectInspection.Inspect(packed);
            using (var published=scripts.Open(scene,null,model,game.Id,motion:motion))
            {
                Require(inspected.MotionFormat==11 && published.AnimationTarget(actor)==track.Id &&
                    published.Character!.TransformTracks.SequenceEqual(final.TransformTracks),
                    "The published controller project lost its animation directory.");
                published.Play(published.State.Revision);
                published.Advance(published.State.Revision,15);
                Require(published.TryReadAnimation(published.State.Revision,actor,out var replay) &&
                    replay.Animation==sample.Animation,"Packed and authored camera playback diverged.");
                published.Stop(published.State.Revision);
            }
            StageIndexed(tools,At("Indexed"));
            tools.Scripts(Stamp(),other.ToString(),[take.Script.ToString()]);
            try {p.Play(p.State.Revision);throw new Exception("Attached a controller to an unrelated model.");}
            catch (Exception ex) when (!p.State.Playing && ex.ToString().Contains("different animated model")) {}
            uint markers=Import("Fourth",Lines(At("Markers")),false);
            var columns=Preview(markers);
            Require(columns.Count(x=>x<24)>10 && columns.Count(x=>x>=72)>10 &&
                columns.All(x=>x is <24 or >=72) && columns.Distinct().Count()==4,
                "The model preview lost an animated line or point instance.");
            var chart=Preview(markers,p.Character!.Parts[^1].Mesh);
            Require(chart.Distinct().Count()==2,"The mesh preview lost a point or line.");
            using (var marker=p.ReadModelAsync(p.State.Revision,markers).GetAwaiter().GetResult())
            {
                var nodes=PlacementData.Nodes(marker) ?? throw new Exception("Missing instance data in the placement.");
                var added=p.Instantiate(p.State.Revision,marker);
                var index=Array.FindIndex(nodes,row=>row is {} value && value.TryGetProperty("mesh",out var m) &&
                    m.TryGetProperty("instancePose",out _));
                Require(index>=0,"An animated placement lost its instance pose.");
                var id=added.FirstId+(ulong)index;
                var mesh=SceneTools.Describe(p.Find(id)).Components.Mesh!;
                byte[] CaptureMarker()
                {
                    using var saved=p.CapturePrefab(p.State.Revision,added.FirstId,marker.Name,marker.Id);
                    return saved.Encode();
                }
                var previous=CaptureMarker();
                p.SetComponents(p.State.Revision,id,null,null,null);
                var stamp=p.State.Revision;
                void RejectMesh(byte[] data,string expected)
                {
                    try
                    {
                        tools.RestoreMesh(Stamp(),id,mesh,data);
                        throw new Exception("Accepted incomplete or mismatched placement data.");
                    }
                    catch (Exception ex) when (ex.Message.Contains(expected)) {}
                    Require(stamp==p.State.Revision && p.Find(id).Mesh==null,"Invalid mesh recovery changed the scene.");
                }
                RejectMesh("""[{"mesh":{"asset":"0"}}]"""u8.ToArray(),"Placement mesh changed");
                RejectMesh("[null]"u8.ToArray(),"Missing placement mesh properties");
                RejectMesh(JsonSerializer.SerializeToUtf8Bytes(new[]{new {mesh=new {asset=mesh.Asset}}}),
                    "Missing placement mesh properties");
                tools.RestoreMesh(Stamp(),id,mesh,JsonSerializer.SerializeToUtf8Bytes(new[]{nodes[index]}));
                Require(CaptureMarker().SequenceEqual(previous),"Selective mesh restore lost the instance pose.");
                p.Undo(p.State.Revision);
                Require(p.Find(id).Mesh==null,"Selective mesh restore crossed the original removal.");
                p.Redo(p.State.Revision);
                Require(CaptureMarker().SequenceEqual(previous),"Mesh recovery did not survive redo.");
                p.Erase(p.State.Revision,added.FirstId);
            }

            // Replace one of two copies of the same original animation.
            // A controller-only source has neither a first mesh nor a
            // material row to use as an identity during migration.
            var baseline=At("CopySource");
            new ProjectInventory(game.Root,default).CopyTo(baseline,default,includeMetadata:true);
            File.Copy(At("Saved.scene.json"),Path.Combine(baseline,Path.GetRelativePath(game.Root,game.Scene)),true);
            var replacement=At("Resampled.fbx");
            File.WriteAllText(replacement,File.ReadAllText(files.Rig).Replace("0,1.5,0.25","0,2.5,0.25"));
            var source=p.SourceAt(p.ModelAt(equipment).File).Path;
            var request=new AssetChange(1,new ModelChange(source,replacement));
            var destinationPath=At("Retargeted");
            var plan=AssetCopy.Review(baseline,destinationPath,request,default).GetAwaiter().GetResult();
            Require(plan.Conflicts.Length==0,"A controller-only replacement requires artificial mesh bindings.");
            var manifest=AssetCopy.Publish(baseline,destinationPath,request,plan.Id,default).GetAwaiter().GetResult();
            var revised=GameWorkspace.Open(manifest);
            using (var loaded=scripts.Open(revised.Scene,null,revised.Assets,revised.Id,revised.Cache))
            {
                var next=loaded.Character!;
                int secondClip=final.Sources[2].FirstClip;
                Require(next.TransformTracks.SequenceEqual(final.TransformTracks) &&
                    next.ClipReference(0).Digest!=final.ClipReference(0).Digest &&
                    next.ClipReference(secondClip).Digest==final.ClipReference(secondClip).Digest &&
                    loaded.AnimationTarget(actor)==track.Id && loaded.Find(actor).Scripts.Contains(take.Script) &&
                    loaded.AnimationTarget(other)==final.TransformTracks[^1].Id,
                    "Replacing one camera animation changed another source or its attachment IDs.");
                take.ResolveBindings(next).Validate(next);
                loaded.Play(loaded.State.Revision);
                loaded.Advance(loaded.State.Revision,15);
                Require(loaded.TryReadAnimation(loaded.State.Revision,actor,out var changed) &&
                    changed.Animation==sample.Animation,"A replaced camera lost its controller during play.");
                loaded.Stop(loaded.State.Revision);
            }
            // Restore a previously cooked character from the exact
            // original, reserving a non-default range for its controller.
            var originalArt=Path.Combine(Path.GetDirectoryName(game.Assets)!,source);
            var project=GameWorkspace.FromCharacter(At("Actor"),"Camera sweep",
                CharacterImport.Parse(originalArt,["--size","16","--scenery","--mesh-id","103"]))
                .GetAwaiter().GetResult();
            Require(project.Character.Parts.Count==0 && project.Character.TransformTracks.Single().Id==103,
                "The character workflow renumbered its single transform controller.");
            var cooked=At("Frozen");
            var editable=At("Restored");
            Cook(project.Workspace,project.Workspace.Scene,cooked);
            File.Copy(Path.Combine(project.Workspace.Scripts,"Performance.cs"),Path.Combine(cooked,"Scripts","Performance.cs"));
            var conversion=CharacterCopy.Plan(cooked,editable,originalArt,null,default);
            var converted=CharacterCopy.Publish(cooked,editable,originalArt,null,conversion.Id,default).GetAwaiter().GetResult();
            var restored=GameWorkspace.Open(converted);
            using (var performance=new ScriptSource(restored.AssemblyPath,deferred:true))
            using (var loaded=performance.Open(restored.Scene,null,restored.Assets,restored.Id,restored.Cache))
            {
                var editor=new SceneTools(loaded,restored.Saves,null,loaded.Actions,null,performance);
                var compiled=restored.Start(editor).GetAwaiter().GetResult();
                Require(compiled.Succeeded,compiled.Issue+" "+compiled.Output);
                var driver=Enumerable.Range(0,(int)loaded.State.Count).Select(i=>loaded.At((uint)i))
                    .Single(item=>loaded.AnimationTarget(item.Id)==103);
                Require(driver.Scripts.Contains(47001UL) && loaded.State.AssetCount==0 &&
                    loaded.Character!.TransformTracks.SequenceEqual(project.Character.TransformTracks),
                    "Recovering the source lost the controller, script or track identity.");
                StageIndexed(editor,At("Solo"));
                loaded.Play(loaded.State.Revision);
                loaded.Advance(loaded.State.Revision,15);
                Require(loaded.TryReadAnimation(loaded.State.Revision,driver.Id,out var cursor) &&
                    cursor.Animation.To is { Clip:0, Tick:15 },"A recovered controller failed to play its original action.");
                loaded.Stop(loaded.State.Revision);
            }
            // Hide the animated branch at rest. The camera remains available,
            // while only a lamp that resets inherited visibility contributes
            // to framing. A static sibling can supply the same visible light.
            const string sweep="P: \"Lcl Translation\", \"Lcl Translation\", \"\", \"A\",0,0,0";
            const string lamp="P: \"Lcl Translation\", \"Lcl Translation\", \"\", \"A\",-1,3,-2";
            var rigText=File.ReadAllText(files.Rig);
            var hidden=rigText.Replace(sweep,sweep+"\n            P: \"Visibility\", \"Visibility\", \"\", \"A\",0");
            uint Variant(string name,string text)
            {
                var file=At(name+".fbx");
                File.WriteAllText(file,text);
                return Import(name,file,true);
            }
            var lit=Preview(equipment);
            var masked=Preview(Variant("Hidden",hidden));
            var far=Preview(Variant("Far",hidden.Replace(lamp,lamp.Replace("-1,","-700,"))));
            var independent=Preview(Variant("Independent",hidden.Replace(lamp,
                lamp+"\n            P: \"Visibility Inheritance\", \"Visibility Inheritance\", \"\", \"\",0")));
            Require(!lit.SequenceEqual(masked) && masked.SequenceEqual(far) && independent.SequenceEqual(lit),
                "A hidden FBX lamp affected preview bounds, or an inheritance reset lost the visible lamp.");
            var from=rigText.IndexOf("    Model: 3,",StringComparison.Ordinal);
            var to=rigText.IndexOf("    AnimationStack:",StringComparison.Ordinal);
            var spare=rigText[from..to].Replace("Model: 3,","Model: 4,")
                .Replace("NodeAttribute: 13,","NodeAttribute: 14,").Replace("::Beam","::Still");
            var mixed=Variant("Mixed",hidden.Replace("    AnimationStack:",spare+"    AnimationStack:")
                .Replace("Connections: {","Connections: {\n    C: \"OO\",4,0\n    C: \"OO\",14,4"));
            Require(Preview(mixed).SequenceEqual(lit),"The static sibling inherited an animated lamp's visibility.");
            using (var prefab=p.ReadModelAsync(p.State.Revision,mixed).GetAwaiter().GetResult())
            {
                var firstCopy=p.Instantiate(p.State.Revision,prefab);
                var secondCopy=p.Instantiate(p.State.Revision,prefab);
                var secondRoot=secondCopy.FirstId;
                byte[] Capture()
                {
                    using var saved=p.CapturePrefab(p.State.Revision,secondRoot,prefab.Name,prefab.Id);
                    return saved.Encode();
                }
                var before=Capture();
                using var data=JsonDocument.Parse(before);
                var lamps=data.RootElement.GetProperty("objects").EnumerateArray()
                    .Where(node=>node.TryGetProperty("light",out _)).ToArray();
                Require(lamps.Length==2 && lamps.Count(node=>node.TryGetProperty("actorMount",out _))==1,
                    "Mixed equipment lost the distinction between static and animated lamps.");
                p.Erase(p.State.Revision,firstCopy.FirstId);
                Require(Capture().SequenceEqual(before),"Deleting a mixed placement changed an independent copy.");
                p.Undo(p.State.Revision);
                Require(Capture().SequenceEqual(before),"Undo reassigned the surviving copy.");
            }
            Console.WriteLine("Passed camera-only creation, FBX drops, timelines, replay, previews, replacement, recovery and indexed export.");
            return 0;
        }

        internal static int Editor(string output)
        {
            var files=WriteInputs(output);
            string At(string name)=>Path.Combine(output,name);
            var project=GameWorkspace.FromModel(At("Project"),"Independent camera",
                new(files.Camera,16,16)).GetAwaiter().GetResult().Workspace;
            var mesh=CharacterFixture.Write(At("Source"));
            return Program.Launch(["--project",project.Root,"--trust-project","--raster","--validation","--cache",
                At("Cache"),"--profile",At("Profile"),"--check",At("Evidence")],async host=>
            {
                var s=host.Session;
                var p=s.Project;
                var scene=host.Scene;
                var pane=host.Timeline;
                string Issues()=>string.Join('\n',s.Activity.Entries().Where(row=>row.State==ActivityState.Failed)
                    .Select(row=>row.Title+" · "+row.Detail));
                async Task Frame()
                {
                    await Until(()=>scene.Failed || scene.Loaded && scene.Displayed==scene.CameraVersion &&
                        scene.Shown.Stamp==p.State.Revision,"No frame for the imported motion.",120);
                    await Flush();
                    Require(!scene.Failed && scene.Shown.Errors==0 && Issues()=="","Camera playback failed. "+Issues());
                }
                async Task<ulong> Drop(string path)
                {
                    await Frame();
                    await Until(()=>host.ProjectPane.CanImport && scene.Displayed==scene.CameraVersion &&
                        scene.Shown.Stamp==p.State.Revision,"Scene is not ready to place a model.");
                    var area=scene.Region();
                    uint index=p.Library.Models;
                    await DropFiles(host,scene.Area,new Point(area.Left+.45*area.Width,area.Top+.5*area.Height),
                        DragDropEffects.Copy,path);
                    await Until(()=>!host.ProjectPane.Importing && (p.Library.Models>index || Issues()!=""),
                        "Missing model after drop.",90);
                    Require(p.Library.Models==index+1 && !host.ProjectPane.Reviewing,"Model drop failed. "+Issues());
                    await Frame();
                    return s.Selection.Single();
                }
                async Task Inspect(uint index,string label)
                {
                    var browser=host.ProjectPane;
                    browser.Browse(Shelf.Models);
                    var details=browser.Details(browser.Matches.Single(item=>item.Index==index));
                    try
                    {
                        await Until(()=>details.PreviewReady || details.PreviewStatus?.Contains("unavailable")==true,
                            "The component preview did not settle.",90);
                        await Flush();
                        Require(details.PreviewReady && details.Description!.Contains("1 camera") &&
                            details.Description.Contains(index==0 ? "0 lights" : "1 light") &&
                            details.Description.Contains("0 mesh instances"),"Invalid camera model preview. "+details.Description);
                        StudioWindow.Capture((Avalonia.Controls.Control)details.Content!,At(label+".png"));
                    }
                    finally {details.Close();}
                }
                await Frame();
                await Inspect(0,"Camera");
                var root=await Drop(files.Rig);
                await Inspect(1,"Equipment");
                var target=s.AnimatedBranch(root,topLevelOnly:true).Single();
                Require(p.State.AssetCount==0 && !p.Bounds(p.State.Revision,root).HasGeometry &&
                    p.Character!.TransformTracks.Single().Id==target.Mesh,"The editor invented camera rig geometry.");
                // A deleted controller and both children are restored in
                // one edit from the sealed prefab placement after a reopen.
                var equipment=await s.Game!.SavePrefab(s.Tools,s.Tools.Status().Revision,root,"Mounted equipment","new",s.Token);
                var added=await s.Game.PlacePrefab(s.Tools,s.Tools.Status().Revision,equipment.Asset.Name,
                    equipment.Asset.Digest,[new()],s.Token);
                var clone=added.Instances.RootAt(0);
                s.Refresh();
                var repeated=s.AnimatedBranch(clone,topLevelOnly:true).Single();
                Require(repeated.Mesh==target.Mesh && repeated.Actor!=target.Actor,
                    "Copied equipment selected the original controller.");
                byte[] Capture()
                {
                    using var asset=p.CapturePrefab(p.State.Revision,clone,equipment.Asset.Name,equipment.Asset.Id);
                    return asset.Encode();
                }
                var original=Capture();
                p.Erase(p.State.Revision,repeated.Actor);
                s.Refresh();
                await s.Save();
                await s.Open(project.Scene,discardAt:s.Tools.Status().Revision);
                var baseline=s.Placements.Origin(clone) ?? throw new Exception("Missing equipment baseline.");
                var removed=s.Placements.Compare(baseline);
                Require(removed.Length==3 && removed.All(change=>change.Kind=="Object" && change.Restore!=null),
                    "The deleted equipment was not recoverable.");
                removed[0].Restore!();
                Require(Capture().SequenceEqual(original) && p.AnimationTarget(repeated.Actor)==target.Mesh,
                    "Recovered equipment lost a mount or its transform track.");
                p.Undo(p.State.Revision);
                p.Redo(p.State.Revision);
                Require(Capture().SequenceEqual(original),"Equipment recovery did not survive undo and redo.");
                // Changing the cone discards its original double-precision angles.
                // Removing just the lamp also discards its extended emission data.
                var beam=p.Find(baseline.Members.Single(row=>row.Components.Light!=null).Id);
                foreach (var edit in new[]{"beam","remove","recreate"})
                {
                    bool remove=edit!="beam";
                    p.SetComponents(p.State.Revision,beam.Id,beam.Mesh,beam.Camera,remove ? null : beam.Light,
                        remove ? null : new LightSettings(.125f,.375f,true));
                    // A recreated lamp can match every public field yet still
                    // differ in its unrounded angles and emission controls.
                    if (edit=="recreate")
                        p.SetComponents(p.State.Revision,beam.Id,beam.Mesh,beam.Camera,beam.Light,beam.LightProfile);
                    s.Refresh();
                    var edited=Capture();
                    Require(!edited.SequenceEqual(original),"The test did not change the mounted light.");
                    s.Placements.Compare(baseline).Single(change=>change.Object==beam.Id && change.Kind=="Light").Restore!();
                    Require(Capture().SequenceEqual(original),"Light-only restoration changed the authored beam or its mount.");
                    p.Undo(p.State.Revision);
                    Require(Capture().SequenceEqual(edited),"Undo failed to recover the edited light.");
                    p.Redo(p.State.Revision);
                    Require(Capture().SequenceEqual(original),"Redo lost authored spotlight data.");
                }
                p.Erase(p.State.Revision,clone);
                s.Refresh();
                await Frame();
                host.Invoke("timeline");
                await Flush();
                pane.Target(root);
                pane.Change(pane.Value with { Name="Sweep" });
                pane.Seek(60);
                await Frame();
                Require(pane.Actor==target.Actor && pane.Value.States is [{Clip:0}] &&
                    scene.DisplayedPose is {Points.Length:1} pose && pose.Root.Object==target.Actor,
                    "A non-mesh controller was omitted from preview.");
                await pane.Publish();
                await pane.Attach(true);
                Require(p.Find(target.Actor).Scripts.Contains(pane.Value.Script),"The controller was not attached.");
                var take=pane.Saved!.Take;
                var extra=await Drop(mesh);
                Require(p.Bounds(p.State.Revision,extra).HasGeometry && p.Character!.Sources.Count==2,
                    "Appending geometry to a camera-only project lost its rig.");
                await s.Save();
                s.Debugger.Begin(continuous:false,reference:true);
                for (int tick=0;tick<=24;++tick)
                {
                    if (tick!=0) s.Tools.Step(s.Tools.Status().Revision);
                    Require(p.TryReadAnimation(p.State.Revision,target.Actor,out var current) &&
                        current.Animation==take.Cursor(tick),"Runtime and preview controller diverged at "+tick);
                }
                s.PlayStop();
                await Frame();
                await host.ProjectPane.Operations.Reload(s.Token);
                await Frame();
                Require(s.AnimatedBranch(root,topLevelOnly:true).Single().Mesh==target.Mesh &&
                    p.Find(target.Actor).Scripts.Contains(take.Script),"Controller changed on reload.");
                var markers=await Drop(Lines(At("Markers")));
                var drawing=await s.Game.SavePrefab(s.Tools,s.Tools.Status().Revision,markers,"Instanced markers","new",s.Token);
                var placed=await s.Game.PlacePrefab(s.Tools,s.Tools.Status().Revision,drawing.Asset.Name,
                    drawing.Asset.Digest,[new()],s.Token);
                s.Refresh();
                var marker=placed.Instances.RootAt(0);
                var record=s.Placements.Origin(marker) ?? throw new Exception("Missing instanced placement.");
                var shared=record.Members.First(member=>member.NodeData is {} data &&
                    data.TryGetProperty("mesh",out var row) && row.TryGetProperty("instancePose",out _));
                byte[] Snapshot()
                {
                    using var saved=p.CapturePrefab(p.State.Revision,marker,drawing.Asset.Name,drawing.Asset.Id);
                    return saved.Encode();
                }
                var intact=Snapshot();
                p.SetComponents(p.State.Revision,shared.Id,null,null,null);
                s.Refresh();
                var recorded=s.Placements.Snapshot();
                var legacy=record with {PendingNodes=true,Members=record.Members.Select(row=>row with {NodeData=null}).ToArray()};
                s.Placements.Replace([legacy]);
                var unknown=s.Placements.Compare(legacy).Single(change=>change.Object==shared.Id && change.Kind=="Mesh and materials");
                Require(unknown.Restore==null && unknown.Current.Contains("original",StringComparison.OrdinalIgnoreCase),
                    "An unresolved legacy mesh offered to restore without its saved instance pose.");
                s.Placements.Replace(recorded);
                s.Placements.Compare(record).Single(change=>change.Object==shared.Id && change.Kind=="Mesh and materials").Restore!();
                Require(Snapshot().SequenceEqual(intact),"Restoring an instanced placement changed the pose.");
                await Frame();
                // Preview adds a hidden mounted light ahead of a visible one.
                // Hide the unrelated equipment light during the preview.
                var gate=await Drop(SwitchingLamp(At("Switch")));
                var front=s.AnimatedBranch(gate,topLevelOnly:true).First();
                var toggle=Take.New("Switch",p.Character!,front.Mesh);
                var drag=new DragPose(p.State.Revision,front.Actor,p.Find(front.Actor).Local);
                var center=p.Bounds(p.State.Revision,gate).Center;
                scene.SetCamera(new(center+4*Vector3.UnitZ,center,Vector3.UnitY,.87f));
                scene.Isolate();
                s.ToggleVisibility(root);
                await Frame();
                async Task<ulong> PickLamp(int tick)
                {
                    var sample=toggle.Cursor(tick);
                    scene.ShowPose(new(drag,sample,[],[],[]));
                    await Frame();
                    Require(scene.DisplayedPose?.Clip==sample,"Lamp visibility preview missed tick "+tick);
                    return (await scene.Probe(new(.5f,.5f))).Object;
                }
                var rearHit=await PickLamp(0);
                var frontHit=await PickLamp(120);
                Require(rearHit!=0 && frontHit!=0 && frontHit!=rearHit && await PickLamp(0)==rearHit,
                    "The animated front triangle did not reveal and cover the rear triangle.");
                // One triangle starts hidden by the clip. The other is visible
                // at rest. Republish both with the branch hidden in the editor.
                s.ToggleVisibility(gate);
                Require(await PickLamp(120)==0 && await PickLamp(0)==0,
                    "Sampling a clip made an editor-hidden mesh pickable.");
                s.ToggleVisibility(gate);
                Require(await PickLamp(0)==rearHit && await PickLamp(120)==frontHit,
                    "Removing the editor mask changed the clip's visibility.");
                scene.ShowPose(null);
                s.ToggleVisibility(root);
                scene.Isolate();
                await Frame();
                Console.WriteLine("Passed Studio camera-only project, FBX drop, preview, attach, play, reload and animated lamps.");
            });
        }
    }
}
