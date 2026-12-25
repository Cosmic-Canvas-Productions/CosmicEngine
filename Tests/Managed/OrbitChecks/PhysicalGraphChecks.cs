using Avalonia.Automation;
using Avalonia.Controls;
using Avalonia.Input;
using Avalonia.VisualTree;
using Cosmic.Studio;
using Cosmic.Tools;
using System.Security.Cryptography;
using System.Text.Json;
using System.Text.Json.Nodes;

namespace Cosmic.OrbitChecks;

internal static partial class Checks
{
    // One ordinary scene uses the full set of physical layers. Every
    // texture in the layered material has a separate UV stream. The eleven
    // extension maps alias several base channels and one another,
    // sometimes with different filtering or transfer functions.
    private static readonly string[] PhysicalExtensions=
    [
        "KHR_materials_specular","KHR_materials_volume","KHR_materials_sheen","KHR_materials_anisotropy",
        "KHR_materials_iridescence","KHR_materials_diffuse_transmission","KHR_materials_dispersion",
        "KHR_materials_retroreflection"
    ];

    // Three identical quads reference primary, secondary and extended
    // coordinates. UV0 points at red, UV1 and UV13 point at green, UVs
    // missing from the mesh would point at transparent black.
    private static void CalibrationScene(string output,JsonNode gltf,JsonNode attributes)
    {
        int ConstantUv(float u,float v)
        {
            var views=gltf["bufferViews"]!.AsArray();
            var accessors=gltf["accessors"]!.AsArray();
            using var file=new BinaryWriter(File.Open(Path.Combine(output,"Panel.bin"),FileMode.Append));
            int start=checked((int)file.BaseStream.Position);
            for (int i=0;i<4;i++) {file.Write(u);file.Write(v);}
            gltf["buffers"]![0]!["byteLength"]=start+32;
            views.Add(new JsonObject {["buffer"]=0,["byteOffset"]=start,["byteLength"]=32});
            accessors.Add(new JsonObject {["bufferView"]=views.Count-1,["count"]=4,["componentType"]=5126,["type"]="VEC2"});
            return accessors.Count-1;
        }
        int red=ConstantUv(.75f,.25f),green=ConstantUv(.25f,.75f);
        var probe=attributes.DeepClone();
        probe["POSITION"]=0;
        for (int i=0;i<24;i++) probe["TEXCOORD_"+i]=i is 1 or 13 ? green : red;
        var meshes=gltf["meshes"]!.AsArray();
        JsonObject Piece(int indices)=>new() {["attributes"]=probe.DeepClone(),["indices"]=indices,["material"]=2};
        meshes.Add(new JsonObject {["name"]="Bindings",["primitives"]=new JsonArray(Piece(3),Piece(4))});
        var nodes=gltf["nodes"]!.AsArray();
        for (int i=0;i<3;i++)
        {
            nodes.Add(new JsonObject {["name"]="Binding "+i,["mesh"]=meshes.Count-1,
                ["translation"]=new JsonArray(-1.5f+i*2.5f,-4.5f,0f)});
            gltf["scenes"]![0]!["nodes"]!.AsArray().Add(nodes.Count-1);
        }
    }

    private static string PhysicalPanel(string output)
    {
        string file=SpecularPanel(output);
        // Bind a shared map above the inline threshold through native
        // import, project close, graph reopen and actual Player export.
        StoredPng(Path.Combine(output,"Normal.png"),1536,1);
        var gltf=JsonNode.Parse(File.ReadAllBytes(file))!;
        var pane=gltf["materials"]![2]!;
        pane["doubleSided"]=true;
        var layers=pane["extensions"]!;
        var neutral=new JsonObject
        {
            ["COSMIC_material_maps"]=new JsonObject {["roughnessFactor"]=.25f,["metallicFactor"]=.625f}
        };
        gltf["materials"]![4]!["extensions"]=neutral;
        foreach (var name in PhysicalExtensions)
        {
            gltf["extensionsUsed"]!.AsArray().Add(name);
            gltf["extensionsRequired"]!.AsArray().Add(name);
            neutral[name]=new JsonObject();
        }
        var attributes=gltf["meshes"]![0]!["primitives"]![2]!["attributes"]!;
        for (int i=2;i<24;i++) attributes["TEXCOORD_"+i]=1+i%2;
        JsonObject Image(int index,int slot)=>new() {["index"]=index,["texCoord"]=slot};
        pane["pbrMetallicRoughness"]!["metallicRoughnessTexture"]=Image(0,1);
        pane["normalTexture"]!["texCoord"]=2;
        layers["COSMIC_material_maps"]=new JsonObject
        {
            ["roughnessTexture"]=Image(0,3),["metallicTexture"]=Image(2,4),
            ["opacityTexture"]=Image(1,5),["heightTexture"]=Image(3,6)
        };
        var coat=layers["KHR_materials_clearcoat"]!;
        coat["clearcoatTexture"]!["texCoord"]=7;
        coat["clearcoatRoughnessTexture"]!["texCoord"]=8;
        coat["clearcoatNormalTexture"]!["texCoord"]=9;
        layers["KHR_materials_transmission"]!["transmissionTexture"]!["texCoord"]=10;
        pane["emissiveTexture"]!["texCoord"]=11;
        pane["occlusionTexture"]!["texCoord"]=12;
        layers[PhysicalExtensions[0]]=new JsonObject
        {
            ["specularFactor"]=0.7125f,["specularColorFactor"]=new JsonArray(4.5f,.5f,.0123f),
            ["specularTexture"]=Image(1,13),["specularColorTexture"]=Image(2,14)
        };
        layers[PhysicalExtensions[1]]=new JsonObject
        {
            ["thicknessFactor"]=2.75f,["thicknessTexture"]=Image(5,15),["attenuationDistance"]=12.78f,
            ["attenuationColor"]=new JsonArray(.41f,.35f,.2f)
        };
        layers[PhysicalExtensions[2]]=new JsonObject
        {
            ["sheenColorFactor"]=new JsonArray(.15f,.377f,.78f),["sheenRoughnessFactor"]=.352f,
            ["sheenColorTexture"]=Image(4,16),["sheenRoughnessTexture"]=Image(0,17)
        };
        layers[PhysicalExtensions[3]]=new JsonObject
        {
            ["anisotropyStrength"]=.4f,["anisotropyRotation"]=-7.55f,["anisotropyTexture"]=Image(3,18)
        };
        layers[PhysicalExtensions[4]]=new JsonObject
        {
            ["iridescenceFactor"]=.937f,["iridescenceIor"]=1.625f,["iridescenceThicknessMinimum"]=312f,
            ["iridescenceThicknessMaximum"]=177f,["iridescenceTexture"]=Image(2,19),["iridescenceThicknessTexture"]=Image(5,20)
        };
        layers[PhysicalExtensions[5]]=new JsonObject
        {
            ["diffuseTransmissionFactor"]=.5625f,["diffuseTransmissionColorFactor"]=new JsonArray(1,.441f,.55f),
            ["diffuseTransmissionTexture"]=Image(1,21),["diffuseTransmissionColorTexture"]=Image(4,22)
        };
        layers[PhysicalExtensions[6]]=new JsonObject {["dispersion"]=2.334f};
        layers[PhysicalExtensions[7]]=new JsonObject
        {
            ["retroreflectionFactor"]=.3125f,["retroreflectionTexture"]=Image(1,23)
        };
        CalibrationScene(output,gltf,attributes);
        File.WriteAllBytes(file,JsonSerializer.SerializeToUtf8Bytes(gltf,Json));
        return file;
    }

    private static void CheckOpticalInputs(SourceInputs source,bool neutral)
    {
        var physical=source.Properties.Optics ?? throw new InvalidDataException("A physical extension was discarded.");
        Require(physical.Mask==(OpticalLayer.All|OpticalLayer.Retroreflection),"Missing a declared physical extension.");
        if (neutral)
        {
            Require(physical.Specular==new SourceFactor(1,1,1,1) && physical.Absorption==new SourceFactor(1,1,1,float.MaxValue) &&
                physical.Sheen==default && physical.Surface==default && physical.Retroreflection==0 && physical.Diffuse==new SourceFactor(1,1,1,0) &&
                physical.Iridescence==new SourceFactor(1.3f,100,400,0) && !source.Properties.ExtraMaps().Any(),
                "Authored default extensions changed.");
            // A disabled, textureless volume can still become transmissive
            // again on the next edit. Keep its required companion layer.
            var volume=source.Properties with {Optics=physical with {Mask=OpticalLayer.Volume}};
            var material=new JsonObject();
            volume.Author(material,new JsonObject(),false,(_,_,_)=>throw new InvalidDataException("Unexpected map."),
                (_,_)=>{});
            Require(material["extensions"]!["KHR_materials_transmission"]?["transmissionFactor"]?.GetValue<float>()==0,
                "A textureless volume lost its transmission model at zero strength.");
            return;
        }
        Require(physical.Specular==new SourceFactor(4.5f,.5f,.0123f,.7125f) &&
            physical.Absorption==new SourceFactor(.41f,.35f,.2f,12.78f) &&
            physical.Sheen==new SourceFactor(.15f,.377f,.78f,.352f) &&
            physical.Iridescence==new SourceFactor(1.625f,312,177,.937f) &&
            physical.Diffuse==new SourceFactor(1,.441f,.55f,.5625f) &&
            physical.Retroreflection==.3125f && physical.Surface==new SourceFactor(.4f,-7.55f,2.75f,2.334f),"A physical factor was lost or clamped.");
        var image=source.Properties.Emission;
        var dot=source.Maps.Single(x=>x.Value.HighPrecision).Key;
        string?[] expected=[image,image,dot,source.Color.Digest,source.Finish.Digest,source.Normal.Digest,
            image,dot,image,source.Color.Digest,image];
        Require(source.Maps.Count==5 && source.Color is {Width:8192,Height:137,Suffix:".jpg"} &&
            source.Normal is {Width:1536,Height:1536,ResidentBytes:0} && source.Color.ResidentBytes>0 &&
            source.Maps[dot] is {Width:1,Height:1} && source.Maps.All(x=>x.Value.Bytes==x.Value.EncodedBytes),
            "An image was expanded, resized or duplicated.");
        for (int i=0;i<OpticalMaps.Count;i++)
        {
            uint state=i is 1 or 3 or 4 or 5 or 6 or 9 ? 57u : 0u;
            Require(physical.Maps[i] is {} map && map.Map==expected[i] && map.Sampler==(((uint)i+13)<<8|state),
                $"Physical map {i} lost its original image, UV stream or sampler.");
        }
    }

    private static void RejectOpticalEdits(SurfaceGraph graph)
    {
        static void Reject(SurfaceGraph test)
        {
            try {test.Order();}
            catch (InvalidDataException) {return;}
            throw new InvalidDataException("A malformed physical edit was accepted.");
        }
        var original=graph.Native!;
        var data=original.Optics!;
        var channels=graph.Channels!;
        void Invalid(SourceOptics value)=>
            Reject(graph with {Channels=channels with {Native=original with {Optics=value}}});
        var zero=data with {Surface=data.Surface with {Z=0}};
        var flat=graph with {Channels=channels with {Native=original with {Optics=zero}}};
        Require(!graph.DoubleSided(0) && flat.DoubleSided(0) && !flat.WithFrontOnly(true).DoubleSided(0),
            "Volume thickness lost its boundary or authored sheet sidedness.");
        Reject(graph with {Version=4});
        Reject(graph with {Channels=channels with {SpecularGlossiness=true}});
        Reject(graph with {Channels=channels with {Source=channels.Source with {ColorSampler=14u<<8}}});
        Reject(graph.WithProfile(0,SurfaceProfile.New(SurfaceModel.Unlit)));
        Invalid(data with {Mask=(OpticalLayer)128});
        Invalid(data with {Mask=data.Mask|OpticalLayer.Scatter});
        Invalid(data with {ScatterAnisotropy=.125f});
        Invalid(data with {Retroreflection=1.0001f});
        Invalid(data with {Retroreflection=-float.Epsilon});
        Invalid(data with {Retroreflection=float.NaN});
        Invalid(data with {Mask=data.Mask&~OpticalLayer.Retroreflection});
        var medium=data with {Mask=(data.Mask&~OpticalLayer.DiffuseTransmission)|OpticalLayer.Scatter};
        Invalid(medium with {ScatterAnisotropy=-1});
        Invalid(medium with {ScatterAnisotropy=1});
        Invalid(medium with {ScatterAnisotropy=float.NaN});
        Invalid(data with {Mask=OpticalLayer.Sheen});
        Invalid(data with {Mask=data.Mask&~OpticalLayer.Sheen,Sheen=default});
        Invalid(data with {Mask=data.Mask&~OpticalLayer.Dispersion});
        Invalid(data with {Specular=data.Specular with {Z=-.001f}});
        Invalid(data with {Absorption=data.Absorption with {W=0}});
        Invalid(data with {Sheen=data.Sheen with {W=1.1f}});
        Invalid(data with {Iridescence=data.Iridescence with {X=.9f}});
        Invalid(data with {Iridescence=data.Iridescence with {Y=-1}});
        Invalid(data with {Surface=data.Surface with {Y=float.NaN}});
        Invalid(data with {Surface=data.Surface with {Z=float.PositiveInfinity}});
        Invalid(data with {Surface=data.Surface with {W=-.5f}});
        Invalid(data with {Diffuse=data.Diffuse with {Z=1.001f}});
        var map=data.Maps.Specular!;
        Reject(graph.WithOpticalMap(0,map with {Map="INVALID"}));
        foreach (uint value in new uint[]{25u<<8,3u,3u<<2,6u<<5,uint.MaxValue})
            Reject(graph.WithOpticalMap(0,map with {Sampler=value}));
    }

    private static void CheckPhysicalDocument(string assets,SurfacePublication result,SourceInputs expected)
    {
        Require(result.BakedOutputs==0,"Publishing physical factors replaced a direct image with a square bake.");
        var file=Path.Combine(Path.GetDirectoryName(assets)!,result.Document.Origin!.Source);
        var gltf=JsonNode.Parse(File.ReadAllBytes(file))!;
        var used=gltf["extensionsUsed"]!.AsArray().Select(x=>x!.GetValue<string>()).ToHashSet();
        var required=gltf["extensionsRequired"]!.AsArray().Select(x=>x!.GetValue<string>()).ToHashSet();
        var optics=expected.Properties.Optics!;
        var scattering=optics.Has(OpticalLayer.Scatter);
        string Layer(string legacy)=>scattering && legacy=="KHR_materials_diffuse_transmission"
            ? "KHR_materials_scatter" : legacy;
        Require(PhysicalExtensions.Select(Layer).All(x=>used.Contains(x) && required.Contains(x)),
            "A declared physical layer became optional or disappeared.");
        var images=gltf["images"]?.AsArray() ?? new JsonArray();
        var ids=images.Select(x=>Path.Combine(Path.GetDirectoryName(file)!,x!["uri"]!.GetValue<string>()))
            .Select(path=>
            {
                using var input=File.OpenRead(path);
                return Convert.ToHexString(SHA256.HashData(input));
            }).ToArray();
        Require(ids.Distinct().Count()==ids.Length && ids.All(id=>expected.Maps.ContainsKey(id)),
            "A shared original was transcoded or copied more than once into the publication.");
        foreach (var m in gltf["materials"]!.AsArray())
        {
            var layers=m!["extensions"]!;
            Require(m["doubleSided"]!.GetValue<bool>()!=expected.FrontOnly,
                "Volume publication replaced the authored sheet sidedness with its boundary culling.");
            if (scattering)
                Require(layers["KHR_materials_diffuse_transmission"]==null &&
                    layers["KHR_materials_scatter"]!["scatterAnisotropy"]!.GetValue<float>()==optics.ScatterAnisotropy,
                    "Material scattering lost the phase control or authored a conflicting layer.");
            Require(layers["KHR_materials_retroreflection"]!["retroreflectionFactor"]!.GetValue<float>()==optics.Retroreflection,
                "Retroreflection changed on disk.");
            Require(PhysicalExtensions.Select(Layer).All(x=>layers[x]!=null) &&
                (layers["KHR_materials_volume"]!["attenuationDistance"]==null)==(optics.Absorption.W==float.MaxValue),
                "A layer or its implicit attenuation distance changed on disk.");
            for (int i=0;i<OpticalMaps.Count;i++)
            {
                var (layer,key,_)=SourceOptics.Input(i,optics.Mask);
                string name=layer==OpticalLayer.Scatter ? "KHR_materials_scatter"
                    : layer==OpticalLayer.Retroreflection ? "KHR_materials_retroreflection"
                    : PhysicalExtensions[System.Numerics.BitOperations.TrailingZeroCount((uint)layer)];
                var prop=layers[name]![key];
                if (optics.Maps[i] is not {} map)
                {
                    Require(prop==null,"Publishing inserted an unexpected texture.");
                    continue;
                }
                var entry=gltf["textures"]![prop!["index"]!.GetValue<int>()]!;
                Require(ids[entry["source"]!.GetValue<int>()]==map.Map &&
                    (prop["texCoord"]?.GetValue<uint>() ?? 0)==map.Sampler>>8,
                    $"Publishing rebound {key}.");
            }
        }
    }

    private static async Task BindCalibration(Session session,GraphLibrary book)
    {
        var assets=ModelAssets(session.Project).ToArray();
        ulong mesh=assets.Single(a=>a.Kind==AssetKind.Mesh && a.Name=="Bindings").Id;
        ulong dot=assets.Single(a=>a.Kind==AssetKind.Material && a.Name=="Dot").Id;
        var colors=new GraphMap(GraphMap.Encode(
            [0,0,0,0,255,0,0,255,0,255,0,255,0,0,0,0],2),source:true);
        ulong[] result=new ulong[3];
        byte[][] swatches=new byte[3][];
        int i=0;
        foreach (uint slot in new uint[]{0,1,13})
        {
            var fork=book.Fork(dot,"Binding UV"+slot,session.Token);
            var prior=fork.Graph;
            var channels=prior.Channels!;
            var graph=prior.Change(prior.Current(1,0) with {Map=colors.Digest})
                .WithProfile(0,SurfaceProfile.New(SurfaceModel.Unlit)) with
            {
                Cutoff=.5f,Channels=channels with
                {
                    Source=channels.Source with {ColorSampler=slot<<8|57u},
                    Native=prior.Native! with {Color=new SourceFactor(1,1,1,1)}
                }
            };
            fork.Maps[colors.Digest]=colors;
            var published=await book.Publish(fork with {Graph=graph},session.Tools.Status().Revision,session.Token);
            ulong id=result[i]=ulong.Parse(published.Document.Graph.Instances[0].Material);
            var input=Host.ReadSource(session,id,session.Token)!;
            Require(input.Color.Digest==colors.Digest && input.Channels.ColorSampler==(slot<<8|57u) &&
                published.BakedOutputs==0,"A color sampler or its image changed in the reusable material.");
            swatches[i++]=Host.DrawGraph(session,mesh,BakedSurface.Read(session,id),128,0,0);
        }
        Require(!swatches[0].SequenceEqual(swatches[1]) && swatches[1].SequenceEqual(swatches[2]),
            "Studio sampled the wrong primary or extended UV stream.");
        var p=session.Project;
        var objects=Enumerable.Range(0,(int)p.State.Count).Select(x=>p.At((uint)x))
            .Where(x=>x.Mesh?.Asset==mesh).OrderBy(x=>x.World.M41).ToArray();
        Require(objects.Length==3,"Missing the three color sampling probes.");
        for (i=0;i<objects.Length;i++)
            p.SetComponents(p.State.Revision,objects[i].Id,new(mesh,[result[i],result[i]]),null,null);
    }

    private static void ReadCalibration(string output)
    {
        using var bitmap=SkiaSharp.SKBitmap.Decode(Path.Combine(output,"Player.png"));
        int rows=0,streak=0;
        for (int y=0;y<bitmap.Height;y++)
        {
            int run=0,last=0;
            var bars=new List<int>();
            for (int x=0;x<bitmap.Width;x++)
            {
                var c=bitmap.GetPixel(x,y);
                // The display transform compresses gamut. Require strong
                // channel dominance and geometry, not an unprocessed sRGB code.
                int color=c.Red>150 && c.Red>2*Math.Max(c.Green,c.Blue) ? 1 :
                    c.Green>150 && c.Green>2*Math.Max(c.Red,c.Blue) ? 2 : 0;
                if (color!=last) run=0;
                if (color!=0 && ++run==12) bars.Add(color);
                last=color;
            }
            streak=bars.SequenceEqual([1,2,2]) ? streak+1 : 0;
            rows=Math.Max(rows,streak);
        }
        Require(rows>=12,"The Player must show a red UV0 probe and green UV1 and UV13 probes.");
        Console.WriteLine($"Player matched the expected UV0, UV1 and UV13 color sequence on {rows} rows.");
    }

    private static int PhysicalEditorChecks(string output)
    {
        if (Path.Exists(output)) throw new IOException("Choose a fresh physical editor test directory.");
        Directory.CreateDirectory(output);
        string project=Path.Combine(output,"Project"),evidence=Path.Combine(output,"Checks");
        GameWorkspace.FromModel(project,"Physical editor",new(PhysicalPanel(output),128,0)).GetAwaiter().GetResult();
        return Program.Launch(["--project",project,"--trust-project","--validation","--raster",
            "--cache",Path.Combine(output,"Cache"),"--profile",Path.Combine(output,"Profile"),"--check",evidence],async host=>
        {
            var session=host.Session;
            ulong id=ModelAssets(session.Project).Single(x=>x.Kind==AssetKind.Material && x.Name=="Pane").Id;
            host.Invoke("materials");
            var pane=host.Materials;
            await pane.Open(id,true);
            pane.Select(pane.Document.Graph.Nodes.Single(n=>n.Op==SurfaceOp.Output).Id);
            await Until(()=>pane.PreviewReady,"The layered source did not render in the material inspector.");
            SourceOptics Layers()=>pane.Document.Graph.Native!.Optics!;
            CheckBox Faces()=>pane.Root.GetVisualDescendants().OfType<CheckBox>().Single(x=>
                x.Content is string title && title.StartsWith("Double-sided",StringComparison.Ordinal));
            async Task Edit(string name,string value)
            {
                var control=pane.Root.GetVisualDescendants().OfType<TextBox>().Single(x=>x.PlaceholderText==name);
                control.Text=value;
                KeyPress(control,Key.Return);
                await Flush();
            }
            Require(!Faces().IsEnabled && Faces().IsChecked==false,"A volume exposed the sheet sidedness setting.");
            await Edit("Thickness   ·   mesh units","0");
            Require(Faces().IsEnabled && Faces().IsChecked==true,"A sheet lost its original sidedness setting.");
            await Edit("Thickness   ·   mesh units","1.25");
            Require(!Faces().IsEnabled && Faces().IsChecked==false,"Restoring a volume lost boundary culling.");
            await Edit("Specular color   ·   linear RGB","2.125 .6 .33");
            await Edit("Specular strength",".9");
            await Edit("Attenuation   ·   linear RGB",".13 .27 .82");
            await Edit("Attenuation distance or infinite","infinite");
            await Edit("Dispersion","3.25");
            await Edit("Sheen color   ·   linear RGB",".14 .15 .93");
            await Edit("Sheen roughness",".893");
            await Edit("Anisotropy strength",".7");
            await Edit("Rotation   ·   radians","-11.35");
            await Edit("Thin film IOR","1.72");
            await Edit("Thickness at black   ·   nm","520");
            await Edit("Thickness at white   ·   nm","262");
            await Edit("Iridescence strength",".625");
            await Edit("Transmission tint   ·   linear RGB",".7 .11 .01");
            await Edit("Diffuse transmission",".445");
            await Edit("Retroreflection strength",".875");
            var layers=Layers();
            Require(layers.Specular==new SourceFactor(2.125f,.6f,.33f,.9f) &&
                layers.Absorption==new SourceFactor(.13f,.27f,.82f,float.MaxValue) &&
                layers.Sheen==new SourceFactor(.14f,.15f,.93f,.893f) &&
                layers.Iridescence==new SourceFactor(1.72f,520,262,.625f) &&
                layers.Diffuse==new SourceFactor(.7f,.11f,.01f,.445f) &&
                layers.Retroreflection==.875f && layers.Surface==new SourceFactor(.7f,-11.35f,1.25f,3.25f),
                "One or more physical inspector fields edited the wrong factor.");
            Expander Card(int index)=>pane.Root.GetVisualDescendants().OfType<Expander>().Single(x=>
                AutomationProperties.GetName(x)==SourceOptics.Inputs[index].Caption);
            for (int i=0;i<OpticalMaps.Count;i++) Require(Card(i).Content!=null,"Missing physical image controls.");
            Card(9).IsExpanded=true;
            await Flush();
            async Task Select(string name,int value)
            {
                var choice=Card(9).GetVisualDescendants().OfType<ComboBox>().Single(x=>
                    AutomationProperties.GetName(x)==SourceOptics.Inputs[9].Caption+" "+name);
                choice.SelectedIndex=value;
                await Flush();
            }
            await Select("Stream",24);
            await Select("U",1);
            await Select("V",2);
            await Select("Mag",0);
            await Select("Min",5);
            const uint sampler=24u<<8|169u;
            Require(Layers().Maps[9]!.Sampler==sampler && Layers().Maps[0]==layers.Maps[0],
                "Editing one image changed another sampler or lost its UV slot.");
            string replacement=Path.Combine(output,"Replacement.png");
            StoredPng(replacement,1536,23);
            await pane.AttachOpticalTexture(9,replacement);
            var prior=Layers().Maps[9]!;
            var payload=pane.Document.Maps[prior.Map];
            Require(payload.ResidentBytes==0 && prior.Sampler==sampler,"A replacement lost its sampler or occupied RAM.");
            pane.Undo(false);
            Require(Layers().Maps[9]!.Map==layers.Maps[9]!.Map,"Undo did not restore the original map.");
            pane.Undo(true);
            Require(Layers().Maps[9]==prior && payload.ReadBytes(data=>data.Length)==payload.EncodedBytes,
                "Redo did not retain the replacement.");
            pane.Undo(false);
            await Edit("Dispersion","3.75");
            Require(!pane.Document.Maps.ContainsKey(prior.Map),"The abandoned branch retained an unused image.");
            await pane.AttachOpticalTexture(9,replacement);
            StoredPng(replacement,1536,24);
            Require(Layers().Maps[9]==prior && prior.Sampler==sampler,"The replacement depended on a live file.");
            Card(9).BringIntoView();
            await Until(()=>pane.PreviewReady,"The edited swatch failed.");
            await Flush();
            StudioWindow.Capture(host.Shell,Path.Combine(evidence,"Physical.png"));
            var expected=pane.Document.Graph.Native;
            await pane.Publish();
            ulong published=ulong.Parse(pane.Document.Graph.Instances[0].Material);
            await pane.Open(published,false);
            using var source=Host.ReadSource(session,published,session.Token);
            Require(source?.Properties==expected && pane.Document.Graph.Native==expected &&
                pane.Document.Maps[prior.Map].ResidentBytes==0,
                "An edited material or private image snapshot changed on publication.");
            Console.WriteLine("Passed 25 optical factors, eleven image rows, sampler controls, replacement, undo, redo and reopen.");
        });
    }

    private static async Task<int> PhysicalGraphChecks(string output,bool player)
    {
        if (Path.Exists(output)) throw new IOException("Choose a fresh physical material test directory.");
        Directory.CreateDirectory(output);
        string project=Path.Combine(output,"Project");
        await GameWorkspace.FromModel(project,"Physical graph",new(PhysicalPanel(output),128,0));
        Session Start()=>new(Options.Read(["--project",project,"--profile",Path.Combine(output,"Profile"),
            "--trust-project","--stdio","--allow-material-writes"]));
        using var snapshots=new GraphInputs();
        var retained=new Dictionary<ulong,SourceInputs>();
        var assignments=new Dictionary<ulong,ulong>();
        using (var session=Start())
        {
            await session.Start();
            Require(session.StartupIssue==null,session.StartupIssue+" "+session.CompilerOutput);
            var book=new GraphLibrary(session);
            var materials=ModelAssets(session.Project).Where(a=>a.Kind==AssetKind.Material).ToArray();
            foreach (bool neutral in new[]{false,true})
            {
                string name=neutral ? "Factors" : "Pane";
                var item=materials.Single(a=>a.Name==name);
                var input=Host.ReadSource(session,item.Id,session.Token)!;
                foreach (var map in input.Maps.Values) snapshots.Add(map);
                CheckOpticalInputs(input,neutral);
                using var fork=book.Fork(item.Id,name+" fork",session.Token);
                Require(fork.Graph.Version==5 && fork.Graph.Native==input.Properties &&
                    fork.Maps.Keys.ToHashSet().SetEquals(input.Maps.Keys),"A fork changed a physical layer.");
                if (neutral)
                {
                    var swatch=new SurfaceProgram(fork.Graph,0,fork.Maps).Bake(4,session.Token);
                    var source=Host.ReadMaterial(session,item.Id,(int)session.Project.Library.TextureSize);
                    foreach (var preview in new[]{swatch,source})
                        Require(preview.Packed[2]==GraphMap.Unit(.25f) && preview.Packed[3]==GraphMap.Unit(.625f),
                            "A swatch ignored independent roughness or metallic factors.");
                }
                else
                {
                    RejectOpticalEdits(fork.Graph);
                    // The same encoded source can drive both color and linear slots,
                    // with different samplers and UV sets, at no extra storage cost.
                    long bytes=input.Maps.Values.Sum(x=>x.Bytes);
                    using var exact=Host.ReadSource(session,item.Id,session.Token,out _,bytes);
                    CompareInputs(input,exact,"Reading shared images");
                    bool limited=false;
                    try {Host.ReadSource(session,item.Id,session.Token,out _,bytes-1);}
                    catch (InvalidDataException) {limited=true;}
                    Require(limited,"Source reads exceeded the image storage budget.");
                }
                async Task<GraphDocument> Publish(GraphDocument doc,SourceInputs expected)
                {
                    var result=await book.Publish(doc,session.Tools.Status().Revision,session.Token);
                    CheckPhysicalDocument(session.Game!.Assets,result,expected);
                    foreach (var instance in result.Document.Graph.Instances)
                    {
                        var id=ulong.Parse(instance.Material);
                        using var current=Host.ReadSource(session,id,session.Token);
                        CompareInputs(expected,current,"Reimporting "+instance.Name);
                        retained[id]=expected;
                    }
                    return result.Document;
                }
                var published=await Publish(fork with {Graph=fork.Graph.AddInstance(name+" variant")},input);
                assignments[item.Id]=ulong.Parse(published.Graph.Instances[0].Material);
                if (neutral) continue;
                var graph=published.Graph;
                var layers=input.Properties.Optics!;
                // Bind a UV stream that never appeared in the source.
                // Keep the zero-strength images editable, drop one map
                // and move another to a shared 16-bit source.
                var edited=layers with
                {
                    Specular=layers.Specular with {W=0},
                    Absorption=layers.Absorption with {W=float.MaxValue},
                    Sheen=layers.Sheen with {X=0,Y=0,Z=0},
                    Iridescence=layers.Iridescence with {W=.01f},
                    Diffuse=layers.Diffuse with {Z=.95f},
                    Retroreflection=.875f,
                    Surface=layers.Surface with {Y=11.35f,W=3.25f}
                };
                var updated=input.Properties with {Optics=edited};
                var channels=input.Channels with {ColorSampler=13u<<8|57u};
                var changed=graph with {Channels=graph.Channels! with {Native=updated,Source=channels}};
                changed=changed.WithOpticalMap(5,null).WithOpticalMap(9,new(layers.Maps.Thickness!.Map,23u<<8|169u));
                var copy=input with {Properties=changed.Native!,Channels=channels};
                var sparse=await Publish(published with {Graph=changed},copy);
                using var reopened=book.Open(ulong.Parse(sparse.Graph.Instances[0].Material),session.Token);
                Require(reopened.Maps[input.Normal.Digest].ResidentBytes==0,"Reopening expanded a large image.");
                Require(reopened.Graph.Native==copy.Properties && reopened.Graph.Channels!.Source==channels,
                    "An edited physical layer or high UV slot changed while reopening its graph.");
                // Layer programs use additional source bindings without
                // consuming a new material socket. Reuse an existing file
                // through a high UV set and a separate angle selector.
                var operations=new SourceExpressions([
                    new(0,SourceStep.Primary,null,1),
                    new(0,SourceStep.Sample,new(layers.Maps.Thickness!.Map,23u<<8|169u),1)
                        {Affine=new(1,.125f,.75f,-.5f,-1,1)},
                    new(0,5,null,.375f),
                    new(SourceExpressions.Rotation,SourceStep.Sample,new(input.Normal.Digest,17u<<8),1),
                    new(SourceExpressions.Index,SourceStep.Sample,new(input.Normal.Digest,57u),1)
                        {VertexStream=ushort.MaxValue,Affine=new(1,0,.25f,.125f,-1,1)},
                    new(SourceExpressions.Filter,SourceStep.Sample,new(input.Color.Digest,20u<<8),1)
                ],2,.75f,-.5f,.125f) {Refraction=new(1,4,0,1.25f,-.375f,.125f,.75f,.5f,.25f,.75f)};
                var compound=graph with {Version=6,Channels=graph.Channels! with
                    {Native=input.Properties with {Expressions=operations}}};
                var compoundPreview=new SurfaceProgram(compound,0,reopened.Maps).Bake(64,session.Token);
                Require(compoundPreview.Base.Length==64*64*4,"Compound swatch failed.");
                var compoundResult=await book.Publish(reopened with {Graph=compound},session.Tools.Status().Revision,session.Token);
                using (var current=Host.ReadSource(session,assignments[item.Id],session.Token))
                    Require(current?.Properties==compound.Native,"A layered material changed on publication.");
                var revised=compoundResult.Document.Graph.WithExpressionImage(1,new(input.Finish.Digest,14u<<8|5u));
                revised=revised.WithExpressionImage(5,new(input.Finish.Digest,23u<<8|57u));
                var adjusted=revised.Native!.Expressions! with
                {
                    Refraction=operations.Refraction!.Value with {Mode=3,Blue=.625f,FilterChannel=4}
                };
                revised=revised with {Channels=revised.Channels! with
                    {Native=revised.Native! with {Expressions=adjusted}}};
                await book.Publish(compoundResult.Document with {Graph=revised},session.Tools.Status().Revision,session.Token);
                using var restored=book.Open(assignments[item.Id],session.Token);
                using (var current=Host.ReadSource(session,assignments[item.Id],session.Token))
                    Require(restored.Graph.Version==6 && current?.Properties==revised.Native &&
                        restored.Graph.Native==revised.Native,"Secondary layer edit lost its image or sampler.");
                var constant=new SourceExpressions([],0,0,1,1)
                    {Refraction=SourceRefraction.Identity with {Mode=2,Green=.25f}};
                var clear=graph with {Version=6,Channels=graph.Channels! with
                    {Native=input.Properties with {Expressions=constant}}};
                var staticPreview=new SurfaceProgram(clear,0,reopened.Maps).Bake(64,session.Token);
                Require(staticPreview.Base.Length==64*64*4,"A static filter required a synthetic texture.");
                var tinted=await book.Publish(restored with {Graph=clear},session.Tools.Status().Revision,session.Token);
                using (var current=Host.ReadSource(session,assignments[item.Id],session.Token))
                    Require(current?.Properties==clear.Native,"A constant transmission filter was lost.");
                var medium=layers with
                {
                    Mask=(layers.Mask&~OpticalLayer.DiffuseTransmission)|OpticalLayer.Scatter,
                    ScatterAnisotropy=-.375f
                };
                var scattering=input.Properties with {Optics=medium};
                var sheet=graph with {Channels=graph.Channels! with {Native=scattering}};
                // The two models share slots but interpret them differently. A
                // published graph must not silently erase the authored layer.
                bool blocked=false;
                try {await book.Publish(tinted.Document with {Graph=sheet},session.Tools.Status().Revision,session.Token);}
                catch (InvalidDataException e) when (e.Message.Contains("original material workflow",StringComparison.Ordinal))
                {blocked=true;}
                Require(blocked,"In-place conversion discarded an authored diffuse transmission layer.");
                await Publish(tinted.Document with {Graph=graph},input);

                // Keep both workflows live across edits, reopen and export.
                using var volume=book.Fork(item.Id,name+" volume",session.Token);
                var converted=volume.Graph with {Channels=volume.Graph.Channels! with {Native=scattering}};
                var initial=await Publish(volume with {Graph=converted},input with {Properties=scattering});
                var volumeId=ulong.Parse(initial.Graph.Instances[0].Material);
                using var scatterGraph=book.Open(volumeId,session.Token);
                Require(scatterGraph.Graph.Native==scattering,"Reopening lost scattering or surface anisotropy.");
                var forward=scattering with {Optics=medium with {ScatterAnisotropy=.625f}};
                var alternate=converted with {Instances=initial.Graph.Instances,Channels=converted.Channels! with {Native=forward}};
                var revision=await Publish(initial with {Graph=alternate},input with {Properties=forward});
                var publishedVolume=await Publish(revision with {Graph=initial.Graph},input with {Properties=scattering});
                assignments[item.Id]=ulong.Parse(publishedVolume.Graph.Instances[0].Material);

            }
        }
        using (var session=Start())
        {
            await session.Start();
            Require(session.StartupIssue==null,session.StartupIssue+" "+session.CompilerOutput);
            var book=new GraphLibrary(session);
            foreach (var (id,source) in retained)
            {
                using var reopened=book.Open(id,session.Token);
                using var current=Host.ReadSource(session,id,session.Token);
                Require(reopened.Graph.Native==source.Properties,"A reopened graph lost a layer.");
                CompareInputs(source,current,"Reopening");
                Require(source.Normal.ReadBytes(data=>Convert.ToHexString(SHA256.HashData(data)))==source.Normal.Digest,
                    "Closing a project invalidated its editable snapshot.");
            }
            await BindCalibration(session,book);
            var p=session.Project;
            var seen=new HashSet<ulong>();
            for (uint i=0;i<p.State.Count;i++)
            {
                var target=p.At(i);
                if (target.Mesh is not {} mesh || !mesh.Materials.Any(assignments.ContainsKey)) continue;
                ulong[] updated=mesh.Materials.Select(id=>assignments.GetValueOrDefault(id,id)).ToArray();
                seen.UnionWith(updated);
                p.SetComponents(p.State.Revision,target.Id,new(mesh.Asset,updated),target.Camera,target.Light);
            }
            Require(assignments.Values.All(seen.Contains),"The forked materials were never assigned.");
            session.Refresh();
            await session.Save();
            await ExportModel(session,output,ModelSnapshot(p));
            string directory=Path.Combine(output,"Published");
            using var scripts=new ScriptSource(Path.Combine(directory,"Scripts","Game.dll"));
            using var packed=scripts.Open(Path.Combine(directory,"Assets","Game.scene.json"),null,
                Path.Combine(directory,"Assets","Game.cpack"),session.Game!.Id);
            foreach (var (id,source) in retained)
            {
                using var current=Host.ReadSource(packed,id,session.Token,out _);
                CompareInputs(source,current,"Reading the Player pack");
            }
        }
        Require(retained.Count==5,"A published physical material was lost.");
        Console.WriteLine("Passed five published physics-based materials, high UV slots, edits, reload and Player pack.");
        if (player)
        {
            using var limit=new CancellationTokenSource(TimeSpan.FromMinutes(5));
            await VerifyModelPlayer(output,true,limit.Token);
            ReadCalibration(output);
        }
        return 0;
    }
}
