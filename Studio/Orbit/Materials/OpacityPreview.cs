using System.Runtime.InteropServices;

namespace Cosmic.Studio;

// Keep separate UV streams and unassociated, linear RGBA until the swatch
// rasterizer knows the surface coordinates. These arrays are preview-only.
// Publication continues to use the original encoded texture and bindings.
[StructLayout(LayoutKind.Sequential)]
internal readonly record struct PreviewStep(uint Op,uint Sampler,uint Image,uint Width,uint Height,
    float Opacity,SourceAffine Affine);

internal sealed record OpacityPreview(PreviewStep[] Steps,SourceTransform[] Mappings,ushort[] Pixels,float[] Linear,
    uint Count,int Side,ScalarTexture Mask,float Bias,float Gain)
{
    internal static OpacityPreview? Create(SourceMaterial? source,IReadOnlyDictionary<string,GraphMap> maps,
        int side,CancellationToken cancel)
    {
        if (source?.Scalars.Opacity is not {} mask) return null;
        const int target=11;
        float bias=0,gain=1;
        if (source.Adjustments is {} controls)
            foreach (var adjustment in controls.Inputs)
                if (adjustment.Input==target) (bias,gain)=(adjustment.Bias,adjustment.Gain);
        var images=new Dictionary<(string Map,uint Sampling),int>();
        var steps=new List<PreviewStep>();
        void Sample(string id,uint sampler,SourceAffine? affine=null)
        {
            var input=maps[id];
            var key=(id,sampler&255u);
            if (!images.TryGetValue(key,out int image)) images.Add(key,image=images.Count);
            steps.Add(new(0,sampler,(uint)image,(uint)input.Width,(uint)input.Height,1,affine??SourceAffine.Identity));
        }
        void Primary()=>Sample(mask.Map,mask.Sampler&~SurfaceChannels.Complement);
        if (source.Expressions is {} program)
            foreach (var step in program.Steps)
            {
                if (step.Target!=target) continue;
                if (step.Op==SourceStep.Primary) Primary();
                else if (step.Image is {} leaf)
                {
                    uint sampler=leaf.Sampler;
                    if (step.VertexStream is {} stream) sampler|=SourceStep.VertexFlag|((uint)stream<<8);
                    Sample(leaf.Map,sampler,step.Affine);
                }
                else steps.Add(new(step.Op,0,0,0,0,step.Opacity,default));
            }
        if (steps.Count==0) Primary();
        int stride=checked(side*side*4);
        bool floating=images.Keys.Any(key=>maps[key.Map].Floating);
        long bytes=(floating ? 4L : 2L)*stride*(images.Count+1);
        if (bytes>GraphLibrary.MapLimit || (long)stride*images.Count>Array.MaxLength)
            throw new InvalidDataException("This opacity preview exceeds the available image working memory.");
        int components=checked(stride*images.Count);
        ushort[] pixels=floating ? [] : GC.AllocateUninitializedArray<ushort>(components);
        float[] linear=floating ? GC.AllocateUninitializedArray<float>(components) : [];
        foreach (var (key,index) in images)
        {
            cancel.ThrowIfCancellationRequested();
            if (floating) maps[key.Map].ReadBytes(bytes=>Host.MaterialInputFloat(bytes,side,key.Sampling,true,false))
                .CopyTo(linear,index*stride);
            else maps[key.Map].ReadBytes(bytes=>Host.MaterialInput16(bytes,side,key.Sampling,true,false))
                    .CopyTo(pixels,index*stride);
        }
        return new([..steps],source.Mappings?.Inputs??[],pixels,linear,(uint)images.Count,side,mask,bias,gain);
    }
}
