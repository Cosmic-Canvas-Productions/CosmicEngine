using Cosmic.Tools;
using System.IO;
using System.Text.Json;
using System.Text.Json.Nodes;

namespace Cosmic.StudioChecks;

internal static partial class Checks
{
    private static async Task CheckLightingDependencies(string scratch)
    {
        Directory.CreateDirectory(scratch);
        string At(string name)=>Path.Combine(scratch,name);
        const string sky="iVBORw0KGgoAAAANSUhEUgAAAAEAAAABCAYAAAAfFcSJAAAADUlEQVR4nGO44pbyHwAF7gJ+cqWp/gAAAABJRU5ErkJggg==";
        const string filter="iVBORw0KGgoAAAANSUhEUgAAAAEAAAABCAYAAAAfFcSJAAAADUlEQVR4nGNI2XKiAQAFwQJhbQfWhwAAAABJRU5ErkJggg==";
        File.WriteAllBytes(At("Sky.png"),Convert.FromBase64String(sky));
        File.WriteAllBytes(At("Filter.png"),Convert.FromBase64String(filter));
        File.WriteAllBytes(At("After.png"),Convert.FromBase64String(filter));
        const string model="""
        {
          "asset":{"version":"2.0"},"scene":0,
          "extensionsUsed":["EXT_lights_image_based","KHR_lights_punctual","COSMIC_light"],
          "extensionsRequired":["EXT_lights_image_based","KHR_lights_punctual","COSMIC_light"],
          "extensions":{
            "KHR_lights_punctual":{"lights":[{"type":"spot","spot":{"outerConeAngle":0.5}}]},
            "EXT_lights_image_based":{"lights":[{"intensity":2,
              "irradianceCoefficients":[[1,2,3],[4,5,6],[7,8,9],[10,11,12],[13,14,15],
                                       [16,17,18],[19,20,21],[22,23,24],[25,26,27]],
              "specularImageSize":1,"specularImages":[[0,0.0,0e0,0,0,0]]}]}},
          "scenes":[{"nodes":[0],"extensions":{"EXT_lights_image_based":{"light":0.0}}}],
          "nodes":[{"extensions":{"KHR_lights_punctual":{"light":0},
                                  "COSMIC_light":{"projectionMaterial":0,"emission":{}}}}],
          "images":[{"uri":"Sky.png"},{"uri":"Filter.png"}],
          "textures":[{"source":1,"sampler":0}],"samplers":[{"wrapS":33071,"wrapT":33071}],
          "materials":[{"alphaMode":"BLEND","pbrMetallicRoughness":{"metallicFactor":0,"baseColorTexture":{"index":0}}}]
        }
        """;
        File.WriteAllText(At("Mixed.gltf"),model);
        File.WriteAllText(At("Edited.gltf"),model.Replace("Sky.png","After.png").Replace("\"intensity\":2","\"intensity\":3"));
        File.WriteAllText(At("Plain.gltf"),"""
        {
          "asset":{"version":"2.0"},"scene":0,"extensionsUsed":["KHR_lights_punctual"],
          "extensions":{"KHR_lights_punctual":{"lights":[{"type":"spot","spot":{}}]}},
          "nodes":[{"extensions":{"KHR_lights_punctual":{"light":0}}}],"scenes":[{"nodes":[0]}]
        }
        """);
        var alone=JsonNode.Parse(model)!.AsObject();
        foreach (var key in new[]{"nodes","textures","samplers","materials"}) alone.Remove(key);
        alone["scenes"]![0]!.AsObject().Remove("nodes");
        alone["extensions"]!.AsObject().Remove("KHR_lights_punctual");
        foreach (var key in new[]{"extensionsUsed","extensionsRequired"}) alone[key]=new JsonArray("EXT_lights_image_based");
        // A dormant image URI must never become an input of an environment-only selection.
        alone["images"]![1]!["uri"]="Unused.png";
        File.WriteAllText(At("Sky.gltf"),alone.ToJsonString());

        var imported=await GameWorkspace.FromModel(At("Original"),"Lighting",new(At("Mixed.gltf"),64,0));
        var game=imported.Workspace;
        var recipe=JsonNode.Parse(File.ReadAllText(game.Assets))!;
        var scene=JsonNode.Parse(File.ReadAllText(game.Scene))!;
        var selected=recipe["sources"]![0]!;
        string source=selected["file"]!.GetValue<string>();
        // Distinguish the existing identity from the scratch importer's first ID.
        selected["imageLight"]="73";
        scene["environment"]!["panorama"]="73";
        File.WriteAllText(game.Assets,recipe.ToJsonString());
        File.WriteAllText(game.Scene,scene.ToJsonString());

        async Task<string> Verify(GameWorkspace workspace,string file,ulong skyId,uint materialCount,params string[] files)
        {
            using var next=JsonDocument.Parse(File.ReadAllBytes(workspace.Assets));
            var sources=next.RootElement.GetProperty("sources");
            // Retaining one material or a sky must narrow the old source's
            // dependency list to the files still selected in that row.
            foreach (var item in sources.EnumerateArray())
            {
                string input=Path.Combine(Path.GetDirectoryName(workspace.Assets)!,item.GetProperty("file").GetString()!);
                var dependencies=item.GetProperty("dependencies").EnumerateArray().Select(x=>x.GetString()!);
                using var data=File.OpenRead(input);
                string hash=Convert.ToHexStringLower(System.Security.Cryptography.SHA256.HashData(data));
                Require(ModelInputs.Dependencies(input,item).SequenceEqual(dependencies) &&
                        item.GetProperty("dependencySourceSha256").GetString()==hash,
                        file+" retained unrelated sidecars or an outdated source hash");
            }
            var row=sources[0];
            string[] declared=row.GetProperty("dependencies").EnumerateArray().Select(x=>x.GetString()!).ToArray();
            Require(row.GetProperty("componentsOnly").GetBoolean() && declared.SequenceEqual(files) &&
                    ModelInputs.Dependencies(At(file),row).SequenceEqual(files),
                    file+" did not retain exactly the selected lighting inputs");
            var stored=JsonNode.Parse(File.ReadAllText(workspace.Scene))!;
            Require(stored["environment"]!["panorama"]!.GetValue<string>()=="73","Existing sky ID changed on reimport");
            string? digest=null;
            for (int pass=0;pass<2;++pass)
            {
                using var project=Project.OpenEditable(workspace.Id,workspace.Scene,workspace.Assets,workspace.Cache,workerLimit:1);
                var modelAsset=project.ModelAt(0);
                Require(project.Library.Models==1 && project.ImageLights().SequenceEqual(new ulong[]{73}) &&
                        modelAsset.ImageLight==skyId && modelAsset.Meshes==0 && modelAsset.Materials==materialCount &&
                        project.Library.GeometryStreams==0 && project.Library.PixelStreams==1 &&
                        (pass==0 || project.Library.Cache.State==LibraryCacheState.Hit && project.Library.Digest==digest),
                        file+" lost the environment, projection material or warmed library");
                using var detached=await project.ReadModelAsync(project.State.Revision,0);
                Require(detached.Meshes==0 && detached.Lights==(file=="Sky.gltf" ? 0u : 1u),
                        file+" changed the component-only model");
                digest=project.Library.Digest;
            }
            return digest!;
        }
        var original=await Verify(game,"Mixed.gltf",73,1,"Filter.png","Sky.png");
        foreach (var name in new[]{"Edited","Plain","Sky"})
        {
            string target=At(name),file=name+".gltf";
            var change=new AssetChange(1,new ModelChange(source,At(file)));
            var plan=await AssetCopy.Review(game.Root,target,change,default);
            Require(plan.Conflicts.Length==0,"Replacing a light-only source required unrelated geometry");
            string manifest=await AssetCopy.Publish(game.Root,target,change,plan.Id,default);
            var revised=GameWorkspace.Open(manifest);
            string[] files=name switch {"Edited"=>["After.png","Filter.png"],"Sky"=>["Sky.png"],_=>[]};
            string rebuilt=await Verify(revised,file,name=="Plain" ? 0UL : 73UL,name=="Edited" ? 1u : 0u,files);
            Require(original!=rebuilt,"Replacement reused stale lighting data");
        }
    }

    private static async Task CheckMotionDependencies(string scratch)
    {
        Directory.CreateDirectory(scratch);
        string file=Path.Combine(scratch,"Selection.gltf");
        var doc=JsonNode.Parse("""
        {
          "asset":{"version":"2.0"},"scene":0,"scenes":[{"nodes":[0]},{"nodes":[6]}],
          "extensionsUsed":["KHR_lights_punctual","KHR_animation_pointer","KHR_materials_variants"],
          "extensions":{
            "KHR_lights_punctual":{"lights":[{"type":"point","intensity":1}]},
            "KHR_materials_variants":{"variants":[{"name":"Alternate"}]}},
          "nodes":[{"children":[1,2,3,4,5]},{"mesh":0,"skin":0},{},{"camera":0},
                   {"extensions":{"KHR_lights_punctual":{"light":0}}},{},{"camera":1}],
          "meshes":[{"primitives":[{"attributes":{"POSITION":0,"JOINTS_0":1,"WEIGHTS_0":2},"material":0,
                     "extensions":{"KHR_materials_variants":{"mappings":[{"material":1,"variants":[0]}]}}}]}],
          "skins":[{"skeleton":2,"joints":[2],"inverseBindMatrices":3}],
          "materials":[{"name":"Main"},{"name":"Alternative","pbrMetallicRoughness":{"baseColorFactor":[1,1,1,1]}},
                       {"name":"Inactive","pbrMetallicRoughness":{"baseColorFactor":[1,1,1,1]}}],
          "cameras":[{"type":"perspective","perspective":{"yfov":1,"znear":0.1}},
                     {"type":"perspective","perspective":{"yfov":1,"znear":0.1}}],
          "animations":[{"samplers":[],"channels":[]}],
          "buffers":[],"bufferViews":[],"accessors":[]
        }
        """)!;
        int Stream(string name,string type,int count,params float[] values)
        {
            string uri=name+".bin";
            int index=doc["accessors"]!.AsArray().Count;
            bool joints=name=="Ids";
            int length=joints ? count*4 : values.Length*sizeof(float);
            doc["buffers"]!.AsArray().Add(new JsonObject{["uri"]=uri,["byteLength"]=length});
            doc["bufferViews"]!.AsArray().Add(new JsonObject{["buffer"]=index,["byteLength"]=length});
            doc["accessors"]!.AsArray().Add(new JsonObject{["bufferView"]=index,["type"]=type,["count"]=count,
                                                        ["componentType"]=joints ? 5121 : 5126});
            // These channels have no selected owner. Native import and
            // metadata inspection both have to leave them untouched.
            if (name is not ("Unused" or "OtherScene" or "OtherMaterial"))
            {
                using var output=new BinaryWriter(File.Create(Path.Combine(scratch,uri)));
                if (joints) output.Write(new byte[length]);
                else foreach (float value in values) output.Write(value);
            }
            return index;
        }
        Stream("Shape","VEC3",3,0,0,0,1,0,0,0,1,0);
        doc["accessors"]![0]!["min"]=new JsonArray(0,0,0);
        doc["accessors"]![0]!["max"]=new JsonArray(1,1,0);
        Stream("Ids","VEC4",3);
        Stream("Weights","VEC4",3,1,0,0,0,1,0,0,0,1,0,0,0);
        Stream("Bind","MAT4",1,1,0,0,0,0,1,0,0,0,0,1,0,0,0,0,1);
        int time=Stream("Clock","SCALAR",2,0,1);
        doc["accessors"]![time]!["min"]=new JsonArray(0);
        doc["accessors"]![time]!["max"]=new JsonArray(1);
        var clip=doc["animations"]![0]!;
        void Channel(int output,int? node,string path)
        {
            var samplers=clip["samplers"]!.AsArray();
            int index=samplers.Count;
            samplers.Add(new JsonObject{["input"]=time,["output"]=output});
            var target=node.HasValue ? new JsonObject{["path"]=path,["node"]=node.Value} :
                new JsonObject{["path"]="pointer",["extensions"]=new JsonObject{
                    ["KHR_animation_pointer"]=new JsonObject{["pointer"]=path}}};
            clip["channels"]!.AsArray().Add(new JsonObject{["sampler"]=index,["target"]=target});
        }
        Channel(Stream("Parent","VEC3",2,0,0,0,0,1,0),0,"translation");
        Channel(Stream("Joint","VEC3",2,0,0,0,1,0,0),null,"/nodes/2/translation");
        Channel(Stream("Camera","SCALAR",2,1,.8f),null,"/cameras/0/perspective/yfov");
        Channel(Stream("Lamp","SCALAR",2,1,3),null,"/extensions/KHR_lights_punctual/lights/0/intensity");
        Channel(Stream("Variant","VEC4",2,1,1,1,1,.2f,.4f,.5f,1),null,"/materials/1/pbrMetallicRoughness/baseColorFactor");
        Channel(Stream("OtherMaterial","VEC4",2,1,1,1,1,1,0,0,1),null,"/materials/2/pbrMetallicRoughness/baseColorFactor");
        Channel(Stream("Unused","VEC3",2,0,0,0,0,0,1),5,"translation");
        Channel(Stream("OtherScene","SCALAR",2,1,.7f),null,"/cameras/1/perspective/yfov");
        File.WriteAllText(file,doc.ToJsonString());

        void Check(GameWorkspace game,params string[] expected)
        {
            using var recipe=JsonDocument.Parse(File.ReadAllBytes(game.Assets));
            var selected=recipe.RootElement.GetProperty("sources")[0];
            var native=selected.GetProperty("dependencies").EnumerateArray().Select(x=>x.GetString()!);
            var managed=ModelInputs.Dependencies(file,selected);
            Require(native.Order(StringComparer.Ordinal).SequenceEqual(expected.Order(StringComparer.Ordinal)) &&
                    managed.SequenceEqual(expected.Order(StringComparer.Ordinal)),
                    "Incorrect selected animation dependencies. Native "+string.Join(", ",native)+
                    ", managed "+string.Join(", ",managed));
        }
        var scene=await GameWorkspace.FromModel(Path.Combine(scratch,"Full"),"Full",new(file,64,0));
        string[] actor=["Bind.bin","Clock.bin","Ids.bin","Joint.bin","Parent.bin","Shape.bin","Variant.bin","Weights.bin"];
        Check(scene.Workspace,[..actor,"Camera.bin","Lamp.bin"]);
        var single=await GameWorkspace.FromCharacter(Path.Combine(scratch,"Only"),"Only",
            CharacterImport.Parse(file,["--size","64","--scene","0","--node","1","--density","0"]));
        Check(single.Workspace,actor);

        // A rig made solely of camera and light nodes must still retain the
        // motion of a shared parent. A transform-only sibling is unrelated.
        doc["nodes"]![0]!["children"]=new JsonArray(3,4,5);
        File.WriteAllText(file,doc.ToJsonString());
        var rig=await GameWorkspace.FromModel(Path.Combine(scratch,"Rig"),"Rig",new(file,64,0));
        Check(rig.Workspace,"Clock.bin","Camera.bin","Lamp.bin","Parent.bin");

        // A rigid model can animate only the material of an alternate
        // finish. No skeleton or node channels are needed to own a clip.
        doc["nodes"]![0]!["children"]=new JsonArray(1);
        doc["nodes"]![1]!.AsObject().Remove("skin");
        doc["meshes"]![0]!["primitives"]![0]!["attributes"]=new JsonObject{["POSITION"]=0};
        var chosen=clip["channels"]!.AsArray()
            .Where(x=>x!["target"]!["extensions"]?["KHR_animation_pointer"]?["pointer"]?.GetValue<string>()
                .StartsWith("/materials/",StringComparison.Ordinal)==true)
            .Select(x=>x!.DeepClone()).ToArray();
        clip["channels"]=new JsonArray(chosen);
        File.WriteAllText(file,doc.ToJsonString());
        var materials=await GameWorkspace.FromModel(Path.Combine(scratch,"Finish"),"Finish",new(file,64,0));
        Check(materials.Workspace,"Clock.bin","Shape.bin","Variant.bin");
        Require(materials.Workspace.Animation is not null,"Import discarded the material-only clip.");

        // Test discovery before opening the additional FBX curve files.
        // Each pointer can retain a separate buffer beyond its ordinary
        // time and value accessors. Only the selected pointer owns one.
        doc["extensionsUsed"]!.AsArray().Add("COSMIC_parameter_curves");
        doc["extensionsRequired"]=new JsonArray("KHR_animation_pointer","COSMIC_parameter_curves");
        void Extra(string uri,JsonNode channel)
        {
            var buffers=doc["buffers"]!.AsArray();
            var views=doc["bufferViews"]!.AsArray();
            channel["extensions"]=new JsonObject{["COSMIC_parameter_curves"]=new JsonObject{["bufferView"]=views.Count}};
            views.Add(new JsonObject{["buffer"]=buffers.Count,["byteLength"]=124});
            buffers.Add(new JsonObject{["uri"]=uri,["byteLength"]=124});
        }
        Extra("Finish.bin",chosen[0]);
        Extra("Disabled.bin",chosen[1]);
        File.WriteAllText(file,doc.ToJsonString());
        using var recipe=JsonDocument.Parse(File.ReadAllBytes(materials.Workspace.Assets));
        var input=recipe.RootElement.GetProperty("sources")[0];
        Require(ModelInputs.Dependencies(file,input).SequenceEqual(["Clock.bin","Finish.bin","Shape.bin","Variant.bin"]),
            "Private material curves did not follow their selected model.");
    }

    private static async Task CheckSharedMeshDependencies(string scratch)
    {
        Directory.CreateDirectory(scratch);
        string file=Path.Combine(scratch,"Aliases.gltf");
        const string model="""
        {
          "asset":{"version":"2.0"},"extensionsUsed":["EXT_mesh_gpu_instancing"],
          "scene":0,"scenes":[{"nodes":[0,1]}],
          "nodes":[
            {"mesh":0,"extensions":{"EXT_mesh_gpu_instancing":{"attributes":{"TRANSLATION":1}}}},
            {"mesh":1,"extensions":{"EXT_mesh_gpu_instancing":{"attributes":{"TRANSLATION":2}}}}
          ],
          "meshes":[{"primitives":[{"attributes":{"POSITION":0}}]},{"primitives":[{"attributes":{"POSITION":0}}]}],
          "buffers":[{"uri":"Shape.bin","byteLength":36},{"uri":"Left.bin","byteLength":12},{"uri":"Right.bin","byteLength":12}],
          "bufferViews":[{"buffer":0,"byteLength":36},{"buffer":1,"byteLength":12},{"buffer":2,"byteLength":12}],
          "accessors":[
            {"bufferView":0,"count":3,"componentType":5126,"type":"VEC3","min":[0,0,0],"max":[1,1,0]},
            {"bufferView":1,"count":1,"componentType":5126,"type":"VEC3"},
            {"bufferView":2,"count":1,"componentType":5126,"type":"VEC3"}
          ]
        }
        """;
        File.WriteAllText(file,model);
        void Write(string name,params float[] values)
        {
            using var output=new BinaryWriter(File.Create(Path.Combine(scratch,name)));
            foreach (var value in values) output.Write(value);
        }
        Write("Shape.bin",0,0,0,1,0,0,0,1,0);
        Write("Left.bin",-1,0,0);
        Write("Right.bin",1,0,0);
        var result=await GameWorkspace.FromModel(Path.Combine(scratch,"Game"),"Aliases",new(file,64,0));
        using var recipe=JsonDocument.Parse(File.ReadAllBytes(result.Workspace.Assets));
        var selection=recipe.RootElement.GetProperty("sources")[0];
        string[] expected=["Left.bin","Right.bin","Shape.bin"];
        Require(result.Meshes==1 && selection.GetProperty("meshes").GetArrayLength()==1 &&
                selection.GetProperty("dependencies").EnumerateArray().Select(x=>x.GetString()).SequenceEqual(expected) &&
                ModelInputs.Dependencies(file,selection).SequenceEqual(expected),
                "A shared mesh binding lost a placement or instance buffer");
        var changed=JsonNode.Parse(model)!;
        changed["meshes"]![1]!["extras"]=new JsonObject {["different"]=true};
        File.WriteAllText(file,changed.ToJsonString());
        try { ModelInputs.Dependencies(file,selection); }
        catch (InvalidDataException) { return; }
        throw new InvalidOperationException("Dependency scan reassigned a split mesh group");
    }

    private static void CheckModelDependencies(string scratch)
    {
        Directory.CreateDirectory(scratch);
        // Deliberately omit the sidecar files. Inspecting the selected inputs
        // must never read a sidecar, even when its accessor is compressed.
        string file=Path.Combine(scratch,"Selection.gltf");
        var doc=JsonNode.Parse("""
            {
              "asset":{"version":"2.0"},"scene":0,"scenes":[{"nodes":[0]},{"nodes":[1]}],
              "extensionsRequired":["KHR_draco_mesh_compression","KHR_meshopt_compression"],
              "nodes":[
                {"mesh":1,"extensions":{"EXT_mesh_gpu_instancing":{"attributes":{"TRANSLATION":8}}}},
                {"children":[2]},
                {"mesh":0,"weights":[0,1],"extensions":{"EXT_mesh_gpu_instancing":{"attributes":{"TRANSLATION":7}}}}
              ],
              "buffers":[
                {"uri":"Raw.bin"},{"uri":"Packed.bin"},{"uri":"Geometry.drc"},{"uri":"Position.bin"},
                {"uri":"Paint%20indices.bin"},{"uri":"Paint.bin"},{"uri":"Secondary.bin"},{"uri":"Muted.bin"},
                {"uri":"Morph.bin"},{"uri":"Instances.bin"},{"uri":"../unsafe.bin"},{"uri":"Unused.bin"},
                {"uri":"Normal0.bin"},{"uri":"Normal1.bin"}
              ],
              "bufferViews":[
                {"buffer":0,"extensions":{"KHR_meshopt_compression":{"buffer":1}}},
                {"buffer":2},{"buffer":3},{"buffer":4},{"buffer":5},{"buffer":6},
                {"buffer":7},{"buffer":8},{"buffer":9},{"buffer":10},{"buffer":11},
                {"buffer":12,"extensions":{"KHR_meshopt_compression":{"buffer":13}}}
              ],
              "accessors":[
                {"bufferView":2},{"sparse":{"indices":{"bufferView":3},"values":{"bufferView":4}}},
                {"bufferView":0},{"bufferView":5},{"bufferView":10},{"bufferView":6},
                {"bufferView":7},{"bufferView":8},{"bufferView":9}
              ],
              "meshes":[
                {"name":"Panel","weights":[1,0],"primitives":[
                  {"material":0,"attributes":{"POSITION":0,"COLOR_0":1,"TEXCOORD_2":2,"TEXCOORD_1":3,"TEXCOORD_0":4},
                   "targets":[{"POSITION":5},{"POSITION":6}],
                   "extensions":{"KHR_draco_mesh_compression":{"bufferView":1,"attributes":{"POSITION":42}}}}
                ]},
                {"name":"Dormant","primitives":[{"attributes":{"POSITION":8},"material":1}]}
              ],
              "materials":[
                {"name":"Paint","normalTexture":{"index":2,"texCoord":2},"emissiveFactor":[1,0,0],
                 "emissiveTexture":{"index":3,"texCoord":2},"occlusionTexture":{"index":5,"texCoord":2,"strength":0},
                 "pbrMetallicRoughness":{"baseColorTexture":{"index":4}},
                 "extensions":{"KHR_materials_pbrSpecularGlossiness":{
                   "diffuseTexture":{"index":0,"texCoord":2},
                   "specularGlossinessTexture":{"index":1,"extensions":{"KHR_texture_transform":{"texCoord":2}}}
                 }}},
                {"name":"Unused","emissiveFactor":[1,1,1],"emissiveTexture":{"index":4}}
              ],
              "textures":[{"source":0},{"source":1},{"source":2},{"source":3},{"source":4},{"source":5}],
              "images":[{"uri":"Diffuse.png"},{"uri":"Gloss.png"},{"bufferView":11,"mimeType":"image/png"},
                        {"uri":"Neon.png"},{"uri":"../dormant.png"},{"uri":"Ambient.png"}]
            }
            """)!;
        using var selection=JsonDocument.Parse("""
            {"selectionScene":1,"meshes":[{"select":"Panel"}],"materials":[{"select":"Paint"}]}
            """);
        void Check(string input,params string[] files)
        {
            var found=ModelInputs.Dependencies(input,selection.RootElement);
            Require(found.SequenceEqual(files.Order(StringComparer.Ordinal)),
                    "Incorrect glTF dependencies "+string.Join(", ",found));
        }
        // UVs remain available for replacement materials, and an initially
        // zero-weight morph can still be animated. Their buffers stay live
        // when an individual map changes coordinates or a surface is unlit.
        string[] shared=["Paint indices.bin","Paint.bin","Secondary.bin","Unused.bin","Muted.bin","Morph.bin",
                         "Instances.bin","Diffuse.png","Gloss.png","Ambient.png"];
        File.WriteAllText(file,doc.ToJsonString());
        Check(file,[..shared,"Neon.png","Geometry.drc","Packed.bin","Normal1.bin"]);
        // Both the Studio scan and the cooker prefer authored KTX2
        // levels unless the asset specifically requires WebP instead.
        var alternatives=doc.DeepClone();
        var images=alternatives["images"]!.AsArray();
        images.Add(new JsonObject{["uri"]="Color.webp"});
        images.Add(new JsonObject{["uri"]="Color.ktx2"});
        images.Add(new JsonObject{["uri"]="Finish.ktx2"});
        alternatives["textures"]![0]!["extensions"]=JsonNode.Parse("""
            {"EXT_texture_webp":{"source":6},"KHR_texture_basisu":{"source":7}}
            """);
        alternatives["textures"]![1]!["extensions"]=JsonNode.Parse("""{"KHR_texture_basisu":{"source":8}}""");
        string[] compressed=[..shared.Except(["Diffuse.png","Gloss.png"]),"Finish.ktx2",
                             "Neon.png","Geometry.drc","Packed.bin","Normal1.bin"];
        File.WriteAllText(file,alternatives.ToJsonString());
        Check(file,[..compressed,"Color.ktx2"]);
        alternatives["extensionsRequired"]!.AsArray().Add("EXT_texture_webp");
        File.WriteAllText(file,alternatives.ToJsonString());
        Check(file,[..compressed,"Color.webp"]);
        alternatives["extensionsRequired"]!.AsArray().Add("KHR_texture_basisu");
        File.WriteAllText(file,alternatives.ToJsonString());
        Check(file,[..compressed,"Color.ktx2"]);

        // Reimport follows every active binding, including zero-strength
        // maps and extra UV and tangent buffers used by a morph target.
        var extended=doc.DeepClone();
        var surface=extended["materials"]![0]!;
        var extensions=surface["extensions"]!.AsObject();
        var primitive=extended["meshes"]![0]!["primitives"]![0]!;
        static int Attribute(JsonNode model,string name)
        {
            var buffers=model["buffers"]!.AsArray();
            var views=model["bufferViews"]!.AsArray();
            var accessors=model["accessors"]!.AsArray();
            buffers.Add(new JsonObject{["uri"]=name+".bin"});
            views.Add(new JsonObject{["buffer"]=buffers.Count-1});
            accessors.Add(new JsonObject{["bufferView"]=views.Count-1});
            return accessors.Count-1;
        }
        primitive["attributes"]!["TANGENT"]=Attribute(extended,"Tangent");
        primitive["targets"]![1]!["TANGENT"]=Attribute(extended,"DeltaTangent");
        primitive["attributes"]!["TEXCOORD_0"]=Attribute(extended,"UV0");
        primitive["targets"]![1]!["TEXCOORD_0"]=Attribute(extended,"DeltaUV0");
        string[] names=["Rough","Metal","Opacity","Height","Coat","CoatRough","CoatNormal",
            "Transmission","TintLayer","OpticalIndex","TransmissionFilter"];
        foreach (var name in names)
        {
            extended["textures"]!.AsArray().Add(new JsonObject{["source"]=extended["images"]!.AsArray().Count});
            extended["images"]!.AsArray().Add(new JsonObject{["uri"]=name+".png"});
        }
        extensions["COSMIC_material_maps"]=JsonNode.Parse("""
            {"roughnessTexture":{"index":6,"texCoord":1},"metallicTexture":{"index":7},
             "opacityTexture":{"index":8,"texCoord":2},"heightTexture":{"index":9},
             "refraction":{"mode":1,"filter":[0.75,0.5,0.25]},
             "expressions":{"baseColorTexture":[{"primary":true},{"index":14},{"blend":5,"opacity":0.5}],
                            "iorTexture":[{"index":15}],"transmissionFilterTexture":[{"index":16}]}}
            """);
        extensions["KHR_materials_clearcoat"]=JsonNode.Parse("""
            {"clearcoatTexture":{"index":10},"clearcoatRoughnessTexture":{"index":11},
             "clearcoatNormalTexture":{"index":12}}
            """);
        extensions["KHR_materials_transmission"]=JsonNode.Parse("""{"transmissionTexture":{"index":13}}""");
        File.WriteAllText(file,extended.ToJsonString());
        Check(file,[..shared.Except(["Unused.bin"]),..names.Select(x=>x+".png"),
            "Tangent.bin","DeltaTangent.bin","UV0.bin","DeltaUV0.bin",
            "Neon.png","Geometry.drc","Packed.bin","Normal1.bin"]);
        extensions.Remove("KHR_materials_pbrSpecularGlossiness");
        extensions["KHR_materials_unlit"]=new JsonObject();
        surface["pbrMetallicRoughness"]=JsonNode.Parse("""
            {"baseColorTexture":{"index":0,"texCoord":2},"metallicRoughnessTexture":{"index":4}}
            """);
        File.WriteAllText(file,extended.ToJsonString());
        Check(file,"Paint indices.bin","Paint.bin","Secondary.bin","Muted.bin","Morph.bin","Instances.bin","Diffuse.png",
            "Opacity.png","TintLayer.png","Tangent.bin","DeltaTangent.bin","UV0.bin","DeltaUV0.bin","Geometry.drc","Packed.bin");
        var target=doc["meshes"]![0]!["primitives"]![0]!["targets"]![1]!.AsObject();
        target["COLOR_0"]=Attribute(doc,"DeltaColor");
        File.WriteAllText(file,doc.ToJsonString());
        Check(file,[..shared,"DeltaColor.bin","Neon.png","Geometry.drc","Packed.bin","Normal1.bin"]);
        target.Remove("COLOR_0");
        var glow=doc["materials"]![0]!["emissiveTexture"]!.AsObject();
        glow["texCoord"]=0;
        File.WriteAllText(file,doc.ToJsonString());
        Check(file,[..shared,"Neon.png","Geometry.drc","Packed.bin","Normal1.bin"]);
        glow["texCoord"]=2;
        glow["extensions"]=JsonNode.Parse("""{"KHR_texture_transform":{"offset":[0.125,0]}}""");
        File.WriteAllText(file,doc.ToJsonString());
        Check(file,[..shared,"Neon.png","Geometry.drc","Packed.bin","Normal1.bin"]);
        glow.Remove("extensions");
        var attributes=doc["meshes"]![0]!["primitives"]![0]!["extensions"]!
            ["KHR_draco_mesh_compression"]!["attributes"]!.AsObject();
        var colors=doc["accessors"]![1]!;
        doc["accessors"]![1]=new JsonObject {["bufferView"]=4};
        attributes.Add("COLOR_0",7);
        File.WriteAllText(file,doc.ToJsonString());
        Check(file,"Neon.png","Ambient.png","Geometry.drc","Packed.bin","Normal1.bin","Diffuse.png","Gloss.png",
              "Secondary.bin","Unused.bin","Muted.bin","Morph.bin","Instances.bin");
        attributes.Remove("COLOR_0");
        doc["accessors"]![1]=colors;
        doc.AsObject().Remove("extensionsRequired");
        doc["materials"]![0]!["extensions"]!["KHR_materials_emissive_strength"]=new JsonObject {["emissiveStrength"]=0};
        var codecs=doc["bufferViews"]![0]!["extensions"]!.AsObject();
        codecs.Remove("KHR_meshopt_compression");
        codecs.Add("EXT_meshopt_compression",new JsonObject {["buffer"]=1});
        File.WriteAllText(file,doc.ToJsonString());
        Check(file,[..shared,"Position.bin","Raw.bin","Normal0.bin","Neon.png"]);
        string glb=Path.ChangeExtension(file,"glb");
        File.WriteAllBytes(Path.Combine(scratch,"Raw.bin"),[0,0,0,0]);
        BinaryInstrument(file,glb);
        Check(glb,[..shared,"Position.bin","Normal0.bin","Neon.png"]);
        byte[] binary=File.ReadAllBytes(glb);
        binary[^12]=8;
        File.WriteAllBytes(glb,binary);
        bool refused=false;
        try { ModelInputs.Dependencies(glb,selection.RootElement); }
        catch (InvalidDataException) { refused=true; }
        Require(refused,"Accepted a truncated binary glTF fallback");
        doc["buffers"]![0]!.AsObject().Remove("uri");
        doc["accessors"]![0]!.AsObject().Remove("bufferView");
        File.WriteAllText(file,doc.ToJsonString());
        Check(file,[..shared,"Geometry.drc","Packed.bin","Normal0.bin","Neon.png"]);
        doc["buffers"]![1]!["uri"]="../outside.bin";
        File.WriteAllText(file,doc.ToJsonString());
        try { ModelInputs.Dependencies(file,selection.RootElement); }
        catch (InvalidDataException) { return; }
        throw new InvalidOperationException("Accepted an unsafe compressed sidecar");
    }
}
