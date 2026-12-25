using System.Text.Json;
using System.Text;
using Avalonia;
using Avalonia.Controls;
using Avalonia.Input;
using Avalonia.Platform.Storage;
using Cosmic.Studio;
using Cosmic.Tools;

namespace Cosmic.OrbitChecks;

internal static partial class Checks
{
    // Both UI workflows start with an independent binary glTF. Its geometry,
    // UVs and PNG live in the binary chunk. Changing only the PNG later
    // should reimport the same assembly and retain the prior source bytes.
    private static void EmbeddedModel(string path,bool revised=false)
    {
        var image=GraphMap.Encode(revised ? [191,83,29,255] : [42,148,220,255],1);
        var json=Encoding.UTF8.GetBytes($$$"""
        {
          "asset":{"version":"2.0"},"scene":0,"scenes":[{"nodes":[0]}],
          "nodes":[{"mesh":0}],"buffers":[{"byteLength":{{{60+image.Length}}}}],
          "bufferViews":[{"buffer":0,"byteLength":60},{"buffer":0,"byteOffset":60,"byteLength":{{{image.Length}}}}],
          "accessors":[{"bufferView":0,"count":3,"componentType":5126,"type":"VEC3","min":[0,0,0],"max":[1,1,0]},
            {"bufferView":0,"byteOffset":36,"count":3,"componentType":5126,"type":"VEC2"}],
          "images":[{"bufferView":1,"mimeType":"image/png"}],"textures":[{"source":0}],
          "materials":[{"name":"Glaze","pbrMetallicRoughness":{"baseColorTexture":{"index":0}
          }}],"meshes":[{"name":"Tile","primitives":[{"attributes":{"POSITION":0,"TEXCOORD_0":1},"material":0}]}]
        }
        """);
        int text=(json.Length+3)&~3,binary=(60+image.Length+3)&~3;
        using var output=new BinaryWriter(File.Create(path));
        output.Write(0x46546C67);
        output.Write(2);
        output.Write(28+text+binary+20);
        output.Write(text);
        output.Write(0x4E4F534A);
        output.Write(json);
        for (int i=json.Length;i<text;i++) output.Write((byte)' ');
        output.Write(binary);
        output.Write(0x004E4942);
        foreach (float n in new float[]{0,0,0,1,0,0,0,1,0,0,0,1,0,0,1}) output.Write(n);
        output.Write(image);
        for (int i=60+image.Length;i<binary;i++) output.Write((byte)0);
        // Keep opaque extension chunks intact through the real Studio drop
        // and dependency check. Their bytes do not belong to the texture.
        output.Write(4);
        output.Write(0x44415441);
        output.Write(0x004E4942);
        output.Write(0);
        output.Write(0x53454C45);
    }

    // Use Avalonia's actual file data, routed drag-over/drop handlers and local
    // storage provider. Disposing data immediately detects delayed path reads.
    private static async Task DropFiles(StudioWindow host,Control target,Point at,DragDropEffects expected,params string[] files)
    {
        using var data=new DataTransfer();
        foreach (var path in files)
        {
            var file=await host.StorageProvider.TryGetFileFromPathAsync(path) ?? throw new FileNotFoundException(path);
            data.Add(DataTransferItem.CreateFile(file));
        }
        foreach (var route in new[]{DragDrop.DragOverEvent,DragDrop.DropEvent})
        {
            var e=new DragEventArgs(route,data,target,at,0);
            target.RaiseEvent(e);
            Require(e.Handled && e.DragEffects==expected,$"Unexpected {route.Name} effect {e.DragEffects} for {files[0]}.");
        }
    }

    private static int ModelDrop(string repo,string output,string obj,string? fbx)
    {
        if (Path.Exists(output)) throw new IOException("Use a fresh drop test folder.");
        Directory.CreateDirectory(output);
        string At(string name)=>Path.Combine(output,name);
        var game=GameWorkspace.NewStudioProject(At("Game"),"Drop",true,512,0);
        var original=Metadata.HashFile(obj);
        var working=Directory.CreateDirectory(At("Working")).FullName;
        using var converted=ModelSource.Prepare(obj,512,false,default).GetAwaiter().GetResult();
        var prepared=converted.Originals!;
        prepared.Stage(working,default);
        var input=OriginalModel.Open(working,converted.Path).Original;
        if (fbx!=null)
        {
            var workingFbx=Directory.CreateDirectory(At("WorkingFbx")).FullName;
            using var preparedFbx=ModelSource.Prepare(fbx,512,false,default).GetAwaiter().GetResult();
            preparedFbx.Originals!.Stage(workingFbx,default);
            fbx=OriginalModel.Open(workingFbx,preparedFbx.Path).Original;
        }
        var gltf=Path.Combine(Path.GetDirectoryName(converted.Path)!,"Loose.gltf");
        File.Copy(converted.Path,gltf);
        var glb=At("Tile.glb");
        EmbeddedModel(glb);
        var bad=At("Missing.obj");
        File.WriteAllText(bad,"mtllib Missing.mtl\nv 0 0 0\nv 1 0 0\nv 0 1 0\nf 1 2 3\n");
        var skipped=At("Readme.txt");
        File.WriteAllText(skipped,"The importer must ignore this sidecar.");
        return Program.Launch(["--project",game.Root,"--trust-project","--raster","--validation","--cache",
            At("Cache"),"--profile",At("Profile"),"--check",At("Evidence")],async host=>
        {
            var s=host.Session;
            var pane=host.ProjectPane;
            var p=s.Project;
            var scene=host.Scene;
            string Issues()=>string.Join('\n',s.Activity.Entries().Where(row=>row.State==ActivityState.Failed)
                .Select(row=>row.Title+" · "+row.Detail));
            async Task Frame()
            {
                await Until(()=>scene.Failed || scene.Loaded && scene.Displayed==scene.CameraVersion &&
                    scene.Shown.Stamp==p.State.Revision,"Scene did not settle.",120);
                Require(!scene.Failed && scene.Shown.Errors==0,"Scene drop failed rendering.");
                await Flush();
            }
            async Task Import(params string[] files)
            {
                await DropFiles(host,pane.Root,new(16,16),DragDropEffects.Copy,files);
                await Until(()=>!pane.Importing,"Stalled import or unexpected modal.",120);
                Require(!pane.Reviewing && host.OwnedWindows.Count==0,"Direct drop unexpectedly opened a review.");
            }
            Require(pane.CanImport && p.State.Count==0,"Studio did not open an editable project. "+s.CompilerOutput);
            await Frame();
            var before=p.Library;
            await DropFiles(host,pane.Root,new(10,10),DragDropEffects.None,skipped);
            await Import(glb,skipped,gltf,glb);
            Require(p.Library.Models==before.Models+2 && p.State.Count==0 && p.ModelAt(before.Models).Name=="Tile" &&
                p.ModelAt(before.Models+1).Name=="Loose" && pane.Current?.Model?.Id==p.ModelAt(before.Models+1).Id,
                "Multi-file drop failed to retain the selected models. "+Issues());
            Require((await pane.Operations.Check(s.Token,true)).Length==0,"Missing glTF dependencies.");
            Console.WriteLine("Passed Project multi-file GLB and glTF drop.");
            await Frame();
            var region=scene.Region();
            var point=new Point(region.Left+.58*region.Width,region.Top+.57*region.Height);
            uint index=p.Library.Models;
            await DropFiles(host,scene.Area,point,DragDropEffects.Copy,input);
            await Until(()=>!pane.Importing && (p.Library.Models>index || Issues()!=""),"Scene drop timed out.",120);
            Require(p.Library.Models==index+1 && s.Selection.Count==1,"Scene drop failed. "+Issues());
            var model=p.ModelAt(index);
            var source=p.SourceAt(model.File);
            var archive=OriginalModel.Open(game.Root,source.Path);
            archive.Verify(s.Token);
            var root=s.Selection.Single();
            var where=p.Find(root).Local.Translation;
            Require(model.Name==Path.GetFileNameWithoutExtension(input),"Lost the filename while importing OBJ.");
            Require(p.State.Count==model.Objects && where.Length()>0 && float.IsFinite(where.Length()),
                $"Placement at {where} created {p.State.Count} instead of {model.Objects} objects.");
            Require(archive.Count==prepared.Count && Metadata.HashFile(archive.Original)==original,
                "The original source or a dependency was lost.");
            Require(ModelSourceLink.Read(s,model.Id,source.Path,archive)==input,"Local source link was lost.");
            await Frame();
            host.Invoke("undo");
            await Until(()=>p.State.Count==0,"Scene drop did not undo as one placement.");
            Require(p.ModelAt(index).Id==model.Id,"Undo removed the library entry.");
            host.Invoke("redo");
            await Until(()=>p.State.Count==model.Objects,"Scene drop redo failed.");
            Require(p.Find(root).Local.Translation==where,"Redo changed the placement transform.");
            s.Select(root);
            scene.FrameSelected();
            await Frame();
            StudioWindow.Capture(host.Shell,At("Placed.png"));
            Console.WriteLine("Passed Scene OBJ drop, original dependencies, undo and redo.");
            BrowserItem ModelItem()
            {
                pane.Browse(Shelf.Models);
                return pane.Matches.Single(x=>x.Model?.Id==model.Id);
            }
            var target=Enumerable.Range(0,checked((int)model.Objects)).Select(i=>p.Find(root+(ulong)i))
                .First(o=>o.Mesh!=null);
            var priorMaterial=target.Mesh!.Materials[0];
            var assigned=s.Assets.First(a=>a.Kind==AssetKind.Material && a.Id!=priorMaterial);
            s.Edits.Assign(new(target.Id,s.Tools.Status().Revision,RefKind.Material),
                new(RefKind.Material,assigned.Id,assigned.Name));
            void CheckPlacement()
            {
                Require(p.Find(root).Local.Translation==where && p.Find(target.Id).Mesh?.Materials[0]==assigned.Id,
                    "Reimport changed a placement or local material override.");
            }
            CheckPlacement();
            // The input paths below are staged test copies, never the artist's
            // model folder. Embedded-only models have no external PNG to edit.
            async Task EditTexture(uint which,string copy)
            {
                var directory=Path.GetDirectoryName(copy)!;
                var image=Directory.EnumerateFiles(directory,"*.png",SearchOption.AllDirectories)
                    .Order(StringComparer.Ordinal).FirstOrDefault();
                if (image==null) return;
                var relative=Path.GetRelativePath(directory,image);
                string Snapshot(OriginalModel saved)=>Path.Combine(Path.GetDirectoryName(saved.Original)!,relative);
                var previous=p.ModelAt(which);
                var oldSource=p.SourceAt(previous.File);
                var oldSnapshot=OriginalModel.Open(game.Root,oldSource.Path);
                string priorDigest=p.Library.Digest,priorHash=Metadata.HashFile(image);
                Require(Metadata.HashFile(Snapshot(oldSnapshot))==priorHash,"Missing original linked image.");
                var pixels=Convert.FromBase64String("iVBORw0KGgoAAAANSUhEUgAAAAQAAAABCAYAAAD5PA/NAAAAD0lEQVR4nGPQDFz4HxkDAEHhCGn14CnQAAAAAElFTkSuQmCC");
                if (new FileInfo(image).Length==pixels.Length && File.ReadAllBytes(image).AsSpan().SequenceEqual(pixels))
                    pixels=Convert.FromBase64String("iVBORw0KGgoAAAANSUhEUgAAAAMAAAABCAYAAAAb4BS0AAAADklEQVR4nGPQCFgQBMMAGmsEP+SjY3wAAAAASUVORK5CYII=");
                File.WriteAllBytes(image,pixels);
                pane.Browse(Shelf.Models);
                await pane.ReimportOriginal(pane.Matches.Single(x=>x.Model?.Id==previous.Id));
                var current=p.ModelAt(which);
                var freshSource=p.SourceAt(current.File);
                var fresh=OriginalModel.Open(game.Root,freshSource.Path);
                fresh.Verify(s.Token);
                Require(current.Id==previous.Id && p.Library.Digest!=priorDigest && freshSource.Path!=oldSource.Path &&
                    Metadata.HashFile(fresh.Original)==Metadata.HashFile(oldSnapshot.Original) &&
                    Metadata.HashFile(Snapshot(oldSnapshot))==priorHash &&
                    Metadata.HashFile(Snapshot(fresh))==Metadata.HashFile(image),
                    "A texture-only reimport lost a linked image, assembly identity or earlier snapshot.");
                CheckPlacement();
                await Frame();
                Console.WriteLine($"Passed texture-only reimport for {Path.GetFileName(copy)} and {relative}.");
            }
            await EditTexture(index,input);
            File.AppendAllText(input,"\n# updated working copy\n");
            await pane.ReimportOriginal(ModelItem());
            var updated=p.ModelAt(index);
            var moved=p.SourceAt(updated.File);
            var edited=OriginalModel.Open(game.Root,moved.Path);
            edited.Verify(s.Token);
            Require(updated.Id==model.Id && moved.Path!=source.Path && edited.Original!=archive.Original &&
                Metadata.HashFile(edited.Original)==Metadata.HashFile(input) && Metadata.HashFile(archive.Original)==original &&
                p.Find(root).Local.Translation==where,"Working-copy reimport lost history, assembly identity or placement.");
            File.Move(input,input+".away");
            await pane.ReimportOriginal(ModelItem());
            var restored=p.SourceAt(p.ModelAt(index).File);
            Require(OriginalModel.Open(game.Root,restored.Path).Original==edited.Original && p.ModelAt(index).Id==model.Id,
                "Reimport could not use the project copy after losing the external source.");
            CheckPlacement();
            Console.WriteLine("Passed reimport from working location and portable snapshot.");
            if (fbx!=null)
            {
                uint next=p.Library.Models;
                await Import(fbx);
                Require(p.Library.Models==next+1 && p.ModelAt(next).Name==Path.GetFileNameWithoutExtension(fbx),
                    "Direct FBX drop failed. "+Issues());
                var fb=OriginalModel.Open(game.Root,p.SourceAt(p.ModelAt(next).File).Path);
                fb.Verify(s.Token);
                Require(Metadata.HashFile(fb.Original)==Metadata.HashFile(fbx),"Original FBX was lost.");
                await EditTexture(next,fbx);
                Console.WriteLine($"Passed FBX drop with {fb.Count} retained inputs.");
            }
            // A directly imported glTF or GLB can have the same filename as
            // a converter output. Its own working link must still win.
            var native=p.Library.Models;
            var binary=At($"Decoded-{Guid.NewGuid():N}.glb");
            File.Copy(glb,binary);
            await Import(converted.Path,binary);
            Require(p.Library.Models==native+2,"Direct model imports failed. "+Issues());
            foreach (var path in new[]{converted.Path,binary})
            {
                var direct=p.ModelAt(native);
                var location=p.SourceAt(direct.File);
                Require(ModelSourceLink.Available(s,location) && !ModelSourceLink.Decoded(s,location) &&
                    ModelSourceLink.Archive(s,direct.Id,location.Path)==null &&
                    ModelSourceLink.Read(s,direct.Id,location.Path)==path,"A filename overrode the selected source format.");
                pane.Browse(Shelf.Models);
                await pane.ReimportOriginal(pane.Matches.Single(x=>x.Model?.Id==direct.Id));
                Require(ModelSourceLink.Read(s,direct.Id,p.SourceAt(p.ModelAt(native).File).Path)==path,
                    "Native reimport switched the original source.");
                ++native;
            }
            Console.WriteLine("Passed independent direct files with converter-style names.");
            Require(Issues()=="","Unexpected import failure. "+Issues());
            string digest=p.Library.Digest,recipe=Metadata.HashFile(game.Assets);
            var prior=File.ReadAllBytes(edited.Original);
            try
            {
                File.AppendAllText(edited.Original,"\n# changed snapshot\n");
                var issues=await pane.Operations.Check(s.Token,true);
                Require(issues.Length==1 && issues[0].Index==p.ModelAt(index).File &&
                    issues[0].Problem.Contains("original model input changed"),
                    "Source verification missed a damaged original or associated it with the wrong model.");
                try
                {
                    await pane.ReimportOriginal(ModelItem());
                    throw new Exception("Modified archive was accepted.");
                }
                catch (InvalidDataException ex) when (ex.Message.Contains("original model input changed")) {}
            }
            finally {File.WriteAllBytes(edited.Original,prior);}
            await Import(bad);
            Require(Issues()!="" && Metadata.HashFile(game.Assets)==recipe && p.Library.Digest==digest &&
                Metadata.HashFile(obj)==original && p.Find(root).Local.Translation==where &&
                !Directory.EnumerateDirectories(game.Cache,".model-*").Any(),"Failed drop changed files or left a staged mount.");
            Require((await pane.Operations.Check(s.Token,true)).Length==0,"Accepted model library has invalid source data.");
            await s.Save();
            await pane.Operations.Reload(s.Token);
            Require(p.ModelAt(index).Id==model.Id && p.Find(root).Local.Translation==where,"Reload changed a placed model.");
            await Frame();
            CheckPlacement();
            File.WriteAllBytes(At("Catalog.json"),ModelCatalog(p));
            File.WriteAllText(At("Result.json"),JsonSerializer.Serialize(new{model,root,where,archive.Count,digest,
                expectedFailure=Issues()},Json));
            Console.WriteLine("Passed archive tamper rejection, invalid model rollback, save and reload.");
        });
    }
}
