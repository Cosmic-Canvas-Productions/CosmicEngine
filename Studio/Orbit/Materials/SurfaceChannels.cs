using System.Runtime.InteropServices;
using System.Text.Json.Nodes;
using System.Text.Json.Serialization;

namespace Cosmic.Studio;

// Surface colors are editable graph nodes. The other glTF channels keep
// their cooked inputs, short of a deliberate change to the graph recipe.
[StructLayout(LayoutKind.Sequential)]
internal readonly record struct SurfaceChannels(uint Blend,uint Lighting,float Red,float Green,float Blue,
    uint ColorSampler,uint SurfaceSampler,uint NormalSampler,uint EmissionSampler,uint OcclusionSampler)
{
    internal bool Emits=>Red!=0 || Green!=0 || Blue!=0;
    // Match TextureSampler in Assets/Material.hpp. Keep channel selection
    // and post-scale inversion separate from the 5-bit coordinate index.
    internal const int ChannelShift=13;
    internal const uint Complement=1u<<16;
    internal static uint Channel(uint bits)=>(bits>>ChannelShift)&7;
    internal static bool Sampler(uint bits,uint streams=14,bool scalar=false,bool allowComplement=false)=>
        bits<(Complement<<1) && Channel(bits)<=(scalar ? 5u : 0u) && (allowComplement || (bits&Complement)==0) &&
        ((bits>>8)&31)<streams && (bits&3)<3 && ((bits>>2)&3)<3 && ((bits>>5)&7)<6;
    internal void Validate(float cutoff,SurfaceProfile profile,string? lighting,SourceMaterial? original=null)
    {
        if (Blend>1 || Lighting>1 || (original==null ? (lighting!=null)!=(Lighting!=0) : lighting!=null) ||
            lighting!=null && (lighting.Length!=64 || !lighting.All(char.IsAsciiHexDigitUpper)) ||
            Red is not (>=0 and <=65504) || Green is not (>=0 and <=65504) || Blue is not (>=0 and <=65504) ||
            !Sampler(ColorSampler) || !Sampler(SurfaceSampler) ||
            !Sampler(NormalSampler) || !Sampler(EmissionSampler) || !Sampler(OcclusionSampler,scalar:true))
            throw new InvalidDataException("Invalid material channels, sampler or lighting input.");
        if (Blend!=0 && (cutoff!=0 || profile!=SurfaceProfile.Default && !profile.IsUnlit))
            throw new InvalidDataException("Alpha blending requires a standard solid or unlit surface without an alpha cutoff.");
        if (profile.IsUnlit && (Emits || Lighting!=0))
            throw new InvalidDataException("Remove emission and occlusion inputs before choosing an unlit surface.");
        if (Emits && profile.Model is SurfaceModel.Emitter or SurfaceModel.Glass)
            throw new InvalidDataException("A surface with additive emission cannot also be a mesh light or glass.");
    }

    internal static JsonObject Texture(int index,uint bits,JsonArray textures,JsonArray samplers,string? codec=null)
    {
        var entry=new JsonObject{["source"]=index};
        if (codec!=null) entry=new JsonObject{["extensions"]=new JsonObject{[codec]=entry}};
        if ((bits&255)!=0)
        {
            static int Edge(uint mode)=>(mode&3) switch {1=>33071,2=>33648,_=>10497};
            var filter=((bits>>5)&7) switch {1=>9728,2=>9729,3=>9984,4=>9985,5=>9986,_=>9987};
            entry["sampler"]=samplers.Count;
            samplers.Add(new JsonObject{["wrapS"]=Edge(bits),["wrapT"]=Edge(bits>>2),
                ["magFilter"]=(bits&16)==0 ? 9729 : 9728,["minFilter"]=filter});
        }
        var result=new JsonObject{["index"]=textures.Count};
        textures.Add(entry);
        uint stream=(bits>>8)&31;
        if (stream!=0) result["texCoord"]=stream;
        return result;
    }

    internal void Author(JsonObject material,JsonObject? light,JsonObject? occlusion)
    {
        if (Blend!=0) material["alphaMode"]="BLEND";
        if (occlusion!=null) material["occlusionTexture"]=occlusion.DeepClone();
        // An explicitly zero gain still leaves an editable source image.
        if (!Emits && light==null) return;
        // A power of two preserves the original FP32 values in this factorization.
        float strength=1,largest=Math.Max(Red,Math.Max(Green,Blue));
        while (strength<largest) strength*=2;
        material["emissiveFactor"]=new JsonArray(Red/strength,Green/strength,Blue/strength);
        if (strength>1)
        {
            material["extensions"]??=new JsonObject();
            material["extensions"]!["KHR_materials_emissive_strength"]=new JsonObject{["emissiveStrength"]=strength};
        }
        if (light!=null) material["emissiveTexture"]=light.DeepClone();
    }
}

internal sealed record GraphChannels(SurfaceChannels Source,string? Lighting,
    [property:JsonIgnore(Condition=JsonIgnoreCondition.WhenWritingDefault)] bool SpecularGlossiness=false,
    [property:JsonIgnore(Condition=JsonIgnoreCondition.WhenWritingNull)] SourceMaterial? Native=null,
    [property:JsonIgnore(Condition=JsonIgnoreCondition.WhenWritingDefault)] bool FrontOnly=false);
