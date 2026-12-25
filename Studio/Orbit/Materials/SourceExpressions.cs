using System.Runtime.InteropServices;
using System.Text.Json;
using System.Text.Json.Serialization;
using System.Text.Json.Nodes;

namespace Cosmic.Studio;

[StructLayout(LayoutKind.Sequential)]
internal readonly record struct SourceAffine(float Ux,float Uy,float UOffset,float Vx,float Vy,float VOffset)
{
    internal static readonly SourceAffine Identity=new(1,0,0,0,1,0);
    internal bool Finite=>float.IsFinite(Ux) && float.IsFinite(Uy) && float.IsFinite(UOffset) &&
        float.IsFinite(Vx) && float.IsFinite(Vy) && float.IsFinite(VOffset);
    internal JsonArray Author()=>new(Ux,Uy,UOffset,Vx,Vy,VOffset);
}

// Existing graphs assign IDs 24..26 to rotation, IOR and transmission
// filter. Their storage IDs stay fixed when the image table grows.
internal sealed class SourceStepTarget : JsonConverter<int>
{
    private const int OriginalImages=24, SpecialTargets=3;
    public override int Read(ref Utf8JsonReader reader,Type type,JsonSerializerOptions options)
    {
        int key=reader.GetInt32();
        if (key<OriginalImages) return key;
        if (key<OriginalImages+SpecialTargets) return SourceExpressions.Rotation+(key-OriginalImages);
        if (key<=SourceExpressions.Filter) return key-SpecialTargets;
        throw new JsonException("Unknown material texture target.");
    }
    public override void Write(Utf8JsonWriter writer,int value,JsonSerializerOptions options)
    {
        int key=value<OriginalImages ? value :
            value<SourceExpressions.Rotation ? value+SpecialTargets :
            OriginalImages+(value-SourceExpressions.Rotation);
        writer.WriteNumberValue(key);
    }
}

// Match TextureExpression.hpp. Image references remain content-addressed
// in the graph. The native image slots are local to the held source view.
internal readonly record struct SourceStep([property:JsonConverter(typeof(SourceStepTarget))] int Target,
    uint Op,SourceTexture? Image,float Opacity)
{
    internal const uint Sample=0,Primary=32,Isolated=64,Reverse=128;
    internal uint Blend=>Op&31;
    public SourceAffine? Affine {get;init;}
    internal const uint VertexFlag=1u<<24;
    [JsonIgnore(Condition=JsonIgnoreCondition.WhenWritingNull)]
    public ushort? VertexStream {get;init;}
}

[StructLayout(LayoutKind.Sequential)]
internal readonly record struct SourceRefraction(uint Mode,uint IorChannel,uint FilterChannel,
    float IorBias,float IorGain,float FilterBias,float FilterGain,float Red,float Green,float Blue)
{
    internal static readonly SourceRefraction Identity=new(0,0,0,0,1,0,1,1,1,1);
    internal bool Valid(bool index,bool filter)=>
        Mode<=3 && IorChannel<=4 && FilterChannel<=5 &&
        float.IsFinite(IorBias) && float.IsFinite(IorGain) &&
        float.IsFinite(FilterBias) && float.IsFinite(FilterGain) &&
        Red is >=0 and <=65504 && Green is >=0 and <=65504 && Blue is >=0 and <=65504 &&
        (index || IorChannel==0 && IorBias==0 && IorGain==1) &&
        (filter || FilterChannel==0 && FilterBias==0 && FilterGain==1) &&
        (Mode!=0 || !filter && Red==1 && Green==1 && Blue==1);

    internal JsonObject Author()
    {
        var control=new JsonObject {["mode"]=Mode};
        if (Mode!=0) control["filter"]=new JsonArray(Red,Green,Blue);
        if (FilterChannel!=0) control["filterChannel"]="rgbal"[(int)FilterChannel-1].ToString();
        if (IorChannel!=0) control["iorChannel"]="rgbal"[(int)IorChannel].ToString();
        if (IorBias!=0) control["iorBias"]=IorBias;
        if (IorGain!=1) control["iorGain"]=IorGain;
        if (FilterBias!=0) control["filterBias"]=FilterBias;
        if (FilterGain!=1) control["filterGain"]=FilterGain;
        return control;
    }
}

internal sealed record SourceExpressions(SourceStep[] Steps,uint RotationChannel,float RotationBias,
    float RotationGain,float RotationScale)
{
    internal const int MaximumSteps=4096,MaximumStack=12,Rotation=SourceAdjustments.Count,
                       Index=Rotation+1,Filter=Rotation+2;
    [JsonIgnore(Condition=JsonIgnoreCondition.WhenWritingNull)]
    public SourceRefraction? Refraction {get;init;}
    [JsonIgnore(Condition=JsonIgnoreCondition.WhenWritingDefault)]
    public bool BaseColorRGBOnly {get;init;}
    internal static string Name(int target)=>target switch
    {
        Rotation=>"anisotropyRotationTexture",
        Index=>"iorTexture",
        Filter=>"transmissionFilterTexture",
        _=>SourceAdjustments.Names[target]
    };
    internal bool Has(int target)=>Steps.Any(step=>step.Target==target);
    internal bool Rotated=>Has(Rotation);
    internal SourceExpressions WithRefraction(SourceRefraction control)=>
        this with {Refraction=control==SourceRefraction.Identity ? null : control};

    public bool Equals(SourceExpressions? other)=>other!=null && RotationChannel==other.RotationChannel &&
        RotationBias==other.RotationBias && RotationGain==other.RotationGain && RotationScale==other.RotationScale &&
        Refraction==other.Refraction && BaseColorRGBOnly==other.BaseColorRGBOnly &&
        Steps.AsSpan().SequenceEqual(other.Steps);
    public override int GetHashCode()
    {
        var hash=new HashCode();
        hash.Add(RotationChannel);
        hash.Add(RotationBias);
        hash.Add(RotationGain);
        hash.Add(RotationScale);
        hash.Add(Refraction);
        hash.Add(BaseColorRGBOnly);
        foreach (var step in Steps) hash.Add(step);
        return hash.ToHashCode();
    }
    internal SourceExpressions Replace(int index,SourceStep step)
    {
        SourceStep[] updated=[..Steps];
        updated[index]=step;
        return this with {Steps=updated};
    }
    internal SourceExpressions? Without(int target)
    {
        var updated=Steps.Where(x=>x.Target!=target).ToArray();
        var program=this with {Steps=updated};
        if (target==Rotation) program=program with {RotationChannel=0,RotationBias=0,RotationGain=1,RotationScale=1};
        if (Refraction is {} control)
        {
            if (target==Index) control=control with {IorChannel=0,IorBias=0,IorGain=1};
            if (target==Filter) control=control with {FilterChannel=0,FilterBias=0,FilterGain=1};
            program=program.WithRefraction(control);
        }
        return updated.Length==0 && program.Refraction==null && !program.BaseColorRGBOnly ? null : program;
    }

    private static bool Bound(SourceMaterial m,int input)=>input switch
    {
        <3=>(m.ConstantInputs&(1u<<input))==0,
        3=>m.Emission!=null,
        4=>m.Occlusion!=null,
        5=>m.Film.StrengthMap!=null,
        6=>m.Film.RoughnessMap!=null,
        7=>m.Film.NormalMap!=null,
        8=>m.Film.TransmissionMap!=null,
        <14=>m.Scalars[input-9]!=null,
        <Rotation=>m.Optics?.Maps[input-14]!=null,
        Rotation=>m.Optics?.Has(OpticalLayer.Anisotropy)==true,
        _=>input is Index or Filter
    };
    internal void Validate(SourceMaterial material,bool unlit)
    {
        if (Steps is not {Length:<=MaximumSteps} || Steps.Length==0 && Refraction==null && !BaseColorRGBOnly ||
            Refraction==SourceRefraction.Identity || unlit && Refraction!=null ||
            !(Refraction??SourceRefraction.Identity).Valid(Has(Index),Has(Filter)) || RotationChannel>4 ||
            !float.IsFinite(RotationBias) || !float.IsFinite(RotationGain) ||
            RotationScale is not (>=-65504 and <=65504) ||
            !Rotated && (RotationChannel!=0 || RotationBias!=0 || RotationGain!=1 || RotationScale!=1))
            throw new InvalidDataException("Invalid material texture operations, angle or refraction controls.");
        int last=-1;
        for (int i=0;i<Steps.Length;)
        {
            int target=Steps[i].Target;
            if (target<=last || target>Filter || unlit && target is not (0 or 11) || !Bound(material,target))
                throw new InvalidDataException("A material texture expression requires an active input.");
            int depth=0;
            bool primary=false,blended=false;
            while (i<Steps.Length && Steps[i].Target==target)
            {
                var item=Steps[i++];
                if (item.VertexStream!=null && (item.Op!=SourceStep.Sample || item.Image is not {Sampler:<256}))
                    throw new InvalidDataException("A direct mesh UV reference requires an independent image.");
                if (item.Affine is {} affine && (item.Op!=SourceStep.Sample || !affine.Finite ||
                    affine==SourceAffine.Identity))
                    throw new InvalidDataException("Invalid layer image coordinate transform.");
                if (item.Op is SourceStep.Sample or SourceStep.Primary)
                {
                    if (item.Opacity!=1 || ++depth>MaximumStack)
                        throw new InvalidDataException("Invalid texture expression sample depth.");
                    if (item.Op==SourceStep.Primary)
                    {
                        if (primary || target>=Rotation || item.Image!=null)
                            throw new InvalidDataException("Invalid primary texture input.");
                        primary=true;
                    }
                    else if (item.Image is not {} image || !SurfaceChannels.Sampler(image.Sampler,SourceMappings.Count))
                        throw new InvalidDataException("Invalid texture expression image or sampler.");
                }
                else
                {
                    bool isolated=(item.Op&SourceStep.Isolated)!=0,reverse=(item.Op&SourceStep.Reverse)!=0;
                    if ((item.Op&~(SourceStep.Isolated|SourceStep.Reverse)) is <1 or >31 ||
                        item.Image!=null || item.Opacity is not (>0 and <=1) || isolated && reverse || depth==0 ||
                        !isolated && --depth==0)
                        throw new InvalidDataException("Invalid texture blend, opacity or operands.");
                    blended=true;
                }
            }
            if (depth!=1 || target<Rotation && (!primary || !blended))
                throw new InvalidDataException("Incomplete material texture expression.");
            last=target;
        }
    }

    internal void Author(JsonObject maps,Func<string,string,uint,JsonObject> image)
    {
        var groups=new JsonObject();
        for (int i=0;i<Steps.Length;)
        {
            int target=Steps[i].Target;
            var group=new JsonArray();
            groups[Name(target)]=group;
            while (i<Steps.Length && Steps[i].Target==target)
            {
                var step=Steps[i++];
                if (step.Image is {} binding)
                {
                    uint sampling=binding.Sampler | (step.VertexStream!=null ? SourceStep.VertexFlag : 0u);
                    var item=image("Layer"+i,binding.Map,sampling);
                    if (step.VertexStream is {} vertex)
                    {
                        item["direct"]=true;
                        item["texCoord"]=(uint)vertex;
                    }
                    if (step.Affine is {} affine) item["affine"]=affine.Author();
                    group.Add(item);
                }
                else if (step.Op==SourceStep.Primary) group.Add(new JsonObject{["primary"]=true});
                else
                {
                    var item=new JsonObject{["blend"]=step.Blend,["opacity"]=step.Opacity};
                    if ((step.Op&SourceStep.Isolated)!=0) item["isolated"]=true;
                    if ((step.Op&SourceStep.Reverse)!=0) item["reverse"]=true;
                    group.Add(item);
                }
            }
        }
        if (groups.Count!=0) maps["expressions"]=groups;
        if (BaseColorRGBOnly) maps["baseColorRGBOnly"]=true;
        if (Refraction is {} control) maps["refraction"]=control.Author();
        if (Rotated)
            maps["rotation"]=new JsonObject{["channel"]="rgbal"[(int)RotationChannel].ToString(),
                ["bias"]=RotationBias,["gain"]=RotationGain,["scale"]=RotationScale};
    }
}

internal static unsafe partial class Host
{
    [StructLayout(LayoutKind.Sequential)]
    private struct MaterialStep
    {
        internal uint Target,Op,Sampler,Length,Owner;
        internal float Opacity;
        internal float Ux,Uy,UOffset,Vx,Vy,VOffset;
    }
    [LibraryImport(Library)]
    private static partial int cosmic_studio_material_program_v2(nint view,ulong id,MaterialStep* steps,uint count,uint stepSize);

    private static SourceExpressions? ReadExpressions(nint view,ulong id,in MaterialSource source,GraphInputs inputs,
        GraphMap?[] images,CancellationToken cancel)
    {
        bool independent=(source.Flags&16u)!=0;
        if (source.StepCount==0 && source.Refraction==SourceRefraction.Identity && !independent) return null;
        if (source.StepCount>SourceExpressions.MaximumSteps)
            throw new InvalidDataException("Invalid texture expression length.");
        var metadata=new MaterialStep[source.StepCount];
        if (metadata.Length!=0)
            fixed (MaterialStep* steps=metadata)
                Native.Check(cosmic_studio_material_program_v2(view,id,steps,source.StepCount,(uint)sizeof(MaterialStep)));
        var result=new SourceStep[metadata.Length];
        var owners=new List<GraphMap?>(images);
        for (int i=0;i<result.Length;i++)
        {
            cancel.ThrowIfCancellationRequested();
            var step=metadata[i];
            SourceTexture? image=null;
            ushort? stream=null;
            if (step.Op==SourceStep.Sample)
            {
                uint slot=(uint)owners.Count;
                if (step.Length==0 || step.Owner>slot)
                    throw new InvalidDataException("Invalid material expression image binding.");
                GraphMap map;
                if (step.Owner!=slot)
                    map=owners[(int)step.Owner] ?? throw new InvalidDataException("Missing shared texture input.");
                else map=inputs.Capture(step.Length,true,target=>
                {
                    fixed (byte* encoded=target)
                        Native.Check(cosmic_studio_material_image_v2(view,id,slot,encoded,step.Length));
                },cancel);
                owners.Add(map);
                if ((step.Sampler&SourceStep.VertexFlag)!=0)
                {
                    if (step.Sampler>=SourceStep.VertexFlag<<1)
                        throw new InvalidDataException("Invalid direct mesh UV stream.");
                    stream=(ushort)((step.Sampler>>8)&65535u);
                    step.Sampler&=255u;
                }
                image=new(map.Digest,step.Sampler);
            }
            var affine=new SourceAffine(step.Ux,step.Uy,step.UOffset,step.Vx,step.Vy,step.VOffset);
            result[i]=new(checked((int)step.Target),step.Op,image,step.Opacity)
                {Affine=affine==SourceAffine.Identity ? null : affine,VertexStream=stream};
        }
        return new SourceExpressions(result,source.RotationChannel,source.RotationBias,
            source.RotationGain,source.RotationScale){BaseColorRGBOnly=independent}.WithRefraction(source.Refraction);
    }
}
