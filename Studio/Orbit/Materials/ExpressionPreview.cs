using System.Numerics;
using System.Runtime.InteropServices;

namespace Cosmic.Studio;

// Evaluate only live preview planes. A graph publication writes the
// uncombined output and individual source files to the native program.
internal sealed class ExpressionPreview
{
    private readonly SourceExpressions program;
    private readonly IReadOnlyDictionary<string,GraphMap> maps;
    private readonly GraphMap?[] primary=new GraphMap?[3];
    private readonly Vector4[][] outputs=new Vector4[3][];
    private readonly Vector4[][] stack=new Vector4[SourceExpressions.MaximumStack][];
    private readonly int side;
    private readonly bool specular;
    private readonly int pixels;
    internal int Rows {get;}

    internal ExpressionPreview(SurfaceGraph graph,int instance,IReadOnlyDictionary<string,GraphMap> inputs,int size)
    {
        program=graph.Native!.Expressions!;
        maps=inputs;
        specular=graph.SpecularGlossiness;
        side=size;
        int live=0,peak=0,target=-1;
        foreach (var step in program.Steps)
        {
            if (step.Target>2) break;
            if (target!=step.Target) {target=step.Target;live=0;}
            if (step.Op is SourceStep.Sample or SourceStep.Primary) peak=Math.Max(peak,++live);
            else if ((step.Op&SourceStep.Isolated)==0) live--;
        }
        // Keep only enough consecutive rows to bound the live stack.
        Rows=Math.Clamp((96<<20)/(16*(peak+3)*side),1,side);
        pixels=Rows*side;
        var direct=SourceMaterial.Direct(graph,instance);
        int[] nodes=[direct.Color,direct.Finish,direct.Normal];
        for (int i=0;i<3;i++)
        {
            if (nodes[i]!=0) primary[i]=maps[graph.Current(nodes[i],instance).Map!];
            outputs[i]=GC.AllocateUninitializedArray<Vector4>(pixels);
        }
    }

    internal void Record(int pixel,Vector4 color,Vector4 finish,Vector4 normal)
    {
        int p=pixel%pixels;
        outputs[0][p]=color;
        outputs[1][p]=specular ? finish : new(1,finish.X,finish.Y,1);
        outputs[2][p]=normal;
    }

    internal void Display(BakedSurface texture,int start,CancellationToken cancel)
    {
        int first=start*side,count=Math.Min(pixels,side*side-first);
        for (int at=0;at<program.Steps.Length && program.Steps[at].Target<3;)
        {
            int target=program.Steps[at].Target;
            int width=side,height=side,depth=0,begin=at;
            SourceStep sampled=default;
            while (at<program.Steps.Length && program.Steps[at].Target==target)
            {
                cancel.ThrowIfCancellationRequested();
                var step=program.Steps[at++];
                if (step.Op is SourceStep.Primary or SourceStep.Sample)
                {
                    var plane=stack[depth++]??=GC.AllocateUninitializedArray<Vector4>(pixels);
                    sampled=step;
                    if (step.Image is {} leaf)
                    {
                        var input=maps[leaf.Map];
                        width=input.Width;
                        height=input.Height;
                        bool linear=target==2 || target==1 && !specular;
                        var image=input.Working(side,leaf.Sampler,linear,target==0,true,step.Affine,target==2);
                        if (image.Width==1 && image.Height==1)
                            plane.AsSpan(0,count).Fill(image.Pixel(0,0,linear));
                        else for (int i=0;i<count;i++)
                        {
                            if ((i&16383)==0) cancel.ThrowIfCancellationRequested();
                            plane[i]=image.Pixel((first+i)%side,(first+i)/side,linear);
                        }
                    }
                    else
                    {
                        width=primary[target]?.Width ?? side;
                        height=primary[target]?.Height ?? side;
                        outputs[target].AsSpan(0,count).CopyTo(plane);
                    }
                }
                else
                {
                    var over=stack[depth-1];
                    if ((step.Op&SourceStep.Isolated)==0) depth--;
                    Host.BlendLayer(stack[depth-1],over,first,count,side,width,height,at-1-begin,step,sampled);
                }
            }
            stack[0].AsSpan(0,count).CopyTo(outputs[target]);
        }
        for (int i=0;i<count;i++)
        {
            if ((i&16383)==0) cancel.ThrowIfCancellationRequested();
            var finish=outputs[1][i];
            texture.Write(first+i,outputs[0][i],specular ? finish : new(finish.Y,finish.Z,0,1),outputs[2][i]);
        }
    }
}

internal static unsafe partial class Host
{
    [LibraryImport(Library)]
    private static partial int cosmic_studio_material_layer_v2(Vector4* under,Vector4* over,uint first,uint count,
        uint side,uint width,uint height,uint instruction,uint op,float opacity,uint sampler,SourceAffine* affine);

    internal static void BlendLayer(Vector4[] under,Vector4[] over,int first,int count,int side,int width,int height,
        int instruction,SourceStep step,SourceStep sampled)
    {
        if (count<1 || count>under.Length || count>over.Length) throw new ArgumentOutOfRangeException(nameof(count));
        var transform=sampled.Affine.GetValueOrDefault();
        fixed (Vector4* a=under,b=over)
            Native.Check(cosmic_studio_material_layer_v2(a,b,(uint)first,(uint)count,(uint)side,(uint)width,(uint)height,
                (uint)instruction,step.Op,step.Opacity,sampled.Image?.Sampler ?? 0,sampled.Affine.HasValue ? &transform : null));
    }
}
