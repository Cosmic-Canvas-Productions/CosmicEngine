using Cosmic.Tools;
using ModelContextProtocol;
using System.IO;
using System.Numerics;

namespace Cosmic.StudioChecks;

internal static partial class Checks
{
    private static async Task TestModelAddition(string output,GameWorkspace game,SceneTools tools,Project project,
                                                ulong dial)
    {
        const string label="Drive & Ω";
        var input=Path.Combine(output,"Offline");
        var selected=new ModelSelection(Path.Combine(input,"Clock β.glb"),0,["30 tooth wheel","18 tooth wheel"]);
        var art=Path.Combine(input,"Meridian.gltf");
        var firstLibrary=project.Library;
        var before=File.ReadAllBytes(game.Assets);
        var scene=File.ReadAllBytes(game.Scene);
        string Token()=>tools.Status().Revision;
        Revision Now()=>project.State.Revision;
        string folder=Path.GetDirectoryName(game.Assets)!;
        string Mount(Guid id)=>Path.Combine(folder,"Model-"+id.ToString("N"));
        Task<GameWorkspace.ModelDraft> Prepare()=>game.PrepareModel(tools,Token(),label,selected);
        static async Task Alter(string file,Func<Task> work,bool scratch=false)
        {
            var date=File.GetLastWriteTimeUtc(file);
            var prior=File.ReadAllBytes(file);
            var modified=prior.ToArray();
            modified[^2]^=1;
            File.WriteAllBytes(file,modified);
            File.SetLastWriteTimeUtc(file,date);
            try { await work(); }
            finally
            {
                if (scratch) Require(!File.Exists(file),"Private scratch survived a rejected review");
                else
                {
                    File.WriteAllBytes(file,prior);
                    File.SetLastWriteTimeUtc(file,date);
                }
            }
        }
        int failed=0;
        async Task Fail(Func<Task> work,string message="",Type? failure=null)
        {
            try { await work(); }
            catch (Exception e) when (e is IOException or ArgumentException or InvalidOperationException or
                                           OperationCanceledException or McpException or InvalidDataException)
            {
                if (!e.Message.Contains(message,StringComparison.OrdinalIgnoreCase) ||
                    failure!=null && !failure.IsInstanceOfType(e)) throw;
                ++failed;
                return;
            }
            throw new InvalidOperationException("Unexpected model operation success. "+message);
        }
        void NoScratch()
        {
            Require(!Directory.EnumerateDirectories(game.Cache,".model-*").Any() &&
                    !Directory.EnumerateFiles(folder,"*.part").Any() &&
                    !File.Exists(game.Assets+".cosmic-lock"),"Leaked a pending model or lock");
        }
        void Original()
        {
            Require(project.Library.Digest==firstLibrary.Digest && project.Library.Models==0 &&
                    before.SequenceEqual(File.ReadAllBytes(game.Assets)) &&
                    scene.SequenceEqual(File.ReadAllBytes(game.Scene)) &&
                    !Directory.EnumerateFiles(folder,"*.bak").Any(),"A failure changed the active library or project");
            NoScratch();
        }

        Require(tools.Models(game,Token()).Items.Length==0 && !firstLibrary.Approximate && !firstLibrary.Packed,
                "Unexpected initial model inventory");
        var aborted=new CancellationToken(true);
        await Fail(()=>game.PrepareModel(tools,Token(),label,selected,aborted),failure:typeof(OperationCanceledException));
        await Fail(()=>game.PrepareModel(tools,Token()," bad",selected));
        await Fail(()=>game.PrepareModel(tools,Token(),label,selected,identity:Guid.Empty));
        await Fail(()=>game.PrepareModel(tools,Token(),label,new(art,0,["Missing"])));
        await Fail(()=>game.PrepareModel(tools,Token(),label,new(art,42)));
        using (var draft=await Prepare())
        {
            await Fail(()=>Prepare(),"already running");
            await Fail(()=>draft.Accept("wrong"),"Review");
            await Fail(()=>project.ReloadAssetsAsync(Now()),"already running");
            draft.Dispose();
            using var next=await Prepare();
            draft.Dispose();
            await Fail(()=>Prepare(),"already running");
            await Fail(()=>draft.Accept(draft.Review.Digest),failure:typeof(ObjectDisposedException));
        }
        Original();

        using (var draft=await Prepare())
        {
            using var lease=game.Lease();
            await Fail(()=>draft.Accept(draft.Review.Digest),failure:typeof(IOException));
        }
        using (var draft=await Prepare())
            await Alter(game.Assets,()=>Fail(()=>draft.Accept(draft.Review.Digest),"recipe"));
        using (var draft=await Prepare())
            await Alter(Path.Combine(folder,"Source","Meridian.gltf"),()=>Fail(()=>draft.Accept(draft.Review.Digest),"changed"));
        using (var draft=await Prepare())
        {
            var target=Directory.EnumerateFiles(game.Cache,"Clock β.glb",SearchOption.AllDirectories).Single();
            await Alter(target,()=>Fail(()=>draft.Accept(draft.Review.Digest),"changed"),scratch:true);
        }
        using (var draft=await Prepare())
        {
            using var cancel=new CancellationTokenSource();
            await Fail(()=>draft.Accept(draft.Review.Digest,cancel.Token,cancel.Cancel),failure:typeof(OperationCanceledException));
        }
        using (var draft=await Prepare())
        {
            project.Play(Now());
            await Fail(()=>draft.Accept(draft.Review.Digest),"stale");
            project.Stop(Now());
        }
        using (var draft=await Prepare())
        {
            var original=project.Find(dial).Name;
            await Fail(()=>draft.Accept(draft.Review.Digest,staged:()=>project.Rename(Now(),dial,"Concurrent")),"stale");
            Require(project.Find(dial).Name=="Concurrent","Model import lost another client's edit");
            project.Undo(Now());
            Require(project.Find(dial).Name==original,"Undo lost original name");
        }
        using (var draft=await Prepare())
        {
            var destination=Mount(draft.Review.Id);
            var other=Path.Combine(destination,"Other");
            await Fail(()=>draft.Accept(draft.Review.Digest,staged:()=>
            {
                Directory.CreateDirectory(destination);
                File.WriteAllText(other,"Retain this folder");
            }),failure:typeof(IOException));
            Require(File.ReadAllText(other)=="Retain this folder","Publication replaced a competing directory");
        }
        Original();

        var count=project.State.Count;
        var oldName=project.Find(dial).Name;
        project.Rename(Now(),dial,"Reviewed");
        var status=tools.Status();
        var world=project.WorldDigest(Now());
        using var prepared=await Prepare();
        var review=prepared.Review;
        Require(review is { Index:0,File:"Clock β.glb",Name:label,Objects:7,Instances:6,Meshes:2,Materials:>0,
                    FirstMesh:3,Files:>0,TextureSize:128,Density:12,Scene:0,Approximate:false } &&
                review.Digest.Length==64 && review.Warnings.Count==0 && !Directory.Exists(Mount(review.Id)) &&
                tools.Status()==status,"Invalid model review");
        // Confirmation uses the exact private copy, even if the original
        // drive drops out. A new review would use the new source bytes.
        var away=Path.Combine(output,"Unplugged");
        Directory.Move(input,away);
        var accepted=await prepared.Accept(review.Digest);
        await Fail(()=>prepared.Accept(review.Digest),failure:typeof(ObjectDisposedException));
        Require(accepted.State==tools.Status() && accepted.State.Revision!=status.Revision &&
                accepted.State.Selection==status.Selection && accepted.State.ObjectCount==count &&
                project.WorldDigest(Now())==world && accepted.Warning==null && project.Library.Digest==review.Digest &&
                before.SequenceEqual(File.ReadAllBytes(Path.Combine(folder,accepted.Backup))) &&
                File.Exists(Path.Combine(Mount(review.Id),review.File)) && scene.SequenceEqual(File.ReadAllBytes(game.Scene)),
                "Publishing a model changed the scene, lost its backup or disagreed with its preview");
        project.Undo(Now());
        Require(project.Find(dial).Name==oldName,"Undo of prior edit failed");
        project.Redo(Now());
        Require(project.Find(dial).Name=="Reviewed","Redo of prior edit failed");
        NoScratch();
        var list=tools.Models(game,Token());
        Require(list.Library.Models==1 && list.Items is [{Name:label,Objects:7,Meshes:2,Scene:0}] &&
                list.Items[0].Id==review.Id && list.Items[0].GameId==game.Id &&
                project.SourceAt(list.Items[0].File).Path.EndsWith(review.File,StringComparison.Ordinal),
                "Incorrect model index");

        await Fail(()=>tools.PlaceModel(game,Token(),0,Guid.NewGuid(),[new()],default),"selection changed");
        await Fail(()=>tools.PlaceModel(game,status.Revision,0,review.Id,[new()],default),"stale");
        await Fail(()=>tools.PlaceModel(game,Token(),0,review.Id,[new(Inputs:[dial])],default));
        await Fail(()=>tools.PlaceModel(game,Token(),0,review.Id,[new(Parent:ulong.MaxValue)],default));
        await Fail(()=>project.ReadModelAsync(Now(),0,aborted),failure:typeof(OperationCanceledException));
        using var layout=await project.ReadModelAsync(Now(),0);
        var bytes=layout.Encode();
        var placed=await tools.PlaceModel(game,Token(),0,review.Id,[new(Local:Matrix4x4.CreateTranslation(2,0,0)),
            new(Parent:dial,Name:"Mounted")],default);
        var roots=placed.Instances;
        var left=project.Find(roots.FirstId);
        var right=project.Find(roots.RootAt(1));
        Require(roots is {Count:2,Stride:7} && left.Name==label && left.Local.M41==2 &&
                right.Name=="Mounted" && right.Parent==dial && placed.State.ObjectCount==count+14,
                "The two placements lost roots or alignment");
        for (ulong i=1;i<roots.Stride;++i)
        {
            var a=project.Find(roots.FirstId+i);
            var b=project.Find(roots.RootAt(1)+i);
            Require(a.Parent==left.Id && b.Parent==right.Id && a.Local==b.Local && a.Mesh is {Asset:3 or 4} &&
                    b.Mesh?.Asset==a.Mesh.Asset && a.Mesh.Materials.SequenceEqual(b.Mesh.Materials) &&
                    a.Mesh.Materials.All(id=>id>=review.FirstMaterial),"Placed model lost hierarchy or bindings");
        }
        var edited=project.WorldDigest(Now());
        project.Undo(Now());
        Require(project.State.Count==count && project.WorldDigest(Now())==world,"Placement undo");
        project.Redo(Now());
        Require(project.WorldDigest(Now())==edited,"Placement redo");
        await project.ReloadAssetsAsync(Now());
        Require(project.WorldDigest(Now())==edited && project.Library.Digest==review.Digest &&
                project.ModelAt(0)==list.Items[0],"Asset reload changed the placed model");
        project.Play(Now());
        project.Advance(Now(),120,Vector2.UnitX);
        Require(Math.Abs(project.Find(right.Id).World.M41-right.World.M41-1)<.0001f &&
                project.Find(left.Id).World==left.World,"Placed model did not follow its scripted parent");
        project.Stop(Now());
        Require(project.WorldDigest(Now())==edited,"Play changed the authoring world");
        string saved=Path.Combine(game.Saves,"Installed.scene.json");
        project.SaveNew(Now(),saved);
        using var reopened=new Project(game.Id,saved,libraryFile:game.Assets);
        using var rebuilt=await reopened.ReadModelAsync(reopened.State.Revision,0);
        Require(reopened.State.Count==count+14 && reopened.WorldDigest(reopened.State.Revision)==edited &&
                rebuilt.Encode().SequenceEqual(bytes) && reopened.Library.Digest==review.Digest,
                "Reopening changed active or detached instances");
        var more=await game.PrepareModel(tools,Token(),"Pole star",
            new ModelSelection(Path.Combine(away,"Meridian.gltf"),meshes:["Pole star"]));
        using (more)
        {
            var result=await more.Accept(more.Review.Digest);
            var page=tools.Models(game,result.State.Revision,0,1);
            Require(page.Next==1 && page.Items.Single().Id==review.Id &&
                    tools.Models(game,Token(),1,1).Items.Single().Id==more.Review.Id &&
                    project.Library.Models==2 && project.WorldDigest(Now())==edited,
                    "Appending another source lost the first model");
        }
        using var retained=await project.ReadModelAsync(Now(),0);
        Require(retained.Encode().SequenceEqual(bytes),"Retained model changed bindings");
        NoScratch();
        Console.WriteLine($"Model review passed with {failed} rejected requests, GLB and glTF, " +
            $"two 7-object placements, parent motion, undo, redo, cold reopen, digest {review.Digest}, world {edited:x16}");
    }
}
