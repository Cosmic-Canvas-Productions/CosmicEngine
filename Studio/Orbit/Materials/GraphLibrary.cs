using System.Security.Cryptography;
using System.Text.Json;
using System.Text.Json.Nodes;
using Cosmic.Tools;

namespace Cosmic.Studio;
internal sealed record GraphOrigin(string Source,string Digest);
// Revisions and undo states of a single draft share immutable snapshots.
// Its owner releases the set on close or transfers surviving maps on save.
internal sealed record GraphDocument(SurfaceGraph Graph,Dictionary<string,GraphMap> Maps,GraphOrigin? Origin) : IDisposable
{
    internal void ReleaseExcept(GraphDocument? next)
    {
        foreach (var (id,map) in Maps)
            if (next?.Maps.GetValueOrDefault(id)!=map) map.Dispose();
    }
    public void Dispose()=>ReleaseExcept(null);
    internal void Prune(IEnumerable<SurfaceGraph> history)
    {
        var retained=history.Prepend(Graph).SelectMany(GraphLibrary.MapIds).ToHashSet();
        foreach (var id in Maps.Keys.Where(x=>!retained.Contains(x)).ToArray())
        {
            Maps[id].Dispose();
            Maps.Remove(id);
        }
    }
}
internal sealed record SurfacePublication(GraphDocument Document,LibraryPublication Library,long Bytes,int Side,int BakedOutputs)
{
    internal string Resolution=>Document.Graph.Native==null ? $"{Side} px" :
        BakedOutputs==0 ? "Original image sizes" : $"{BakedOutputs} baked at {Side} px";
}

// Each recipe points to one fully built revision. Preparing a graph never
// rewrites the last accepted textures, graph or source DCC files. All material
// IDs, including instance IDs, survive changes to the node topology.
internal sealed class GraphLibrary(Session s)
{
    private const string SpecularExtension="KHR_materials_pbrSpecularGlossiness";
    // Applies to resident images and active working planes. The logical
    // total of disk-backed source files is independent of this RAM budget.
    internal static readonly long MapLimit=Math.Min(2L<<30,GC.GetGCMemoryInfo().TotalAvailableMemoryBytes/8);
    private const int DocumentLimit=8<<20;
    private static void CheckMaps(long bytes)
    {
        if (bytes>MapLimit)
            throw new InvalidDataException($"Graph inputs require {bytes:N0} bytes. This editor can hold {MapLimit:N0}.");
    }
    private static string Child(string root,string relative)=>AssetOperations.Child(root,relative);
    private GameWorkspace Game=>s.Game?.EditableLibrary==true && s.Extensions?.Safe!=true ? s.Game :
        throw new InvalidOperationException("Use a trusted project with an editable asset library.");
    private static string Hash(ReadOnlySpan<byte> bytes)=>Convert.ToHexString(SHA256.HashData(bytes));
    private static string Folder(Guid id)=>"Materials/"+id.ToString("N")+"/";
    private static string DirectoryOf(string file)=>file[..(file.LastIndexOf('/')+1)];
    private static string Input(string digest)=>"Materials/Inputs/"+digest+".image";
    internal static IEnumerable<string> MapIds(SurfaceGraph graph)=>graph.Nodes.Where(n=>n.Op==SurfaceOp.Texture && n.Map!=null)
        .Select(n=>n.Map!)
        .Concat(graph.Instances.SelectMany(i=>i.Overrides).Where(o=>o.Map!=null).Select(o=>o.Map!))
        .Concat(graph.Channels?.Lighting is {} lighting ? [lighting] : Array.Empty<string>())
        .Concat(graph.Native?.ExtraMaps() ?? []).Distinct();
    // A published bake, editable graph and source maps form one revision.
    // Their layout is part of the graph identity even if a file is missing.
    internal static bool PublishedSource(string path)
    {
        var parts=path.Replace('\\','/').Split('/');
        return parts.Length==4 && parts[0].Equals("Materials",StringComparison.OrdinalIgnoreCase) &&
            Guid.TryParseExact(parts[1],"N",out _) && Guid.TryParseExact(parts[2],"N",out _) &&
            parts[3].Equals("Surface.gltf",StringComparison.OrdinalIgnoreCase);
    }
    private static byte[] Read(string root,string file,int maximum=DocumentLimit)
    {
        using var input=new FileStream(Child(root,file),FileMode.Open,FileAccess.Read,FileShare.Read);
        if (input.Length<1 || input.Length>maximum) throw new InvalidDataException("Invalid graph file length.");
        var bytes=new byte[(int)input.Length];
        input.ReadExactly(bytes);
        return bytes;
    }
    private static JsonArray Sources(JsonObject recipe)=>recipe["sources"]!.AsArray();
    // The recipe retains numeric rows for variant retirement. Bind each row
    // to the same glTF identity the cooker uses when source order changes.
    private static unsafe void BindMaterials(byte[] gltf,JsonArray materials)
    {
        var keys=new byte[checked(64*materials.Count)];
        fixed (byte* bytes=gltf,output=keys)
            Native.Check(Native.cosmic_inspect_bindings(bytes,(uint)gltf.Length,null,0,output,(uint)keys.Length));
        for (int i=0;i<materials.Count;i++)
            materials[i]!["binding"]=System.Text.Encoding.ASCII.GetString(keys,i*64,64);
    }

    private static SurfaceGraph ReadGraph(string root,string file,JsonObject entry,out string digest)
    {
        if (!PublishedSource(file) || entry["meshes"]!.AsArray().Count!=0 || entry["model"]!=null)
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
        var materials=asset.RootElement.GetProperty("materials");
        if (materials.GetArrayLength()!=bindings.Count) throw new InvalidDataException("A graph material is missing.");
        for (int i=0;i<bindings.Count;i++)
        {
            if (!graph.Profile(i).Matches(bindings[i]!["surface"]))
                throw new InvalidDataException("A surface model differs from its graph. Review the project recipe or fork the material.");
            var material=materials[i];
            bool specular=material.TryGetProperty("extensions",out var extensions) &&
                extensions.TryGetProperty(SpecularExtension,out _);
            if (graph.SpecularGlossiness!=specular || specular && material.TryGetProperty("pbrMetallicRoughness",out _))
                throw new InvalidDataException("The graph and its published surface use different material workflows.");
            // Earlier graph publications wrote effective volume culling.
            // Both values describe an oriented boundary while it is thick.
            if (material.TryGetProperty("doubleSided",out var sides) &&
                sides.GetBoolean()!=graph.SheetDoubleSided(i) && sides.GetBoolean()!=graph.DoubleSided(i))
                throw new InvalidDataException("The graph and its published surface use different face culling.");
        }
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
        using var inputs=new GraphInputs(space:s.Activity.Budget);
        foreach (var id in MapIds(graph))
        {
            var map=inputs.Read(Child(folder,Input(id)),graph.Native!=null,cancel);
            if (map.Digest!=id) throw new InvalidDataException("A material source image changed.");
        }
        cancel.ThrowIfCancellationRequested();
        return new(graph,inputs.Take(),new(file,digest));
    }
    internal GraphDocument Fork(ulong id,string name,CancellationToken cancel)
    {
        if (Host.ReadSource(s,id,cancel,out bool frontOnly) is {} source)
        {
            try
            {
                return ForkGraph(name,source.Color,source.Finish,source.Normal,source.Maps,
                    new(source.Channels,null,source.Paired,source.Properties,frontOnly),source.Cutoff,source.Profile);
            }
            catch {source.Dispose();throw;}
        }
        var value=BakedSurface.Read(s,id);
        using var inputs=new GraphInputs(space:s.Activity.Budget);
        GraphMap Encode(byte[] input)
        {
            cancel.ThrowIfCancellationRequested();
            var bytes=GraphMap.Encode(input,value.Side);
            return inputs.Capture(bytes.Length,false,target=>bytes.CopyTo(target),cancel);
        }
        var rgb=Encode(value.Base);
        var layers=Encode(value.Layers);
        var normal=Encode(value.Normals);
        bool paired=value.Reflectance!=null;
        GraphChannels? channels=null;
        if (value.Channels!=default || paired || frontOnly)
        {
            var lighting=value.Lighting!=null ? Encode(value.Lighting) : null;
            channels=new(value.Channels,lighting?.Digest,paired,FrontOnly:frontOnly);
        }
        var document=ForkGraph(name,rgb,layers,normal,inputs.Maps,channels,value.Cutoff,value.Profile);
        inputs.Take();
        return document;
    }

    private static GraphDocument ForkGraph(string name,GraphMap rgb,GraphMap layers,GraphMap normal,
        Dictionary<string,GraphMap> maps,GraphChannels? channels,float cutoff,SurfaceProfile profile)
    {
        CheckMaps(maps.Values.Sum(m=>m.ResidentBytes));
        bool paired=channels?.SpecularGlossiness==true;
        SurfaceNode[] nodes=paired ? [
            new(1,SurfaceOp.Texture,"Diffuse",228,30,[],Map:rgb.Digest),
            new(2,SurfaceOp.Texture,"Specular + gloss",32,216,[],Map:layers.Digest),
            new(3,SurfaceOp.Texture,"Normal",228,276,[],Map:normal.Digest,Linear:true),
            new(4,SurfaceOp.Channel,"Glossiness",228,143,[2],3),
            new(6,SurfaceOp.Output,"Surface",426,126,[1,4,2,3])
        ] : [
            new(1,SurfaceOp.Texture,"Base color",32,30,[],Map:rgb.Digest),
            new(2,SurfaceOp.Texture,profile.Model==SurfaceModel.Foliage ? "Rough leaf" : "Rough metal",32,156,[],Map:layers.Digest,Linear:true),
            new(3,SurfaceOp.Texture,"Normal",32,305,[],Map:normal.Digest,Linear:true),
            new(4,SurfaceOp.Channel,"Roughness",228,148,[2],1),
            new(5,SurfaceOp.Channel,SurfaceNode.Ports(SurfaceOp.Output,profile.Model)[2],228,264,[2],2),
            new(6,SurfaceOp.Output,"Surface",426,126,[1,4,5,3])
        ];
        int version=channels?.Native?.Expressions!=null ? 6 : channels?.Native?.Optics!=null ? 5 :
            channels?.Native!=null ? 4 : paired ? 3 : channels==null ? 1 : 2;
        var graph=new SurfaceGraph(version,
            Guid.NewGuid(),nodes,[new(SurfaceGraph.Name(name),"0",[])],cutoff,channels).WithProfile(0,profile);
        graph.Order();
        return new(graph,maps,null);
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
        graph.CheckWorkflow(previous);
        if (digest!=origin.Digest || previous.Id!=graph.Id || graph.Instances.Length<previous.Instances.Length ||
            !previous.Instances.Select(i=>i.Material).SequenceEqual(graph.Instances.Take(previous.Instances.Length).Select(i=>i.Material)) ||
            graph.Instances.Skip(previous.Instances.Length).Any(i=>i.Material!="0"))
            throw new InvalidOperationException("Stale graph or a published material was removed or renumbered.");
    }
    private static long PublicationBytes(GraphDocument document,int side)
    {
        var graph=document.Graph;
        long bytes=document.Maps.Values.Sum(x=>(long)x.EncodedBytes)+(16L<<20);
        // All variants share the same source directory. Budget a second
        // copy for the glTF, and square bakes only for computed outputs.
        bool wide=document.Maps.Values.Any(map=>map.HighPrecision);
        var originals=(graph.Native?.ExtraMaps() ?? []).ToHashSet();
        for (int i=0;i<graph.Instances.Length;i++)
        {
            var direct=graph.Native!=null ? SourceMaterial.Direct(graph,i) : default;
            var program=wide && (direct.Color==0 || direct.Finish==0 || direct.Normal==0) ?
                new SurfaceProgram(graph,i,document.Maps) : null;
            var bits=program?.HighPrecision??0;
            var floating=program?.Floating??0;
            void Plane(int node,SurfaceOutputs mask)
            {
                if (node==0) bytes+=(floating&mask)!=0 ? 148+16L*side*side : ((bits&mask)!=0 ? 9L : 5L)*side*side;
                else originals.Add(graph.Current(node,i).Map!);
            }
            Plane(direct.Color,SurfaceOutputs.Color);
            Plane(direct.Finish,SurfaceOutputs.Finish);
            Plane(direct.Normal,SurfaceOutputs.Normal);
        }
        if (graph.Channels?.Lighting is {} light)
            bytes+=document.Maps[light].EncodedBytes+5L*side*side;
        return bytes+originals.Sum(key=>(long)document.Maps[key].EncodedBytes);
    }
    internal async Task<SurfacePublication> Publish(GraphDocument input,string revision,CancellationToken cancel,
        Action? reviewed=null,string actor="Studio",long? parent=null)
    {
        var game=Game;
        s.Tools.CheckReview(game,revision);
        input.Graph.Order();
        var maps=MapIds(input.Graph).ToDictionary(key=>key,key=>input.Maps.TryGetValue(key,out var map) && key==map.Digest ?
            map : throw new InvalidDataException("Missing texture input."));
        CheckMaps(maps.Values.Sum(m=>m.ResidentBytes));
        var document=input with {Maps=maps};
        int side=checked((int)s.Project.Library.TextureSize);
        long estimated=PublicationBytes(document,side);
        var outcome=await s.Activity.Run("Publish material graph",job=>Task.Run(()=>
        {
            using var lease=game.ContentLease();
            s.Tools.CheckReview(game,revision);
            var prior=JsonNode.Parse(SceneStorage.Read(game.Assets).Bytes)!.AsObject();
            string root=Path.GetDirectoryName(game.Assets)!;
            VerifyPrior(root,prior,document);
            var used=Sources(prior).SelectMany(x=>x!["materials"]!.AsArray().Select(m=>ulong.Parse(m!["id"]!.GetValue<string>()))).ToHashSet();
            ulong reserved=ulong.Parse(prior["lastMaterial"]?.GetValue<string>() ?? "0",System.Globalization.CultureInfo.InvariantCulture);
            ulong next=Math.Max(used.DefaultIfEmpty().Max(),reserved);
            var graph=document.Graph with {Instances=document.Graph.Instances.Select(i=>
                i.Material=="0" ? i with {Material=checked(++next).ToString()} : i).ToArray()};
            var token=job.Token;
            var key=Folder(graph.Id)+Guid.NewGuid().ToString("N")+"/";
            const string leaf="Surface.gltf";
            string source=key+leaf;
            var artifacts=new Dictionary<string,string>();
            long written=0;
            void Store(string relative,ReadOnlySpan<byte> content,string? digest=null,bool shared=false)
            {
                token.ThrowIfCancellationRequested();
                string path=Child(root,relative);
                Directory.CreateDirectory(Path.GetDirectoryName(path)!);
                Child(root,relative);
                digest??=Hash(content);
                if (shared && File.Exists(path))
                {
                    using var saved=File.OpenRead(path);
                    if (saved.Length!=content.Length || Convert.ToHexString(SHA256.HashData(saved))!=digest)
                        throw new IOException("An existing texture differs from its content digest.");
                }
                else
                {
                    GraphImage.WriteNew(path,content,token);
                    written+=content.Length;
                }
                artifacts.Add(relative,digest);
            }
            void StoreMap(string path,GraphMap map,bool shared=false)=>map.ReadBytes(data=>
            {
                Store(path,data,map.Digest,shared);
                return true;
            });
            foreach (var pair in maps) StoreMap(Input(pair.Key),pair.Value,true);
            var encoded=JsonSerializer.SerializeToUtf8Bytes(graph,SurfaceGraph.Format);
            if (encoded.Length>DocumentLimit) throw new InvalidDataException("Material graph exceeds 8 MiB.");
            Store(key+"Surface.cosmat",encoded);
            var digest=Hash(encoded);
            var images=new JsonArray();
            var textures=new JsonArray();
            var samplers=new JsonArray();
            var channels=graph.Channels?.Source ?? default;
            var native=graph.Native;
            var copied=new Dictionary<string,int>();
            var sharedTextures=new Dictionary<(string Id,uint Sampler),JsonObject>();
            var usedExtensions=new SortedSet<string>(StringComparer.Ordinal);
            var requiredExtensions=new SortedSet<string>(StringComparer.Ordinal);
            void Declare(string extension,bool required)
            {
                usedExtensions.Add(extension);
                if (required) requiredExtensions.Add(extension);
            }
            JsonObject Texture(string name,byte[] encodedMap,uint sampler,bool floating=false)
            {
                string uri=name+(floating ? ".dds" : ".png");
                string? codec=floating ? "MSFT_texture_dds" : null;
                if (codec!=null) Declare(codec,true);
                Store(key+uri,encodedMap);
                int index=images.Count;
                images.Add(new JsonObject{["uri"]=uri});
                var descriptor=SurfaceChannels.Texture(index,sampler,textures,samplers,codec);
                native?.Mappings?.Author(descriptor,sampler,Declare);
                return descriptor;
            }
            JsonObject Original(string name,string id,uint sampler)
            {
                if (sharedTextures.TryGetValue((id,sampler),out var shared))
                    return shared.DeepClone().AsObject();
                if (!copied.TryGetValue(id,out int index))
                {
                    var map=maps[id];
                    string uri=name+map.Suffix;
                    StoreMap(key+uri,map);
                    index=images.Count;
                    images.Add(new JsonObject{["uri"]=uri});
                    copied.Add(id,index);
                }
                string? codec=maps[id].TextureExtension;
                if (codec!=null) Declare(codec,true);
                bool direct=(sampler&SourceStep.VertexFlag)!=0;
                var descriptor=SurfaceChannels.Texture(index,sampler&~SourceStep.VertexFlag,textures,samplers,codec);
                if (!direct) native?.Mappings?.Author(descriptor,sampler,Declare);
                sharedTextures.Add((id,sampler),descriptor);
                return descriptor.DeepClone().AsObject();
            }
            JsonObject? emission=null,occlusion=null;
            if (graph.Channels?.Lighting is {} lighting)
            {
                var aux=maps[lighting];
                if (channels.Emits) emission=Original("Emission",lighting,channels.EmissionSampler);
                occlusion=Texture("Occlusion",aux.OcclusionTexture(side),channels.OcclusionSampler);
            }
            if (native?.Emission is {} e) emission=Original("Emission",e,channels.EmissionSampler);
            if (native?.Occlusion is {} o) occlusion=Original("Occlusion",o,channels.OcclusionSampler);
            var materials=new JsonArray();
            var bindings=new JsonArray();
            int bakedOutputs=0;
            for (int i=0;i<graph.Instances.Length;i++)
            {
                var current=graph.Instances[i];
                job.Update("Preparing "+current.Name,i,graph.Instances.Length);
                var program=new SurfaceProgram(graph,i,maps);
                var profile=graph.Profile(i);
                var direct=native==null ? default : SourceMaterial.Direct(graph,i);
                SurfaceImages? baked=null;
                void InputMap(JsonObject owner,string property,string name,int node,int plane,uint sampler)
                {
                    if (node!=0)
                    {
                        string id=graph.Current(node,i).Map!;
                        if ((native!.ConstantInputs&(1u<<plane))!=0 &&
                            id==(plane==2 ? SourceMaterial.Flat : SourceMaterial.White).Digest) return;
                        owner[property]=Original(name+i,id,sampler);
                        return;
                    }
                    // A procedural edit affects only this output. Unchanged
                    // outputs above still use their original encoded images.
                    baked??=program.BakeOutputs(side,token,direct);
                    bakedOutputs++;
                    owner[property]=Texture(name+i,baked.Encode(plane,token),sampler,baked.IsFloating(plane));
                }
                Store(key+$"Bake{i}.slang",System.Text.Encoding.UTF8.GetBytes(program.Slang(side)));
                var surface=new JsonObject{["name"]=current.Name};
                var pbr=new JsonObject();
                if (graph.SpecularGlossiness)
                {
                    InputMap(pbr,"diffuseTexture","Diffuse",direct.Color,0,channels.ColorSampler);
                    InputMap(pbr,"specularGlossinessTexture","Specular",direct.Finish,1,channels.SurfaceSampler);
                    surface["extensions"]=new JsonObject{[SpecularExtension]=pbr};
                    Declare(SpecularExtension,true);
                }
                else
                {
                    InputMap(pbr,"baseColorTexture","Base",direct.Color,0,channels.ColorSampler);
                    InputMap(pbr,"metallicRoughnessTexture","Pbr",direct.Finish,1,channels.SurfaceSampler);
                    surface["pbrMetallicRoughness"]=pbr;
                }
                InputMap(surface,"normalTexture","Normal",direct.Normal,2,channels.NormalSampler);
                if (graph.Cutoff>0) {surface["alphaMode"]="MASK";surface["alphaCutoff"]=graph.Cutoff;}
                channels.Author(surface,emission,occlusion);
                native?.Author(surface,pbr,graph.SpecularGlossiness,Original,Declare,channels.OcclusionSampler);
                surface["doubleSided"]=graph.SheetDoubleSided(i);
                if (profile.IsUnlit)
                {
                    if (graph.SpecularGlossiness) throw new InvalidDataException("Unlit and specular-glossiness shading cannot be combined.");
                    surface["extensions"]??=new JsonObject();
                    surface["extensions"]!["KHR_materials_unlit"]=new JsonObject();
                    Declare("KHR_materials_unlit",false);
                }
                materials.Add(surface);
                var binding=new JsonObject{["name"]=current.Name,["select"]=i,["id"]=current.Material};
                if (profile!=SurfaceProfile.Default) binding["surface"]=profile.ToRecipe();
                bindings.Add(binding);
            }
            var gltf=new JsonObject
            {
                ["asset"]=new JsonObject{["version"]="2.0",["generator"]="Cosmic Studio"},
                ["extras"]=new JsonObject{["graph"]=digest},
                ["materials"]=materials
            };
            if (images.Count>0) {gltf["images"]=images;gltf["textures"]=textures;}
            if (samplers.Count>0) gltf["samplers"]=samplers;
            if (channels.Red>1 || channels.Green>1 || channels.Blue>1) Declare("KHR_materials_emissive_strength",false);
            if (usedExtensions.Count>0) gltf["extensionsUsed"]=JsonSerializer.SerializeToNode(usedExtensions);
            if (requiredExtensions.Count>0) gltf["extensionsRequired"]=JsonSerializer.SerializeToNode(requiredExtensions);
            var exported=JsonSerializer.SerializeToUtf8Bytes(gltf,StudioProfile.Json);
            if (exported.Length>DocumentLimit) throw new InvalidDataException("Generated glTF exceeds 8 MiB.");
            BindMaterials(exported,bindings);
            Store(source,exported);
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
            return new SurfacePublication(new(graph,maps,new(source,digest)),publication,written,side,bakedOutputs);
        },job.Token),cancel,actor,game.Assets,estimated,true,revision,
            result=>$"{result.Document.Graph.Instances.Length} materials · {result.Resolution} · {result.Bytes:N0} bytes",parent:parent);
        s.Refresh();
        if (outcome.Library.Warning is {} warning) s.Report(warning,true);
        return outcome;
    }
}
