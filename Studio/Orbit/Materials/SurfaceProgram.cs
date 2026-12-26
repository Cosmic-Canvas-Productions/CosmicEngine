using System.Buffers.Binary;
using System.Diagnostics;
using System.Globalization;
using System.Numerics;
using System.Text;
using Cosmic.Tools;

namespace Cosmic.Studio;
internal sealed record ShaderProof(int Side,int InstancedNodes,int SampledMaps,int Instructions,int Bytes,
    float MaximumError,double CpuMs,double CompileMs,double DeviceMs,string Diagnostics,string Source);

// Both evaluators consume the same validated, topologically sorted DAG.
// Texture nodes are resampled into input planes before compute, in the same
// linear space as the interpreter. No paths, labels or user code enter Slang.
internal sealed class SurfaceProgram
{
    private readonly record struct Op(SurfaceOp Type,int A,int B,int C,int D,Vector4 Parameter,
        GraphMap? Map,bool Linear,int Plane,uint Sampler,bool Coverage,bool Normal=false);
    private readonly Op[] program;
    private readonly SurfaceOutputs[] uses;
    private readonly SurfaceOutputs highPrecision;
    internal SurfaceOutputs Floating {get;}
    private readonly bool needsWorkingImages;
    private readonly SurfaceChannels channels;
    private readonly SourceMaterial? source;
    private readonly SurfaceGraph graph;
    private readonly int instance;
    private readonly IReadOnlyDictionary<string,GraphMap> maps;
    private readonly bool specularGlossiness;
    private readonly bool frontOnly;
    private readonly float cutoff;
    private readonly SurfaceProfile profile;
    internal int Operations=>program.Length;
    internal int Textures {get;}
    internal SurfaceOutputs HighPrecision=>highPrecision;
    internal SurfaceProgram(SurfaceGraph graph,int instance,IReadOnlyDictionary<string,GraphMap> maps)
    {
        var order=graph.Order();
        if ((uint)instance>=graph.Instances.Length) throw new ArgumentOutOfRangeException(nameof(instance));
        this.graph=graph;
        this.instance=instance;
        this.maps=maps;
        cutoff=graph.Cutoff;
        channels=graph.Channels?.Source ?? default;
        source=graph.Native;
        specularGlossiness=graph.SpecularGlossiness;
        profile=graph.Profile(instance);
        frontOnly=profile.Model==SurfaceModel.Solid && !graph.DoubleSided(instance);
        program=new Op[order.Length];
        var index=new Dictionary<int,int>();
        int textures=0;
        for (int i=0;i<order.Length;i++)
        {
            var node=graph.Current(order[i].Id,instance);
            int At(int port)=>node.Inputs.Length>port && node.Inputs[port]!=0 ? index[node.Inputs[port]] : -1;
            var constant=node.Constant();
            if (node.Op==SurfaceOp.Gradient)
            {
                float angle=node.Value*MathF.PI/180;
                constant=new(MathF.Cos(angle),MathF.Sin(angle),0,0);
            }
            GraphMap? map=null;
            if (node.Op==SurfaceOp.Texture && (!maps.TryGetValue(node.Map!,out map) || map.Digest!=node.Map))
                throw new InvalidDataException("Missing image for "+node.Label+".");
            program[i]=new(node.Op,At(0),At(1),At(2),At(3),constant,map,node.Linear,map!=null ? textures++ : -1,
                0,false);
            index.Add(node.Id,i);
        }
        Textures=textures;
        // A Channel or arithmetic edit still samples its source in the
        // original domain. Propagate each output through the whole DAG.
        uses=new SurfaceOutputs[program.Length];
        uses[^1]=SurfaceOutputs.All;
        void Mark(int index,SurfaceOutputs mask)
        {
            if (index>=0) uses[index]|=mask;
        }
        var output=program[^1];
        Mark(output.A,SurfaceOutputs.Color);
        Mark(output.B,SurfaceOutputs.Finish);
        Mark(output.C,SurfaceOutputs.Finish);
        Mark(output.D,SurfaceOutputs.Normal);
        for (int i=program.Length-2;i>=0;i--)
        {
            var op=program[i];
            var mask=uses[i];
            Mark(op.A,mask);
            Mark(op.B,mask);
            Mark(op.C,mask);
            if (op.Map==null) continue;
            if (op.Map.HighPrecision) highPrecision|=mask;
            if (op.Map.Floating) Floating|=mask;
            needsWorkingImages|=source!=null || op.Map.Deferred;
            bool color=(mask&SurfaceOutputs.Color)!=0;
            uint sampler=color ? channels.ColorSampler :
                (mask&SurfaceOutputs.Finish)!=0 ? channels.SurfaceSampler : channels.NormalSampler;
            bool layered=source?.Expressions?.Steps is [{Target:0},..];
            bool associated=(cutoff>0 || channels.Blend!=0) && source?.Expressions?.BaseColorRGBOnly!=true;
            program[i]=op with {Sampler=sampler,Coverage=color && (associated || layered),
                Normal=mask==SurfaceOutputs.Normal && op.Map.RedGreen};
        }
    }
    private void Evaluate(int side,CancellationToken cancel,BakedSurface? texture,Vector4[]? planes=null,
        Vector4[]? inputs=null,SurfaceImages? published=null)
    {
        var preview=texture!=null && source?.Expressions?.Steps is [{Target:<3},..] ?
            new ExpressionPreview(graph,instance,maps,side) : null;
        var ops=program;
        var requested=published?.Requested ?? SurfaceOutputs.All;
        if (needsWorkingImages || requested!=SurfaceOutputs.All)
        {
            ops=program.ToArray();
            long workingBytes=ops.Select(op=>op.Map).OfType<GraphMap>().Distinct().Sum(map=>map.ResidentBytes);
            static (string Id,uint Sampler,bool Linear,bool Coverage,bool Normal) Key(Op op,GraphMap image)=>
                image.OriginalPixels ? (image.Digest,0,false,false,false) :
                    (image.Digest,op.Sampler,op.Linear,op.Coverage,op.Normal);
            var filtered=new Dictionary<(string Id,uint Sampler,bool Linear,bool Coverage,bool Normal),GraphMap>();
            // Preflight the complete working set before decoding the first
            // plane. A file-backed original can represent hundreds of MiB.
            for (int i=0;i<ops.Length;i++)
            {
                if ((uses[i]&requested)==0)
                {
                    // This input is not used by any edited output.
                    ops[i]=default(Op) with {Type=SurfaceOp.Color};
                    continue;
                }
                var op=ops[i];
                if (op.Map is not {} image || source==null && !image.Deferred) continue;
                cancel.ThrowIfCancellationRequested();
                if (filtered.TryAdd(Key(op,image),image))
                    workingBytes+=image.WorkingBytes(side,preview!=null);
                if (workingBytes>GraphLibrary.MapLimit)
                    throw new InvalidDataException("This bake needs more working image memory. Reduce the number of texture reads.");
            }
            foreach (var (key,image) in filtered)
            {
                cancel.ThrowIfCancellationRequested();
                filtered[key]=image.Working(side,key.Sampler,key.Linear,key.Coverage,preview!=null,normal:key.Normal);
            }
            for (int i=0;i<ops.Length;i++)
                if (ops[i].Map is {} image && filtered.TryGetValue(Key(ops[i],image),out var map))
                    ops[i]=ops[i] with {Map=map};
        }
        var options=new ParallelOptions{MaxDegreeOfParallelism=Math.Clamp(Environment.ProcessorCount/3,1,6),CancellationToken=cancel};
        int rows=preview?.Rows ?? side;
        for (int first=0;first<side;first+=rows)
        {
            Parallel.For(first,Math.Min(side,first+rows),options,y=>
            {
                Span<Vector4> values=stackalloc Vector4[ops.Length];
                float v=(y+.5f)/side;
                for (int x=0;x<side;x++)
                {
                    if ((x&255)==0) cancel.ThrowIfCancellationRequested();
                    float u=(x+.5f)/side;
                    int pixel=y*side+x;
                    for (int i=0;i<ops.Length;i++)
                    {
                        ref readonly var op=ref ops[i];
                        switch (op.Type)
                        {
                            case SurfaceOp.Color:
                            case SurfaceOp.Number:values[i]=op.Parameter;break;
                            case SurfaceOp.Texture:
                                // A fork already has one texel per output pixel. Avoid
                                // fractional UV round-off, especially on non-power-of-two maps.
                                var map=op.Map!;
                                values[i]=map.Width==1 && map.Height==1 ? map.Pixel(0,0,op.Linear) :
                                    op.Parameter.X==1 && map.Width==side && map.Height==side ? map.Pixel(x,y,op.Linear) :
                                    map.Sample(u*op.Parameter.X,v*op.Parameter.X,op.Linear,op.Sampler,op.Parameter.X>1);
                                if (inputs!=null) inputs[pixel+op.Plane*side*side]=values[i];
                                break;
                            case SurfaceOp.Checker:
                                int parity=(int)(u*op.Parameter.X)+(int)(v*op.Parameter.X);
                                values[i]=values[(parity&1)==0 ? op.A : op.B];
                                break;
                            case SurfaceOp.Add:values[i]=Vector4.Min(values[op.A]+values[op.B],Vector4.One);break;
                            case SurfaceOp.Multiply:values[i]=values[op.A]*values[op.B];break;
                            case SurfaceOp.Invert:values[i]=Vector4.One-values[op.A];break;
                            case SurfaceOp.Blend:values[i]=Vector4.Lerp(values[op.A],values[op.B],values[op.C].X);break;
                            case SurfaceOp.Channel:values[i]=new(values[op.A][(int)op.Parameter.X]);break;
                            case SurfaceOp.Gradient:
                                values[i]=new(Math.Clamp(.5f+(u-.5f)*op.Parameter.X+(v-.5f)*op.Parameter.Y,0,1));
                                break;
                            case SurfaceOp.Output:
                                var color=values[op.A];
                                var material=values[op.C];
                                Vector4 layer=specularGlossiness ?
                                    new(material.X,material.Y,material.Z,values[op.B].X) :
                                    new(values[op.B].X,material.X,0,1);
                                var normal=op.D<0 ? new Vector4(.5f,.5f,1,1) : values[op.D];
                                if (preview!=null) preview.Record(pixel,color,layer,normal);
                                else texture?.Write(pixel,color,layer,normal);
                                published?.Write(pixel,color,layer,normal,specularGlossiness);
                                if (planes!=null)
                                {
                                    planes[pixel]=color;
                                    planes[pixel+side*side]=layer;
                                    planes[pixel+side*side*2]=normal;
                                }
                                break;
                        }
                    }
                }
            });
            preview?.Display(texture!,first,cancel);
        }
    }
    internal SurfaceImages BakeOutputs(int side,CancellationToken cancel,(int Color,int Finish,int Normal) direct)
    {
        var requested=(direct.Color==0 ? SurfaceOutputs.Color : 0) |
            (direct.Finish==0 ? SurfaceOutputs.Finish : 0) | (direct.Normal==0 ? SurfaceOutputs.Normal : 0);
        var images=new SurfaceImages(side,requested,highPrecision,Floating);
        Evaluate(side,cancel,null,published:images);
        return images;
    }

    internal BakedSurface Bake(int side,CancellationToken cancel)
    {
        if (side is <4 or >GraphMap.MaximumSide) throw new ArgumentOutOfRangeException(nameof(side));
        var result=new BakedSurface(side,cutoff)
        {
            Profile=profile,Channels=channels,Reflectance=specularGlossiness ? new byte[4*side*side] : null,
            Source=source,FrontOnly=frontOnly,
            Opacity=channels.Blend!=0 || cutoff>0 ? OpacityPreview.Create(source,maps,side,cancel) : null
        };
        Evaluate(side,cancel,result);
        if (source is {} original)
            BakedSurface.PreviewOverrides(result.Packed,original.Scalars.RoughnessFactor,original.Scalars.MetallicFactor);
        return result;
    }
    internal string Slang(int side)
    {
        if (side is <4 or >GraphMap.MaximumSide) throw new ArgumentOutOfRangeException(nameof(side));
        var text=new StringBuilder();
        text.AppendLine("// Cosmic surface bake. Textures use prefiltered linear RGBA input planes.")
            .AppendLine("[[vk::binding(0,0)]] StructuredBuffer<float4> maps;")
            .AppendLine("[[vk::binding(1,0)]] RWStructuredBuffer<float4> planes;")
            .AppendLine("[numthreads(8,8,1)]")
            .AppendLine("void bakeCS(uint3 p : SV_DispatchThreadID) {")
            .AppendLine($"    if (p.x >= {side} || p.y >= {side}) return;")
            .AppendLine($"    uint i = p.y * {side} + p.x;")
            .AppendLine($"    float2 uv = (float2(p.xy) + 0.5) / {side}.0;");
        static string Number(float f)=>f.ToString("R",CultureInfo.InvariantCulture);
        static string V(Vector4 v)=>$"float4({Number(v.X)}, {Number(v.Y)}, {Number(v.Z)}, {Number(v.W)})";
        for (int i=0;i<program.Length;i++)
        {
            var item=program[i];
            var value=Number(item.Parameter.X);
            var (a,b,c)=($"n{item.A}",$"n{item.B}",$"n{item.C}");
            if (item.Type==SurfaceOp.Output)
            {
                var normal=item.D<0 ? "float4(0.5, 0.5, 1, 1)" : $"n{item.D}";
                var layer=specularGlossiness ? $"float4({c}.rgb, {b}.x)" : $"float4({b}.x, {c}.x, 0, 1)";
                text.AppendLine($"    planes[i] = {a};")
                    .AppendLine($"    planes[i + {side*side}] = {layer};")
                    .AppendLine($"    planes[i + {side*side*2}] = {normal};");
                continue;
            }
            string expression=item.Type switch
            {
                SurfaceOp.Color or SurfaceOp.Number=>V(item.Parameter),
                SurfaceOp.Texture=>$"maps[i + {item.Plane*side*side}]",
                SurfaceOp.Checker=>$"((uint(uv.x * {value}) + uint(uv.y * {value})) & 1u) == 0 ? {a} : {b}",
                SurfaceOp.Add=>$"saturate({a} + {b})",
                SurfaceOp.Multiply=>$"{a} * {b}",
                SurfaceOp.Invert=>$"1.0 - {a}",
                SurfaceOp.Blend=>$"lerp({a}, {b}, {c}.x)",
                SurfaceOp.Channel=>$"{a}.{"xyzw"[(int)item.Parameter.X].ToString().PadLeft(4,"xyzw"[(int)item.Parameter.X])}",
                SurfaceOp.Gradient=>$"saturate(0.5 + dot(uv - 0.5, {V(item.Parameter)}.xy)).xxxx",
                _=>throw new InvalidOperationException("Unsupported node")
            };
            text.AppendLine($"    float4 n{i} = {expression};");
        }
        return text.AppendLine("}").ToString();
    }
    private static int InstructionCount(byte[] module)
    {
        if (module.Length is <24 or >1048576 || module.Length%4!=0 || BinaryPrimitives.ReadUInt32LittleEndian(module)!=0x07230203)
            throw new InvalidDataException("No valid SPIR-V module was produced.");
        int count=0;
        for (int i=20;i<module.Length;)
        {
            int length=BinaryPrimitives.ReadUInt16LittleEndian(module.AsSpan(i+2))*4;
            if (length==0 || i+length>module.Length) throw new InvalidDataException("Invalid SPIR-V instruction.");
            i+=length;
            count++;
        }
        return count;
    }
    internal async Task<ShaderProof> CheckShader(bool validation,CancellationToken cancel)
    {
        const int side=128;
        string sdk=Environment.GetEnvironmentVariable("VULKAN_SDK") ?? "";
        var tool=Path.Combine(sdk,"Bin","slangc.exe");
        if (!Path.IsPathFullyQualified(sdk) || !File.Exists(tool))
            throw new InvalidOperationException("For GPU verification install the Vulkan SDK and set VULKAN_SDK. CPU baking is available.");
        var text=Slang(side);
        var directory=Directory.CreateTempSubdirectory("Cosmic-Graph-").FullName;
        try
        {
            long start=Stopwatch.GetTimestamp();
            var planes=new Vector4[3*side*side];
            var inputs=new Vector4[Math.Max(1,Textures*side*side)];
            Evaluate(side,cancel,null,planes,inputs);
            double cpu=Stopwatch.GetElapsedTime(start).TotalMilliseconds;
            var file=Path.Combine(directory,"Generated.slang");
            var binary=Path.Combine(directory,"Generated.spv");
            await File.WriteAllTextAsync(file,text,cancel).ConfigureAwait(false);
            using var hold=File.OpenRead(file);
            var info=new ProcessStartInfo(tool){CreateNoWindow=true,UseShellExecute=false,WorkingDirectory=directory,
                RedirectStandardInput=true,RedirectStandardError=true,RedirectStandardOutput=true};
            foreach (var arg in new[]{"Generated.slang","-entry","bakeCS","-stage","compute","-target","spirv",
                "-profile","spirv_1_5","-O2","-o","Generated.spv"}) info.ArgumentList.Add(arg);
            start=Stopwatch.GetTimestamp();
            var compile=await ProjectCompiler.Execute(info,"Slang",TimeSpan.FromSeconds(30),cancel).ConfigureAwait(false);
            double elapsed=Stopwatch.GetElapsedTime(start).TotalMilliseconds;
            if (compile.ExitCode!=0) throw new InvalidDataException("Slang compilation failed. "+compile.Output);
            var code=await File.ReadAllBytesAsync(binary,cancel).ConfigureAwait(false);
            int count=InstructionCount(code);
            cancel.ThrowIfCancellationRequested();
            start=Stopwatch.GetTimestamp();
            var result=Host.GraphDispatch(code,side,inputs,validation);
            double device=Stopwatch.GetElapsedTime(start).TotalMilliseconds;
            float error=0;
            for(int i=0;i<planes.Length;i++)
            {
                var d=Vector4.Abs(planes[i]-result[i]);
                error=Math.Max(error,Math.Max(Math.Max(d.X,d.Y),Math.Max(d.Z,d.W)));
            }
            if (!float.IsFinite(error) || error>.00002f) throw new InvalidDataException($"GPU surface diverged from CPU by {error:G5}.");
            return new(side,Operations,Textures,count,code.Length,error,cpu,elapsed,device,compile.Output,text);
        }
        finally
        {
            // Only our two compiler products have authority to be removed.
            foreach (var name in new[]{"Generated.slang","Generated.spv"})
                try {File.Delete(Path.Combine(directory,name));} catch (IOException) {}
            try {Directory.Delete(directory);} catch (IOException) {}
        }
    }
}
