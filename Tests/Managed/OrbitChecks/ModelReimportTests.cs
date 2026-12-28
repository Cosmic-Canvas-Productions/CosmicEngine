using System.Numerics;
using System.Text.Json;
using Avalonia.Platform.Storage;
using Cosmic.Studio;
using Cosmic.Tools;

namespace Cosmic.OrbitChecks;

internal static partial class Checks
{
    private static void ModelPublicationChecks(string root)
    {
        string source=Directory.CreateDirectory(Path.Combine(root,"Draft")).FullName;
        string file=Path.Combine(source,"Texture.bin");
        File.WriteAllText(file,"original");
        var target=Path.Combine(root,"Published");
        var conflict=Directory.CreateDirectory(Path.Combine(root,"Occupied")).FullName;
        File.WriteAllText(Path.Combine(conflict,"Keep"),"unrelated");
        try
        {
            ModelPublication.Move(source,conflict,default,_=>throw new Exception("Retried a name collision."));
            throw new Exception("Replaced someone else's folder.");
        }
        catch (IOException ex) when (ex.Message.Contains("already exists")) {}
        Require(File.ReadAllText(Path.Combine(conflict,"Keep"))=="unrelated","A competing file was displaced.");
        // An open child without delete sharing prevents a Windows directory
        // rename. Release it from the retry itself so timings cannot hide a bug.
        using (var locked=File.OpenRead(file))
        using (var stop=new CancellationTokenSource())
        {
            try
            {
                ModelPublication.Move(source,target,stop.Token,retry=>{if (retry) stop.Cancel();});
                throw new Exception("Cancelled publication succeeded.");
            }
            catch (OperationCanceledException) when (stop.IsCancellationRequested) {}
        }
        using (var locked=File.OpenRead(file))
        {
            try
            {
                ModelPublication.Move(source,target,default,retry=>
                {
                    if (retry) {locked.Dispose();File.WriteAllText(file,"different");}
                    if (File.ReadAllText(file)!="original") throw new InvalidDataException("Stale texture.");
                });
                throw new Exception("Changed files were published after a sharing failure.");
            }
            catch (InvalidDataException ex) when (ex.Message=="Stale texture.") {}
        }
        using (var locked=File.OpenRead(file))
            ModelPublication.Move(source,target,default,retry=>{if (retry) locked.Dispose();});
        Require(!Path.Exists(source) && File.ReadAllText(Path.Combine(target,"Texture.bin"))=="different",
            "The verified retry did not publish the expected bytes.");
        Console.WriteLine("Passed Windows sharing, cancellation, competing destination and changed file checks.");
    }

    // Keep the artist's directory independent of both project caches. The
    // extra UVs and texture really are required by the second material only.
    private static string LinkedModel(string directory,out string image)
    {
        Directory.CreateDirectory(directory);
        image=Path.Combine(directory,"Ink #1 雪.png");
        File.WriteAllBytes(image,GraphMap.Encode([150,27,41,255],1));
        File.WriteAllBytes(Path.Combine(directory,"Finish.png"),GraphMap.Encode([75,40,120,255],1));
        using (var file=new BinaryWriter(File.Create(Path.Combine(directory,"Positions.bin"))))
        {
            foreach (float n in new float[]{-1,-1,0,1,-1,0,1,1,0,-1,1,0}) file.Write(n);
            foreach (ushort n in new ushort[]{0,1,2,0,2,3}) file.Write(n);
        }
        for (int set=0;set<4;set++)
        {
            using var uv=new BinaryWriter(File.Create(Path.Combine(directory,$"UV{set}.bin")));
            foreach (float n in new float[]{0,0,1,0,1,1,0,1}) uv.Write(n+set*.125f);
        }
        string source=Path.Combine(directory,"Print Ω.GLTF");
        File.WriteAllText(source,"""
        {
          "asset":{"version":"2.0"},"scene":0,"scenes":[{"nodes":[0]}],
          "extensionsUsed":["KHR_texture_transform","COSMIC_material_maps"],
          "nodes":[{"mesh":0,"name":"Art"}],
          "buffers":[{"uri":"Positions.bin","byteLength":60},{"uri":"UV0.bin","byteLength":32},
            {"uri":"UV1.bin","byteLength":32},{"uri":"UV2.bin","byteLength":32},{"uri":"UV3.bin","byteLength":32}],
          "bufferViews":[{"buffer":0,"byteLength":48},{"buffer":0,"byteOffset":48,"byteLength":12},
            {"buffer":1,"byteLength":32},{"buffer":2,"byteLength":32},{"buffer":3,"byteLength":32},{"buffer":4,"byteLength":32}],
          "accessors":[{"bufferView":0,"count":4,"componentType":5126,"type":"VEC3","min":[-1,-1,0],"max":[1,1,0]},
            {"bufferView":1,"count":3,"componentType":5123,"type":"SCALAR"},
            {"bufferView":1,"byteOffset":6,"count":3,"componentType":5123,"type":"SCALAR"},
            {"bufferView":2.0,"count":4,"componentType":5126,"type":"VEC2"},
            {"bufferView":3,"count":4,"componentType":5126,"type":"VEC2"},
            {"bufferView":4,"count":4,"componentType":5126,"type":"VEC2"},
            {"bufferView":5,"count":4,"componentType":5126,"type":"VEC2"}],
          "images":[{"uri":"Ink%20%231%20%E9%9B%AA.png"},{"uri":"Finish.png"},{"uri":"Unused.png"}],
          "textures":[{"source":0},{"source":1},{"source":2}],
          "materials":[{"name":"Border","pbrMetallicRoughness":{"baseColorTexture":{"index":0.0}}},
            {"name":"Inner","pbrMetallicRoughness":{"baseColorTexture":{"index":0}},
             "emissiveFactor":[0,0,0],"emissiveTexture":{"index":1,"texCoord":1e0},
             "occlusionTexture":{"index":1,"extensions":{"KHR_texture_transform":{"texCoord":2,"offset":[0.1,0.2]}}},
             "extensions":{"COSMIC_material_maps":{"roughnessTexture":{"index":1,"channel":"r","texCoord":3}}}}],
          "meshes":[{"name":"Print","primitives":[
            {"attributes":{"POSITION":0,"TEXCOORD_0":3,"TEXCOORD_1":4},"indices":1,"material":0},
            {"attributes":{"POSITION":0,"TEXCOORD_0":3,"TEXCOORD_1":4,"TEXCOORD_2":5.0,"TEXCOORD_3":6},"indices":2,"material":1.0}]}]
        }
        """);
        return source;
    }

    private static int ModelReimport(string repo,string output,string obj,string fbx)
    {
        if (Path.Exists(output)) throw new IOException("Use a fresh reimport test folder.");
        Directory.CreateDirectory(output);
        string At(string name)=>Path.Combine(output,name);
        ModelPublicationChecks(At("Transfers"));
        var game=GameWorkspace.NewStudioProject(At("Workshop"),"Workshop",true,256,0);
        string CopySource(string source,string name)
        {
            string root=Directory.CreateDirectory(At(name)).FullName;
            using var model=ModelSource.Prepare(source,256,false,default).GetAwaiter().GetResult();
            model.Originals!.Stage(root,default);
            var archive=OriginalModel.Open(root,model.Path);
            Require(archive.ConversionAdvice(model.Path)==null,"The importer and Studio disagree on conversion version.");
            string probe=Path.Combine(root,"Edited.gltf");
            string? Advice(string json)
            {
                File.WriteAllText(probe,json);
                return archive.ConversionAdvice(probe);
            }
            Require(Advice("""{"extras":{"asset":{"generator":"Cosmic"}},"asset":{"version":"2.0"}}""")?.Contains("unknown")==true &&
                Advice("""{"asset":{"generator":"Cosmic","generator":"Other"}}""")?.Contains("unknown")==true &&
                Advice("""{"asset":{"generator":"\uD800"}}""")?.Contains("unknown")==true &&
                Advice("""{"asset":{"generator":"Cosmic""")?.Contains("unknown")==true &&
                Advice(JsonSerializer.Serialize(new{asset=new{generator=$"Cosmic Interchange {OriginalModel.InterchangeVersion+1}"}}))
                    ?.Contains("newer")==true,"An edited or future conversion was mistaken for a legacy source.");
            return archive.Original;
        }
        var original=Metadata.HashFile(obj);
        var other=Metadata.HashFile(fbx);
        var gltf=LinkedModel(At("Print"),out var image);
        var glb=At("Panel.GLB");
        EmbeddedModel(glb);
        var inputs=new[]{gltf,glb,CopySource(obj,"Drawing"),CopySource(fbx,"Sculpture")};
        var initial=inputs.Select(file=>Metadata.HashFile(file)).ToArray();
        return Program.Launch(["--project",game.Root,"--trust-project","--raster","--validation","--cache",
            At("Cache"),"--profile",At("Profile"),"--check",At("Evidence")],async host=>
        {
            var s=host.Session;
            var pane=host.ProjectPane;
            var p=s.Project;
            var ops=pane.Operations;
            string Revision()=>s.Tools.Status().Revision;
            string SourcePath(SourceFile source)=>Path.Combine(Path.GetDirectoryName(game.Assets)!,source.Path);
            SourceFile Source(uint index)=>p.SourceAt(p.ModelAt(index).File);
            BrowserItem Item(uint index)
            {
                pane.Browse(Shelf.Models);
                return pane.Matches.Single(x=>x.Model?.Id==p.ModelAt(index).Id);
            }
            string Issues()=>string.Join('\n',s.Activity.Entries().Where(row=>row.State==ActivityState.Failed)
                .Select(row=>row.Title+" · "+row.Detail));
            // Exercise the real picker options, storage objects and continuation.
            // Supplying only the platform dialog's answer keeps CI noninteractive.
            async Task Pick(params string[] files)
            {
                await pane.ImportFromPicker(async options=>
                {
                    Require(options.AllowMultiple && options.FileTypeFilter!.Any(type=>type.Patterns!=null &&
                        new[]{"*.gltf","*.glb","*.fbx","*.obj"}.All(pattern=>type.Patterns.Contains(pattern))),
                        "The standard file picker does not include the four native model formats.");
                    var picked=new List<IStorageFile>();
                    foreach (var file in files)
                        picked.Add(await host.StorageProvider.TryGetFileFromPathAsync(file) ?? throw new FileNotFoundException(file));
                    return picked;
                });
                Require(!pane.Importing && !pane.Reviewing && host.OwnedWindows.Count==0,
                    "An ordinary model selection left a modal open.");
            }
            Require(pane.CanImport && p.Library.Models==0,"A fresh project was not ready for import.");
            var empty=Revision();
            await Pick();
            Require(empty==Revision() && p.Library.Models==0,"Cancelling the picker changed the library.");
            await Pick([..inputs,gltf]);
            Require(p.Library.Models==4 && p.State.Count==0 && Issues()=="","Multi-file picker import failed. "+Issues());
            var models=Enumerable.Range(0,inputs.Length).Select(i=>p.ModelAt((uint)i)).ToArray();
            void VerifySource(uint i)
            {
                var source=Source(i);
                var item=Item(i);
                var mounted=SourcePath(source);
                var archive=i<2 ? null : OriginalModel.Open(game.Root,source.Path);
                archive?.Verify(s.Token);
                Require(archive?.ConversionAdvice(mounted)==null && item.Source==source && ModelSourceLink.Available(s,source) &&
                    ModelSourceLink.Read(s,models[i].Id,source.Path,archive)==inputs[i] &&
                    Metadata.HashFile(archive?.Original ?? mounted)==Metadata.HashFile(inputs[i]),
                    "Lost original, browser association or working copy for "+inputs[i]);
            }
            for (uint i=0;i<models.Length;i++) VerifySource(i);
            Console.WriteLine("Passed picker cancellation and multi-file GLB, glTF, OBJ and FBX import.");
            p.CreateBatch(p.State.Revision,[new("View",Local:Matrix4x4.CreateTranslation(3,1,16),Camera:new(1))]);
            s.Refresh();
            var roots=new ulong[models.Length];
            for (uint i=0;i<models.Length;i++)
                roots[i]=await s.PlaceModels(i,models[i].Id,[new(Local:Matrix4x4.CreateTranslation(i*3,0,0)),
                    new(Local:Matrix4x4.CreateTranslation(i*3,0,4))],Revision());
            ulong Renderable(ulong root,uint count)=>Enumerable.Range(0,(int)count).Select(n=>root+(ulong)n)
                .First(id=>p.Find(id).Mesh!=null);
            var first=Renderable(roots[0],models[0].Objects);
            var mesh=p.Find(first).Mesh!;
            Require(mesh.Materials.Length==2,"The imported mesh lost a material slot.");
            var book=new GraphLibrary(s);
            var edit=await Task.Run(()=>book.Fork(mesh.Materials[0],"Print variants",s.Token));
            var graph=edit.Graph.AddInstance("Azure");
            var paint=At("Azure.png");
            File.WriteAllBytes(paint,GraphMap.Encode([17,44,231,255],1));
            var map=GraphMap.Read(paint,source:true);
            edit.Maps.Add(map.Digest,map);
            graph=graph.Set(1,graph.Current(1,1) with {Map=map.Digest});
            var changed=await book.Publish(edit with {Graph=graph},Revision(),s.Token);
            var variant=ulong.Parse(changed.Document.Graph.Instances[1].Material);
            var assignments=new List<(ulong Id,uint Offset,ulong[] Before,ulong[] After)>();
            for (int i=0;i<models.Length;i++)
            {
                ulong id=Renderable(roots[i],models[i].Objects);
                var part=p.Find(id).Mesh!;
                var slots=part.Materials.ToArray();
                slots[^1]=variant;
                assignments.Add((id,models[i].Objects,part.Materials,slots));
                p.SetComponents(p.State.Revision,id,new(part.Asset,slots),null,null);
            }
            var prefab=await game.SavePrefab(s.Tools,Revision(),first,"Print","new",s.Token);
            var placed=await game.PlacePrefab(s.Tools,Revision(),prefab.Asset.Name,prefab.Asset.Digest,
                [new(Local:Matrix4x4.CreateTranslation(-3,0,0))],s.Token);
            var child=placed.Instances.RootAt(0);
            p.SetComponents(p.State.Revision,child,new(mesh.Asset,[mesh.Materials[1],variant]),null,null);
            s.Refresh();
            await s.Save();
            void CheckPlacements(Project project)
            {
                for (uint i=0;i<models.Length;i++)
                    Require(project.Find(roots[i]).Local.Translation==new Vector3(i*3,0,0) &&
                        project.Find(roots[i]+models[i].Objects).Local.Translation==new Vector3(i*3,0,4),
                        "A placement changed for "+inputs[i]);
                foreach (var (id,offset,before,after) in assignments)
                    Require(project.Find(id).Mesh!.Materials.SequenceEqual(after) &&
                        project.Find(id+offset).Mesh!.Materials.SequenceEqual(before),
                        $"A slot edit on object {id} was lost or leaked into another instance.");
                Require(project.Find(child).Mesh!.Materials.SequenceEqual([mesh.Materials[1],variant]),
                    "A prefab instance lost its slot edit.");
            }
            void CheckState()
            {
                CheckPlacements(p);
                for (uint i=0;i<models.Length;i++)
                    Require(p.ModelAt(i).Id==models[i].Id && p.ModelAt(i).GameId==game.Id,"Model identity changed.");
                Require(s.Placements.Origin(child)?.Members.Single().Components.Mesh?.Materials[1]==variant.ToString(),
                    "The prefab instance lost its variant baseline.");
            }
            CheckState();
            Console.WriteLine("Passed distinct placements, two material slots, graph variant and prefab override.");
            string Snapshot()=>Metadata.HashFile(game.Assets)+"/"+p.Library.Digest+"/"+Revision();
            var assets=Path.GetDirectoryName(game.Assets)!;
            async Task Reject(Func<Task> action,string reason,string? destination=null)
            {
                string before=Snapshot();
                bool failed=false;
                try {await action();}
                catch (Exception ex) when (ex is IOException or InvalidOperationException or InvalidDataException or OperationCanceledException)
                {
                    if (reason=="cancel") Require(ex is OperationCanceledException,"Unexpected cancellation error. "+ex);
                    else Require(ex.Message.Contains(reason,StringComparison.OrdinalIgnoreCase),
                        "Incorrect diagnostic for "+reason+". "+ex);
                    failed=true;
                }
                Require(failed && before==Snapshot() && !pane.Importing &&
                    (destination==null || !Directory.Exists(Path.Combine(assets,destination))),
                    "A failed replacement changed the active library or blocked retry. "+reason);
                CheckState();
            }
            const string retry="Moved/Print";
            using (var stop=new CancellationTokenSource())
                await Reject(()=>ops.Transfer(Source(0).Index,retry,gltf,stop.Token,stop.Cancel),"cancel",retry);
            var priorImage=File.ReadAllBytes(image);
            var nextImage=GraphMap.Encode([35,135,13,255],1);
            DateTime stamp=File.GetLastWriteTimeUtc(image);
            void Swap(byte[] bytes)
            {
                File.WriteAllBytes(image,bytes);
                File.SetLastWriteTimeUtc(image,stamp);
            }
            await Reject(()=>ops.Transfer(Source(0).Index,retry,gltf,default,()=>Swap(nextImage)),"changed during review",retry);
            Swap(priorImage);
            await Reject(()=>ops.Transfer(Source(2).Index,retry,inputs[2],default,
                ()=>File.AppendAllText(inputs[2],"\n# superseded while reviewing\n")),"original model input changed",retry);
            Require(await ops.CheckTransfers()==0,"Handled cancellations or rejections were reported as interrupted moves.");
            // A second editor modified the candidate itself. Preserve its bytes
            // in place, keep the old recipe active, and report it exactly once.
            const string conflicting="Changed/Panel";
            var otherCopy=Path.Combine(assets,conflicting,Path.GetFileName(glb));
            await Reject(()=>ops.Transfer(Source(1).Index,conflicting,glb,default,()=>EmbeddedModel(otherCopy,true)),
                "changed during review");
            Require(File.Exists(otherCopy) && Metadata.HashFile(otherCopy)!=initial[1] &&
                await ops.CheckTransfers()==1 && await ops.CheckTransfers()==0,"A competing write was displaced or hidden.");
            Console.WriteLine("Passed cancellation and stale source rejection without losing edits or blocking retry.");
            var moved=await ops.Transfer(Source(0).Index,retry,null,default);
            Require(moved.Archived.Length==8 && !File.Exists(Path.Combine(assets,retry,"Unused.png")),
                "Relocation did not copy the selected image, geometry and UV buffers exactly.");
            for (uint i=1;i<models.Length;i++) await ops.Transfer(Source(i).Index,"Moved/Part"+i,null,default);
            CheckState();
            for (uint i=0;i<models.Length;i++)
                if (i!=2) VerifySource(i);
            // Recreate the unversioned FBX header in this disposable project,
            // accept it as an older library would, then verify read-only advice.
            var legacy=SourcePath(Source(3));
            var archiveKey=OriginalModel.Key(legacy);
            string current=JsonSerializer.Serialize($"Cosmic Interchange {OriginalModel.InterchangeVersion}");
            File.WriteAllText(legacy,File.ReadAllText(legacy).Replace(current,"\"Cosmic\"",StringComparison.Ordinal));
            await ops.Reload(s.Token);
            var accepted=Snapshot();
            var advice=await ops.Check(s.Token,true);
            Require(advice.Length==1 && advice[0].Index==Source(3).Index &&
                advice[0].Problem.Contains("Unversioned FBX") && advice[0].Problem.Contains("Reimport original") &&
                accepted==Snapshot(),"Verifying a legacy FBX changed the library or missed the upgrade advice.");
            CheckState();
            var beforeLinked=SourcePath(Source(0));
            string SavedImage(string file)=>Path.Combine(Path.GetDirectoryName(file)!,Path.GetFileName(image));
            var beforeGlb=SourcePath(Source(1));
            var history=Enumerable.Range(0,models.Length).Select(i=>Path.GetDirectoryName(SourcePath(Source((uint)i)))!)
                .SelectMany(folder=>Directory.EnumerateFiles(folder,"*",SearchOption.AllDirectories))
                .ToDictionary(file=>file,file=>Metadata.HashFile(file));
            File.Move(image,image+".missing");
            try {await Reject(()=>pane.ReimportOriginal(Item(0)),Path.GetFileName(image));}
            finally {File.Move(image+".missing",image);}
            Swap(nextImage);
            EmbeddedModel(glb,revised:true);
            for (uint i=0;i<models.Length;i++)
            {
                await pane.ReimportOriginal(Item(i));
                VerifySource(i);
                CheckState();
            }
            Require(OriginalModel.Key(Source(3).Path)==archiveKey && (await ops.Check(s.Token,true)).Length==0,
                "Explicit reimport changed the FBX archive identity or retained the legacy conversion.");
            Require(File.ReadAllBytes(SavedImage(beforeLinked)).SequenceEqual(priorImage) &&
                File.ReadAllBytes(SavedImage(SourcePath(Source(0)))).SequenceEqual(nextImage) &&
                Metadata.HashFile(beforeLinked)==initial[0] && Metadata.HashFile(beforeGlb)==initial[1] &&
                Metadata.HashFile(SourcePath(Source(1)))!=initial[1],"Reimport lost the original snapshot or ignored working edits.");
            Console.WriteLine("Passed four-format move, linked texture change, GLB edit, missing sidecar rejection and reimport.");
            File.Move(gltf,gltf+".offline");
            var storedImage=SavedImage(SourcePath(Source(0)));
            var tampered=nextImage.ToArray();
            tampered[0]^=1;
            File.WriteAllBytes(storedImage,tampered);
            try {await Reject(()=>pane.ReimportOriginal(Item(0)),"saved model input changed");}
            finally {File.WriteAllBytes(storedImage,nextImage);}
            await pane.ReimportOriginal(Item(0));
            CheckState();
            File.Move(gltf+".offline",gltf);
            VerifySource(0);
            await s.Save();
            await ops.Reload(s.Token);
            CheckState();
            await s.Open(game.Scene);
            CheckState();
            for (uint i=0;i<models.Length;i++) VerifySource(i);
            var reopened=await Task.Run(()=>book.Open(variant,s.Token));
            Require(reopened.Graph.Current(1,1).Map==map.Digest &&
                reopened.Graph.Current(1,0).Map!=map.Digest,"The material instance lost its independent map.");
            Require((await ops.Check(s.Token,true)).Length==0,"A required source was not retained.");
            ProjectInspection.Inspect(game.Manifest);
            await Until(()=>host.Scene.Failed || host.Scene.Shown.Stamp==p.State.Revision,
                "The reopened scene did not settle.",120);
            Require(!host.Scene.Failed && host.Scene.Shown.Errors==0,"The reopened scene failed to render.");
            var target=At("Published");
            await game.Export(s.Tools,Revision(),null,target,s.Token);
            using (var cold=new Project(game.Id,game.Scene,libraryFile:game.Assets)) CheckPlacements(cold);
            using (var packed=new Project(game.Id,Path.Combine(target,"Assets","Game.scene.json"),
                libraryFile:Path.Combine(target,"Assets","Game.cpack"))) CheckPlacements(packed);
            Require(Metadata.HashFile(obj)==original && Metadata.HashFile(fbx)==other,
                "The supplied OBJ or FBX changed.");
            Require(history.All(entry=>Metadata.HashFile(entry.Key)==entry.Value),"A retained dependency was overwritten.");
            File.WriteAllBytes(At("Catalog.json"),ModelCatalog(p));
            File.WriteAllBytes(At("Result.json"),JsonSerializer.SerializeToUtf8Bytes(
                new{game.Id,models,roots,variant,child,p.Library.Digest,expectedFailures=Issues()},Json));
            Console.WriteLine("Passed offline reimport, tamper rejection, save, reopen, cold source and exported pack checks.");
        });
    }
}
