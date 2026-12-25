using System.Text.Json.Nodes;

namespace Cosmic.Studio;

// A variant can sample the same raw coordinates as another finish
// with its own offset, rotation and scale. The table follows the sampler
// slots, independent of how many inputs share a source image.
[System.Runtime.InteropServices.StructLayout(System.Runtime.InteropServices.LayoutKind.Sequential)]
internal readonly record struct SourceTransform(uint Source,float OffsetU,float OffsetV,float ScaleU,float ScaleV,float Rotation);
internal sealed record SourceMappings(SourceTransform[] Inputs)
{
    internal const int Count=14+OpticalMaps.Count;
    public bool Equals(SourceMappings? other)=>other!=null && Inputs.AsSpan().SequenceEqual(other.Inputs);
    public override int GetHashCode()
    {
        var hash=new HashCode();
        foreach (var transform in Inputs) hash.Add(transform);
        return hash.ToHashCode();
    }
    internal void Validate()
    {
        if (Inputs==null || Inputs.Length is <1 or >Count)
            throw new InvalidDataException("Invalid material UV mapping count.");
        foreach (var t in Inputs)
            if (t.Source>ushort.MaxValue || !float.IsFinite(t.OffsetU) || !float.IsFinite(t.OffsetV) ||
                !float.IsFinite(t.ScaleU) || !float.IsFinite(t.ScaleV) || !float.IsFinite(t.Rotation))
                throw new InvalidDataException("Invalid material UV set, offset, scale or rotation.");
    }
    internal void Author(JsonObject texture,uint sampler,Action<string,bool> declare)
    {
        uint slot=(sampler>>8)&31;
        if (slot>=Inputs.Length) return;
        var t=Inputs[slot];
        const string extension="KHR_texture_transform";
        declare(extension,true);
        texture["extensions"]??=new JsonObject();
        texture["extensions"]![extension]=new JsonObject
        {
            ["texCoord"]=t.Source,
            ["offset"]=new JsonArray(t.OffsetU,t.OffsetV),
            ["scale"]=new JsonArray(t.ScaleU,t.ScaleV),
            ["rotation"]=t.Rotation
        };
    }
}
