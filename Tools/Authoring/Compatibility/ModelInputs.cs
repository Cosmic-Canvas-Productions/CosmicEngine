using System.Buffers.Binary;
using System.Buffers.Text;
using System.Runtime.InteropServices;
using System.Text;
using System.Text.Json;
using System.Text.Json.Nodes;
using static Cosmic.Tools.Metadata;

namespace Cosmic.Tools;

// Shared metadata walk for project inspection, health reports and source
// transfer. Never follow unselected URIs, infer file types from suffixes,
// load a project assembly or convert a mesh just to list its inputs.
internal sealed class ModelInputs
{
    internal const int MaximumJson=96<<20,MaximumFiles=16384;
    // GLB chunk lengths and external binary offsets are unsigned 32-bit.
    // Only the JSON chunk is read into an array, under its own bound.
    private const int MaximumDocument=1<<30;
    internal const long MaximumSource=uint.MaxValue,MaximumTotal=8L<<30;
    private readonly Dictionary<string,JsonElement[]> tables=new(StringComparer.Ordinal);
    private readonly SortedSet<string> required=new(StringComparer.Ordinal);
    private readonly HashSet<int> accessors=[],views=[],images=[];
    private readonly HashSet<int> selectedMeshes=[];
    private int[]? slotOffsets;
    private readonly HashSet<string> requiredExtensions=new(StringComparer.Ordinal);
    // Priority matches textureCodecs in GltfReader.h. A required source
    // takes precedence over every optional alternative.
    private static readonly string[] TextureCodecs=["KHR_texture_basisu","MSFT_texture_dds","EXT_texture_webp"];
    private readonly JsonElement root;
    private readonly byte[] json;
    private readonly bool hasBinary;
    private readonly CancellationToken cancel;
    private byte[]? meshKeys,materialKeys;

    private ModelInputs(JsonElement model,byte[] json,bool hasBinary,CancellationToken cancel)
        =>(root,this.json,this.hasBinary,this.cancel)=(model,json,hasBinary,cancel);

    // JSON allows even an ASCII scheme to contain Unicode escapes. A
    // short prefix check avoids materializing a potentially 1 GiB string.
    private static bool Embedded(ReadOnlySpan<byte> raw)
    {
        foreach (byte value in "data:"u8)
        {
            if (raw.IsEmpty) return false;
            if (raw[0]==value) raw=raw[1..];
            else if (raw.Length>=6 && raw.StartsWith("\\u"u8) &&
                Utf8Parser.TryParse(raw.Slice(2,4),out ushort code,out int used,'X') && used==4 && code==value)
                raw=raw[6..];
            else return false;
        }
        return true;
    }

    // Match the native reader's UTF-8 byte count after JSON unescaping.
    // The JSON reader has already validated each escape's syntax.
    private static int DecodedBytes(ReadOnlySpan<byte> raw,CancellationToken cancel)
    {
        int length=raw.Length;
        while (true)
        {
            int slash=raw.IndexOf((byte)'\\');
            if (slash<0) return length;
            cancel.ThrowIfCancellationRequested();
            raw=raw[(slash+1)..];
            if (raw[0]!='u') { --length; raw=raw[1..]; continue; }
            Require(Utf8Parser.TryParse(raw.Slice(1,4),out ushort code,out int used,'X') &&
                used==4 && !char.IsLowSurrogate((char)code),"Invalid glTF URI escape");
            raw=raw[5..];
            if (char.IsHighSurrogate((char)code))
            {
                Require(raw.Length>=6 && raw.StartsWith("\\u"u8) &&
                    Utf8Parser.TryParse(raw.Slice(2,4),out ushort low,out used,'X') && used==4 &&
                    char.IsLowSurrogate((char)low),"Invalid glTF URI escape");
                length-=8;
                raw=raw[6..];
            }
            else length-=code<128 ? 5 : code<2048 ? 4 : 3;
        }
    }

    // A data URI is image or buffer storage. Count only the surrounding
    // JSON against the metadata budget before allocating the DOM.
    private static void CheckMetadata(ReadOnlySpan<byte> data,CancellationToken cancel)
    {
        if (data.Length<=MaximumJson) return;
        var reader=new Utf8JsonReader(data,new JsonReaderOptions {MaxDepth=96});
        long resources=0;
        bool table=false,uri=false;
        while (reader.Read())
        {
            cancel.ThrowIfCancellationRequested();
            if (reader.TokenType==JsonTokenType.PropertyName)
            {
                if (reader.CurrentDepth==1)
                    table=reader.ValueTextEquals("images"u8) || reader.ValueTextEquals("buffers"u8);
                uri=table && reader.CurrentDepth==3 && reader.ValueTextEquals("uri"u8);
            }
            else
            {
                if (uri && reader.TokenType==JsonTokenType.String && Embedded(reader.ValueSpan))
                    resources+=reader.ValueIsEscaped ? DecodedBytes(reader.ValueSpan,cancel) : reader.ValueSpan.Length;
                uri=false;
            }
            Require(reader.BytesConsumed-resources<=MaximumJson,"Invalid glTF metadata size");
        }
        Require(data.Length-resources<=MaximumJson,"Invalid glTF metadata size");
    }

    internal static string[] Dependencies(string file,JsonElement selection,CancellationToken cancel=default)
        =>ReadModel(file,scan=>scan.Selected(selection),cancel);

    private static T ReadModel<T>(string file,Func<ModelInputs,T> inspect,CancellationToken cancel)
    {
        cancel.ThrowIfCancellationRequested();
        using var input=Metadata.Read(file,MaximumSource);
        Span<byte> header=stackalloc byte[20];
        int size;
        bool glb=false;
        if (input.Length>=20)
        {
            input.ReadExactly(header);
            if (header[..4].SequenceEqual("glTF"u8))
            {
                glb=true;
                uint length=BinaryPrimitives.ReadUInt32LittleEndian(header[12..]);
                Require(BinaryPrimitives.ReadUInt32LittleEndian(header[4..])==2 &&
                    BinaryPrimitives.ReadUInt32LittleEndian(header[8..])==input.Length &&
                    header[16..].SequenceEqual("JSON"u8) && length>0 && length<=MaximumDocument &&
                    length%4==0 && length<=input.Length-header.Length,"Invalid binary glTF header");
                size=(int)length;
            }
            else
            {
                Require(input.Length<=MaximumDocument,"Invalid glTF JSON size");
                input.Position=0;
                size=(int)input.Length;
            }
        }
        else { input.Position=0; size=checked((int)input.Length); }
        Require(size>0 && size<=MaximumDocument,"Invalid glTF JSON size");
        var data=GC.AllocateUninitializedArray<byte>(size);
        input.ReadExactly(data);
        bool hasBinary=false,second=true;
        while (glb && input.Position!=input.Length)
        {
            cancel.ThrowIfCancellationRequested();
            Require(input.Length-input.Position>=8,"Truncated binary glTF chunk");
            input.ReadExactly(header[..8]);
            uint length=BinaryPrimitives.ReadUInt32LittleEndian(header);
            Require(length%4==0 && length<=input.Length-input.Position,"Invalid binary glTF chunk length");
            Require(!header[4..8].SequenceEqual("JSON"u8),"Duplicate glTF JSON chunk");
            if (header[4..8].SequenceEqual("BIN\0"u8))
            {
                Require(second,"Invalid glTF binary chunk position");
                hasBinary=length>0;
            }
            // Unknown chunks may contain opaque vendor data. The original
            // file is copied intact. Only BIN supplies the embedded buffer.
            input.Position+=length;
            second=false;
        }
        CheckMetadata(data,cancel);
        using var document=JsonDocument.Parse(data,new(){MaxDepth=96,AllowDuplicateProperties=false});
        var scan=new ModelInputs(document.RootElement,data,hasBinary,cancel);
        try { return inspect(scan); }
        catch (Exception e) when (e is IndexOutOfRangeException or KeyNotFoundException or
            InvalidOperationException or FormatException or OverflowException)
        {
            throw new InvalidDataException($"Invalid resource selection in {Path.GetFileName(file)}. {e.Message}",e);
        }
    }

    // Recover assignment keys from the corresponding source. In
    // particular, an old variant ordinal must be interpreted using the
    // accepted table, never an already reordered replacement.
    internal sealed class BindingUpgrade
    {
        internal readonly Dictionary<string,string?[]> Slots=new(StringComparer.Ordinal);
        internal readonly Dictionary<string,(string Stable,string Group,string Declaration)> Materials=new(StringComparer.Ordinal);
        internal void Apply(JsonNode item)
        {
            if (Slots.Count!=0)
                foreach (var mesh in item["meshes"]!.AsArray())
                    if (Slots.TryGetValue(mesh!["id"]!.GetValue<string>(),out var roles))
                        mesh["slotBindings"]=JsonSerializer.SerializeToNode(roles);
            if (Materials.Count!=0)
                foreach (var material in item["materials"]!.AsArray())
                    if (material!["binding"] is {} value && Materials.TryGetValue(value.GetValue<string>(),out var update))
                    {
                        material["binding"]=update.Stable;
                        material["bindingEvidence"]=new JsonArray(update.Group,update.Declaration);
                    }
        }
    }

    internal static bool NeedsUpgrade(JsonElement selection,out bool slots)
    {
        bool Missing(JsonElement mesh)
        {
            if (mesh.TryGetProperty("slotBindings",out _)) return false;
            var ids=new HashSet<string?>();
            return mesh.GetProperty("materials").EnumerateArray().Any(id=>!ids.Add(id.GetString()));
        }
        slots=selection.GetProperty("meshes").EnumerateArray().Any(Missing);
        return slots || selection.GetProperty("materials").EnumerateArray().Any(row=>row.TryGetProperty("binding",out _));
    }

    internal static BindingUpgrade Upgrade(string file,JsonElement selection,CancellationToken cancel)
        =>NeedsUpgrade(selection,out bool slots) ? ReadModel(file,scan=>scan.Upgrade(selection,slots),cancel) : new();

    // Incoming rows have just been discovered from this exact file.
    // Read their numeric positions before reconciling tied roles against
    // the accepted declarations. Explicit copy rules retain their names.
    internal static BindingUpgrade Incoming(string file,JsonElement selection,JsonElement accepted,CancellationToken cancel)
        =>NeedsUpgrade(selection,out bool slots)
            ? ReadModel(file,scan=>scan.Upgrade(selection,slots,accepted),cancel) : new();

    private BindingUpgrade Upgrade(JsonElement selection,bool slots,JsonElement? accepted=null)
    {
        var result=new BindingUpgrade();
        if (!root.TryGetProperty("extensions",out var ext) || !ext.TryGetProperty("KHR_materials_variants",out _))
            return result;
        var meshes=Table("meshes");
        if (slots)
        {
            slotOffsets=new int[meshes.Length+1];
            slotOffsets[0]=meshes.Length;
            for (int i=0;i<meshes.Length;i++)
                slotOffsets[i+1]=checked(slotOffsets[i]+meshes[i].GetProperty("primitives").GetArrayLength());
        }
        ResolveBindings(accepted ?? selection,true);
        int count=Table("materials").Length;
        var materials=new Dictionary<int,string>();
        foreach (var (index,row) in SelectedRows(selection,"materials",accepted.HasValue))
        {
            if (slots) materials[index]=row.GetProperty("id").GetString()!;
            // Only tied finish identities carry group and declaration
            // evidence. Leave all unrelated bindings intact.
            if (materialKeys![64*(index+4*count)]==0 || !row.TryGetProperty("binding",out var key)) continue;
            string Read(int table)=>Encoding.ASCII.GetString(materialKeys,64*(index+table*count),64);
            var stable=Read(1);
            var group=Read(4);
            var declaration=Read(5);
            if (key.GetString()!=stable || !row.TryGetProperty("bindingEvidence",out var proof) ||
                proof[0].GetString()!=group || proof[1].GetString()!=declaration)
                result.Materials[key.GetString()!]=(stable,group,declaration);
        }
        if (!slots) return result;
        string? implicitId=selection.GetProperty("materials").EnumerateArray()
            .FirstOrDefault(row=>row.GetProperty("select").ValueKind==JsonValueKind.Null) is {ValueKind:JsonValueKind.Object} missing
            ? missing.GetProperty("id").GetString() : null;
        foreach (var (index,row) in SelectedRows(selection,"meshes"))
        {
            string mesh=row.GetProperty("id").GetString()!;
            if (row.TryGetProperty("slotBindings",out _) || result.Slots.ContainsKey(mesh)) continue;
            var order=row.GetProperty("materials").EnumerateArray().Select(i=>i.GetString()!).ToArray();
            if (order.Distinct().Count()==order.Length) continue;
            var byMaterial=new Dictionary<string,Queue<string?>>(StringComparer.Ordinal);
            int next=slotOffsets![index];
            foreach (var part in meshes[index].GetProperty("primitives").EnumerateArray())
            {
                string? id=part.TryGetProperty("material",out var input) ? materials[ResourceIndex(input)] : implicitId;
                if (id==null) throw new InvalidDataException("An accepted primitive lost its material.");
                if (!byMaterial.TryGetValue(id,out var roles)) byMaterial[id]=roles=new();
                int start=checked(64*next++);
                roles.Enqueue(meshKeys![start]==0 ? null : Encoding.ASCII.GetString(meshKeys,start,64));
            }
            var keys=order.Select(id=>byMaterial[id].Dequeue()).ToArray();
            if (keys.Any(key=>key!=null)) result.Slots.Add(mesh,keys);
        }
        return result;
    }

    private JsonElement[] Table(string name)
    {
        if (tables.TryGetValue(name,out var rows)) return rows;
        if (!root.TryGetProperty(name,out var value)) return tables[name]=[];
        Require(value.ValueKind==JsonValueKind.Array && value.GetArrayLength()<=1_048_576,"Invalid glTF "+name);
        return tables[name]=value.EnumerateArray().ToArray();
    }

    // Numeric bindings use the same graph identities as the native cooker.
    // The metadata call accepts only JSON bytes and has no filesystem input.
    private unsafe void ResolveBindings(JsonElement selection,bool includeEvidence=false)
    {
        if (meshKeys!=null) return;
        meshKeys=new byte[checked(64*(slotOffsets?[^1] ?? Table("meshes").Length))];
        // The first four output tables contain current and legacy keys.
        // Tied selectors can request group and declaration hashes too.
        // Only selected prior pairs occupy the trailing input region.
        var prior=selection.GetProperty("materials").EnumerateArray()
            .Where(item=>item.TryGetProperty("bindingEvidence",out _)).ToArray();
        int tables=includeEvidence || prior.Length!=0 ? 6 : 4;
        int offset=checked(tables*64*Table("materials").Length);
        materialKeys=new byte[checked(offset+prior.Length*128)];
        foreach (var item in prior)
        {
            var evidence=item.GetProperty("bindingEvidence");
            Require(evidence.ValueKind==JsonValueKind.Array && evidence.GetArrayLength()==2 &&
                    item.TryGetProperty("binding",out _),"Invalid material binding evidence");
            foreach (var value in evidence.EnumerateArray())
            {
                string key=value.GetString() ?? "";
                Require(key.Length==64 && key.All(char.IsAsciiHexDigit),"Invalid material binding digest");
                offset+=Encoding.ASCII.GetBytes(key,materialKeys.AsSpan(offset,64));
            }
        }
        fixed (byte* bytes=json,meshes=meshKeys,materials=materialKeys)
            Native.Check(Native.cosmic_inspect_bindings(bytes,(uint)json.Length,meshes,(uint)meshKeys.Length,
                materials,(uint)materialKeys.Length));
    }

    private IEnumerable<(int Index,JsonElement Item)> SelectedRows(JsonElement selection,string table,bool discovered=false)
    {
        var rows=Table(table);
        Dictionary<string,int>? byName=null,byKey=null;
        Dictionary<int,List<int>>? aliases=null;
        foreach (var item in selection.GetProperty(table).EnumerateArray())
        {
            cancel.ThrowIfCancellationRequested();
            var select=item.GetProperty("select");
            if (select.ValueKind==JsonValueKind.Null && table=="materials") continue;
            bool keyed=item.TryGetProperty("binding",out var binding);
            if ((!keyed || discovered) && select.ValueKind==JsonValueKind.Number)
            {
                int index=select.GetInt32();
                Require((uint)index<(uint)rows.Length,"Invalid "+table+" selector");
                yield return (index,item);
                continue;
            }
            var matches=keyed ? byKey : byName;
            if (matches==null)
            {
                matches=new(StringComparer.Ordinal);
                if (keyed) { ResolveBindings(selection); byKey=matches; }
                else byName=matches;
                var keys=table=="meshes" ? meshKeys : materialKeys;
                for (int i=0;i<rows.Length;i++)
                {
                    var name=keyed ? Encoding.ASCII.GetString(keys!,64*i,64)
                        : rows[i].TryGetProperty("name",out var label) ? label.GetString() : null;
                    if (string.IsNullOrEmpty(name) || matches.TryAdd(name,i)) continue;
                    int first=matches[name];
                    // A shared native mesh binding can have several placements
                    // with different instance buffers. Bare selectors retain
                    // their original positional or unique-name semantics.
                    if (!keyed || table!="meshes" || first<0 || !JsonElement.DeepEquals(rows[first],rows[i]))
                    {
                        matches[name]=-1;
                        continue;
                    }
                    aliases??=[];
                    if (!aliases.TryGetValue(first,out var group)) aliases[first]=group=[];
                    group.Add(i);
                }
                if (keyed && table=="materials")
                    for (int i=0;i<rows.Length;i++) for (int alias=1;alias<=3;alias++)
                    {
                        int offset=64*(i+alias*rows.Length);
                        if (keys![offset]==0) continue;
                        var name=Encoding.ASCII.GetString(keys,offset,64);
                        if (!matches.TryAdd(name,i) && matches[name]!=i) matches[name]=-1;
                    }
            }
            string? key=(keyed ? binding : select).GetString();
            if (key==null || !matches.TryGetValue(key,out var resolved) || resolved<0)
                throw new InvalidDataException($"Missing or ambiguous glTF {table} selector {key}");
            yield return (resolved,item);
            if (keyed && aliases!=null && aliases.TryGetValue(resolved,out var members))
                foreach (var member in members) yield return (member,item);
        }
    }

    private void Uri(JsonElement resource)
    {
        if (!resource.TryGetProperty("uri",out var path)) return;
        Require(path.ValueKind==JsonValueKind.String,"Missing glTF URI");
        var raw=JsonMarshal.GetRawUtf8Value(path)[1..^1];
        if (Embedded(raw)) return;
        Require(raw.Length<=6*6144,"Invalid glTF source path");
        string uri=path.GetString()!;
        Require(Encoding.UTF8.GetByteCount(uri)<=6144,"Invalid glTF source path");
        string relative=ProjectInspection.LocalUri(uri);
        Require(Encoding.UTF8.GetByteCount(relative)<=2048 && !relative.Contains('\\') &&
            !relative.Contains(':') && relative.Split('/').All(LocalName),"Invalid glTF source path");
        required.Add(relative);
        Require(required.Count<MaximumFiles,"Too many model dependencies");
    }

    // glTF uses integer-valued JSON numbers. Match GltfJson::natural,
    // including indices written with a decimal point or exponent by a DCC.
    // Recipe selectors above retain their own stricter integer syntax.
    private static int ResourceIndex(JsonElement value)
    {
        if (value.TryGetInt32(out int index) && index>=0 && index<int.MaxValue) return index;
        double number=value.GetDouble();
        Require(number>=0 && number<int.MaxValue && Math.Truncate(number)==number,
            "Invalid glTF resource index");
        return (int)number;
    }

    private void View(JsonElement value)
    {
        if (!value.TryGetProperty("bufferView",out var field)) return;
        int view=ResourceIndex(field);
        if (!views.Add(view)) return;
        var descriptor=Table("bufferViews")[view];
        var buffers=Table("buffers");
        int index=ResourceIndex(descriptor.GetProperty("buffer"));
        if (descriptor.TryGetProperty("extensions",out var extensions))
        {
            foreach (var codec in extensions.EnumerateObject())
            {
                if (codec.Name is not ("KHR_meshopt_compression" or "EXT_meshopt_compression")) continue;
                bool ordinary=buffers[index].TryGetProperty("uri",out _) || index==0 && hasBinary;
                if (!ordinary || requiredExtensions.Contains(codec.Name))
                    index=ResourceIndex(codec.Value.GetProperty("buffer"));
                break;
            }
        }
        Uri(buffers[index]);
    }

    private void Accessor(JsonElement index)
    {
        int id=ResourceIndex(index);
        if (!accessors.Add(id)) return;
        var accessor=Table("accessors")[id];
        View(accessor);
        if (!accessor.TryGetProperty("sparse",out var sparse)) return;
        View(sparse.GetProperty("indices"));
        View(sparse.GetProperty("values"));
    }

    private void Image(int id)
    {
        if (!images.Add(id)) return;
        var image=Table("images")[id];
        if (image.TryGetProperty("bufferView",out _)) View(image);
        else Uri(image);
    }

    private void Material(int index,JsonElement item)
    {
        var material=Table("materials")[index];
        // Match the native material walk and never open unselected fallback images.
        void Texture(JsonElement container,string name)
        {
            if (!container.TryGetProperty(name,out var info)) return;
            TextureInfo(info);
        }
        void TextureInfo(JsonElement info)
        {
            var texture=Table("textures")[ResourceIndex(info.GetProperty("index"))];
            // Match GltfJson. A supporting client selects the extension
            // source without opening an unrelated fallback URI.
            if (texture.TryGetProperty("extensions",out var codecs))
            {
                bool selected=false;
                foreach (string name in TextureCodecs)
                {
                    if (!codecs.TryGetProperty(name,out var image)) continue;
                    if (requiredExtensions.Contains(name)) { texture=image; break; }
                    if (!selected) texture=image;
                    selected=true;
                }
            }
            Image(ResourceIndex(texture.GetProperty("source")));
        }
        bool extensions=material.TryGetProperty("extensions",out var ext);
        bool unlit=extensions && ext.TryGetProperty("KHR_materials_unlit",out _) ||
            item.TryGetProperty("surface",out var surface) && surface.GetProperty("model").GetString()=="unlit";
        if (extensions && ext.TryGetProperty("KHR_materials_pbrSpecularGlossiness",out var spec))
        {
            Texture(spec,"diffuseTexture");
            Texture(spec,"specularGlossinessTexture");
        }
        else if (material.TryGetProperty("pbrMetallicRoughness",out var pbr))
        {
            Texture(pbr,"baseColorTexture");
            if (!unlit) Texture(pbr,"metallicRoughnessTexture");
        }
        if (!unlit) Texture(material,"normalTexture");
        if (extensions && ext.TryGetProperty("COSMIC_material_maps",out var maps))
        {
            if (!unlit)
            {
                Texture(maps,"roughnessTexture");
                Texture(maps,"metallicTexture");
            }
            if (maps.TryGetProperty("expressions",out var expressions))
                foreach (var group in expressions.EnumerateObject())
                {
                    if (unlit && group.Name is not ("baseColorTexture" or "opacityTexture")) continue;
                    foreach (var step in group.Value.EnumerateArray())
                        if (step.TryGetProperty("index",out _)) TextureInfo(step);
                }
            Texture(maps,"opacityTexture");
            if (!unlit)
            {
                Texture(maps,"heightTexture");
                Texture(maps,"shininessTexture");
            }
        }
        if (!unlit)
        {
            if (extensions && ext.TryGetProperty("KHR_materials_clearcoat",out var coat))
            {
                Texture(coat,"clearcoatTexture");
                Texture(coat,"clearcoatRoughnessTexture");
                Texture(coat,"clearcoatNormalTexture");
            }
            if (extensions && ext.TryGetProperty("KHR_materials_transmission",out var transmission))
                Texture(transmission,"transmissionTexture");
            if (extensions)
            {
                void Maps(string extension,params string[] fields)
                {
                    if (ext.TryGetProperty(extension,out var layer))
                        foreach (var field in fields) Texture(layer,field);
                }
                Maps("KHR_materials_specular","specularTexture","specularColorTexture");
                Maps("KHR_materials_volume","thicknessTexture");
                Maps("KHR_materials_sheen","sheenColorTexture","sheenRoughnessTexture");
                Maps("KHR_materials_anisotropy","anisotropyTexture");
                Maps("KHR_materials_iridescence","iridescenceTexture","iridescenceThicknessTexture");
                Maps("KHR_materials_retroreflection","retroreflectionTexture");
                Maps("KHR_materials_scatter","scatterStrengthTexture","multiscatterColorTexture");
                Maps("KHR_materials_diffuse_transmission","diffuseTransmissionTexture","diffuseTransmissionColorTexture");
            }
            // Zero-strength maps are editable after import.
            Texture(material,"emissiveTexture");
            Texture(material,"occlusionTexture");
        }
    }

    private void ActiveNodes(JsonElement selection)
    {
        var nodes=Table("nodes");
        bool environment=selection.TryGetProperty("imageLight",out _);
        bool animated=selection.TryGetProperty("character",out var actor);
        if (!environment && !animated && !nodes.Any(n=>n.TryGetProperty("extensions",out var ext) &&
            ext.TryGetProperty("EXT_mesh_gpu_instancing",out _))) return;
        var scenes=Table("scenes");
        var toVisit=new Stack<int>();
        if (scenes.Length==0)
            for (int i=0;i<nodes.Length;++i) toVisit.Push(i);
        else
        {
            int chosen=selection.TryGetProperty("model",out var model) && model.TryGetProperty("scene",out var id) ||
                selection.TryGetProperty("selectionScene",out id) || root.TryGetProperty("scene",out id) ? ResourceIndex(id) : 0;
            if (environment)
            {
                const string extension="EXT_lights_image_based";
                var light=scenes[chosen].GetProperty("extensions").GetProperty(extension);
                var sources=root.GetProperty("extensions").GetProperty(extension).GetProperty("lights");
                var selected=sources[ResourceIndex(light.GetProperty("light"))];
                foreach (var level in selected.GetProperty("specularImages").EnumerateArray())
                    foreach (var face in level.EnumerateArray()) Image(ResourceIndex(face));
            }
            if (scenes[chosen].TryGetProperty("nodes",out var roots))
                foreach (var node in roots.EnumerateArray()) toVisit.Push(ResourceIndex(node));
        }
        var seen=new HashSet<int>();
        int[] parents=animated ? new int[nodes.Length] : [];
        while (toVisit.TryPop(out int index))
        {
            cancel.ThrowIfCancellationRequested();
            if (!seen.Add(index)) continue;
            var node=nodes[index];
            if (node.TryGetProperty("children",out var children))
                foreach (var child in children.EnumerateArray())
                {
                    int next=ResourceIndex(child);
                    if (animated) parents[next]=index+1;
                    toVisit.Push(next);
                }
            if (!node.TryGetProperty("mesh",out var mesh)) continue;
            int selected=ResourceIndex(mesh);
            if (!selectedMeshes.Contains(selected)) continue;
            if (!node.TryGetProperty("extensions",out var ext) ||
                !ext.TryGetProperty("EXT_mesh_gpu_instancing",out var inst)) continue;
            foreach (var field in inst.GetProperty("attributes").EnumerateObject())
                if (field.Name is "TRANSLATION" or "ROTATION" or "SCALE" || field.Name.StartsWith('_'))
                    Accessor(field.Value);
        }
        if (animated) MotionInputs(actor,nodes,seen,parents);
    }

    // A channel is an input only if it can affect the selected model.
    // Use the same scene roots, selected parts, joint ancestry and shared
    // component definitions as the native character reader. In particular
    // a camera or light can own an entire clip without any geometry.
    private void MotionInputs(JsonElement actor,JsonElement[] nodes,HashSet<int> active,int[] parents)
    {
        bool scenery=actor.GetProperty("scenery").GetBoolean();
        int explicitNode=actor.TryGetProperty("node",out var nodeId) ? ResourceIndex(nodeId) : -1;
        HashSet<int> parts=[],rig=[],skins=[],skinnedMeshes=[];
        void Include(int node)
        {
            Require(active.Contains(node),"Joint outside the selected glTF scene");
            while (node>=0 && rig.Add(node)) node=parents[node]-1;
        }
        foreach (int i in active)
        {
            cancel.ThrowIfCancellationRequested();
            var node=nodes[i];
            if (scenery && (node.TryGetProperty("camera",out _) ||
                node.TryGetProperty("extensions",out var ext) && ext.TryGetProperty("KHR_lights_punctual",out _)))
                Include(i);
            if ((explicitNode>=0 && explicitNode!=i) || !node.TryGetProperty("mesh",out var mesh) ||
                !node.TryGetProperty("skin",out var skin)) continue;
            int id=ResourceIndex(mesh);
            if (!selectedMeshes.Contains(id)) continue;
            parts.Add(i);
            Include(i);
            skins.Add(ResourceIndex(skin));
            skinnedMeshes.Add(id);
        }

        // Without scenery only rigid descendants owned by a selected
        // skin are attachments. Two independent skeletons can share a
        // scene pivot. Only their joints, not that pivot, imply ownership.
        var owned=new HashSet<int>(parts);
        Dictionary<int,int> palettes=[],jointOwners=[],anchors=[];
        int Palette(int id)
        {
            while (palettes[id]!=id)
            {
                palettes[id]=palettes[palettes[id]];
                id=palettes[id];
            }
            return id;
        }
        foreach (int id in skins)
        {
            cancel.ThrowIfCancellationRequested();
            var skin=Table("skins")[id];
            if (skin.TryGetProperty("inverseBindMatrices",out var inverse)) Accessor(inverse);
            ExtensionView(skin,"COSMIC_dual_quaternion");
            ExtensionView(skin,"COSMIC_associate_skin");
            palettes[id]=id;
            foreach (var item in skin.GetProperty("joints").EnumerateArray())
            {
                int joint=ResourceIndex(item);
                Include(joint);
                if (scenery) continue;
                owned.Add(joint);
                if (!jointOwners.TryAdd(joint,id)) palettes[Palette(id)]=Palette(jointOwners[joint]);
            }
        }
        if (!scenery && skins.Count!=0)
        {
            foreach (int id in skins)
            {
                if (!Table("skins")[id].TryGetProperty("skeleton",out var skeleton)) continue;
                int pivot=ResourceIndex(skeleton),group=Palette(id);
                if (!anchors.TryAdd(pivot,group) && anchors[pivot]!=group) anchors[pivot]=-1;
            }
            foreach (var (pivot,group) in anchors)
                if (group>=0 && active.Contains(pivot)) owned.Add(pivot);
            var pending=new Stack<int>(owned);
            while (pending.TryPop(out int owner))
            {
                cancel.ThrowIfCancellationRequested();
                if (!nodes[owner].TryGetProperty("children",out var children)) continue;
                foreach (var child in children.EnumerateArray())
                {
                    int index=ResourceIndex(child);
                    if (owned.Add(index)) pending.Push(index);
                }
            }
        }
        foreach (int i in active)
        {
            var node=nodes[i];
            if (node.TryGetProperty("skin",out _) || !node.TryGetProperty("mesh",out var mesh) ||
                !selectedMeshes.Contains(ResourceIndex(mesh))) continue;
            if (skins.Count==0 ? explicitNode>=0 && explicitNode!=i : !scenery && !owned.Contains(i)) continue;
            parts.Add(i);
            Include(i);
        }

        bool precise=false;
        foreach (int mesh in skinnedMeshes)
            foreach (var primitive in Table("meshes")[mesh].GetProperty("primitives").EnumerateArray())
            {
                precise|=ExtensionView(primitive,"COSMIC_dual_quaternion");
                precise|=ExtensionView(primitive,"COSMIC_ordered_skin");
            }
        HashSet<int> cameras=[],lights=[],materials=[],meshes=[];
        foreach (int i in rig)
        {
            cancel.ThrowIfCancellationRequested();
            var node=nodes[i];
            if (precise) ExtensionView(node,"COSMIC_dual_quaternion");
            if (node.TryGetProperty("camera",out var camera)) cameras.Add(ResourceIndex(camera));
            if (node.TryGetProperty("extensions",out var ext) && ext.TryGetProperty("KHR_lights_punctual",out var light))
                lights.Add(ResourceIndex(light.GetProperty("light")));
            if (!node.TryGetProperty("mesh",out var mesh)) continue;
            int id=ResourceIndex(mesh);
            if (!meshes.Add(id)) continue;
            foreach (var primitive in Table("meshes")[id].GetProperty("primitives").EnumerateArray())
            {
                if (primitive.TryGetProperty("material",out var material)) materials.Add(ResourceIndex(material));
                if (!primitive.TryGetProperty("extensions",out var extensions) ||
                    !extensions.TryGetProperty("KHR_materials_variants",out var variants)) continue;
                foreach (var mapping in variants.GetProperty("mappings").EnumerateArray())
                    materials.Add(ResourceIndex(mapping.GetProperty("material")));
            }
        }

        bool SelectedTarget(JsonElement target)
        {
            string? path=target.GetProperty("path").GetString();
            if (target.TryGetProperty("node",out var node))
                return (path=="weights" ? parts : rig).Contains(ResourceIndex(node));
            if (path!="pointer") return false;
            var pointer=target.GetProperty("extensions").GetProperty("KHR_animation_pointer")
                .GetProperty("pointer").GetString().AsSpan();
            static bool Matches(ReadOnlySpan<char> address,string prefix,HashSet<int> indices,
                                HashSet<int>? weights=null)
            {
                if (!address.StartsWith(prefix,StringComparison.Ordinal)) return false;
                var member=address[prefix.Length..];
                int end=member.IndexOf('/');
                if (end<=0 || (end>1 && member[0]=='0') || !int.TryParse(member[..end],
                    System.Globalization.NumberStyles.None,System.Globalization.CultureInfo.InvariantCulture,
                    out int index)) return false;
                var property=member[(end+1)..];
                if (weights!=null && (property.SequenceEqual("weights") ||
                    property.StartsWith("weights/",StringComparison.Ordinal))) indices=weights;
                return indices.Contains(index);
            }
            return Matches(pointer,"/nodes/",rig,parts) || Matches(pointer,"/cameras/",cameras) ||
                   Matches(pointer,"/materials/",materials) ||
                   Matches(pointer,"/extensions/KHR_lights_punctual/lights/",lights);
        }
        foreach (var clip in Table("animations"))
        {
            var samplers=clip.GetProperty("samplers").EnumerateArray().ToArray();
            foreach (var channel in clip.GetProperty("channels").EnumerateArray())
            {
                cancel.ThrowIfCancellationRequested();
                if (!SelectedTarget(channel.GetProperty("target"))) continue;
                var sampler=samplers[ResourceIndex(channel.GetProperty("sampler"))];
                Accessor(sampler.GetProperty("input"));
                Accessor(sampler.GetProperty("output"));
                ExtensionView(channel,"COSMIC_morph_curves");
                ExtensionView(channel,"COSMIC_transform_curves");
                ExtensionView(channel,"COSMIC_parameter_curves");
            }
        }
    }

    private bool ExtensionView(JsonElement item,string name)
    {
        if (!item.TryGetProperty("extensions",out var extensions) || !extensions.TryGetProperty(name,out var payload))
            return false;
        View(payload);
        return true;
    }

    // Keep this choice in step with Gltf::compressed. A complete optional
    // fallback can live in a different file from the compressed stream.
    private bool Draco(JsonElement part,JsonElement attributes,out JsonElement encoded)
    {
        encoded=default;
        if (!part.TryGetProperty("extensions",out var extensions) ||
            !extensions.TryGetProperty("KHR_draco_mesh_compression",out var codec)) return false;
        var fields=codec.GetProperty("attributes");
        bool Stored(JsonElement index)
        {
            var entry=Table("accessors")[ResourceIndex(index)];
            return entry.TryGetProperty("bufferView",out _) || entry.TryGetProperty("sparse",out _);
        }
        if (!requiredExtensions.Contains("KHR_draco_mesh_compression") &&
            (!part.TryGetProperty("indices",out var indices) || Stored(indices)) &&
            fields.EnumerateObject().All(field=>Stored(attributes.GetProperty(field.Name)))) return false;
        View(codec);
        encoded=fields;
        return true;
    }

    private void Primitive(JsonElement part)
    {
        var attributes=part.GetProperty("attributes");
        bool compressed=Draco(part,attributes,out var encoded);
        if (!compressed && part.TryGetProperty("indices",out var indices)) Accessor(indices);
        Require(attributes.TryGetProperty("POSITION",out _),"Missing glTF position attribute");
        // The native reader retains every selected vertex stream. This
        // includes UVs used only by alternative finishes, secondary colors
        // and custom fields. Draco owns just its declared base attributes.
        foreach (var attribute in attributes.EnumerateObject())
            if (!compressed || !encoded.TryGetProperty(attribute.Name,out _)) Accessor(attribute.Value);
        if (!part.TryGetProperty("targets",out var targets)) return;
        // A dormant morph can be animated or edited after import.
        foreach (var target in targets.EnumerateArray())
        {
            cancel.ThrowIfCancellationRequested();
            foreach (var attribute in target.EnumerateObject()) Accessor(attribute.Value);
        }
    }

    private string[] Selected(JsonElement selection)
    {
        if (root.TryGetProperty("extensionsRequired",out var requiredList))
            foreach (var item in requiredList.EnumerateArray())
                requiredExtensions.Add(item.GetString() ?? throw new InvalidDataException("Null glTF extension"));
        foreach (var (id,item) in SelectedRows(selection,"materials")) Material(id,item);
        foreach (var (id,_) in SelectedRows(selection,"meshes")) selectedMeshes.Add(id);
        ActiveNodes(selection);
        foreach (var id in selectedMeshes)
        {
            var mesh=Table("meshes")[id];
            ExtensionView(mesh,"COSMIC_morph_normals");
            foreach (var part in mesh.GetProperty("primitives").EnumerateArray())
            {
                cancel.ThrowIfCancellationRequested();
                Primitive(part);
            }
        }
        return required.ToArray();
    }
}
