using System.Numerics;
using System.Text.Json.Nodes;

namespace Cosmic.Studio;

// Values are sparse and sorted in MaterialMap order. An adjustment
// belongs to a binding even when other bindings share the image bytes.
internal readonly record struct SourceAdjustment(int Input,float Bias,float Gain);
internal sealed record SourceAdjustments(SourceAdjustment[] Inputs,float Halo)
{
    internal const int Count=14+OpticalMaps.Count;
    internal static readonly string[] Names=[
        "baseColorTexture","surfaceTexture","normalTexture","emissiveTexture","occlusionTexture",
        "clearcoatTexture","clearcoatRoughnessTexture","clearcoatNormalTexture","transmissionTexture",
        ..SourceMaterial.ScalarKeys,..SourceOptics.Inputs.Select(x=>x.Key)];

    public bool Equals(SourceAdjustments? other)=>other!=null && Halo==other.Halo &&
        Inputs.AsSpan().SequenceEqual(other.Inputs);
    public override int GetHashCode()
    {
        var hash=new HashCode();
        hash.Add(Halo);
        foreach (var adjustment in Inputs) hash.Add(adjustment);
        return hash.ToHashCode();
    }
    internal void Validate(bool blended)
    {
        if (Halo is not (>=0 and <=1) || !blended && Halo!=1 ||
            Inputs==null || Inputs.Length>Count || Inputs.Length==0 && Halo==1)
            throw new InvalidDataException("Invalid material map adjustments or angular opacity.");
        int last=-1;
        foreach (var item in Inputs)
        {
            if (item.Input<=last || item.Input>=Count || !float.IsFinite(item.Bias) ||
                !float.IsFinite(item.Gain) || item.Bias==0 && item.Gain==1)
                throw new InvalidDataException("Invalid material input, base or gain.");
            last=item.Input;
        }
    }
    internal SourceAdjustments? Without(int input)
    {
        var kept=Inputs.Where(x=>x.Input!=input).ToArray();
        return kept.Length==0 && Halo==1 ? null : this with {Inputs=kept};
    }
    internal void Author(JsonObject bindings)
    {
        if (Halo!=1) bindings["halo"]=Halo;
        if (Inputs.Length==0) return;
        var settings=new JsonObject();
        foreach (var item in Inputs)
            settings[Names[item.Input]]=new JsonObject {["bias"]=item.Bias,["gain"]=item.Gain};
        bindings["adjustments"]=settings;
    }
    // A swatch is viewed straight on. Keep alpha and any glossiness
    // stored in alpha independent of the RGB adjustment.
    internal void Preview(ref Vector4 color,ref Vector4 finish,ref Vector4 normal)
    {
        color.W*=Halo;
        foreach (var item in Inputs)
        {
            if (item.Input>2) break;
            ref var pixel=ref (item.Input==0 ? ref color : ref (item.Input==1 ? ref finish : ref normal));
            float alpha=pixel.W;
            pixel=pixel*item.Gain+new Vector4(item.Bias);
            pixel.W=alpha;
        }
    }
}
