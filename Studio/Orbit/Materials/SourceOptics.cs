using System.Text.Json.Nodes;
using System.Text.Json.Serialization;

namespace Cosmic.Studio;

// Values remain in the source material's linear domain. The mask records
// authoring intent even where a factor is zero, a map is absent, or an
// extension uses all its defaults. See MaterialOptics in Material.hpp.
[Flags]
internal enum OpticalLayer : uint
{
    Specular=1, Volume=2, Sheen=4, Anisotropy=8, Iridescence=16, DiffuseTransmission=32, Dispersion=64,
    All=Specular|Volume|Sheen|Anisotropy|Iridescence|DiffuseTransmission|Dispersion,
    AbsoluteSpecular=128, // Specular RGB is authored F0, independent of IOR.
    Scatter=256, Retroreflection=512
}

internal sealed record OpticalMaps(SourceTexture? Specular,SourceTexture? SpecularColor,SourceTexture? Thickness,
    SourceTexture? SheenColor,SourceTexture? SheenRoughness,SourceTexture? Anisotropy,SourceTexture? Iridescence,
    SourceTexture? IridescenceThickness,SourceTexture? DiffuseTransmission,SourceTexture? DiffuseTransmissionColor,
    [property:JsonIgnore(Condition=JsonIgnoreCondition.WhenWritingNull)] SourceTexture? Retroreflection=null)
{
    internal const int Count=11;
    internal SourceTexture? this[int index]=>index switch
    {
        0=>Specular,1=>SpecularColor,2=>Thickness,3=>SheenColor,4=>SheenRoughness,5=>Anisotropy,
        6=>Iridescence,7=>IridescenceThickness,8=>DiffuseTransmission,9=>DiffuseTransmissionColor,10=>Retroreflection,
        _=>throw new ArgumentOutOfRangeException(nameof(index))
    };

    internal OpticalMaps Replace(int index,SourceTexture? value)=>index switch
    {
        0=>this with {Specular=value},1=>this with {SpecularColor=value},2=>this with {Thickness=value},
        3=>this with {SheenColor=value},4=>this with {SheenRoughness=value},5=>this with {Anisotropy=value},
        6=>this with {Iridescence=value},7=>this with {IridescenceThickness=value},
        8=>this with {DiffuseTransmission=value},9=>this with {DiffuseTransmissionColor=value},
        10=>this with {Retroreflection=value},
        _=>throw new ArgumentOutOfRangeException(nameof(index))
    };
}

internal sealed record SourceOptics(OpticalLayer Mask,SourceFactor Specular,SourceFactor Absorption,SourceFactor Sheen,
    SourceFactor Iridescence,SourceFactor Diffuse,SourceFactor Surface,OpticalMaps Maps,
    [property:JsonIgnore(Condition=JsonIgnoreCondition.WhenWritingDefault)] float ScatterAnisotropy=0,
    [property:JsonIgnore(Condition=JsonIgnoreCondition.WhenWritingDefault)] float Retroreflection=0)
{
    // Ordered like MaterialMap::Specular through Retroreflection.
    internal static readonly (OpticalLayer Layer,string Key,string Caption)[] Inputs=
    [
        (OpticalLayer.Specular,"specularTexture","Specular strength   ·   A"),
        (OpticalLayer.Specular,"specularColorTexture","Specular color   ·   sRGB"),
        (OpticalLayer.Volume,"thicknessTexture","Thickness   ·   G"),
        (OpticalLayer.Sheen,"sheenColorTexture","Sheen color   ·   sRGB"),
        (OpticalLayer.Sheen,"sheenRoughnessTexture","Sheen roughness   ·   A"),
        (OpticalLayer.Anisotropy,"anisotropyTexture","Direction RG   ·   Strength B"),
        (OpticalLayer.Iridescence,"iridescenceTexture","Iridescence   ·   R"),
        (OpticalLayer.Iridescence,"iridescenceThicknessTexture","Film thickness   ·   G"),
        (OpticalLayer.DiffuseTransmission,"diffuseTransmissionTexture","Diffuse transmission   ·   A"),
        (OpticalLayer.DiffuseTransmission,"diffuseTransmissionColorTexture","Transmission color   ·   sRGB"),
        (OpticalLayer.Retroreflection,"retroreflectionTexture","Retroreflection   ·   R")
    ];

    // The alpha and sRGB sockets have different physical meanings
    // under the mutually exclusive transmission workflows.
    internal static (OpticalLayer Layer,string Key,string Caption) Input(int index,OpticalLayer layers)
    {
        if ((layers&OpticalLayer.Scatter)!=0)
        {
            if (index==8) return (OpticalLayer.Scatter,"scatterStrengthTexture","Scattering strength   ·   A");
            if (index==9) return (OpticalLayer.Scatter,"multiscatterColorTexture","Multiple scattering   ·   sRGB");
        }
        return Inputs[index];
    }
    internal bool Has(OpticalLayer layer)=>(Mask&layer)!=0;
    internal static bool ScalarInput(int index)=>index is 0 or 2 or 3 or 4 or 5 or 6 or 7 or 8 or 10;

    internal void Validate()
    {
        static bool Positive(float value)=>value>=0 && float.IsFinite(value);
        static bool Unit(float value)=>value is >=0 and <=1;
        if (Mask==0 || (Mask&~(OpticalLayer.All|OpticalLayer.AbsoluteSpecular|OpticalLayer.Scatter|OpticalLayer.Retroreflection))!=0 || Maps==null ||
            (Has(OpticalLayer.Retroreflection) ? !Unit(Retroreflection) : Retroreflection!=0) ||
            (Has(OpticalLayer.Scatter) ? Has(OpticalLayer.DiffuseTransmission) ||
                ScatterAnisotropy is not (>-1 and <1) : ScatterAnisotropy!=0) ||
            Has(OpticalLayer.AbsoluteSpecular) && (!Has(OpticalLayer.Specular) ||
                Specular.X>65504 || Specular.Y>65504 || Specular.Z>65504) ||
            !Has(OpticalLayer.Specular) && Specular!=new SourceFactor(1,1,1,1) ||
            !Has(OpticalLayer.Volume) && (Absorption!=new SourceFactor(1,1,1,float.MaxValue) || Surface.Z!=0) ||
            !Has(OpticalLayer.Sheen) && Sheen!=default ||
            !Has(OpticalLayer.Anisotropy) && (Surface.X!=0 || Surface.Y!=0) ||
            !Has(OpticalLayer.Iridescence) && Iridescence!=new SourceFactor(1.3f,100,400,0) ||
            !Has(OpticalLayer.DiffuseTransmission|OpticalLayer.Scatter) && Diffuse!=new SourceFactor(1,1,1,0) ||
            !Has(OpticalLayer.Dispersion) && Surface.W!=0)
            throw new InvalidDataException("A physical material contains settings for an absent layer.");
        if (!Positive(Specular.X) || !Positive(Specular.Y) || !Positive(Specular.Z) || !Unit(Specular.W) ||
            !Unit(Absorption.X) || !Unit(Absorption.Y) || !Unit(Absorption.Z) ||
            !float.IsFinite(Absorption.W) || Absorption.W<=0 ||
            !Sheen.Valid || !Diffuse.Valid || !Unit(Iridescence.W) ||
            !float.IsFinite(Iridescence.X) || Iridescence.X<1 || !Positive(Iridescence.Y) || !Positive(Iridescence.Z) ||
            !Unit(Surface.X) || !float.IsFinite(Surface.Y) || !Positive(Surface.Z) || !Positive(Surface.W))
            throw new InvalidDataException("A physical material factor is outside its supported range.");
        for (int i=0;i<Inputs.Length;i++)
            if (Maps[i] is {} map && (!Has(Input(i,Mask).Layer) || !SurfaceChannels.Sampler(map.Sampler,SourceMappings.Count,ScalarInput(i))))
                throw new InvalidDataException($"Invalid physical material input for {Input(i,Mask).Key}.");
    }

    internal void Author(Func<string,string,uint,JsonObject> image,Action<string,JsonObject,bool> extension)
    {
        static JsonArray Rgb(SourceFactor color)=>new(color.X,color.Y,color.Z);
        void Add(OpticalLayer layer,string name,JsonObject data)
        {
            for (int i=0;i<Inputs.Length;i++)
            {
                var socket=Input(i,Mask);
                if (socket.Layer==layer && Maps[i] is {} map)
                    data[socket.Key]=image(socket.Key,map.Map,map.Sampler);
            }
            extension("KHR_materials_"+name,data,true);
        }
        if (Has(OpticalLayer.Specular))
            Add(OpticalLayer.Specular,"specular",new() {["specularColorFactor"]=Rgb(Specular),["specularFactor"]=Specular.W});
        if (Has(OpticalLayer.Volume))
        {
            var volume=new JsonObject {["attenuationColor"]=Rgb(Absorption),["thicknessFactor"]=Surface.Z};
            if (Absorption.W<float.MaxValue) volume["attenuationDistance"]=Absorption.W;
            Add(OpticalLayer.Volume,"volume",volume);
        }
        if (Has(OpticalLayer.Sheen))
            Add(OpticalLayer.Sheen,"sheen",new() {["sheenColorFactor"]=Rgb(Sheen),["sheenRoughnessFactor"]=Sheen.W});
        if (Has(OpticalLayer.Anisotropy))
            Add(OpticalLayer.Anisotropy,"anisotropy",new() {["anisotropyStrength"]=Surface.X,["anisotropyRotation"]=Surface.Y});
        if (Has(OpticalLayer.Iridescence))
            Add(OpticalLayer.Iridescence,"iridescence",new()
            {
                ["iridescenceIor"]=Iridescence.X,["iridescenceThicknessMinimum"]=Iridescence.Y,
                ["iridescenceThicknessMaximum"]=Iridescence.Z,["iridescenceFactor"]=Iridescence.W
            });
        if (Has(OpticalLayer.Retroreflection))
            Add(OpticalLayer.Retroreflection,"retroreflection",new() {["retroreflectionFactor"]=Retroreflection});
        if (Has(OpticalLayer.Scatter))
            Add(OpticalLayer.Scatter,"scatter",new()
            {
                ["multiscatterColorFactor"]=Rgb(Diffuse),["scatterStrengthFactor"]=Diffuse.W,
                ["scatterAnisotropy"]=ScatterAnisotropy
            });
        if (Has(OpticalLayer.DiffuseTransmission))
            Add(OpticalLayer.DiffuseTransmission,"diffuse_transmission",new()
            {
                ["diffuseTransmissionColorFactor"]=Rgb(Diffuse),["diffuseTransmissionFactor"]=Diffuse.W
            });
        if (Has(OpticalLayer.Dispersion)) Add(OpticalLayer.Dispersion,"dispersion",new() {["dispersion"]=Surface.W});
    }
}
