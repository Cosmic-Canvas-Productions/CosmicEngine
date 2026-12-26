using Cosmic.Studio;
using Cosmic.Tools;
using System.Buffers.Binary;
using System.Text.Json.Nodes;

namespace Cosmic.OrbitChecks;

internal static partial class Checks
{
    // DX10 R16G16B16A16_UNORM. Adjacent channel values deliberately
    // round to the same byte, so an 8-bit working layer cannot pass.
    private static byte[] EmissiveDds()
    {
        byte[] file=new byte[148+8*8*8];
        void Set(int offset,uint value)=>BinaryPrimitives.WriteUInt32LittleEndian(file.AsSpan(offset),value);
        "DDS "u8.CopyTo(file);
        Set(4,124); Set(8,0x100f); Set(12,8); Set(16,8); Set(20,64);
        Set(76,32); Set(80,4);
        "DX10"u8.CopyTo(file.AsSpan(84));
        Set(108,0x1000); Set(128,11); Set(132,3); Set(140,1);
        for (int i=148;i<file.Length;i+=8)
        {
            Set(i,0x20022001);
            Set(i+4,0xffff2003);
        }
        return file;
    }

    private static byte[] FlatBc5Dds()
    {
        byte[] file=new byte[148+4*16];
        EmissiveDds().AsSpan(0,148).CopyTo(file);
        BinaryPrimitives.WriteUInt32LittleEndian(file.AsSpan(8),0x81007);
        BinaryPrimitives.WriteUInt32LittleEndian(file.AsSpan(128),83); // BC5_UNORM
        for (int i=148;i<file.Length;i+=8) file[i]=128;
        return file;
    }

    private static byte[] ExtendedDds(bool signed)
    {
        var file=signed ? FlatBc5Dds() : EmissiveDds();
        BinaryPrimitives.WriteUInt32LittleEndian(file.AsSpan(128),signed ? 84u : 10u);
        if (signed)
        {
            for (int i=148;i<file.Length;i+=16)
            {
                file[i]=192; // -64
                file[i+8]=32;
            }
        }
        else for (int i=148;i<file.Length;i+=8)
        {
            BinaryPrimitives.WriteUInt32LittleEndian(file.AsSpan(i),0xc0004400); // 4, -2
            BinaryPrimitives.WriteUInt32LittleEndian(file.AsSpan(i+4),0x3c003800); // 0.5, 1
        }
        return file;
    }

    private static async Task<int> CompressedImageChecks(string output)
    {
        if (Path.Exists(output)) throw new IOException("Choose a fresh texture format test folder.");
        Directory.CreateDirectory(output);
        string At(string name)=>Path.Combine(output,name);

        // Two painted squares with transparency, stored as lossless WebP,
        // linear UASTC + Zstd, and ETC1S + BasisLZ with an alpha slice.
        var color=Convert.FromBase64String(
            "UklGRiQAAABXRUJQVlA4TBcAAAAvB8AAEA9wpOxLWH8C7GH/0YI+RPQ/AAA=");
        var finish=Convert.FromBase64String(
            "q0tUWCAyMLsNChoKAAAAAAEAAAAIAAAABAAAAAAAAAAAAAAAAQAAAAQAAAACAAAAsAAAACwAAADcAAAAJAAAAAAAAA"+
            "AAAAAAAAAAAAAAAABLAQAAAAAAACEAAAAAAAAAIAAAAAAAAAAyAQAAAAAAABkAAAAAAAAAEAAAAAAAAAAZAQAAAAAA"+
            "ABkAAAAAAAAAEAAAAAAAAAAAAQAAAAAAABkAAAAAAAAAEAAAAAAAAAAsAAAAAAAAAAIAKACmAQEAAwMAABAAAAAAAA"+
            "AAAAB/AwAAAAAAAAAA/////x8AAABLVFh3cml0ZXIAQmFzaXMgVW5pdmVyc2FsIDIuNTAAACi1L/0gEIEAALevTw1W"+
            "PMcAAAAAAAAAAAAotS/9IBCBAAB/Fm3F8E1Q7hsZ3/jPz88PKLUv/SAQgQAAf4BhB7gGirRcmFk+Dw8PDyi1L/0gIM"+
            "UAAIAXPWQOLOjlAQBXIhvsfxqbAgAzi8nAEQ==");
        // The ETC1S metadata includes both NUL-terminated KTXorientation
        // and KTXswizzle strings. The WebP normal has four known quadrants.
        var variant=Convert.FromBase64String(
            "q0tUWCAyMLsNChoKAAAAAAEAAAAIAAAABAAAAAAAAAAAAAAAAQAAAAQAAAABAAAAsAAAADwAAADsAAAALAAAABgBAA"+
            "AAAAAA6QAAAAAAAAAHAgAAAAAAAAQAAAAAAAAAAAAAAAAAAAAFAgAAAAAAAAIAAAAAAAAAAAAAAAAAAAADAgAAAAAA"+
            "AAIAAAAAAAAAAAAAAAAAAAABAgAAAAAAAAIAAAAAAAAAAAAAAAAAAAA8AAAAAAAAAAIAOACjAQIAAwMAAAgIAAAAAA"+
            "AAAAA/AAAAAAAAAAAA/////0AAPw8AAAAAAAAAAP////8SAAAAS1RYb3JpZW50YXRpb24AcmQAAAAQAAAAS1RYc3dp"+
            "enpsZQByZ2JhAAoABgBBAAAAGQAAACsAAAAAAAAAAAAAAAAAAAACAAAAAgAAAAIAAAAAAAAAAAAAAAEAAAABAAAAAQ"+
            "AAAAAAAAAAAAAAAQAAAAEAAAABAAAAAAAAAAAAAAABAAAAAQAAAAEAAAAWQBQAAQAAQNCtIPAIAryBEAAACOgpRRl0"+
            "WUgygBgAAAAAgCAKHqMOgAkAAgAAQADoBLIfnkkA/EP6lO/IKjxEA6yvr6/v7+/vr6qqqgIAAABQVVVV1dfX1wcAwU"+
            "QAAAAAAADyX00BeAAQAAAA5PYDIAKCAAAAIIhGA4AJAAAAAAAABBAAdl4mGgwiMB5UAg==");
        var normal=Convert.FromBase64String(
            "UklGRkQAAABXRUJQVlA4TDcAAAAvB8ABAB8gFED8eRLIo52TQIAYEiFFpECBAOHD/5QKCfMf2lOMAQVt2zAlWZIl+TYQEf0P+YMfAA==");
        File.WriteAllBytes(At("Albedo.webp"),color);
        File.WriteAllBytes(At("Packed.ktx2"),finish);
        File.WriteAllBytes(At("Other.ktx2"),variant);
        File.WriteAllBytes(At("Normal.webp"),normal);
        var glow=EmissiveDds();
        File.WriteAllBytes(At("Glow.dds"),glow);
        using (var data=new BinaryWriter(File.Create(At("Panel.bin"))))
        {
            foreach (float n in new float[]{-1,-1,0,1,-1,0,1,1,0,-1,1,0,0,0,1,0,1,1,0,1}) data.Write(n);
            foreach (ushort n in new ushort[]{0,1,2,0,2,3}) data.Write(n);
            // UV1 is constant at the first pixel center. UV0 spans both
            // painted squares. A UV0 fallback changes half the matte.
            for (int i=0;i<4;i++) {data.Write(.0625f);data.Write(.125f);}
        }
        // The unused core fallback is intentionally absent. Copy, import,
        // reimport and export must all agree on the images actually selected.
        File.WriteAllText(At("Codec.gltf"),"""
        {
          "asset":{"version":"2.0"},"scene":0,"scenes":[{"nodes":[0,1]}],
          "extensionsUsed":["KHR_texture_basisu","EXT_texture_webp","MSFT_texture_dds","COSMIC_material_maps"],
          "extensionsRequired":["KHR_texture_basisu","MSFT_texture_dds","COSMIC_material_maps"],
          "nodes":[{"mesh":0,"name":"Panel"},{"mesh":1,"name":"Matte panel","translation":[3,0,0]}],
          "buffers":[{"uri":"Panel.bin","byteLength":124}],
          "bufferViews":[{"buffer":0,"byteLength":48},{"buffer":0,"byteOffset":48,"byteLength":32},
            {"buffer":0,"byteOffset":80,"byteLength":12},{"buffer":0,"byteOffset":92,"byteLength":32}],
          "accessors":[{"bufferView":0,"count":4,"componentType":5126,"type":"VEC3","min":[-1,-1,0],"max":[1,1,0]},
            {"bufferView":1,"count":4,"componentType":5126,"type":"VEC2"},
            {"bufferView":2,"count":6,"componentType":5123,"type":"SCALAR"},
            {"bufferView":3,"count":4,"componentType":5126,"type":"VEC2"}],
          "images":[{"uri":"Albedo.webp"},{"uri":"Packed.ktx2"},{"uri":"Unselected.png"},{"uri":"Normal.webp"},
            {"uri":"Glow.dds"},{"uri":"Unselected.webp"}],
          "samplers":[{"magFilter":9728,"minFilter":9984,"wrapS":33071,"wrapT":33648}],
          "textures":[{"source":2,"sampler":0,"extensions":{"EXT_texture_webp":{"source":0}}},
            {"extensions":{"KHR_texture_basisu":{"source":1}}},
            {"sampler":0,"extensions":{"KHR_texture_basisu":{"source":1}}},
            {"source":2,"extensions":{"EXT_texture_webp":{"source":3}}},
            {"source":2,"extensions":{"EXT_texture_webp":{"source":5},"MSFT_texture_dds":{"source":4}}}],
          "materials":[{"name":"Stripes","alphaMode":"BLEND","occlusionTexture":{"index":2,"strength":0.75},
            "emissiveFactor":[1,1,1],"emissiveTexture":{"index":4},
            "normalTexture":{"index":3,"scale":0.625},"pbrMetallicRoughness":{
            "baseColorTexture":{"index":0},"metallicRoughnessTexture":{"index":1,"texCoord":1}}},
            {"name":"Independent","alphaMode":"BLEND","pbrMetallicRoughness":{
              "baseColorTexture":{"index":0},"baseColorFactor":[1,1,1,0.5]},
              "extensions":{"COSMIC_material_maps":{"baseColorRGBOnly":true,
                "opacityTexture":{"index":0,"channel":"a","texCoord":1,"scale":0.75}}}}],
          "meshes":[{"name":"Panel","primitives":[{"attributes":{"POSITION":0,"TEXCOORD_0":1,"TEXCOORD_1":1},
             "indices":2,"material":0}]},{"name":"Matte panel","primitives":[
             {"attributes":{"POSITION":0,"TEXCOORD_0":1,"TEXCOORD_1":3},"indices":2,"material":1}]}]
        }
        """);

        void Check(SourceInputs? source,byte[] expected)
        {
            Require(source?.Channels is {Blend:1,ColorSampler:>0,SurfaceSampler:>=256,OcclusionSampler:>0} &&
                source.Channels.OcclusionSampler==source.Channels.ColorSampler &&
                source.Properties is {NormalScale:0.625f,Visibility:0.75f} &&
                source.Properties.Occlusion==source.Finish.Digest &&
                source.Normal is {Width:8,Height:8} && source.Normal.ReadBytes(bytes=>bytes.SequenceEqual(normal)) &&
                source.Color is {Width:8,Height:4} && source.Finish is {Width:8,Height:4} &&
                source.Color.ReadBytes(bytes=>bytes.SequenceEqual(expected)) &&
                source.Finish.ReadBytes(bytes=>bytes.SequenceEqual(finish)),
                "Source resolution, sampler, blending, UV stream or encoded texture changed.");
            Require(source!.Properties.Emission is {} key &&
                source.Maps[key] is {Width:8,Height:8,HighPrecision:true,Suffix:".dds"} emission &&
                emission.ReadBytes(bytes=>bytes.SequenceEqual(glow) &&
                    Host.MaterialInput16(bytes,8,0,false,false).AsSpan(0,4)
                        .SequenceEqual((ReadOnlySpan<ushort>)[0x2001,0x2002,0x2003,0xffff])),
                "The DDS emission image changed its original bytes or lost a 16-bit channel.");
        }

        // The opacity socket aliases the color bytes on another UV set.
        // There are no blend steps or refraction inputs to carry this flag.
        void CheckIndependent(SourceInputs? source,bool changed)
        {
            Require(source is {Channels.Blend:1,Properties.Color.W:0.5f,
                    Properties.Expressions:{BaseColorRGBOnly:true,Steps.Length:0,Refraction:null}} &&
                source.Properties.Scalars.Opacity is {Scale:0.75f} mask &&
                mask.Channel==(changed ? 1u : 3u) && mask.Invert==changed &&
                mask.Sampler==(source.Channels.ColorSampler|(1u<<8)) && mask.Map==source.Color.Digest &&
                source.Color.ReadBytes(bytes=>bytes.SequenceEqual(color)),
                "An independent opacity socket lost its original RGBA image, UV, selector, scale or inversion.");
        }

        string project=At("Project");
        await GameWorkspace.FromModel(project,"Texture formats",new(At("Codec.gltf"),32,0));
        Session Start()=>new(Options.Read(["--project",project,"--profile",At("Profile"),
            "--trust-project","--stdio","--allow-material-writes"]));
        ulong copy,edited,independent;
        var extendedOutputs=new List<(ulong Material,string Source,string Published,System.Numerics.Vector4 Value)>();
        using (var session=Start())
        {
            await session.Start();
            Require(session.StartupIssue==null,session.StartupIssue+" "+session.CompilerOutput);
            var p=session.Project;
            var original=ModelAssets(p).Single(a=>a.Kind==AssetKind.Material && a.Name=="Stripes").Id;
            using var input=Host.ReadSource(session,original,session.Token);
            Check(input,color);
            var book=new GraphLibrary(session);
            using var fork=book.Fork(original,"Striped panel",session.Token);
            var map=GraphMap.Read(At("Other.ktx2"),source:true);
            fork.Maps.Add(map.Digest,map);
            var graph=fork.Graph.AddInstance("Selected");
            graph=graph.Set(1,graph.Current(1,1) with {Map=map.Digest});
            var preview=new SurfaceProgram(graph,0,fork.Maps).Bake(8,session.Token);
            var modified=new SurfaceProgram(graph,1,fork.Maps).Bake(8,session.Token);
            Require(preview.Base.AsSpan(0,4).SequenceEqual((ReadOnlySpan<byte>)[232,33,115,96]) &&
                modified.Base.AsSpan(0,4).SequenceEqual((ReadOnlySpan<byte>)[231,33,115,97]) &&
                preview.Packed[2]==33 && preview.Packed[3]==115 && modified.Packed.SequenceEqual(preview.Packed) &&
                preview.Normals.AsSpan(0,4).SequenceEqual((ReadOnlySpan<byte>)[204,128,229,255]) &&
                preview.Normals.AsSpan(252,4).SequenceEqual((ReadOnlySpan<byte>)[160,165,245,255]) &&
                preview.Normals.SequenceEqual(modified.Normals),
                "A WebP or KTX2 preview changed RGB, alpha, normal, roughness or metallic samples.");
            using (var pair=new GraphMap(FlatBc5Dds(),source:true))
            {
                var maps=new Dictionary<string,GraphMap>(fork.Maps) { [pair.Digest]=pair };
                var both=graph.Set(1,graph.Current(2,1) with {Map=pair.Digest});
                both=both.Set(1,both.Current(3,1) with {Map=pair.Digest});
                var test=new SurfaceProgram(both,1,maps).Bake(8,session.Token);
                Require(test.Normals.AsSpan(0,4).SequenceEqual((ReadOnlySpan<byte>)[128,128,255,255]) &&
                    test.Packed[2]==128 && test.Packed[3]==0,
                    "BC5 preview changed normal direction or a shared scalar channel.");
            }
            var result=await book.Publish(fork with {Graph=graph},session.Tools.Status().Revision,session.Token);
            Require(result.BakedOutputs==0,"Publishing baked a direct WebP, DDS or KTX2 map to a square texture.");
            string file=Path.Combine(Path.GetDirectoryName(session.Game!.Assets)!,result.Document.Origin!.Source);
            var document=JsonNode.Parse(File.ReadAllText(file))!;
            var required=document["extensionsRequired"]!.AsArray().Select(e=>e!.GetValue<string>()).ToHashSet();
            var images=document["images"]!.AsArray().Select(e=>Path.GetExtension(e!["uri"]!.GetValue<string>())).ToArray();
            Require(required.Contains("EXT_texture_webp") && required.Contains("KHR_texture_basisu") &&
                required.Contains("MSFT_texture_dds") && images.Count(s=>s==".dds")==1 &&
                images.Count(s=>s==".ktx2")==2 && images.Count(s=>s==".webp")==2,
                "The published glTF lost a compressed image declaration or duplicated shared image bytes.");
            copy=ulong.Parse(result.Document.Graph.Instances[0].Material);
            edited=ulong.Parse(result.Document.Graph.Instances[1].Material);
            using var exported=Host.ReadSource(session,copy,session.Token);
            CompareInputs(input,exported,"Publishing direct WebP and KTX2 inputs");
            using var changed=Host.ReadSource(session,edited,session.Token);
            Check(changed,variant);
            var matte=ModelAssets(p).Single(a=>a.Kind==AssetKind.Material && a.Name=="Independent").Id;
            using (var before=Host.ReadSource(session,matte,session.Token)) CheckIndependent(before,false);
            using var draft=book.Fork(matte,"Green matte",session.Token);
            var native=draft.Graph.Native!;
            var green=native with {Scalars=native.Scalars with
                {Opacity=native.Scalars.Opacity! with {Channel=1,Invert=true}}};
            var update=draft.Graph with {Channels=draft.Graph.Channels! with {Native=green}};
            // These are base layers only. The independent mask is applied at
            // its own coordinates during rendering, never in the base swatch.
            var swatch=new SurfaceProgram(update,0,draft.Maps).Bake(8,session.Token);
            Require(BakedSurface.Read(session,matte).Base[3]==128 && swatch.Base[3]==128,
                "Base color consumed its image alpha as well as an independent matte.");
            var panel=ModelAssets(p).Single(a=>a.Kind==AssetKind.Mesh && a.Name=="Matte panel").Id;
            void ExpectAlpha(BakedSurface surface,int alpha)
            {
                var image=Host.DrawGraph(session,panel,surface,64,0,0);
                var coverage=image.Where((value,i)=>i%4==3 && value!=0).ToArray();
                Require(coverage.Length>256 && coverage.All(value=>value==alpha),
                    $"Expected opacity {alpha} across the matte. Saw {string.Join(',',coverage.Distinct().Take(8))}.");
            }
            // The first WebP texel has A=96 and G=33. Reapply the same
            // selector and scaling equations independently of the preview.
            ExpectAlpha(new SurfaceProgram(draft.Graph,0,draft.Maps).Bake(8,session.Token),36);
            // The authored factor is .5 even though the base swatch holds
            // byte 128. Rounding that factor before the mask yields 84.
            ExpectAlpha(swatch,83);
            foreach (bool signed in new[]{false,true})
            {
                using var inputMap=new GraphMap(ExtendedDds(signed),source:true);
                var plane=inputMap.Working(8,0,false,false);
                var sampled=plane.Pixel(0,0,false);
                float x=-64f/127,y=32f/127;
                Require(inputMap.Floating && inputMap.HighPrecision && inputMap.RedGreen==signed &&
                    inputMap.WorkingBytes(8)==8*8*16 &&
                    sampled==(signed ? new System.Numerics.Vector4(x,y,0,1) : new(4,-2,.5f,1)),
                    "The Studio graph clipped signed or HDR samples, or applied an sRGB transfer.");
                if (signed)
                {
                    var n=inputMap.Working(8,0,true,false,normal:true).Pixel(0,0,true);
                    Require(Math.Abs(n.X-(x+1)*.5f)<1e-7f && Math.Abs(n.Y-(y+1)*.5f)<1e-7f &&
                        Math.Abs(n.Z-(1+MathF.Sqrt(1-x*x-y*y))*.5f)<2e-7f,
                        "A signed tangent normal was filtered as a data pair.");
                }
                // Both inputs produce alpha near 0.1875 after linear
                // bias, gain, inversion, scale and the base factor.
                var external=green with {Scalars=green.Scalars with
                    {Opacity=green.Scalars.Opacity! with {Channel=0,Map=inputMap.Digest}},
                    Adjustments=new([new(11,signed ? .75f : 0,signed ? .5f : .125f)],1)};
                var material=update with {Channels=update.Channels! with {Native=external}};
                var inputs=new Dictionary<string,GraphMap>(draft.Maps){[inputMap.Digest]=inputMap};
                ExpectAlpha(new SurfaceProgram(material,0,inputs).Bake(8,session.Token),48);
                using var extended=book.Fork(original,signed ? "Signed color" : "HDR color",session.Token);
                extended.Maps.Add(inputMap.Digest,new GraphMap(ExtendedDds(signed),source:true));
                var plugged=extended.Graph.Change(extended.Graph.Current(1,0) with {Map=inputMap.Digest});
                var direct=await book.Publish(extended with {Graph=plugged},session.Tools.Status().Revision,session.Token);
                ulong publishedId=ulong.Parse(direct.Document.Graph.Instances[0].Material);
                using (var unchanged=Host.ReadSource(session,publishedId,session.Token))
                    Require(direct.BakedOutputs==0 && unchanged?.Color.Digest==inputMap.Digest,
                        "A directly connected signed or HDR source changed during publication.");
                var previous=direct.Document.Graph;
                var repeat=previous.Change(previous.Current(1,0) with {Value=2});
                var baked=await book.Publish(direct.Document with {Graph=repeat},session.Tools.Status().Revision,session.Token);
                using var computed=Host.ReadSource(session,publishedId,session.Token);
                Require(baked.BakedOutputs==1 && computed?.Color is {Floating:true,Width:32,Height:32} outputMap &&
                    outputMap.Working(32,0,false,false).Pixel(0,0,false)==sampled,
                    "A computed graph output quantized signed or HDR values.");
                extendedOutputs.Add((publishedId,inputMap.Digest,computed!.Color.Digest,sampled));
            }
            var cutout=swatch with {Channels=swatch.Channels with {Blend=0},Cutoff=.326f};
            ExpectAlpha(cutout,255);
            Require(Host.DrawGraph(session,panel,cutout with {Cutoff=.327f},64,0,0).All(value=>value==0),
                "The alpha cutoff used a rounded base byte instead of the independent factor.");
            var halo=green with {Adjustments=new([],.25f)};
            var softened=update with {Channels=update.Channels! with {Native=halo}};
            ExpectAlpha(new SurfaceProgram(softened,0,draft.Maps).Bake(8,session.Token),21);
            // At the exact center of this odd-sized panel, U=.5. Applying
            // .478 + .044*U after interpolation rounds to .5, whereas
            // interpolating pretransformed vertices gives .49999997.
            // The inverted green mask turns on at the nearest-tap boundary.
            var maskPlane=new ushort[8*8*4];
            for (int y=0;y<8;y++) for (int x=0;x<4;x++) maskPlane[4*(y*8+x)+1]=ushort.MaxValue;
            var edge=swatch with {Opacity=swatch.Opacity! with
                {Pixels=maskPlane,Mappings=[new(0,0,0,1,1,0),new(0,.478f,.125f,.044f,0,0)]}};
            var taps=Host.DrawGraph(session,panel,edge,125,0,0);
            const int center=4*(62*125+62)+3;
            Require(taps[center-4]==0 && taps[center]==96 && taps[center+4]==96,
                "The opacity transform moved the nearest sample across a texel boundary.");
            // Repeat the boundary on the color socket with a uniform mask.
            // Pretransforming triangle corners would leave the center dark.
            var split=new byte[8*8*4];
            for (int i=0;i<64;i++)
            {
                if (i%8>=4) split.AsSpan(4*i,3).Fill(255);
                split[4*i+3]=128;
            }
            var boundary=swatch with {Base=split,Opacity=swatch.Opacity! with
                {Pixels=new ushort[8*8*4],Mappings=[new(0,.478f,.125f,.044f,0,0),new(0,0,0,1,1,0)]}};
            var rgb=Host.DrawGraph(session,panel,boundary,125,0,0);
            int Energy(int at)=>rgb[at-3]+rgb[at-2]+rgb[at-1];
            Require(rgb[center]==96 && Energy(center)>Energy(center-4)+15 &&
                    Math.Abs(Energy(center)-Energy(center+4))<10,
                "The color transform moved the nearest sample across a texel boundary.");
            foreach (int value in new[]{1,2})
            {
                var faint=green with {Scalars=green.Scalars with
                    {Opacity=green.Scalars.Opacity! with {Scale=value*.01f}}};
                var low=update with {Channels=update.Channels! with {Native=faint}};
                ExpectAlpha(new SurfaceProgram(low,0,draft.Maps).Bake(8,session.Token),value);
            }
            // The second WebP has G=128. Skipping this operand would yield
            // 66 instead of 57 after mixing, gain, bias, inversion and scale.
            using var operand=new GraphMap(normal,source:true);
            var layerMaps=new Dictionary<string,GraphMap>(draft.Maps){[operand.Digest]=operand};
            var blend=new SourceExpressions([
                new(11,SourceStep.Primary,null,1),
                new(11,SourceStep.Sample,new(operand.Digest,16),1)
                    {VertexStream=0,Affine=new(0,0,.0625f,0,0,.0625f)},
                new(11,6,null,.5f)
            ],0,0,1,1){BaseColorRGBOnly=true};
            var layers=green with {Expressions=blend,
                Mappings=new([new(0,0,0,1,1,0),new(0,.0625f,.125f,0,0,0)]),
                Adjustments=new([new(11,.25f,.5f)],1)};
            var layered=update with {Channels=update.Channels! with {Native=layers}};
            ExpectAlpha(new SurfaceProgram(layered,0,layerMaps).Bake(8,session.Token),57);
            Require(swatch.Base[3]==128,"Preview rendering modified the raw base channel.");
            var published=await book.Publish(draft with {Graph=update},session.Tools.Status().Revision,session.Token);
            Require(published.BakedOutputs==0,"Editing only opacity baked a duplicate texture.");
            independent=ulong.Parse(published.Document.Graph.Instances[0].Material);
            using (var after=Host.ReadSource(session,independent,session.Token)) CheckIndependent(after,true);
            bool assigned=false,assignedMatte=false;
            for (uint i=0;i<p.State.Count;i++)
            {
                var target=p.At(i);
                if (target.Mesh is not {} mesh ||
                    !mesh.Materials.Contains(original) && !mesh.Materials.Contains(matte)) continue;
                assigned|=mesh.Materials.Contains(original);
                assignedMatte|=mesh.Materials.Contains(matte);
                ulong[] updated=mesh.Materials.Select(id=>id==original ? edited : id==matte ? independent : id).ToArray();
                p.SetComponents(p.State.Revision,target.Id,new(mesh.Asset,updated),target.Camera,target.Light);
            }
            Require(assigned && assignedMatte,"An edited material was never assigned.");
            session.Refresh();
            await session.Save();
        }
        using (var session=Start())
        {
            await session.Start();
            Require(session.StartupIssue==null,session.StartupIssue+" "+session.CompilerOutput);
            using var graph=new GraphLibrary(session).Open(edited,session.Token);
            var active=graph.Graph.Current(1,1);
            Require(graph.Maps[active.Map!].ReadBytes(bytes=>bytes.SequenceEqual(variant)),
                "Reopening an edited KTX2 instance lost the selected image.");
            using var current=Host.ReadSource(session,edited,session.Token);
            Check(current,variant);
            using var matte=new GraphLibrary(session).Open(independent,session.Token);
            using var reopened=Host.ReadSource(session,independent,session.Token);
            CheckIndependent(reopened,true);
            Require(matte.Graph.Native==reopened!.Properties,"Graph reload changed the independent opacity socket.");
            await ExportModel(session,output,ModelSnapshot(session.Project));
            string directory=At("Published");
            Require(File.Exists(Path.Combine(directory,"licenses","TextureCodecs.txt")),
                "Export did not include the texture decoder licenses.");
            using var scripts=new ScriptSource(Path.Combine(directory,"Scripts","Game.dll"));
            using var packed=scripts.Open(Path.Combine(directory,"Assets","Game.scene.json"),null,
                Path.Combine(directory,"Assets","Game.cpack"),session.Game!.Id);
            using var first=Host.ReadSource(packed,copy,session.Token,out _);
            using var second=Host.ReadSource(packed,edited,session.Token,out _);
            Check(first,color);
            CompareInputs(current,second,"Reading a KTX2 variant from the Player pack");
            using var third=Host.ReadSource(packed,independent,session.Token,out _);
            CheckIndependent(third,true);
            CompareInputs(reopened,third,"Reading an independent opacity socket from the Player pack");
            foreach (var outputMap in extendedOutputs)
            {
                using var restored=new GraphLibrary(session).Open(outputMap.Material,session.Token);
                Require(restored.Maps.TryGetValue(outputMap.Source,out var source) && source.Floating &&
                    source.Working(8,0,false,false).Pixel(0,0,false)==outputMap.Value,
                    "Reopening an edited graph lost its signed or HDR source.");
                using var editable=Host.ReadSource(session,outputMap.Material,session.Token);
                using var player=Host.ReadSource(packed,outputMap.Material,session.Token,out _);
                Require(player?.Color is {Floating:true,Width:32,Height:32} plane &&
                    plane.Digest==outputMap.Published && plane.Working(32,0,false,false).Pixel(0,0,false)==outputMap.Value,
                    "The Player pack changed a signed or HDR graph output.");
                CompareInputs(editable,player,"Reading a floating-point material from the Player pack");
            }
        }
        Console.WriteLine("Passed BC5 SNORM and RGBA16F graph sources, computed edits, reload and Player pack.");
        Console.WriteLine("Passed DDS, WebP and KTX2 import, graph edit, publication, reload, export and Player source recovery.");
        Console.WriteLine("Passed zero-step independent RGB and opacity, shared RGBA, channel edit, reload and Player pack.");
        return 0;
    }
}
