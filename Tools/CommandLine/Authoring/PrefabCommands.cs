using ModelContextProtocol;
using ModelContextProtocol.Server;
using System.ComponentModel;
using System.Reflection;
using System.Text.Json;

namespace Cosmic.Tools;

internal sealed record PrefabNames(string Version,int Count,int? Next,string[] Names,bool Writable);
internal sealed record PrefabHeader(Guid Id,string Name,string Digest,int Bytes,string RootName,float[] Local,
    uint Objects,uint Meshes,uint Scripts,uint Lights,uint Cameras,bool HasBody,int InputCount);
internal sealed record PrefabLink(int Index,string Name,string Source,string Object,string Script,uint Field,uint Uses);
internal sealed record PrefabPage(PrefabHeader Asset,int? Next,PrefabLink[] Inputs);
internal sealed record PrefabPublished(Snapshot State,PrefabHeader Asset,bool Changed,string? Backup,bool Review);
internal sealed record PrefabPose(string? Parent=null,string? Name=null,float[]? Local=null,string[]? Inputs=null);
internal sealed record PrefabResult(Snapshot State,string[] Roots,uint Stride,ScriptMigration Migration);

internal sealed partial class SceneTools
{
    // Project-scoped file access is separate from the generic scene tools
    // and from permission to write C# files, compile or export a game.
    internal IEnumerable<McpServerTool> PrefabTools(GameWorkspace game,bool writable)
    {
        var client=new PrefabCommands(this,game,writable);
        foreach (var method in typeof(PrefabCommands).GetMethods(BindingFlags.Instance|BindingFlags.Public))
            if (method.GetCustomAttribute<McpServerToolAttribute>()!=null &&
                (method.Name!=nameof(PrefabCommands.Capture) || writable))
                yield return McpServerTool.Create(method,client);
    }

    internal static PrefabPlacement[] Placements(PrefabPose[] placements)
    {
        if (placements==null || placements.Length is 0 or >1024)
            throw new McpException("Supply 1–1024 placements");
        var batch=new PrefabPlacement[placements.Length];
        int remaining=262144;
        for (int i=0;i<batch.Length;++i)
        {
            var p=placements[i] ?? throw new McpException("Missing placement");
            if ((p.Inputs?.Length ?? 0)>remaining) throw new McpException("Supply at most 262144 input bindings per request");
            remaining-=p.Inputs?.Length ?? 0;
            batch[i]=new(p.Parent==null ? 0 : Id(p.Parent),p.Local==null ? null : ReadMatrix(p.Local),
                p.Name,p.Inputs?.Select(Id).ToArray());
        }
        return batch;
    }

    internal static PrefabResult Placed(PrefabEdit applied)
    {
        var roots=new string[applied.Instances.Count];
        for (uint i=0;i<roots.Length;++i) roots[i]=Number(applied.Instances.RootAt(i));
        return new PrefabResult(applied.State,roots,applied.Instances.Stride,applied.Instances.Migration);
    }

    private sealed class PrefabCommands(SceneTools tools,GameWorkspace game,bool writable)
    {
        private async Task<T> Protect<T>(Func<Task<T>> work)
        {
            try {return await work().ConfigureAwait(false);}
            catch (Exception e) when (e is IOException or InvalidDataException or ArgumentException or
                                           InvalidOperationException or UnauthorizedAccessException or JsonException)
            {
                throw new McpException(e.Message.Replace(game.Root,"<project>",StringComparison.OrdinalIgnoreCase));
            }
        }

        private static PrefabHeader Header(PrefabAsset asset)=>new(asset.Id,asset.Name,asset.Digest,asset.Bytes,
            asset.RootName,Matrix(asset.Local),asset.Objects,asset.Meshes,asset.Scripts,asset.Lights,asset.Cameras,
            asset.HasBody,asset.Inputs.Count);

        private static int End(int offset,int limit,int count)
        {
            if (offset<0 || offset>count || limit is <1 or >128)
                throw new McpException("Choose a valid offset and a page size from 1 to 128");
            return Math.Min(count,offset+limit);
        }

        [McpServerTool(Name="prefab_list",ReadOnly=true,OpenWorld=false,UseStructuredContent=true)]
        [Description("List saved project prefab names. Pass the membership version with each later page. Inspect an individual asset for its current digest and required inputs.")]
        public Task<PrefabNames> List(CancellationToken cancellationToken,int offset=0,int limit=64,string? version=null)=>
            Protect(async ()=>
            {
                var index=await game.ListPrefabs(cancellationToken).ConfigureAwait(false);
                if ((version!=null || offset!=0) && version!=index.Version)
                    throw new McpException("The prefab list changed or this page lacks its version. Start at offset zero");
                int end=End(offset,limit,index.Names.Length);
                return new PrefabNames(index.Version,index.Names.Length,end<index.Names.Length ? end : null,
                    index.Names[offset..end],writable);
            });

        [McpServerTool(Name="prefab_inspect",ReadOnly=true,OpenWorld=false,UseStructuredContent=true)]
        [Description("Read one prefab by exact name. Each input names a former target and its first referring object and field. Object IDs here are local. Names are hints. Supply the returned digest for all later pages and edits.")]
        public Task<PrefabPage> Inspect(string name,CancellationToken cancellationToken,int offset=0,int limit=64,
            string? digest=null)=>Protect(async ()=>
        {
            if (offset!=0 && digest==null) throw new McpException("Supply the inspected asset digest for another page");
            var asset=await game.InspectPrefab(name,digest,cancellationToken).ConfigureAwait(false);
            int end=End(offset,limit,asset.Inputs.Count);
            var links=new PrefabLink[end-offset];
            for (int i=offset;i<end;++i)
            {
                var input=asset.Inputs[i];
                links[i-offset]=new(i,input.Name,input.Source,Number(input.Object),Number(input.Script),input.Field,input.Uses);
            }
            return new PrefabPage(Header(asset),end<asset.Inputs.Count ? end : null,links);
        });

        [McpServerTool(Name="prefab_capture",Destructive=true,OpenWorld=false,UseStructuredContent=true)]
        [Description("Save the authored branch at object root under a project prefab name. Set expected to 'new' to create, or to the exact inspected digest to replace with a backup. Existing scene instances remain independent. Returns review=true for a disk conflict detected after replacement.")]
        public Task<PrefabPublished> Capture(string revision,string root,string name,string expected,
            CancellationToken cancellationToken)=>Protect(async ()=>
        {
            if (!writable) throw new McpException("This session cannot write prefab assets");
            var saved=await game.SavePrefab(tools,revision,Id(root),name,expected,cancellationToken).ConfigureAwait(false);
            return new PrefabPublished(saved.State,Header(saved.Asset),saved.Changed,saved.Backup,saved.Warning!=null);
        });

        [McpServerTool(Name="prefab_instantiate",Destructive=false,OpenWorld=false,UseStructuredContent=true)]
        [Description("Place 1–1024 independent instances in a single undoable scene edit. Each placement takes optional parent ID, root name and local matrix of 16 values in scene order. Supply one existing scene ID per required input in index order. Omit local to keep the stored local pose. Parent defaults to '0' and must be '0' for a rigid body. Returns the new root IDs and any script field migrations.")]
        public Task<PrefabResult> Instantiate(string revision,string name,string digest,PrefabPose[] placements,
            CancellationToken cancellationToken)=>Protect(async ()=>
        {
            var batch=Placements(placements);
            return Placed(await game.PlacePrefab(tools,revision,name,digest,batch,cancellationToken).ConfigureAwait(false));
        });
    }
}
