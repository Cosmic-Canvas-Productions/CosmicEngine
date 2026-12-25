using Cosmic.Studio;
using Cosmic.Tools;
using System.Buffers.Binary;
using System.Text.Json;
using System.Text.Json.Nodes;

namespace Cosmic.OrbitChecks;

internal static partial class Checks
{
    // Work directly through Studio's session and source transactions. No
    // desktop, shader compiler, viewport, Player or GPU is started here.
    private static async Task<int> SourceGraphChecks(string output,string? input)
    {
        if (Path.Exists(output)) throw new IOException("Choose a fresh graph check directory.");
        Directory.CreateDirectory(output);
        SourcePrecisionChecks(output);
        await GameWorkspace.FromModel(Path.Combine(output,"Project"),"Source check",
            new(input ?? SpecularPanel(output),128,0));
        Session Start()=>new(Options.Read(["--project",Path.Combine(output,"Project"),"--profile",Path.Combine(output,"Profile"),
            "--trust-project","--stdio","--allow-material-writes"]));
        var saved=new Dictionary<ulong,ulong>();
        int checkedInputs=0;
        using (var session=Start())
        {
            await session.Start();
            Require(session.StartupIssue==null,session.StartupIssue+" "+session.CompilerOutput);
            var book=new GraphLibrary(session);
            if (input==null) SourcePreviewChecks(session);
            foreach (var item in ModelAssets(session.Project).Where(a=>a.Kind==AssetKind.Material).ToArray())
            {
                using var original=Host.ReadSource(session,item.Id,session.Token);
                if (original==null)
                {
                    Require(input!=null,$"{item.Name} lost its source images and factors.");
                    continue;
                }
                using var doc=book.Fork(item.Id,"Fork "+item.Id,session.Token);
                Require(doc.Graph.Native==original.Properties && doc.Graph.Channels!.FrontOnly==original.FrontOnly &&
                    doc.Maps.Keys.ToHashSet().SetEquals(original.Maps.Keys),"A fork changed the source inputs.");
                if (input==null)
                    Require(original.FrontOnly==(item.Name is not ("Paint" or "Dot")),
                        $"{item.Name} lost its authored single or double-sided setting.");
                if (input==null && item.Name=="Pane")
                {
                    var film=original.Properties.Film;
                    Require(original.Properties is {Occlusion:not null,Visibility:0,Emission:not null} &&
                        !original.Channels.Emits,"A zero multiplier discarded the authored image.");
                    Require(film.StrengthMap?.Sampler>>8==1 && film.RoughnessMap?.Sampler>>8==2 &&
                        film.NormalMap?.Sampler>>8==3 && film.TransmissionMap?.Sampler>>8==4,
                        "A distinct texture transform was folded into the wrong UV stream.");
                }
                if (input==null && item.Name=="Dot")
                    Require(original.Color is {HighPrecision:true,Width:1,Height:1} &&
                        original.Properties is {ConstantInputs:6,Color.W:0.875f,Finish.Y:0.3125f},
                        "A single 16-bit pixel or its factors were lost.");
                if (input==null && item.Name=="Factors")
                    Require(original.Properties is {ConstantInputs:7,Color.X:0.123456f,Finish.X:0.875f,Finish.Y:0.1875f},
                        "A material with only scalar inputs was quantized.");
                checkedInputs++;
                if (input!=null && saved.Count>0) continue;
                var publication=await book.Publish(doc,session.Tools.Status().Revision,session.Token);
                ulong id=ulong.Parse(publication.Document.Graph.Instances[0].Material);
                Require(publication.BakedOutputs==0,"A direct connection baked a replacement image.");
                using (var published=Host.ReadSource(session,id,session.Token))
                    CompareInputs(original,published,item.Name);
                if (input==null && item.Name=="Dot")
                {
                    // A non-unit repeat deliberately requests a bake. All
                    // texels must still contain the original unscaled RGBA.
                    var previous=publication.Document.Graph;
                    var repeated=previous.Change(previous.Current(1,0) with {Value=2}).WithFrontOnly(true);
                    var edit=await book.Publish(publication.Document with {Graph=repeated},
                        session.Tools.Status().Revision,session.Token);
                    using var current=Host.ReadSource(session,id,session.Token)!;
                    Require(edit.BakedOutputs==1 && current is {FrontOnly:true,Color:{HighPrecision:true,Width:128,Height:128}} &&
                        current.Properties==original.Properties,"A single-channel edit changed the other source properties.");
                    var pixels=current.Color.ReadBytes(data=>Host.MaterialInput16(data,128,0,false,false));
                    ushort[] expected=[0x0102,0x7f80,0xfffe,0x403f];
                    for (int i=0;i<pixels.Length;i+=4)
                        Require(pixels.AsSpan(i,4).SequenceEqual(expected),"A 16-bit bake lost low bits or baked a factor twice.");
                    await book.Publish(edit.Document with {Graph=previous},session.Tools.Status().Revision,session.Token);
                    using var restored=Host.ReadSource(session,id,session.Token);
                    CompareInputs(original,restored,"Restoring a single pixel");
                }
                saved.Add(item.Id,id);
            }
        }
        Require(saved.Count==(input==null ? 5 : 1),"Expected original source materials were absent.");
        using (var session=Start())
        {
            await session.Start();
            Require(session.StartupIssue==null,session.StartupIssue+" "+session.CompilerOutput);
            var book=new GraphLibrary(session);
            foreach (var (original,id) in saved)
            {
                using var source=Host.ReadSource(session,original,session.Token);
                using var opened=book.Open(id,session.Token);
                Require(source!=null && opened.Graph.Native==source.Properties &&
                    opened.Graph.Channels!.FrontOnly==source.FrontOnly,"Reopening the project changed a source property.");
                using var published=Host.ReadSource(session,id,session.Token);
                CompareInputs(source,published,"Reopen");
            }
        }
        Console.WriteLine($"Verified {checkedInputs} source forks. Checked {saved.Count} published " +
            (saved.Count==1 ? "material" : "materials")+" after reopening the project.");
        return 0;
    }

    private static void SourcePreviewChecks(Session session)
    {
        var assets=ModelAssets(session.Project).ToArray();
        ulong mesh=assets.First(a=>a.Kind==AssetKind.Mesh && a.Name=="Plate").Id;
        ulong material=assets.First(a=>a.Kind==AssetKind.Material && a.Name=="Pane").Id;
        var source=BakedSurface.Read(session,material);
        byte[] At(uint slot)=>Host.DrawGraph(session,mesh,source with
        {
            Channels=source.Channels with {NormalSampler=(slot<<8)|(source.Channels.NormalSampler&255)}
        },128,0,0);
        Require(!At(2).SequenceEqual(At(3)),"The graph swatch sampled two transformed UVs from the same stream.");
        Require(!At(3).SequenceEqual(At(13)),"A missing UV stream did not use the GPU's zero fallback.");
        var preview=new GraphLibrary(session).Fork(material,"Face culling",session.Token);
        byte[] Back(bool frontOnly)
        {
            var graph=preview.Graph.WithFrontOnly(frontOnly);
            var pixels=new SurfaceProgram(graph,0,preview.Maps).Bake(128,session.Token);
            return Host.DrawGraph(session,mesh,pixels,128,MathF.PI,0);
        }
        Require(Back(true).All(v=>v==0) && Back(false).Any(v=>v!=0),
            "The live graph swatch did not follow the double-sided setting.");
        // Both triangles have the same red tint. The first has an
        // authored +Y tangent and the second derives +X from its UVs.
        ulong swatches=assets.Single(a=>a.Kind==AssetKind.Mesh && a.Name=="Swatches").Id;
        var white=new BakedSurface(4,0);
        Array.Fill(white.Base,(byte)255);
        for (int i=0;i<white.Packed.Length;i+=4)
        {
            white.Packed[i]=255;
            white.Packed[i+1]=128;
            white.Packed[i+2]=255;
        }
        var unlit=Host.DrawGraph(session,swatches,white with {Profile=SurfaceProfile.New(SurfaceModel.Unlit)},128,0,0);
        var lit=Host.DrawGraph(session,swatches,white,128,0,0);
        const int first=(96*128+96)*4,second=(32*128+32)*4;
        foreach (int pixel in new[]{first,second})
            Require(unlit[pixel+2]>100 && unlit[pixel]<2 && unlit[pixel+1]<2,
                "The graph swatch discarded vertex tint.");
        Require(Math.Abs(lit[first+2]-lit[second+2])>8,
            "The graph swatch discarded the authored tangent or used it outside its primitive.");
    }

    // Compare every decoded component. A PNG bit-depth tag alone cannot
    // show whether the graph discarded the low byte before publication.
    private static void SourcePrecisionChecks(string output)
    {
        ushort[] values=[1,255,256,0,10001,10002,10003,10004,21324,24364,64972,65435,40001,40002,40003,65535];
        var bytes=new byte[values.Length*2];
        for (int i=0;i<values.Length;i++)
            BinaryPrimitives.WriteUInt16BigEndian(bytes.AsSpan(i*2),values[i]);
        var file=SurfaceImages.Encode16(bytes,2,2,default);
        var map=new GraphMap(file,source:true);
        Require(map.HighPrecision && Host.MaterialInput16(file,2,0,false,false).SequenceEqual(values),
            "Native 16-bit read changed a component.");
        using (var taps=map.Working(2,0,true,false))
        {
            var left=taps.Pixel(0,0,true);
            var right=taps.Pixel(1,0,true);
            float before=MathF.BitDecrement(.5f);
            Require(taps.Sample(before,.25f,true,18,false)==left &&
                    taps.Sample(-before,.25f,true,18,false)==left &&
                    taps.Sample(.5f,.25f,true,18,false)==right &&
                    taps.Sample(-1e-14f,.25f,true,16,false)==right &&
                    taps.Sample(MathF.BitDecrement(-.5f),.25f,true,32,true)==left &&
                    taps.Sample(-.5f,.25f,true,32,true)==right,
                "The graph changed a nearest tap at a mirror or repeat boundary.");
            Require(taps.Sample(-1,.25f,true,0,false)==System.Numerics.Vector4.Lerp(right,left,.5f) &&
                    taps.Sample(MathF.BitIncrement(-1f),.25f,true,0,false).X>left.X,
                "The graph failed to interpolate across a negative repeat seam.");
        }
        var ramp=new byte[11*11*4];
        for (int i=0;i<121;i++)
        {
            ramp[4*i]=(byte)i;
            ramp[4*i+3]=255;
        }
        using (var taps=new GraphMap(GraphMap.Encode(ramp,11)))
        {
            float edge=5f/11f,below=MathF.BitDecrement(edge);
            Require(taps.Sample(below,edge,true,16,false)==taps.Pixel(4,5,true) &&
                    taps.Sample(-below,-below,true,16|2|8,false)==taps.Pixel(4,4,true) &&
                    taps.Sample(-edge,-below,true,32,true)==taps.Pixel(5,6,true),
                "The graph rounded a non-power-of-two nearest sample across a boundary.");
        }
        const uint sampler=256|32|16|8|1; // UV1, nearest, S clamp, T mirror
        var original=new SourceMaterial(new(1,1,1,1),new(0.5f,1,1,1),1,1,5,null,null,
            new(0,0,1,0,1.5f,null,null,null,null),new(null,null,null,null,null));
        var channels=new SurfaceChannels(0,0,0,0,0,0,sampler,0,0,0);
        var graph=new SurfaceGraph(4,Guid.NewGuid(),[
            new(1,SurfaceOp.Color,"Diffuse",0,0,[],Tint:"#6090b0"),
            new(2,SurfaceOp.Texture,"Reflection",0,100,[],Map:map.Digest),
            new(3,SurfaceOp.Number,"Glossiness",0,200,[],0.25f),
            new(4,SurfaceOp.Output,"Surface",200,100,[1,3,2,0])
        ],[new("Precise","0",[])],Channels:new(channels,null,true,original));
        var maps=new Dictionary<string,GraphMap>{{map.Digest,map}};
        foreach (bool frontOnly in new[]{true,false})
        {
            var faces=graph.WithFrontOnly(frontOnly);
            var saved=JsonSerializer.SerializeToUtf8Bytes(faces,SurfaceGraph.Format);
            var reopened=JsonSerializer.Deserialize<SurfaceGraph>(saved,SurfaceGraph.Format)!;
            Require(reopened.Channels==faces.Channels && reopened.DoubleSided(0)!=frontOnly,
                "The graph changed the sidedness of a solid material.");
        }
        foreach (int repeat in new[]{1,2})
        {
            var current=graph.Change(graph.Current(2,0) with {Value=repeat});
            var program=new SurfaceProgram(current,0,maps);
            var published=program.BakeOutputs(8,default,SourceMaterial.Direct(current,0));
            var encoded=published.Encode(1,default);
            File.WriteAllBytes(Path.Combine(output,$"Specular16-{repeat}.png"),encoded);
            Require(encoded[24]==16 && published.Encode(0,default)[24]==8 && published.Encode(2,default)[24]==8,
                "The graph did not select precision independently per output.");
            var pixels=Host.MaterialInput16(encoded,8,0,true,false);
            for (int y=0;y<8;y++)
            for (int x=0;x<8;x++)
            {
                int sx=Math.Min(1,x*repeat/4),sy=y*repeat/4;
                if (sy>1) sy=3-sy;
                int from=4*(sy*2+sx),to=4*(y*8+x);
                Require(pixels.AsSpan(to,3).SequenceEqual(values.AsSpan(from,3)) && pixels[to+3]==16384,
                    "An edited 16-bit output changed RGB, baked in its factor, or ignored the authored sampler.");
            }
        }
        foreach (float ior in new[]{0f,0.6f,1.5f,5.5f})
        {
            var image=original with {Film=original.Film with {Ior=ior}};
            image.Validate(SurfaceProfile.Default,true,channels);
            var material=new JsonObject();
            image.Author(material,new JsonObject(),true,(_,_,_)=>throw new Exception("Unexpected texture"),(_,_)=>{});
            float written=material["extensions"]?["KHR_materials_ior"]?["ior"]?.GetValue<float>() ?? 1.5f;
            Require(ior==written,"The source index of refraction changed.");
        }
        uint last=(13u<<8)|49u;
        Require(SurfaceChannels.Sampler(last) && !SurfaceChannels.Sampler(14u<<8) &&
            SurfaceChannels.Texture(0,last,new(),new())["texCoord"]!.GetValue<uint>()==13,
            "The sampler lost its source UV slot.");
        var unpowered=channels with {Lighting=1};
        var dark=original with {Emission=map.Digest,Occlusion=map.Digest,Visibility=0};
        dark.Validate(SurfaceProfile.Default,true,unpowered);
        var inactive=new JsonObject();
        unpowered.Author(inactive,new JsonObject{["index"]=1},new JsonObject{["index"]=2});
        dark.Author(inactive,new JsonObject(),true,(_,_,_)=>throw new Exception("Unexpected texture"),(_,_)=>{});
        Require(inactive["emissiveTexture"]?["index"]?.GetValue<int>()==1 &&
            inactive["occlusionTexture"]?["strength"]?.GetValue<float>()==0,
            "A zero multiplier discarded its editable input.");
    }
}
