using System.Globalization;
using System.Numerics;
using System.Text.Json;
using System.Text.Json.Serialization;

namespace Cosmic.Studio;

[JsonConverter(typeof(JsonStringEnumConverter<SurfaceOp>))]
internal enum SurfaceOp { Color,Number,Checker,Multiply,Add,Blend,Invert,Texture,Channel,Gradient,Output }
internal sealed record SurfaceNode(int Id,SurfaceOp Op,string Label,int X,int Y,int[] Inputs,
    float Value=1,string Tint="#ffffff",string? Map=null,bool Linear=false)
{
    internal static string[] Ports(SurfaceOp op,SurfaceModel model=SurfaceModel.Solid,bool specularGlossiness=false)=>op switch
    {
        SurfaceOp.Output when specularGlossiness=>["Diffuse","Glossiness","Specular RGB","Normal"],
        SurfaceOp.Output when model==SurfaceModel.Foliage=>["Base color","Roughness","Thickness","Normal"],
        SurfaceOp.Output when model==SurfaceModel.Textile=>["Base color","Roughness","Metal thread","Normal"],
        SurfaceOp.Output=>["Base color","Roughness","Metallic","Normal"],
        SurfaceOp.Checker or SurfaceOp.Multiply or SurfaceOp.Add=>["A","B"],
        SurfaceOp.Blend=>["A","B","Mask"],
        SurfaceOp.Channel or SurfaceOp.Invert=>["Source"],
        _=>[]
    };
    internal static SurfaceNode New(int id,SurfaceOp op,int x,int y)=>new(id,op,op.ToString(),x,y,new int[Ports(op).Length],
        op switch { SurfaceOp.Checker=>6,SurfaceOp.Number=>.5f,SurfaceOp.Channel or SurfaceOp.Gradient=>0,_=>1 });
    internal Vector4 Constant()
    {
        if (Op!=SurfaceOp.Color) return new(Value);
        if (Tint is not {Length:7 or 9} || Tint[0]!='#' ||
            !uint.TryParse(Tint.AsSpan(1),NumberStyles.AllowHexSpecifier,CultureInfo.InvariantCulture,out var color))
            throw new InvalidDataException($"#{Id} needs #RRGGBB or #RRGGBBAA.");
        if (Tint.Length==7) color=color<<8|255;
        return new(GraphMap.Linear((byte)(color>>24)),GraphMap.Linear((byte)(color>>16)),
            GraphMap.Linear((byte)(color>>8)),(byte)color/255f);
    }
    internal SurfaceNode Connect(int index,int source)
    {
        if ((uint)index>=Inputs.Length) throw new ArgumentOutOfRangeException(nameof(index));
        var inputs=Inputs.ToArray();
        inputs[index]=source;
        return this with {Inputs=inputs};
    }
}
internal sealed record SurfaceOverride(int Node,float Value,string Tint,
    [property:JsonIgnore(Condition=JsonIgnoreCondition.WhenWritingNull)] string? Map=null);
internal sealed record SurfaceInstance(string Name,string Material,SurfaceOverride[] Overrides,
    [property:JsonIgnore(Condition=JsonIgnoreCondition.WhenWritingNull)] SurfaceProfile? Surface=null);
internal sealed record SurfaceGraph(int Version,Guid Id,SurfaceNode[] Nodes,SurfaceInstance[] Instances,float Cutoff=0,
    [property:JsonIgnore(Condition=JsonIgnoreCondition.WhenWritingNull)] GraphChannels? Channels=null)
{
    internal const int MaximumNodes=256, MaximumTextures=64, MaximumInstances=(1<<(24-9))-1; // One-based source above the sampler bits.
    internal static readonly JsonSerializerOptions Format=new(JsonSerializerDefaults.Web)
    {
        WriteIndented=true,AllowDuplicateProperties=false,MaxDepth=12,UnmappedMemberHandling=JsonUnmappedMemberHandling.Disallow,
        RespectRequiredConstructorParameters=true,RespectNullableAnnotations=true
    };
    internal static SurfaceGraph New(string name)=>new(1,Guid.NewGuid(),[
        new(1,SurfaceOp.Color,"Glaze",28,38,[],Tint:"#1c9389"),
        new(2,SurfaceOp.Color,"Inlay",28,152,[],Tint:"#ecba65"),
        new(3,SurfaceOp.Checker,"Pattern",225,76,[1,2],6),
        new(4,SurfaceOp.Number,"Roughness",225,226,[],.34f),
        new(5,SurfaceOp.Number,"Metallic",225,336,[],.68f),
        new(6,SurfaceOp.Output,"Surface",436,102,[3,4,5,0])
    ],[new(name,"0",[])]);
    internal static string Name(string value)
    {
        if (string.IsNullOrWhiteSpace(value) || value.Length>80 || value.Trim()!=value || value.Any(char.IsControl))
            throw new InvalidDataException("Choose a name of 1–80 characters without leading or trailing space.");
        return value;
    }
    internal SurfaceProfile Profile(int instance)=>Instances[instance].Surface ?? Instances[0].Surface ?? SurfaceProfile.Default;
    internal bool SpecularGlossiness=>Channels?.SpecularGlossiness==true;
    internal SourceMaterial? Native=>Channels?.Native;
    // A nonzero thickness turns a solid into a volume boundary. Keep
    // the authored sheet preference available if thickness returns to zero.
    internal bool SolidVolume=>Native?.Optics is {Surface.Z:>0};
    internal bool SheetDoubleSided(int instance)=>Profile(instance).Model switch
    {
        SurfaceModel.UnlitFront=>false,
        SurfaceModel.Solid=>Channels?.FrontOnly!=true,
        _=>true
    };
    internal bool DoubleSided(int instance)=>SheetDoubleSided(instance) &&
        !(SolidVolume && Profile(instance).Model==SurfaceModel.Solid);
    internal SurfaceGraph WithFrontOnly(bool frontOnly)=>this with
    {
        Version=Math.Max(2,Version),
        Channels=(Channels ?? new GraphChannels(default,null)) with {FrontOnly=frontOnly}
    };
    internal SurfaceGraph WithOpticalMap(int index,SourceTexture? binding)
    {
        if (Native?.Optics is not {} optics || (uint)index>=OpticalMaps.Count || !optics.Has(SourceOptics.Input(index,optics.Mask).Layer))
            throw new InvalidOperationException("Choose a texture on an authored physical layer.");
        var updated=optics with {Maps=optics.Maps.Replace(index,binding)};
        var adjustments=binding==null ? Native.Adjustments?.Without(14+index) : Native.Adjustments;
        var expressions=binding==null ? Native.Expressions?.Without(14+index) : Native.Expressions;
        return this with {Version=expressions==null ? 5 : 6,Channels=Channels! with
            {Native=Native with {Optics=updated,Adjustments=adjustments,Expressions=expressions}}};
    }
    internal string[] Ports(SurfaceOp op,int instance)=>SurfaceNode.Ports(op,Profile(instance).Model,SpecularGlossiness);
    internal void CheckWorkflow(SurfaceGraph previous)
    {
        if (previous.SpecularGlossiness!=SpecularGlossiness || previous.Channels!=null && Channels==null ||
            previous.Native!=null && Native==null ||
            previous.Native?.Optics is {} before && ((Native?.Optics?.Mask ?? 0)&before.Mask)!=before.Mask)
            throw new InvalidDataException("Keep the original material workflow and channel settings when editing this graph.");
    }
    internal SurfaceGraph WithProfile(int instance,SurfaceProfile? value)
    {
        if (instance==0 && value==SurfaceProfile.Default) value=null;
        return Replace(instance,Instances[instance] with {Surface=value});
    }
    internal SurfaceGraph Rename(string name,int instance)=>Replace(instance,Instances[instance] with {Name=Name(name)});
    internal SurfaceGraph Replace(int index,SurfaceInstance instance)
    {
        var next=Instances.ToArray();
        next[index]=instance;
        return this with {Instances=next};
    }
    internal SurfaceGraph Change(SurfaceNode item)=>this with {Nodes=Nodes.Select(n=>n.Id==item.Id ? item : n).ToArray()};
    internal SurfaceNode Current(int id,int instance)
    {
        var node=Nodes.Single(x=>x.Id==id);
        var other=Instances[instance].Overrides.FirstOrDefault(x=>x.Node==id);
        return other==null ? node : node.Op==SurfaceOp.Texture ? node with {Map=other.Map} :
            node with {Value=other.Value,Tint=other.Tint};
    }
    internal SurfaceGraph Set(int instance,SurfaceNode item,bool reset=false)
    {
        if (instance==0) return Change(item);
        if (item.Op is not (SurfaceOp.Color or SurfaceOp.Number or SurfaceOp.Texture))
            throw new InvalidOperationException("Choose the base material to edit the graph.");
        var selected=Instances[instance];
        var values=selected.Overrides.Where(x=>x.Node!=item.Id).ToList();
        if (!reset) values.Add(new(item.Id,item.Value,item.Tint,item.Map));
        var updated=Replace(instance,selected with {Overrides=values.ToArray()});
        return item.Op==SurfaceOp.Texture ? updated with {Version=Math.Max(2,Version)} : updated;
    }
    internal SurfaceGraph AddInstance(string name)
    {
        if (Instances.Length>=MaximumInstances) throw new InvalidOperationException($"A library supports up to {MaximumInstances} materials.");
        if (Instances.Any(i=>i.Name.Equals(name,StringComparison.OrdinalIgnoreCase)))
            throw new InvalidOperationException("This material name is already in use.");
        return this with {Instances=[..Instances,new(Name(name),"0",[])]};
    }
    internal SurfaceGraph Remove(int id)
    {
        if (Nodes.Single(n=>n.Id==id).Op==SurfaceOp.Output) throw new InvalidOperationException("The graph needs an output.");
        return this with
        {
            Nodes=Nodes.Where(n=>n.Id!=id).Select(n=>n with {Inputs=n.Inputs.Select(x=>x==id ? 0 : x).ToArray()}).ToArray(),
            Instances=Instances.Select(i=>i with {Overrides=i.Overrides.Where(x=>x.Node!=id).ToArray()}).ToArray()
        };
    }
    internal SurfaceGraph Connect(int id,int port,int source)
    {
        var target=Nodes.Single(n=>n.Id==id);
        var next=Change(target.Connect(port,source));
        next.Order(true);
        return next;
    }
    internal SurfaceNode[] Order(bool editing=false)
    {
        if (Version is <1 or >6 || Version==1 && Channels!=null || (Version>=4)!=(Native!=null) ||
            (Version==6)!=(Native?.Expressions!=null) || Version<6 && (Version==5)!=(Native?.Optics!=null) ||
            Version<4 && (Version==3)!=SpecularGlossiness ||
            Id==Guid.Empty ||
            Nodes is not {Length:>=1 and <=MaximumNodes} ||
            Instances is not {Length:>=1 and <=MaximumInstances} || !float.IsFinite(Cutoff) || Cutoff < 0)
            throw new InvalidDataException("Invalid graph version, identity, node count, materials or alpha cutoff.");
        var index=new Dictionary<int,SurfaceNode>();
        foreach (var node in Nodes)
        {
            if (node==null || node.Id is <1 or >100000 || !index.TryAdd(node.Id,node) || !Enum.IsDefined(node.Op) ||
                node.Inputs==null || node.Inputs.Length!=SurfaceNode.Ports(node.Op).Length ||
                node.X is <0 or >8000 || node.Y is <0 or >8000 || node.Tint==null || node.Tint.Length>9 ||
                node.Op!=SurfaceOp.Texture && node.Map!=null)
                throw new InvalidDataException("Invalid material node, ports or layout.");
            Name(node.Label);
            CheckParameter(node);
        }
        static void CheckParameter(SurfaceNode node)
        {
            if (!float.IsFinite(node.Value) || node.Value<0 || node.Value>(node.Op==SurfaceOp.Gradient ? 360 : 128) ||
                node.Op==SurfaceOp.Number && node.Value>1 ||
                node.Op is SurfaceOp.Texture or SurfaceOp.Checker && node.Value<.125f ||
                node.Op==SurfaceOp.Channel && (node.Value>3 || (int)node.Value!=node.Value))
                throw new InvalidDataException($"#{node.Id} has a value outside its range.");
            _=node.Constant();
        }
        if (Nodes.Count(n=>n.Op==SurfaceOp.Output)!=1 || Nodes.Count(n=>n.Op==SurfaceOp.Texture)>MaximumTextures)
            throw new InvalidDataException($"Use one surface output and at most {MaximumTextures} texture reads.");
        var names=new HashSet<string>(StringComparer.OrdinalIgnoreCase);
        var assigned=new HashSet<ulong>();
        foreach (var item in Instances)
        {
            if (item==null || !names.Add(Name(item.Name)) || item.Overrides is not {Length:<=MaximumNodes} ||
                !ulong.TryParse(item.Material,NumberStyles.None,CultureInfo.InvariantCulture,out var id) ||
                id.ToString()!=item.Material || id!=0 && !assigned.Add(id))
                throw new InvalidDataException("Each material needs a unique name and asset ID.");
            item.Surface?.Validate(Cutoff);
            var profile=item.Surface ?? Instances[0].Surface ?? SurfaceProfile.Default;
            Channels?.Source.Validate(Cutoff,profile,Channels.Lighting,Native);
            Native?.Validate(profile,SpecularGlossiness,Channels!.Source);
            if (SpecularGlossiness && profile.IsUnlit)
                throw new InvalidDataException("A specular-glossiness graph requires a lit surface.");
            var keys=new HashSet<int>();
            foreach (var value in item.Overrides)
            {
                if (item==Instances[0] || value==null || !keys.Add(value.Node) ||
                    !index.TryGetValue(value.Node,out var node) ||
                    (node.Op==SurfaceOp.Texture ?
                        Version<2 || value.Map is not {Length:64} || !value.Map.All(char.IsAsciiHexDigitUpper) :
                        node.Op is not (SurfaceOp.Color or SurfaceOp.Number) || value.Map!=null) ||
                    value.Tint==null || value.Tint.Length>9)
                    throw new InvalidDataException("Invalid override. Only instances may override exposed values.");
                CheckParameter(node with {Value=value.Value,Tint=value.Tint});
            }
        }
        var visiting=new HashSet<int>();
        var done=new HashSet<int>();
        var order=new List<SurfaceNode>();
        void Visit(SurfaceNode node,bool used)
        {
            if (done.Contains(node.Id)) return;
            if (!visiting.Add(node.Id)) throw new InvalidDataException($"Cycle at #{node.Id} · {node.Label}.");
            for (int port=0;port<node.Inputs.Length;port++)
            {
                int source=node.Inputs[port];
                if (source==0)
                {
                    if (used && !editing && !(node.Op==SurfaceOp.Output && port==3))
                        throw new InvalidDataException($"Connect {node.Label} · {Ports(node.Op,0)[port]}.");
                    continue;
                }
                if (!index.TryGetValue(source,out var previous) || previous.Op==SurfaceOp.Output)
                    throw new InvalidDataException("Choose a valid source node.");
                Visit(previous,used);
            }
            if (node.Op==SurfaceOp.Texture && (!editing || node.Map!=null) &&
                (node.Map is not {Length:64} || !node.Map.All(char.IsAsciiHexDigitUpper)))
                throw new InvalidDataException($"Choose a PNG, JPEG, WebP, Basis KTX2 or DDS image for {node.Label}.");
            if (used) order.Add(node);
            done.Add(node.Id);
            visiting.Remove(node.Id);
        }
        Visit(Nodes.Single(n=>n.Op==SurfaceOp.Output),true);
        foreach (var node in Nodes) Visit(node,false);
        return order.ToArray();
    }
}
