using ModelContextProtocol;
using ModelContextProtocol.Server;
using System.ComponentModel;
using System.Reflection;
using System.Security.Cryptography;

namespace Cosmic.Tools;

internal sealed record ModelList(Snapshot State,string Digest,uint Total,uint Offset,uint Next,
    uint TextureSize,float Density,bool Approximate,bool CanImport,ModelAsset[] Items);
internal sealed record IncomingModels(string Version,int Count,int? Next,string[] Files);
internal sealed record ImportWarnings(int Count,int? Next,string[] Items);
internal sealed record ImportReview(string Revision,Guid Id,string Digest,string Name,string File,uint? Scene,
    uint Objects,uint Instances,uint Meshes,uint Materials,string FirstMesh,string FirstMaterial,uint Files,
    uint TextureSize,float Density,bool Approximate,ImportWarnings Warnings);
internal sealed record ImportResult(Snapshot State,Guid Id,uint Index,string Digest,string Backup,bool Review);

internal sealed partial class GameWorkspace
{
    internal string Incoming=>Path.Combine(Root,"Incoming");

    // Only offer exact names from the project's incoming directory.
    // Never combine a client-supplied path with the filesystem root.
    private (string Version,string[] Files) ScanIncoming(CancellationToken cancel)
    {
        CheckModelProject();
        string folder=Incoming;
        var choices=new List<string>();
        var pending=new Stack<(string Path,int Depth)>();
        if (Directory.Exists(folder)) pending.Push((folder,0));
        int entries=0,bytes=0;
        while (pending.TryPop(out var dir))
        {
            cancel.ThrowIfCancellationRequested();
            Regular(dir.Path,true);
            if (dir.Depth>16) throw new IOException("Too many subdirectory levels in Incoming");
            foreach (string file in Directory.EnumerateFileSystemEntries(dir.Path))
            {
                cancel.ThrowIfCancellationRequested();
                if (++entries>32_768) throw new IOException("Too many entries in Incoming");
                var flags=File.GetAttributes(file);
                if ((flags&FileAttributes.ReparsePoint)!=0)
                    throw new IOException("Links are not supported in Incoming");
                if ((flags&FileAttributes.Directory)!=0)
                {
                    pending.Push((file,dir.Depth+1));
                    continue;
                }
                var ext=Path.GetExtension(file);
                if (!ext.Equals(".glb",StringComparison.OrdinalIgnoreCase) &&
                    !ext.Equals(".gltf",StringComparison.OrdinalIgnoreCase)) continue;
                string relative=Path.GetRelativePath(folder,file).Replace(Path.DirectorySeparatorChar,'/');
                int count=Utf8.GetByteCount(relative);
                if (count>2048 || (bytes+=count)>2*1024*1024)
                    throw new IOException("Incoming model list is too large");
                choices.Add(relative);
            }
        }
        choices.Sort(StringComparer.Ordinal);
        using var hash=IncrementalHash.CreateHash(HashAlgorithmName.SHA256);
        foreach (var choice in choices)
        {
            hash.AppendData(Utf8.GetBytes(choice));
            hash.AppendData([0]);
        }
        return (Convert.ToHexString(hash.GetHashAndReset()),choices.ToArray());
    }

    internal Task<IncomingModels> IncomingPage(string? version,int offset,int limit,CancellationToken cancel)=>
        Task.Run(()=>
        {
            var list=ScanIncoming(cancel);
            if ((version!=null || offset!=0) && version!=list.Version)
                throw new McpException("Incoming names changed. Start at offset zero");
            if (offset<0 || offset>list.Files.Length || limit is <1 or >32)
                throw new McpException("Choose a valid offset and a page size from 1 to 32");
            int end=Math.Min(list.Files.Length,offset+limit);
            return new IncomingModels(list.Version,list.Files.Length,end<list.Files.Length ? end : null,
                list.Files[offset..end]);
        },cancel);

    internal Task<ModelSelection> FromIncoming(string file,uint? scene,string[] meshes,CancellationToken cancel)=>
        Task.Run(()=>
        {
            var list=ScanIncoming(cancel);
            int i=Array.BinarySearch(list.Files,file,StringComparer.Ordinal);
            if (i<0) throw new McpException("Choose an exact filename from model_incoming");
            return new ModelSelection(Path.Combine(Incoming,list.Files[i]),scene,meshes);
        },cancel);
}

internal sealed partial class SceneTools
{
    internal IEnumerable<McpServerTool> ModelTools(GameWorkspace game,bool imports)
    {
        var client=new ModelCommands(this,game,imports);
        foreach (var method in typeof(ModelCommands).GetMethods(BindingFlags.Instance|BindingFlags.Public))
        {
            if (method.GetCustomAttribute<McpServerToolAttribute>()==null) continue;
            if (imports || method.Name is nameof(ModelCommands.List) or nameof(ModelCommands.Instantiate))
                yield return McpServerTool.Create(method,client);
        }
    }

    private sealed class ModelCommands(SceneTools tools,GameWorkspace game,bool imports)
    {
        // Keep only the options and one bounded review. No project gate,
        // native candidate or temporary file survives a client disconnect.
        private sealed record Proposal(ModelReview Review,string File,string[] Meshes);
        private readonly object gate=new();
        private Proposal? pending;

        private static ImportWarnings Warnings(ModelReview review,int offset)
        {
            int count=review.Warnings.Count;
            if (offset<0 || offset>count) throw new McpException("Invalid warning offset");
            int end=Math.Min(count,offset+16);
            return new(count,end<count ? end : null,review.Warnings.Skip(offset).Take(end-offset).ToArray());
        }

        private async Task<T> Protect<T>(Func<Task<T>> work)
        {
            try { return await work().ConfigureAwait(false); }
            catch (Exception e) when (e is IOException or InvalidOperationException or ArgumentException or
                                           InvalidDataException or UnauthorizedAccessException or McpException)
            {
                string message=e.Message.Replace(game.Root,"<project>",StringComparison.OrdinalIgnoreCase);
                throw new McpException(message);
            }
        }

        [McpServerTool(Name="model_list",ReadOnly=true,OpenWorld=false,UseStructuredContent=true)]
        [Description("List reusable models in the accepted library at a scene revision. Start at offset 0. Continue with next while nonzero. Each index is offset plus its position on this page. File is the source index in scene_asset_sources. Objects includes the identity group. Use model_instantiate to place copies.")]
        public ModelList List(string revision,uint offset=0,int limit=64)
        {
            var page=tools.Models(game,revision,offset,limit);
            var active=page.Library;
            return new(page.State,active.Digest,active.Models,offset,page.Next,active.TextureSize,
                       active.ChartDensity,active.Approximate,imports,page.Items);
        }

        [McpServerTool(Name="model_instantiate",Destructive=false,OpenWorld=false,UseStructuredContent=true)]
        [Description("Place 1–1024 independent instances of an accepted model in one undoable edit. Use both the index and id from model_list. Each placement takes optional parent ID, root name and local matrix of 16 values in scene order. The group defaults to identity. Models have no script inputs.")]
        public Task<PrefabResult> Instantiate(string revision,uint index,Guid id,PrefabPose[] placements,
            CancellationToken cancellationToken)=>Protect(async ()=>
        {
            var batch=Placements(placements);
            return Placed(await tools.PlaceModel(game,revision,index,id,batch,cancellationToken).ConfigureAwait(false));
        });

        [McpServerTool(Name="model_incoming",ReadOnly=true,OpenWorld=false,UseStructuredContent=true)]
        [Description("List glTF and GLB filenames offered for import in the project's Incoming folder. Pass the membership version with each later page. File contents are checked separately during review and import.")]
        public Task<IncomingModels> Incoming(CancellationToken cancellationToken,int offset=0,int limit=32,
            string? version=null)=>Protect(()=>game.IncomingPage(version,offset,limit,cancellationToken));

        [McpServerTool(Name="model_review",Destructive=false,OpenWorld=false,UseStructuredContent=true)]
        [Description("Prepare a model from an exact model_incoming file. Name is the label for its identity group. Optionally select a glTF scene index and up to 256 unique mesh names. The project keeps its texture, density and approximation settings. Inspect the result, including warnings. A successful review replaces the previous pending review in this session. No library or scene changes.")]
        public Task<ImportReview> Review(string revision,string file,string name,CancellationToken cancellationToken,
                                        uint? scene=null,string[]? meshes=null)=>Protect(async ()=>
        {
            if (!imports) throw new McpException("Importing models requires permission");
            if (meshes is { Length:>256 }) throw new McpException("Select at most 256 meshes or use the entire scene");
            tools.CheckReview(game,revision);
            var selected=await game.FromIncoming(file,scene,meshes ?? [],cancellationToken).ConfigureAwait(false);
            using var draft=await game.PrepareModel(tools,revision,name,selected,cancellationToken).ConfigureAwait(false);
            var r=draft.Review;
            var result=new ImportReview(revision,r.Id,r.Digest,r.Name,file,r.Scene,r.Objects,r.Instances,
                r.Meshes,r.Materials,Number(r.FirstMesh),Number(r.FirstMaterial),r.Files,r.TextureSize,
                r.Density,r.Approximate,Warnings(r,0));
            var receipt=new Proposal(r,file,selected.Meshes.ToArray());
            cancellationToken.ThrowIfCancellationRequested();
            lock (gate) pending=receipt;
            return result;
        });

        private Proposal Receipt(string revision,Guid id,string digest,bool consume)
        {
            if (!imports) throw new McpException("Importing models requires permission");
            tools.CheckReview(game,revision);
            lock (gate)
            {
                var value=pending;
                if (value==null || value.Review.Revision!=revision || value.Review.Id!=id || value.Review.Digest!=digest)
                    throw new McpException("Use the most recent model review and its exact digest");
                if (consume) pending=null;
                return value;
            }
        }

        [McpServerTool(Name="model_review_warnings",ReadOnly=true,OpenWorld=false,UseStructuredContent=true)]
        [Description("Read up to 16 approximations from the latest model_review. Supply the returned warning offset, id and digest. Stop when next is absent.")]
        public ImportWarnings More(string revision,Guid id,string digest,int offset)=>
            Warnings(Receipt(revision,id,digest,false).Review,offset);

        [McpServerTool(Name="model_import",Destructive=true,OpenWorld=false,UseStructuredContent=true)]
        [Description("Publish the reviewed asset files and library recipe with a backup. This consumes the latest review. Supply its exact id, digest and revision. Rechecks every source, refusing changes. Returns review=true for a possible concurrent file change. The scene and undo history stay intact. Use model_instantiate separately to place the model.")]
        public Task<ImportResult> Import(string revision,Guid id,string digest,CancellationToken cancellationToken)=>
            Protect(async ()=>
            {
                var value=Receipt(revision,id,digest,true);
                var input=await game.FromIncoming(value.File,value.Review.Scene,value.Meshes,cancellationToken)
                    .ConfigureAwait(false);
                using var draft=await game.PrepareModel(tools,revision,value.Review.Name,input,cancellationToken,id)
                    .ConfigureAwait(false);
                if (draft.Review.Digest!=digest)
                    throw new McpException("The selected source files changed. Review the model again");
                var result=await draft.Accept(digest,cancellationToken).ConfigureAwait(false);
                return new ImportResult(result.State,id,result.Model.Index,digest,result.Backup,result.Warning!=null);
            });
    }
}
