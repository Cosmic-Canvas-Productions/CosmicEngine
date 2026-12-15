using System.Diagnostics;
using System.Globalization;
using System.Numerics;
using System.Text.Json;
using System.Text.Json.Nodes;

namespace MeridianSource;

internal sealed record Instance(Mesh Mesh, string Name, Vector3 Position, float Rotation, int Script);

internal sealed class Model(string title = "Meridian", int chartDensity = 40)
{
    internal readonly List<Instance> Instances = [];
    internal void Place(Mesh mesh, float x = 0, float y = 0, float z = 0, float rotation = 0, int script = 0,
                        string? name = null) =>
        Instances.Add(new(mesh,name ?? mesh.Name,new(x,y,z),rotation,script));

    private static float[] V(Vector3 v) => [v.X,v.Y,v.Z];
    private static float[] Matrix(Matrix4x4 m) =>
        [m.M11,m.M12,m.M13,m.M14,m.M21,m.M22,m.M23,m.M24,m.M31,m.M32,m.M33,m.M34,m.M41,m.M42,m.M43,m.M44];
    private static string Id(int i) => i.ToString(CultureInfo.InvariantCulture);
    private static readonly JsonSerializerOptions Options = new() { WriteIndented = true };

    internal void Export(string source)
    {
        string buffer = title + ".bin";
        var accessors = new List<object>();
        var views = new List<object>();
        var meshes = new List<object>();
        var nodes = new List<object>();
        var materials = new List<JsonObject>();
        var textures = new List<string>();
        var finishes = new Dictionary<Finish,int>();
        var geometry = new Dictionary<Mesh,int>();
        using var writer = new BinaryWriter(new FileStream(Path.Combine(source,buffer),FileMode.CreateNew));
        JsonObject Texture(string name)
        {
            if (!textures.Contains(name)) textures.Add(name);
            return new() { ["index"] = textures.IndexOf(name) };
        }
        int Material(Finish kind)
        {
            if (finishes.TryGetValue(kind,out int index)) return index;
            Paint paint = Finishes.Material(kind);
            var pbr = new JsonObject
            {
                ["baseColorFactor"] = new JsonArray(paint.Tint.X,paint.Tint.Y,paint.Tint.Z,1),
                ["metallicFactor"] = paint.Metal,
                ["roughnessFactor"] = paint.Roughness
            };
            var material = new JsonObject { ["name"] = kind.ToString(), ["pbrMetallicRoughness"] = pbr };
            if (paint.Pigment != null) pbr["baseColorTexture"] = Texture(paint.Pigment);
            if (paint.Surface != null) pbr["metallicRoughnessTexture"] = Texture(paint.Surface);
            if (paint.Normal != null) material["normalTexture"] = Texture(paint.Normal);
            finishes.Add(kind,materials.Count);
            materials.Add(material);
            return materials.Count-1;
        }
        int View(Action write)
        {
            long start = writer.BaseStream.Position;
            write();
            views.Add(new { buffer = 0, byteOffset = start, byteLength = writer.BaseStream.Position-start });
            return views.Count-1;
        }
        void Write(Vector3 v)
        {
            writer.Write(v.X);
            writer.Write(v.Y);
            writer.Write(v.Z);
        }
        int Accessor(object data)
        {
            accessors.Add(data);
            return accessors.Count-1;
        }
        object PrimitiveData(Finish kind, Primitive part)
        {
            var low = new Vector3(float.MaxValue);
            var high = -low;
            var count = part.Vertices.Count;
            int pos = View(() =>
            {
                foreach (var vertex in part.Vertices)
                {
                    low = Vector3.Min(low,vertex.Position);
                    high = Vector3.Max(high,vertex.Position);
                    Write(vertex.Position);
                }
            });
            int normal = View(() => { foreach (var vertex in part.Vertices) Write(vertex.Normal); });
            int uv = View(() => { foreach (var vertex in part.Vertices) { writer.Write(vertex.Uv.X); writer.Write(vertex.Uv.Y); } });
            int triangles = View(() => { foreach (var index in part.Triangles) writer.Write(index); });
            return new
            {
                attributes = new
                {
                    POSITION = Accessor(new { bufferView = pos, componentType = 5126, count, type = "VEC3", min = V(low), max = V(high) }),
                    NORMAL = Accessor(new { bufferView = normal, componentType = 5126, count, type = "VEC3" }),
                    TEXCOORD_0 = Accessor(new { bufferView = uv, componentType = 5126, count, type = "VEC2" })
                },
                indices = Accessor(new { bufferView = triangles, componentType = 5125, count = part.Triangles.Count, type = "SCALAR" }),
                material = Material(kind)
            };
        }
        foreach (var instance in Instances)
        {
            if (!geometry.TryGetValue(instance.Mesh,out int index))
            {
                index = meshes.Count;
                geometry.Add(instance.Mesh,index);
                var primitives = instance.Mesh.Parts.Select(p => PrimitiveData(p.Key,p.Value)).ToArray();
                meshes.Add(new { name = instance.Mesh.Name, primitives });
            }
            nodes.Add(new { name = instance.Name, mesh = index,
                matrix = Matrix(Matrix4x4.CreateRotationZ(instance.Rotation) * Matrix4x4.CreateTranslation(instance.Position)) });
        }
        var document = new
        {
            asset = new { version = "2.0", generator = "Cosmic / " + title }, scene = 0,
            scenes = new[] { new { nodes = Enumerable.Range(0,nodes.Count) } }, nodes, meshes, materials,
            images = textures.Select(s => new { uri = s }),
            textures = Enumerable.Range(0,textures.Count).Select(i => new { source = i }),
            buffers = new[] { new { uri = buffer, byteLength = writer.BaseStream.Length } },
            bufferViews = views, accessors
        };
        File.WriteAllText(Path.Combine(source,title+".gltf"), JsonSerializer.Serialize(document,Options));
    }

    private void Author(string scene, Action<JsonObject>? customize)
    {
        var document = JsonNode.Parse(File.ReadAllText(scene))!;
        var objects = document["objects"]!.AsArray();
        var scripts = Instances.Where(i => i.Script != 0).ToDictionary(i => i.Name);
        foreach (var item in objects)
        {
            if (scripts.TryGetValue(item!["name"]!.GetValue<string>(),out var instance))
                item["scripts"] = new JsonArray(Id(instance.Script));
        }
        var camera = objects.Single(n => n!["camera"] != null)!;
        camera["name"] = "Player";
        var pose = Matrix4x4.CreateWorld(new(.10f,.31f,6.52f),new(-.10f,-.27f,-6.32f),Vector3.UnitY);
        camera["local"] = JsonSerializer.SerializeToNode(Matrix(pose));
        camera["camera"]!["verticalFovRadians"] = .625f;
        int last = objects.Count;
        void Lamp(string name, Vector3 position, Vector3 intensity, float radius, float range)
        {
            objects.Add(JsonSerializer.SerializeToNode(new
            {
                id = Id(++last), name, parent = "0", local = Matrix(Matrix4x4.CreateTranslation(position)),
                light = new { intensity = V(intensity), radius, range }
            }));
        }
        Lamp("Warm softbox",new(-2.2f,2.4f,3.8f),new(4200,3250,2250),.84f,9);
        Lamp("Window",new(2.9f,1.3f,2.1f),new(1450,2360,3280),.73f,7);
        Lamp("Lower bounce",new(.4f,-1.7f,3.25f),new(990,650,396),.84f,7);
        Lamp("Top edge",new(0,2.5f,-.32f),new(1100,660,270),.36f,4.7f);
        document["lastId"] = Id(last);
        customize?.Invoke(document.AsObject());
        File.WriteAllText(scene,document.ToJsonString(Options) + "\n");
    }

    internal void Create(string importer, string target, Action<JsonObject>? customize = null)
    {
        string output = Path.GetFullPath(target);
        string parent = Path.GetDirectoryName(output) ?? throw new ArgumentException("Expected a project directory");
        if (Directory.Exists(output) || File.Exists(output)) throw new IOException("Choose a new directory");
        var work = Directory.CreateDirectory(Path.Combine(parent, ".tabletop-" + Guid.NewGuid().ToString("N")));
        try
        {
            Finishes.Write(work.FullName);
            Export(work.FullName);
            string staging = Path.Combine(work.FullName,"Project");
            var command = new ProcessStartInfo(Path.GetFullPath(importer))
            {
                CreateNoWindow = true, UseShellExecute = false,
                RedirectStandardOutput = true, RedirectStandardError = true,
                ArgumentList = { "create", Path.Combine(work.FullName,title+".gltf"), staging,
                                 "--size", "512", "--density", Id(chartDensity) }
            };
            using var child = Process.Start(command) ?? throw new Exception("Could not start CosmicImport");
            var log = child.StandardOutput.ReadToEndAsync();
            var errors = child.StandardError.ReadToEndAsync();
            child.WaitForExit();
            Console.Out.Write(log.GetAwaiter().GetResult());
            Console.Error.Write(errors.GetAwaiter().GetResult());
            if (child.ExitCode != 0) throw new Exception($"Import failed ({child.ExitCode})");
            Author(Path.Combine(staging,"Game.scene.json"),customize);
            Directory.Move(staging,output);
        }
        finally { work.Delete(recursive: true); }
    }
}

