using Cosmic.Studio;
using Cosmic.Tools;
using SkiaSharp;
using System.Text.Json;

namespace Cosmic.OrbitChecks;

internal static partial class Checks
{
    // One pair uses separate samplers and UV sets, the other shares both.
    // The sample covers transparent diffuse, nonzero RGB at zero gloss,
    // a grazing normal and lighting channels independent of reflectance.
    private static string SpecularPanel(string output)
    {
        using (var data=new BinaryWriter(File.Create(Path.Combine(output,"Panel.bin"))))
        {
            foreach (float n in new float[]{-1,-1,0,1,-1,0,1,1,0,-1,1,0,0,0,1,0,1,1,0,1,1,0,0,0,0,1,1,1}) data.Write(n);
            foreach (ushort n in new ushort[]{0,1,2,0,2,3}) data.Write(n);
            foreach (float n in new float[]{1,-1,0,3,-1,0,3,1,0,1,1,0}) data.Write(n);
            for (int i=0;i<4;i++) {data.Write(0f);data.Write(0f);data.Write(1f);}
            for (int i=0;i<4;i++) {data.Write(0f);data.Write(1f);data.Write(0f);data.Write(1f);}
            for (int i=0;i<4;i++) data.Write(new byte[]{255,0,0,255});
        }
        void Map(string name,byte[] pixels)=>File.WriteAllBytes(Path.Combine(output,name),GraphMap.Encode(pixels,2));
        Map("Diffuse.png",[18,80,40,210,210,14,30,192,60,150,240,128,20,48,136,250]);
        Map("Specular.png",[255,65,215,0,25,205,127,255,36,110,243,125,98,9,147,30]);
        Map("Normal.png",[7,138,127,255,128,127,255,255,136,158,183,255,124,111,250,255]);
        File.WriteAllBytes(Path.Combine(output,"Dot.png"),SurfaceImages.Encode16([1,2,127,128,255,254,64,63],1,1,default));
        using (var wide=new SKBitmap(8192,137))
        {
            wide.Erase(new SKColor(82,141,230));
            for (int x=0;x<wide.Width;x++)
                wide.SetPixel(x,x%wide.Height,new SKColor((byte)x,(byte)(x>>5),61));
            using var image=wide.Encode(SKEncodedImageFormat.Jpeg,96);
            File.WriteAllBytes(Path.Combine(output,"Wide.jpg"),image.ToArray());
        }
        string source=Path.Combine(output,"Panel.gltf");
        File.WriteAllText(source,"""
        {
          "asset":{"version":"2.0"},"scene":0,"scenes":[{"nodes":[0,1]}],
          "extensionsUsed":["KHR_materials_pbrSpecularGlossiness","KHR_materials_emissive_strength",
            "KHR_materials_clearcoat","KHR_materials_transmission","KHR_materials_ior","COSMIC_material_maps",
            "KHR_texture_transform"],
          "extensionsRequired":["KHR_materials_pbrSpecularGlossiness","COSMIC_material_maps"],
          "nodes":[{"mesh":0,"name":"Panel"},{"mesh":1,"name":"Swatches","translation":[0,-2,0]}],
          "buffers":[{"uri":"Panel.bin","byteLength":300}],
          "bufferViews":[{"buffer":0,"byteLength":48},{"buffer":0,"byteOffset":48,"byteLength":32},
            {"buffer":0,"byteOffset":80,"byteLength":32},{"buffer":0,"byteOffset":112,"byteLength":12},
            {"buffer":0,"byteOffset":124,"byteLength":48},{"buffer":0,"byteOffset":172,"byteLength":48},
            {"buffer":0,"byteOffset":220,"byteLength":64},{"buffer":0,"byteOffset":284,"byteLength":16}],
          "accessors":[{"bufferView":0,"count":4,"componentType":5126,"type":"VEC3","min":[-1,-1,0],"max":[1,1,0]},
            {"bufferView":1,"count":4,"componentType":5126,"type":"VEC2"},
            {"bufferView":2,"count":4,"componentType":5126,"type":"VEC2"},
            {"bufferView":3,"count":3,"componentType":5123,"type":"SCALAR"},
            {"bufferView":3,"byteOffset":6,"count":3,"componentType":5123,"type":"SCALAR"},
            {"bufferView":4,"count":4,"componentType":5126,"type":"VEC3","min":[1,-1,0],"max":[3,1,0]},
            {"bufferView":5,"count":4,"componentType":5126,"type":"VEC3"},
            {"bufferView":6,"count":4,"componentType":5126,"type":"VEC4"},
            {"bufferView":7,"count":4,"componentType":5121,"normalized":true,"type":"VEC4"}],
          "images":[{"uri":"Diffuse.png"},{"uri":"Specular.png"},{"uri":"Normal.png"},{"uri":"Wide.jpg"},{"uri":"Dot.png"}],
          "samplers":[{"magFilter":9728,"minFilter":9728,"wrapS":33071,"wrapT":33648}],
          "textures":[{"source":0,"sampler":0},{"source":1},{"source":1,"sampler":0},{"source":2,"sampler":0},
            {"source":3,"sampler":0},{"source":4}],
          "materials":[{"name":"Paint","doubleSided":true,"alphaMode":"BLEND","normalTexture":{"index":3},
            "emissiveFactor":[0.125,0.25,1],"emissiveTexture":{"index":1},
            "occlusionTexture":{"index":0,"texCoord":1,"strength":0.5},
            "extensions":{"KHR_materials_emissive_strength":{"emissiveStrength":4},
              "COSMIC_material_maps":{"roughnessFactor":0.375},
              "KHR_materials_pbrSpecularGlossiness":{"diffuseTexture":{"index":4},
                "diffuseFactor":[0.5,0.75,1,0.625],
                "specularGlossinessTexture":{"index":1,"texCoord":1}}}},
            {"name":"Foil","extensions":{
              "COSMIC_material_maps":{"heightTexture":{"index":4,"channel":"l","scale":-0.7,"invert":true,"texCoord":1},
                "shininessTexture":{"index":2,"channel":"a","scale":300},"metallicFactor":0.625},
              "KHR_materials_pbrSpecularGlossiness":{
              "diffuseTexture":{"index":0},"specularGlossinessTexture":{"index":2},"glossinessFactor":0.5}}},
            {"name":"Pane","pbrMetallicRoughness":{"baseColorTexture":{"index":4},
              "metallicRoughnessTexture":{"index":0},"metallicFactor":0.2,"roughnessFactor":0.75},
              "occlusionTexture":{"index":0,"strength":0},"emissiveTexture":{"index":1},
              "normalTexture":{"index":3,"scale":0.45},"extensions":{
              "KHR_materials_clearcoat":{"clearcoatFactor":0.65,"clearcoatRoughnessFactor":0.125,
                "clearcoatTexture":{"index":1,"texCoord":1},
                "clearcoatRoughnessTexture":{"index":0,
                  "extensions":{"KHR_texture_transform":{"offset":[0.125,0.25]}}},
                "clearcoatNormalTexture":{"index":3,"scale":0.6,
                  "extensions":{"KHR_texture_transform":{"rotation":0.125}}}},
              "KHR_materials_transmission":{"transmissionFactor":0.3,"transmissionTexture":{"index":1,
                "extensions":{"KHR_texture_transform":{"scale":[0.5,2]}}}},
              "KHR_materials_ior":{"ior":1.65}}},
            {"name":"Dot","doubleSided":true,"pbrMetallicRoughness":{"baseColorTexture":{"index":5},
              "baseColorFactor":[0.125,0.3,1,0.875],"metallicFactor":0.3125}},
            {"name":"Factors","pbrMetallicRoughness":{"baseColorFactor":[0.123456,0.5,0.888,1],
              "metallicFactor":0.1875,"roughnessFactor":0.875}}],
          "meshes":[{"name":"Plate","primitives":[
            {"attributes":{"POSITION":0,"TEXCOORD_0":1,"TEXCOORD_1":2},"indices":3,"material":0},
            {"attributes":{"POSITION":0,"TEXCOORD_0":1,"TEXCOORD_1":2},"indices":4,"material":1},
            {"attributes":{"POSITION":5,"TEXCOORD_0":1,"TEXCOORD_1":2},"indices":3,"material":2}]},
            {"name":"Swatches","primitives":[
            {"attributes":{"POSITION":0,"NORMAL":6,"TANGENT":7,"COLOR_0":8,"TEXCOORD_0":1},"indices":3,"material":3},
            {"attributes":{"POSITION":0,"NORMAL":6,"COLOR_0":8,"TEXCOORD_0":1},"indices":4,"material":4}]}]
        }
        """);
        return source;
    }

    private static void CompareSpecular(BakedSurface before,BakedSurface after,string step,bool lighting)
    {
        Require(before.Profile==after.Profile && before.Channels==after.Channels && before.Cutoff==after.Cutoff,
            step+" changed surface properties, emission or sampling.");
        Require(before.Base.SequenceEqual(after.Base),step+" changed diffuse or opacity.");
        Require(before.Reflectance!=null && after.Reflectance!=null && before.Reflectance.SequenceEqual(after.Reflectance),
            step+" changed specular color.");
        Require(before.Layers.SequenceEqual(after.Layers),step+" changed glossiness.");
        Require(before.Packed.SequenceEqual(after.Packed),step+" changed normal or roughness.");
        if (lighting) Require((before.Lighting ?? []).SequenceEqual(after.Lighting ?? []),step+" changed lighting.");
    }

    private static void CompareInputs(SourceInputs? source,SourceInputs? published,string step)
    {
        Require(source?.Properties==published?.Properties && source?.Channels==published?.Channels &&
            source?.FrontOnly==published?.FrontOnly && source?.Cutoff==published?.Cutoff &&
            source?.Profile==published?.Profile && source?.Paired==published?.Paired &&
            source?.Color.Digest==published?.Color.Digest && source?.Finish.Digest==published?.Finish.Digest &&
            source?.Normal.Digest==published?.Normal.Digest &&
            (source==null || source.Maps.Keys.ToHashSet().SetEquals(published!.Maps.Keys)),
            step+" changed original image bytes, factors, scalar bindings or sampling.");
    }

    private static int SpecularGraph(string output,string? input)
    {
        if (Path.Exists(output)) throw new IOException("Choose a fresh specular material test directory.");
        Directory.CreateDirectory(output);
        if (input==null) SourcePrecisionChecks(output);
        string project=Path.Combine(output,"Project"),evidence=Path.Combine(output,"Checks");
        GameWorkspace.FromModel(project,"Specular review",new(input ?? SpecularPanel(output),input==null ? 128 : 512,0))
            .GetAwaiter().GetResult();
        return Program.Launch(["--project",project,"--trust-project","--validation","--raster",
            "--cache",Path.Combine(output,"Cache"),"--profile",Path.Combine(output,"Profile"),"--check",evidence],async host=>
        {
            var s=host.Session;
            ModelTimings(evidence,"Started");
            var p=s.Project;
            var book=new GraphLibrary(s);
            var pairs=new List<ulong>();
            bool film=false;
            foreach (var item in ModelAssets(p).Where(a=>a.Kind==AssetKind.Material).ToArray())
            {
                var native=BakedSurface.Read(s,item.Id);
                if (native.Reflectance==null && (input!=null || item.Name!="Pane")) continue;
                var source=Host.ReadSource(s,item.Id,s.Token);
                if (input==null && item.Name=="Pane" && source!=null)
                {
                    // Nine maps share four files. The last reference must
                    // still fit after the fourth file uses the final byte.
                    Require(source.Maps.Count==4 && source.Properties.ExtraMaps().Count()==6,
                        "The shared material fixture lost a binding.");
                    long bytes=source.Maps.Values.Sum(map=>map.Bytes);
                    CompareInputs(source,Host.ReadSource(s,item.Id,s.Token,out _,bytes),"Shared image budget");
                    try
                    {
                        Host.ReadSource(s,item.Id,s.Token,out _,bytes-1);
                        throw new Exception("A material over its image budget succeeded.");
                    }
                    catch (InvalidDataException) {}
                }
                var copy=book.Fork(item.Id,"Fork "+item.Id,s.Token);
                if (native.Reflectance==null)
                {
                    Require(source?.Properties is {Film:{Coat:0.65f,Transmission:0.3f,Ior:1.65f},
                        Finish:{X:0.75f,Y:0.2f},NormalScale:0.45f},"Film or PBR factors were omitted.");
                    var paneMaterial=await book.Publish(copy,s.Tools.Status().Revision,s.Token);
                    ulong id=ulong.Parse(paneMaterial.Document.Graph.Instances[0].Material);
                    CompareInputs(source,Host.ReadSource(s,id,s.Token),"Clearcoat and transmission");
                    film=true;
                    continue;
                }
                Require(copy.Graph.Version==(source==null ? 3 : 4) && copy.Graph.SpecularGlossiness,"Missing specular workflow.");
                if (source!=null)
                {
                    var direct=SourceMaterial.Direct(copy.Graph,0);
                    Require(copy.Graph.Native==source.Properties && copy.Maps.Keys.ToHashSet().SetEquals(source.Maps.Keys) &&
                        copy.Graph.Current(direct.Color,0).Map==source.Color.Digest &&
                        copy.Graph.Current(direct.Finish,0).Map==source.Finish.Digest &&
                        copy.Graph.Current(direct.Normal,0).Map==source.Normal.Digest,"Fork changed native source images.");
                }
                if (source==null || input==null)
                {
                    var result=new SurfaceProgram(copy.Graph,0,copy.Maps).Bake(native.Side,s.Token);
                    CompareSpecular(native,result,"Fork of "+item.Name,false);
                }
                pairs.Add(item.Id);
                if (input==null && item.Name=="Foil")
                {
                    Require(native.Channels.ColorSampler==native.Channels.SurfaceSampler &&
                        native.Reflectance[0]==255 && native.Layers[3]==0,"Zero gloss erased the independent RGB channels.");
                    Require(source?.Properties is {Scalars.MetallicFactor:0.625f,Scalars.Height:{Channel:4,Scale:-0.7f,Invert:true,Sampler:>=256},
                        Scalars.Shininess:{Scale:300}},"Scalar source bindings were omitted.");
                    var foil=await book.Publish(copy,s.Tools.Status().Revision,s.Token);
                    ulong id=ulong.Parse(foil.Document.Graph.Instances[0].Material);
                    CompareInputs(source,Host.ReadSource(s,id,s.Token),"Scalar maps");
                    CompareSpecular(native,BakedSurface.Read(s,id),"Scalar maps",true);
                }
            }
            Require(pairs.Count>0 && (input!=null || pairs.Count==2 && film),"Expected specular and film materials.");
            ulong original=pairs[0];
            var before=BakedSurface.Read(s,original);
            var originalSource=Host.ReadSource(s,original,s.Token);
            if (input==null) Require(originalSource is {Color:{Width:8192,Height:137,Suffix:".jpg"},
                Properties.Color:{X:0.5f,Y:0.75f,W:0.625f},Properties.Scalars.RoughnessFactor:0.375f},
                "The rectangular JPEG or its live factors changed.");
            if (input==null) Require(before.Channels is {Blend:1,Lighting:1,Blue:4,SurfaceSampler:>=256,OcclusionSampler:>=256} &&
                before.Packed[0]==0 && before.Packed[1]==116,"Fixture lost UV1, alpha, emission or its grazing normal.");
            host.Invoke("materials");
            var pane=host.Materials;
            await pane.Open(original,true);
            var graph=pane.Document.Graph;
            pane.Select(graph.Nodes.Single(n=>n.Op==SurfaceOp.Output).Id);
            Require(graph.Ports(SurfaceOp.Output,0).SequenceEqual(["Diffuse","Glossiness","Specular RGB","Normal"]) &&
                pane.Pins.Length==4,"Wrong output controls.");
            foreach (var invalid in new[]{graph with {Version=2},graph.WithProfile(0,SurfaceProfile.New(SurfaceModel.Unlit))})
            {
                try {invalid.Order();throw new Exception("Allowed a graph to discard its specular workflow.");}
                catch (InvalidDataException) {}
            }
            var downgraded=graph with {Version=2,Channels=null};
            try {downgraded.CheckWorkflow(graph);throw new Exception("Allowed a fork to lose its source channels.");}
            catch (InvalidDataException) {}
            await Until(()=>pane.PreviewReady,"The paired swatch did not render.");
            await pane.Check();
            Require(pane.Proof!=null,"Missing paired GPU check.");
            File.WriteAllBytes(Path.Combine(evidence,"Shader.json"),JsonSerializer.SerializeToUtf8Bytes(pane.Proof,Json));
            await Flush();
            StudioWindow.Capture(host.Shell,Path.Combine(evidence,"Specular.png"));
            var variantMap=Path.Combine(output,"Override.png");
            File.WriteAllBytes(variantMap,GraphMap.Encode([48,251,90,176],1));
            pane.AddInstance("Green reflection");
            await pane.AttachTexture(2,variantMap);
            Require(pane.Document.Graph.Version==graph.Version,"A texture override downgraded the graph.");
            await pane.Publish();
            var published=pane.Document.Graph;
            ulong fork=ulong.Parse(published.Instances[0].Material);
            ulong variant=ulong.Parse(published.Instances[1].Material);
            var reopened=book.Open(variant,s.Token);
            Require(reopened.Graph.Channels==graph.Channels && reopened.Graph.Current(2,0).Map!=reopened.Graph.Current(2,1).Map,
                "Reopening lost the shared recipe or instance override.");
            var revised=await book.Publish(reopened,s.Tools.Status().Revision,s.Token);
            Require(originalSource==null || revised.BakedOutputs==0,"A direct texture assignment was unnecessarily baked.");
            Require(revised.Document.Graph.Instances.Select(i=>i.Material).SequenceEqual(published.Instances.Select(i=>i.Material)),
                "Republishing changed the assigned material IDs.");
            using (var recipe=JsonDocument.Parse(File.ReadAllBytes(s.Game!.Assets)))
            {
                var row=recipe.RootElement.GetProperty("sources").EnumerateArray().Single(source=>
                    source.GetProperty("file").GetString()==revised.Document.Origin!.Source);
                var keys=row.GetProperty("materials").EnumerateArray().Select(m=>m.GetProperty("binding").GetString());
                Require(keys.Distinct().Count()==2,"Each graph instance needs its own source binding.");
            }
            var retained=BakedSurface.Read(s,fork);
            CompareSpecular(before,retained,"Publication",true);
            CompareInputs(originalSource,Host.ReadSource(s,fork,s.Token),"Publication");
            var altered=BakedSurface.Read(s,variant);
            var factor=originalSource?.Properties.Finish ?? new SourceFactor(1,1,1,1);
            static byte Tint(byte channel,float factor)=>GraphMap.Srgb(GraphMap.Linear(channel)*factor);
            byte[] expected=[Tint(48,factor.X),Tint(251,factor.Y),Tint(90,factor.Z),255];
            Require(before.Base.SequenceEqual(altered.Base) && before.Channels==altered.Channels &&
                (before.Lighting ?? []).SequenceEqual(altered.Lighting ?? []) && altered.Reflectance!=null &&
                altered.Reflectance.Take(4).SequenceEqual(expected) && altered.Packed[2]==GraphMap.Unit(1-factor.W*(176/255f)) &&
                altered.Packed[3]==0,"Specular overrides changed diffuse, lighting, gloss or metallic.");
            if (input==null)
            {
                var tint=retained with {Reflectance=altered.Reflectance};
                Require(!Host.DrawGraph(s,0,retained,128,0,0).SequenceEqual(Host.DrawGraph(s,0,tint,128,0,0)),
                    "The swatch ignored a change in specular color at unchanged glossiness.");
                // Edit the diffuse multiplier and replace the gloss channel
                // with a scalar. Only the specular output needs a new bake.
                var previous=revised.Document.Graph;
                var settings=previous.Native!;
                var edited=previous.Change(new(4,SurfaceOp.Number,"Glossiness",228,143,[],0.25f)) with
                {
                    Channels=previous.Channels! with {Native=settings with {Color=settings.Color with {X=0.25f}}}
                };
                var modified=await book.Publish(revised.Document with {Graph=edited},s.Tools.Status().Revision,s.Token);
                Require(modified.BakedOutputs==2,"A glossiness edit should bake one output per instance.");
                var changed=Host.ReadSource(s,fork,s.Token)!;
                var changedPixels=BakedSurface.Read(s,fork);
                Require(changed.Color.Digest==originalSource!.Color.Digest && changed.Properties.Color.X==0.25f &&
                    changed.Normal.Digest==originalSource.Normal.Digest && changed.Finish is {Width:128,Height:128} &&
                    changedPixels.Packed[2]==191 && !changedPixels.Base.SequenceEqual(before.Base),
                    "Editing a factor and one output resampled other inputs or discarded a source change.");
                await book.Publish(modified.Document with {Graph=previous},s.Tools.Status().Revision,s.Token);
                CompareInputs(originalSource,Host.ReadSource(s,fork,s.Token),"Restoring the original graph");
            }
            var target=Enumerable.Range(0,(int)p.State.Count).Select(i=>p.At((uint)i))
                .First(o=>o.Mesh?.Materials.Contains(original)==true);
            var mesh=target.Mesh!;
            p.SetComponents(p.State.Revision,target.Id,new(mesh.Asset,mesh.Materials.Select(m=>m==original ? fork : m).ToArray()),
                target.Camera,target.Light);
            s.Refresh();
            await s.Save();
            host.Dock.Show("scene");
            s.Select(target.Id);
            host.Scene.FrameSelected();
            await Until(()=>host.Scene.Failed || host.Scene.Displayed==host.Scene.CameraVersion &&
                host.Scene.Shown.Stamp==p.State.Revision,"The published material did not render.",180);
            Require(!host.Scene.Failed && host.Scene.Shown.Errors==0,"Invalid published frame.");
            await Flush();
            StudioWindow.Capture(host.Shell,Path.Combine(evidence,"Published.png"));
            var saved=ModelSnapshot(p);
            File.WriteAllBytes(Path.Combine(output,"Saved.json"),saved);
            await VerifyModelExport(s,output,saved,raster:true);
            ModelTimings(evidence,"Verified");
            Console.WriteLine($"Verified {pairs.Count} specular graph forks, shader, texture override, publication and export.");
        });
    }
}
