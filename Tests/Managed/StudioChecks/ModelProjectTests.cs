using Cosmic.Tools;
using System.IO;
using System.Numerics;
using System.Security.Cryptography;
using System.Text;
using System.Text.Json.Nodes;

namespace Cosmic.StudioChecks;

internal static partial class Checks
{
    // Keep the five images external and put the instrument geometry in
    // the binary chunk. Exercise both source formats with the same art.
    private static void BinaryInstrument(string file,string target)
    {
        var doc=JsonNode.Parse(File.ReadAllBytes(file))!;
        var binary=doc["buffers"]![0]!.AsObject();
        var vertices=File.ReadAllBytes(Path.Combine(Path.GetDirectoryName(file)!,binary["uri"]!.GetValue<string>()));
        binary.Remove("uri");
        var json=Encoding.UTF8.GetBytes(doc.ToJsonString());
        int text=(json.Length+3)&~3, data=(vertices.Length+3)&~3;
        using var output=new BinaryWriter(File.Open(target,FileMode.CreateNew));
        output.Write(0x46546C67);
        output.Write(2);
        output.Write(28+text+data);
        output.Write(text);
        output.Write(0x4E4F534A);
        output.Write(json);
        for (int i=json.Length;i<text;i++) output.Write((byte)' ');
        output.Write(data);
        output.Write(0x004E4942);
        output.Write(vertices);
        for (int i=vertices.Length;i<data;i++) output.Write((byte)0);
    }

    private static async Task TestModelProject(string fixture,string output)
    {
        if (Directory.Exists(output)) throw new IOException("Use a new check directory");
        string input=Path.Combine(output,"Source art & Ω");
        Directory.CreateDirectory(input);
        CheckModelDependencies(Path.Combine(output,"Dependencies"));
        await CheckSharedMeshDependencies(Path.Combine(output,"Shared"));
        await CheckLightingDependencies(Path.Combine(output,"Lighting"));
        await CheckMotionDependencies(Path.Combine(output,"Motion"));
        foreach (var f in Directory.EnumerateFiles(fixture))
            File.Copy(f,Path.Combine(input,Path.GetFileName(f)));
        string model=Path.Combine(input,"Meridian.gltf"),glb=Path.Combine(input,"Clock β.glb");
        BinaryInstrument(model,glb);
        var broken=Path.Combine(input,"Invalid.glb");
        File.WriteAllBytes(broken,File.ReadAllBytes(glb)[..173]);
        string[] Fingerprints()=>Directory.GetFiles(input).OrderBy(f=>f,StringComparer.Ordinal)
            .Select(f=>Path.GetFileName(f)+Convert.ToHexString(SHA256.HashData(File.ReadAllBytes(f)))).ToArray();
        var before=Fingerprints();
        string title="My Meridian Ω";
        var changes=new[]{"Solar dial","Lunar dial"};
        var selected=new ModelImport(model,128,12,0,false,changes);
        changes[0]="External mutation";
        Require(selected.Meshes[0]=="Solar dial","Selection retained mutable input");
        string dest=Path.Combine(output,"New & Θ");
        string keep=Path.Combine(dest,"Mine.txt");
        void CheckDrafts()=>Require(!Directory.EnumerateDirectories(output,".cosmic-create-*").Any(),"A partial project survived");
        int failed=0;
        async Task RejectImport(ModelImport plan,Action? staged=null,CancellationToken cancel=default,bool occupied=false)
        {
            try { await GameWorkspace.FromModel(dest,title,plan,cancel,staged); }
            catch (Exception e) when (e is IOException or OperationCanceledException or InvalidDataException)
            {
                ++failed;
                CheckDrafts();
                Require(occupied ? File.ReadAllText(keep)=="Mine" && Directory.GetFileSystemEntries(dest).Length==1 :
                        !Path.Exists(dest),"The failed import published something");
                return;
            }
            throw new InvalidOperationException("Invalid import succeeded");
        }

        Decline(()=>new ModelImport(input));
        Decline(()=>new ModelImport(model,3));
        Require(new ModelImport(model,8192).TextureSize==8192,"8K model imports must retain the requested size");
        Decline(()=>new ModelImport(model,ModelImport.MaximumTextureSize+1));
        Decline(()=>new ModelImport(model,density:.12f));
        Decline(()=>new ModelImport(model,density:float.NaN));
        Decline(()=>new ModelImport(model,density:257));
        Decline(()=>new ModelImport(model,meshes:["same","same"]));
        Decline(()=>ModelImport.Parse(model,["--scene","0","--scene","1"]));
        Decline(()=>ModelImport.Parse(model,["--mesh"]));
        Decline(()=>ModelImport.Parse(model,["--density","1","--size","4","--unknown","1"]));
        var parsed=ModelImport.Parse(model,["--density","0.125","--size","64","--approximate","--mesh","Solar dial"]);
        Require(parsed.TextureSize==64 && parsed.Density==.125f && parsed.Approximate && parsed.Scene==null &&
                parsed.Meshes is ["Solar dial"],"Command line lost import options");
        await RejectImport(new(broken));
        await RejectImport(new(Path.Combine(input,"missing.glb")));
        await RejectImport(new(model,scene:19));
        await RejectImport(new(model,meshes:["not a dial"]));
        await RejectImport(selected,cancel:new CancellationToken(true));
        using var canceled=new CancellationTokenSource();
        await RejectImport(selected,canceled.Cancel,canceled.Token);

        var result=await GameWorkspace.FromModel(dest,title,selected);
        Require(result is { ImportMilliseconds:>0,Meshes:2,Materials:>0,TextureSize:128 } && result.Summary.Contains("meshes=2"),"No two-mesh import summary");
        var game=GameWorkspace.Open(dest);
        Require(result.Workspace.Id==game.Id && game.Name==title && game.Imported && game.Id!=Guid.Empty &&
                game.ReadScript("Move.cs").Text.Contains("class Move") && !File.Exists(game.AssemblyPath) &&
                File.Exists(Path.Combine(game.Cache,"Content.cosmiccache")) &&
                result.Summary.Contains("Cache writtenBytes="),"Missing primed cache or unexpected compilation");
        Require(Directory.Exists(Path.Combine(dest,"Assets","Source")) && !File.ReadAllText(game.Assets).Contains(input),
                "Imported art still depends on the external folder");
        string original=File.ReadAllText(game.Manifest);
        try { await GameWorkspace.FromModel(dest,title,selected); throw new Exception("Replaced a project"); }
        catch (IOException) {++failed;}
        Require(File.ReadAllText(game.Manifest)==original,"A repeated import changed the manifest");

        dest=Path.Combine(output,"Race");
        keep=Path.Combine(dest,"Mine.txt");
        await RejectImport(selected,()=>{Directory.CreateDirectory(dest);File.WriteAllText(keep,"Mine");},occupied:true);
        CheckDrafts();

        var second=await GameWorkspace.FromModel(Path.Combine(output,"Binary"),"Binary",new(glb,128,12));
        Require(second.Workspace.Id!=game.Id && second is {Meshes:13,Materials:16} && second.Summary.Contains("meshes=13"),"Binary model failed");
        Require(before.SequenceEqual(Fingerprints()),"Model import edited its input");
        Directory.Move(input,Path.Combine(output,"Offline"));
        using (var loaded=new Project(second.Workspace.Id,second.Workspace.Scene,libraryFile:second.Workspace.Assets))
        {
            Require(loaded.State.HasCatalog && loaded.State.AssetCount==29 && loaded.Library.Models==1 &&
                    loaded.Library.Cache==default && loaded.Library.DecodedImages>0,
                    "Incomplete binary material library");
            var first=loaded.ModelAt(0);
            using var grouping=await loaded.ReadModelAsync(loaded.State.Revision,0);
            Require(first.GameId==second.Workspace.Id && first.Scene==null && first.Meshes==13 &&
                    first.Materials==16 && first.Name=="Binary" && grouping.Id==first.Id &&
                    grouping.Objects==first.Objects && grouping.Cameras==0,"Lost the initial GLB assembly");
        }
        using (var loaded=Project.OpenEditable(game.Id,game.Scene,game.Assets,game.Cache))
        {
            Require(loaded.Library.Cache is {State:LibraryCacheState.Hit,AcceptedBytes:>0,WrittenBytes:0,WriteFailed:false} &&
                    loaded.Library is {Packed:false,ChartsBaked:0,DecodedImages:0,ReusedMeshes:2},
                    $"The first project open discarded the importer's conversions. {loaded.Library}");
            var first=loaded.ModelAt(0);
            using var grouping=await loaded.ReadModelAsync(loaded.State.Revision,0);
            Require(first.GameId==game.Id && first.Name==title && first.Scene==0 && first.Meshes==2 &&
                grouping.GameId==game.Id && grouping.Id==first.Id && grouping.Name==title &&
                grouping.Objects==first.Objects && grouping.Cameras==0,"Lost the initial glTF selection");
            ulong world=loaded.WorldDigest(loaded.State.Revision);
            var pair=loaded.InstantiateBatch(loaded.State.Revision,grouping,[new(),new()]);
            Require(pair.Stride==first.Objects && pair.Count==2,"Initial hierarchy was not placeable");
            loaded.Undo(loaded.State.Revision);
            Require(world==loaded.WorldDigest(loaded.State.Revision),"Initial model undo changed the document");
        }

        // Emulate an older kit's version-one recipe. An existing project
        // must continue to work and upgrade on its first accepted import.
        {
            var legacy=JsonNode.Parse(File.ReadAllBytes(game.Assets))!;
            Require(legacy["sources"]![0]!.AsObject().Remove("model"),"No initial model metadata");
            legacy["cosmicLibrary"]=1;
            File.WriteAllText(game.Assets,legacy.ToJsonString());
        }

        using var source=new ScriptSource(game.AssemblyPath,deferred:true);
        using var project=source.Open(game.Scene,null,game.Assets,game.Id,game.Cache);
        Require(project.Library.Cache is {State:LibraryCacheState.Changed,AcceptedBytes:>0,WrittenBytes:>0,WriteFailed:false}
                && project.Library is {Models:0,DecodedImages:0,ReusedMeshes:2},
                "An edited recipe revived the previous model table or discarded independent conversions");
        var tools=new SceneTools(project,game.Saves,null,project.Actions,null,source);
        var built=await game.Start(tools);
        if (!built.Succeeded) throw new InvalidOperationException(built.Issue+" "+built.Output);
        var ids=Enumerable.Range(0,(int)project.State.AssetCount).Select(n=>project.AssetAt((uint)n))
            .Where(item=>item.Kind==AssetKind.Mesh).Select(item=>item.Name).Order().ToArray();
        Require(ids is ["Lunar dial","Solar dial"],"Unexpected mesh selection");
        var dial=Enumerable.Range(0,(int)project.State.Count).Select(n=>project.At((uint)n))
            .First(row=>row.Mesh!=null);
        Revision Now()=>project.State.Revision;
        project.SetScripts(Now(),dial.Id,[1]);
        using var prefab=project.CapturePrefab(Now(),dial.Id,"Dial");
        var placed=project.Instantiate(Now(),prefab,new(Name:"Second dial"));
        ulong copy=placed.FirstId;
        Require(project.Find(copy).Mesh?.Asset==dial.Mesh!.Asset && project.Find(copy).Scripts is [1],
                "Placement lost the imported binding or script");
        var edit=project.WorldDigest(Now());
        project.Play(Now());
        project.Advance(Now(),120,Vector2.UnitX);
        foreach (var id in new[]{dial.Id,copy})
            Require(Math.Abs(project.Find(id).Local.M41-dial.Local.M41-1)<.0001f,"Move did not run");
        var played=project.WorldDigest(Now());
        project.Stop(Now());
        Require(project.WorldDigest(Now())==edit && played!=edit,"Stop did not restore the authored art");
        project.ReloadAssets(Now());
        Require(project.WorldDigest(Now())==edit,"Reload changed authored transforms");
        CheckDrafts();
        await TestModelAddition(output,game,tools,project,dial.Id);
        Console.WriteLine($"Model projects GLB + glTF, 13 and 2 meshes, {failed} rejected imports, independent source copies, "+
            $"2 moving dials, 120 ticks, edit={edit:x16} play={played:x16}, {result.ImportMilliseconds:F2} ms import");
    }
}
