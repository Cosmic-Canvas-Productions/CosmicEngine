using System.IO;

namespace Cosmic.TestAssets;

// Five vertices around a ridge. The mesh's +51 offset is ignored for
// skinning. The actual character is at +16. One vertex has two influences.
internal static class CharacterFixture
{
    internal static string Ensemble(string folder)
    {
        string file=Write(folder,scenery:true);
        static System.Text.Json.Nodes.JsonNode Parse(string value)=>System.Text.Json.Nodes.JsonNode.Parse(value)!;
        var source=Parse(File.ReadAllText(file));
        var roots=source["scenes"]![0]!["nodes"]!.AsArray();
        foreach (int id in new[]{6,7,8}) roots.Add(id);
        var nodes=source["nodes"]!.AsArray();
        nodes[0]!["name"]="Hips";
        nodes[1]!["name"]="Hand";
        nodes[1]!["children"]=Parse("[10]");
        nodes[2]!["name"]="Body";
        nodes.Add(Parse("""{"name":"Jacket","mesh":0,"skin":1}"""));
        nodes.Add(Parse("""{"name":"Second body","mesh":0,"skin":2}"""));
        nodes.Add(Parse("""{"name":"Spine","translation":[21,0,0],"children":[9]}"""));
        nodes.Add(Parse("""{"name":"Claw","translation":[0,1,0]}"""));
        nodes.Add(Parse("""{"name":"Sword","mesh":1,"translation":[0,0,0.5]}"""));
        var skins=source["skins"]!.AsArray();
        skins.Add(Parse("""{"joints":[0,1]}"""));
        skins.Add(Parse("""{"joints":[8,9],"inverseBindMatrices":4}"""));
        var clip=source["animations"]![1]!.DeepClone();
        clip["name"]="Claw wave";
        clip["channels"]![0]!["target"]!["node"]=9;
        source["animations"]!.AsArray().Add(clip);
        File.WriteAllText(file,source.ToJsonString());
        return file;
    }

    internal static string Write(string folder,bool scenery=false)
    {
        Directory.CreateDirectory(folder);
        string file=Path.Combine(folder,"Sail Ω.gltf");
        using (var bytes=new BinaryWriter(File.Create(Path.Combine(folder,"Sail.bin"))))
        {
            void Floats(params ReadOnlySpan<float> values)
            {
                foreach (float f in values) bytes.Write(f);
            }
            Floats(0,0,0, .64f,1,0, 0,2,0, -.64f,1,0, 0,1,.3f);
            bytes.Write(new byte[]{0,0,0,0, 0,0,0,0, 1,0,0,0, 0,0,0,0, 0,1,0,0});
            for (int i=0;i<4;++i) Floats(1,0,0,0);
            Floats(.5f,.5f,0,0);
            foreach (ushort index in new ushort[]{0,1,4, 1,2,4, 2,3,4, 3,0,4}) bytes.Write(index);
            for (int i=0;i<2;++i) Floats(1,0,0,0, 0,1,0,0, 0,0,1,0, 0,-i,0,1);
            Floats(0,.5f,1);
            Floats(16,0,0, 16.25f,0,0, 16,0,0);
            Floats(0,0,0,1, 0,0,.5f,.8660254f, 0,0,0,1);
            Floats(1,1,1, 1,1.375f,1, 1,1,1);
            if (bytes.BaseStream.Position!=444) throw new InvalidDataException("Sail stream layout changed");
        }
        File.WriteAllText(file,"""
            {
              "asset":{"version":"2.0"},"scene":0,"scenes":[{"nodes":[0,2]}],
              "nodes":[{"translation":[16,0,0],"children":[1]},
                       {"translation":[0,1,0]},{"translation":[51,0,0],"mesh":0,"skin":0}],
              "skins":[{"joints":[0,1],"inverseBindMatrices":4}],
              "meshes":[{"name":"Sail","primitives":[{"attributes":{"POSITION":0,"JOINTS_0":1,"WEIGHTS_0":2},
                         "indices":3,"material":0}]}],
              "materials":[{"name":"Apricot","pbrMetallicRoughness":{"baseColorFactor":[1,0.35,0.12,1],
                            "metallicFactor":0.1,"roughnessFactor":0.64}}],
              "animations":[
                {"name":"Drift Ω","samplers":[{"input":5,"output":6}],
                 "channels":[{"sampler":0,"target":{"node":0,"path":"translation"}}]},
                {"name":"Turn","samplers":[{"input":5,"output":7}],
                 "channels":[{"sampler":0,"target":{"node":1,"path":"rotation"}}]},
                {"name":"Reach","samplers":[{"input":5,"output":8}],
                 "channels":[{"sampler":0,"target":{"node":1,"path":"scale"}}]}
              ],
              "buffers":[{"uri":"Sail.bin","byteLength":444}],
              "bufferViews":[
                {"buffer":0,"byteOffset":0,"byteLength":60},
                {"buffer":0,"byteOffset":60,"byteLength":20},
                {"buffer":0,"byteOffset":80,"byteLength":80},
                {"buffer":0,"byteOffset":160,"byteLength":24},
                {"buffer":0,"byteOffset":184,"byteLength":128},
                {"buffer":0,"byteOffset":312,"byteLength":12},
                {"buffer":0,"byteOffset":324,"byteLength":36},
                {"buffer":0,"byteOffset":360,"byteLength":48},
                {"buffer":0,"byteOffset":408,"byteLength":36}
              ],
              "accessors":[
                {"bufferView":0,"componentType":5126,"count":5,"type":"VEC3","min":[-0.64,0,0],"max":[0.64,2,0.3]},
                {"bufferView":1,"componentType":5121,"count":5,"type":"VEC4"},
                {"bufferView":2,"componentType":5126,"count":5,"type":"VEC4"},
                {"bufferView":3,"componentType":5123,"count":12,"type":"SCALAR"},
                {"bufferView":4,"componentType":5126,"count":2,"type":"MAT4"},
                {"bufferView":5,"componentType":5126,"count":3,"type":"SCALAR","min":[0],"max":[1]},
                {"bufferView":6,"componentType":5126,"count":3,"type":"VEC3"},
                {"bufferView":7,"componentType":5126,"count":3,"type":"VEC4"},
                {"bufferView":8,"componentType":5126,"count":3,"type":"VEC3"}
              ]
            }
            """);
        if (scenery)
        {
            // The skeleton is at +16. Two unskinned diamonds on one
            // parent have their own transforms and share a single mesh.
            var model=System.Text.Json.Nodes.JsonNode.Parse(File.ReadAllText(file))!;
            model["scenes"]![0]!["nodes"]!.AsArray().Add(3);
            static System.Text.Json.Nodes.JsonNode Parse(string value)=>System.Text.Json.Nodes.JsonNode.Parse(value)!;
            var nodes=model["nodes"]!.AsArray();
            nodes.Add(Parse("""{"name":"Rigging","translation":[16,0,-0.5],"children":[4,5]}"""));
            nodes.Add(Parse("""{"name":"Port","mesh":1,"translation":[-1.1,0.5,0],"scale":[0.5,0.5,0.5]}"""));
            nodes.Add(Parse("""{"name":"Starboard","mesh":1,"translation":[1.1,0.5,0],"scale":[0.5,0.5,0.5]}"""));
            model["materials"]!.AsArray().Add(Parse("""
                {"name":"Sky","pbrMetallicRoughness":{"baseColorFactor":[0.08,0.38,0.76,1],"metallicFactor":0.08}}
                """));
            model["meshes"]!.AsArray().Add(Parse("""
                {"name":"Buoy","primitives":[{"attributes":{"POSITION":0},"indices":3,"material":1}]}
                """));
            File.WriteAllText(file,model.ToJsonString());
        }
        return file;
    }
}
