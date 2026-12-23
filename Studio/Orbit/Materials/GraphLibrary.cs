using System.Security.Cryptography;
using System.Text.Json;
using System.Text.Json.Nodes;
using Cosmic.Tools;

namespace Cosmic.Studio;
internal sealed record GraphOrigin(string Source,string Digest);
internal sealed record GraphDocument(SurfaceGraph Graph,Dictionary<string,GraphMap> Maps,GraphOrigin? Origin);
internal sealed record SurfacePublication(GraphDocument Document,LibraryPublication Library,long Bytes,int Side);

// Each recipe points to one fully built revision. Preparing a graph never
// rewrites the last accepted textures, graph or source DCC files. All material
// IDs, including instance IDs, survive changes to the node topology.
internal sealed class GraphLibrary(Session s)
{
    internal const long MapLimit=192L<<20;
    private static string Child(string root,string relative)=>AssetOperations.Child(root,relative);
    private GameWorkspace Game=>s.Game?.EditableLibrary==true && s.Extensions?.Safe!=true ? s.Game :
        throw new InvalidOperationException("Use a trusted project with an editable asset library.");
    private static string Hash(byte[] bytes)=>Convert.ToHexString(SHA256.HashData(bytes));
    private static string Folder(Guid id)=>"Materials/"+id.ToString("N")+"/";
    private static string DirectoryOf(string file)=>file[..(file.LastIndexOf('/')+1)];
    private static string Input(string digest)=>"Materials/Inputs/"+digest+".image";
    private static IEnumerable<string> MapIds(SurfaceGraph graph)=>graph.Nodes.Where(n=>n.Op==SurfaceOp.Texture && n.Map!=null)
        .Select(n=>n.Map!).Distinct();
    private static bool Recognized(string path)
    {
        var parts=path.Split('/');
        return parts.Length==4 && parts[0]=="Materials" && Guid.TryParseExact(parts[1],"N",out _) &&
            Guid.TryParseExact(parts[2],"N",out _) && parts[3]=="Surface.gltf";
    }
    private static byte[] Read(string root,string file,int maximum=1048576)
    {
        using var input=new FileStream(Child(root,file),FileMode.Open,FileAccess.Read,FileShare.Read);
        if (input.Length<1 || input.Length>maximum) throw new InvalidDataException("Invalid graph file length.");
        var bytes=new byte[(int)input.Length];
        input.ReadExactly(bytes);
        return bytes;
    }
    private static JsonArray Sources(JsonObject recipe)=>recipe["sources"]!.AsArray();
    private static SurfaceGraph ReadGraph(string root,string file,JsonObject entry,out string digest)
    {
        if (!Recognized(file) || entry["meshes"]!.AsArray().Count!=0 || entry["model"]!=null)
            throw new InvalidDataException("Choose a material created in the graph editor.");
        var bytes=Read(root,DirectoryOf(file)+"Surface.cosmat");
        digest=Hash(bytes);
        using var asset=JsonDocument.Parse(Read(root,file));
        if (asset.RootElement.GetProperty("extras").GetProperty("graph").GetString()!=digest)
            throw new InvalidDataException("Graph digest differs from its published material. Reopen an intact revision.");
        var graph=JsonSerializer.Deserialize<SurfaceGraph>(bytes,SurfaceGraph.Format) ?? throw new InvalidDataException("Missing graph.");
        graph.Order();
        if (!file.StartsWith(Folder(graph.Id),StringComparison.Ordinal) ||
            !entry["materials"]!.AsArray().Select(m=>m!["id"]!.GetValue<string>()).SequenceEqual(graph.Instances.Select(i=>i.Material)))
            throw new InvalidDataException("Material IDs differ from the accepted graph.");
        var bindings=entry["materials"]!.AsArray();
        for (int i=0;i<bindings.Count;i++)
            if (!graph.Profile(i).Matches(bindings[i]!["surface"]))
                throw new InvalidDataException("A surface model differs from its graph. Review the project recipe or fork the material.");
        return graph;
    }
    internal GraphDocument Open(ulong material,CancellationToken cancel)
    {
        var game=Game;
        string folder=Path.GetDirectoryName(game.Assets)!;
        var document=JsonNode.Parse(SceneStorage.Read(game.Assets).Bytes)!.AsObject();
        var entry=Sources(document).SingleOrDefault(x=>x!["materials"]!.AsArray().Any(y=>y!["id"]!.GetValue<string>()==material.ToString()));
        if (entry==null) throw new InvalidOperationException("Material no longer exists.");
        string file=entry["file"]!.GetValue<string>();
        var graph=ReadGraph(folder,file,entry.AsObject(),out string digest);
        var maps=new Dictionary<string,GraphMap>();
        long total=0;
        foreach (var id in MapIds(graph))
        {
            cancel.ThrowIfCancellationRequested();
            var map=GraphMap.Read(Child(folder,Input(id)));
            if (map.Digest!=id) throw new InvalidDataException("A material source image changed.");
            if ((total+=map.Bytes)>MapLimit) throw new InvalidDataException("Source images exceed 192 MiB.");
            maps.Add(id,map);
        }
        return new(graph,maps,new(file,digest));
    }
    internal GraphDocument Fork(ulong id,string name,CancellationToken cancel)
    {
        var value=BakedSurface.Read(s,id);
        GraphMap Encode(byte[] input)
        {
            cancel.ThrowIfCancellationRequested();
            return new(GraphMap.Encode(input,value.Side));
        }
        var rgb=Encode(value.Base);
        var mr=Encode(value.Layers);
        var normal=Encode(value.Normals);
        var maps=new[]{rgb,mr,normal}.DistinctBy(m=>m.Digest).ToDictionary(m=>m.Digest);
        var graph=new SurfaceGraph(1,Guid.NewGuid(),[
            new(1,SurfaceOp.Texture,"Base color",32,30,[],Map:rgb.Digest),
            new(2,SurfaceOp.Texture,value.Profile.Model==SurfaceModel.Foliage ? "Rough leaf" : "Rough metal",32,156,[],Map:mr.Digest,Linear:true),
            new(3,SurfaceOp.Texture,"Normal",32,305,[],Map:normal.Digest,Linear:true),
            new(4,SurfaceOp.Channel,"Roughness",228,148,[2],1),
            new(5,SurfaceOp.Channel,SurfaceNode.Ports(SurfaceOp.Output,value.Profile.Model)[2],228,264,[2],2),
            new(6,SurfaceOp.Output,"Surface",426,126,[1,4,5,3])
        ],[new(SurfaceGraph.Name(name),"0",[])],value.Cutoff);
        return new(graph.WithProfile(0,value.Profile),maps,null);
    }
    private static void VerifyPrior(string root,JsonObject recipe,GraphDocument document)
    {
        var graph=document.Graph;
        var entries=Sources(recipe).Where(x=>x!["file"]!.GetValue<string>().StartsWith(Folder(graph.Id),
            StringComparison.OrdinalIgnoreCase)).ToArray();
        if (document.Origin==null)
        {
            if (entries.Length!=0 || graph.Instances.Any(i=>i.Material!="0"))
                throw new InvalidOperationException("New graphs require unassigned IDs and a new identity.");
            return;
        }
        var origin=document.Origin;
        if (entries.Length!=1 || entries[0]!["file"]!.GetValue<string>()!=origin.Source)
            throw new InvalidOperationException("Material graph changed. Reopen before editing.");
        var previous=ReadGraph(root,origin.Source,entries[0]!.AsObject(),out string digest);
        if (digest!=origin.Digest || previous.Id!=graph.Id || graph.Instances.Length<previous.Instances.Length ||
            !previous.Instances.Select(i=>i.Material).SequenceEqual(graph.Instances.Take(previous.Instances.Length).Select(i=>i.Material)) ||
            graph.Instances.Skip(previous.Instances.Length).Any(i=>i.Material!="0"))
            throw new InvalidOperationException("Stale graph or a published material was removed or renumbered.");
    }
    internal async Task<SurfacePublication> Publish(GraphDocument input,string revision,CancellationToken cancel,
        Action? reviewed=null,string actor="Studio",long? parent=null)
    {
        var game=Game;
        s.Tools.CheckReview(game,revision);
        input.Graph.Order();
        var maps=MapIds(input.Graph).ToDictionary(key=>key,key=>input.Maps.TryGetValue(key,out var map) && key==map.Digest ?
            map : throw new InvalidDataException("Missing texture input."));
        if (maps.Values.Sum(m=>m.Bytes)>MapLimit) throw new InvalidDataException("Source images exceed 192 MiB.");
        var document=input with {Maps=maps};
        int side=Math.Min(2048,(int)s.Project.Library.TextureSize);
        long estimated=maps.Values.Sum(x=>x.FileBytes.LongLength)+16L*side*side*input.Graph.Instances.Length+(16L<<20);
        var outcome=await s.Activity.Run("Publish material graph",job=>Task.Run(()=>
        {
            using var lease=game.ContentLease();
            s.Tools.CheckReview(game,revision);
            var prior=JsonNode.Parse(SceneStorage.Read(game.Assets).Bytes)!.AsObject();
            string root=Path.GetDirectoryName(game.Assets)!;
            VerifyPrior(root,prior,document);
            var used=Sources(prior).SelectMany(x=>x!["materials"]!.AsArray().Select(m=>ulong.Parse(m!["id"]!.GetValue<string>()))).ToHashSet();
            ulong next=used.DefaultIfEmpty().Max();
            var graph=document.Graph with {Instances=document.Graph.Instances.Select(i=>
                i.Material=="0" ? i with {Material=checked(++next).ToString()} : i).ToArray()};
            var token=job.Token;
            var key=Folder(graph.Id)+Guid.NewGuid().ToString("N")+"/";
            const string leaf="Surface.gltf";
            string source=key+leaf;
            var artifacts=new Dictionary<string,string>();
            long written=0;
            void Store(string relative,byte[] content,bool shared=false)
            {
                token.ThrowIfCancellationRequested();
                string path=Child(root,relative);
                Directory.CreateDirectory(Path.GetDirectoryName(path)!);
                Child(root,relative);
                var digest=Hash(content);
                if (shared && File.Exists(path))
                {
                    if (Hash(Read(root,relative,33554432))!=digest)
                        throw new IOException("An existing texture differs from its content digest.");
                }
                else
                {
                    using var file=new FileStream(path,FileMode.CreateNew,FileAccess.Write,FileShare.None);
                    file.Write(content);
                    file.Flush(true);
                    written+=content.Length;
                }
                artifacts.Add(relative,digest);
            }
            foreach (var pair in maps) Store(Input(pair.Key),pair.Value.FileBytes,true);
            var encoded=JsonSerializer.SerializeToUtf8Bytes(graph,SurfaceGraph.Format);
            Store(key+"Surface.cosmat",encoded);
            var digest=Hash(encoded);
            var images=new JsonArray();
            var textures=new JsonArray();
            var materials=new JsonArray();
            var bindings=new JsonArray();
            for (int i=0;i<graph.Instances.Length;i++)
            {
                var current=graph.Instances[i];
                job.Update("Baking "+current.Name,i,graph.Instances.Length);
                var program=new SurfaceProgram(graph,i,maps);
                var baked=program.Bake(side,token);
                Store(key+$"Bake{i}.slang",System.Text.Encoding.UTF8.GetBytes(program.Slang(side)));
                JsonObject Texture(string name,byte[] image)
                {
                    string uri=$"{name}{i}.png";
                    Store(key+uri,GraphMap.Encode(image,side));
                    int index=images.Count;
                    images.Add(new JsonObject{["uri"]=uri});
                    textures.Add(new JsonObject{["source"]=index});
                    return new JsonObject{["index"]=index};
                }
                var surface=new JsonObject
                {
                    ["name"]=current.Name,
                    ["pbrMetallicRoughness"]=new JsonObject
                    {
                        ["baseColorTexture"]=Texture("Base",baked.Base),
                        ["metallicRoughnessTexture"]=Texture("Pbr",baked.Layers)
                    },
                    ["normalTexture"]=Texture("Normal",baked.Normals)
                };
                if (graph.Cutoff>0) {surface["alphaMode"]="MASK";surface["alphaCutoff"]=graph.Cutoff;}
                materials.Add(surface);
                var binding=new JsonObject{["name"]=current.Name,["select"]=i,["id"]=current.Material};
                if (baked.Profile!=SurfaceProfile.Default) binding["surface"]=baked.Profile.ToRecipe();
                bindings.Add(binding);
            }
            var gltf=new JsonObject
            {
                ["asset"]=new JsonObject{["version"]="2.0",["generator"]="Cosmic Studio"},
                ["extras"]=new JsonObject{["graph"]=digest},
                ["materials"]=materials,["images"]=images,["textures"]=textures
            };
            Store(source,JsonSerializer.SerializeToUtf8Bytes(gltf,StudioProfile.Json));
            var publication=new RecipeWriter(s).Apply(game,revision,recipe=>
            {
                VerifyPrior(root,recipe,document);
                var list=Sources(recipe);
                var entry=new JsonObject{["file"]=source,["meshes"]=new JsonArray(),["materials"]=bindings};
                if (document.Origin==null) list.Add(entry);
                else list[list.IndexOf(list.Single(x=>x!["file"]!.GetValue<string>()==document.Origin.Source))]=entry;
            },job,()=>
            {
                reviewed?.Invoke();
                foreach (var (name,expected) in artifacts)
                {
                    token.ThrowIfCancellationRequested();
                    using var stream=File.OpenRead(Child(root,name));
                    if (Convert.ToHexString(SHA256.HashData(stream))!=expected)
                        throw new IOException("Material files changed during publication.");
                }
            });
            return new SurfacePublication(new(graph,maps,new(source,digest)),publication,written,side);
        },job.Token),cancel,actor,game.Assets,estimated,true,revision,
            result=>$"{result.Document.Graph.Instances.Length} materials · {side} px · {result.Bytes:N0} bytes",parent:parent);
        s.Refresh();
        if (outcome.Library.Warning is {} warning) s.Report(warning,true);
        return outcome;
    }
}
