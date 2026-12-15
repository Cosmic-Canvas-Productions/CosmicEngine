using MeridianSource;
using System.Globalization;
using System.Numerics;
using System.Text.Json;
using System.Text.Json.Nodes;

namespace MoonwakeSource;

// The same glTF passes through the production importer as an outside
// model. The extra editable scene includes gameplay, lights and bodies.
internal sealed partial class Harbor
{
    private readonly Model model=new("Moonwake",20);
    private readonly Dictionary<string,Vector3> origins=new(StringComparer.Ordinal)
    {
        ["Ferry"]=new(0,-1.28f,0),
        ["Lantern"]=new(-1.6f,.68f,0)
    };
    private readonly Dictionary<string,string> parents=new(StringComparer.Ordinal);
    private readonly Dictionary<string,JsonArray> fields=new(StringComparer.Ordinal);

    private static string Id(int n)=>n.ToString(CultureInfo.InvariantCulture);
    private static JsonNode Data(object value)=>JsonSerializer.SerializeToNode(value)!;
    private static JsonNode Matrix(Matrix4x4 m)=>Data(new float[]
    {
        m.M11,m.M12,m.M13,m.M14,m.M21,m.M22,m.M23,m.M24,
        m.M31,m.M32,m.M33,m.M34,m.M41,m.M42,m.M43,m.M44
    });
    private static JsonNode Position(Vector3 origin)=>Matrix(Matrix4x4.CreateTranslation(origin));

    private void Place(Mesh mesh,Vector3 at=default,int script=0,string? name=null,int number=0)
    {
        name??=mesh.Name;
        model.Place(mesh,at.X,at.Y,at.Z,0,script,name);
        origins.Add(name,at);
        if (number!=0)
            fields.Add(name,new JsonArray(Data(new {script=Id(script),id=1,type="int",value=number})));
    }

    private void Child(Mesh mesh,string parent,Vector3 at,int script)
    {
        Place(mesh,origins[parent]+at,script);
        parents.Add(mesh.Name,parent);
    }

    private void Author(JsonObject scene)
    {
        scene["cosmicScene"]=4;
        scene["physics"]=Data(new {gravity=new[]{0,0,0},substeps=2});
        var nodes=scene["objects"]!.AsArray();
        for (int i=nodes.Count-1;i>=0;--i)
            if (nodes[i]!["light"]!=null) nodes.RemoveAt(i);

        void Root(int index,string name,string script,object body)
        {
            var node=Data(new {name,parent="0",scripts=new[]{script},body});
            node["local"]=Position(origins[name]);
            nodes.Insert(index,node);
        }
        Root(0,"Ferry","7401",new {motion="kinematic",sensor=true,layer=0,mask=2,
            collider=new {type="box",halfExtents=new[]{.68f,.095f,.32f}}});
        Root(1,"Lantern","7402",new {motion="dynamic",startSuspended=true,layer=1,mask=1,
            linearDamping=0,gravityFactor=0,collider=new {type="sphere",radius=.212f}});
        fields.Add("Ferry",new JsonArray(Data(new {script="7401",id=1,type="object",value="2"})));
        var ids=new Dictionary<string,string>(StringComparer.Ordinal);
        for (int i=0;i<nodes.Count;++i)
        {
            var node=nodes[i]!;
            string name=node["name"]!.GetValue<string>();
            node["id"]=Id(i+1);
            ids.Add(name,Id(i+1));
            if (parents.TryGetValue(name,out var parent))
            {
                node["parent"]=ids[parent];
                node["local"]=Position(origins[name]-origins[parent]);
            }
            if (fields.TryGetValue(name,out var style)) node["scriptFields"]=style;
        }
        var camera=nodes.Single(n=>n!["camera"]!=null)!;
        camera["name"]="Waterfront";
        camera["local"]=Matrix(Matrix4x4.CreateWorld(new(0,1.55f,9.25f),new(0,-1.62f,-9.25f),Vector3.UnitY));
        camera["camera"]!["verticalFovRadians"]=.622f;

        void Light(string name,Vector3 at,Vector3 color,float radius,float range,string parent="0")
        {
            var lamp=Data(new {id=Id(nodes.Count+1),name,parent,
                light=new {intensity=new[]{color.X,color.Y,color.Z},radius,range}});
            lamp["local"]=Position(at);
            nodes.Add(lamp);
        }
        Light("Silk glow",new(.08f,.041f,.695f),new(319,158,26),.226f,1.47f,"2");
        Light("Cabin lamp",new(.12f,.58f,.91f),new(129,91,62),.32f,2.4f,"1");
        Light("Quay",new(-2,3.8f,3.5f),new(3720,2780,1900),.89f,8.5f);
        Light("Night sky",new(2.5f,2.5f,4.54f),new(1750,2500,3420),.94f,9);
        Light("Gate",new(-.5f,1.85f,3.8f),new(1281,1214,964),.62f,5.9f);
        Light("Wake",new(0,-.38f,2.2f),new(320,676,764),.78f,5.6f);
        Light("Moonlight",new(.64f,1.48f,-6.8f),new(4100,3830,3470),1.01f,7.63f);
        Light("Roof tiles",new(-2.27f,3.2f,-1.84f),new(469,730,1460),.78f,8);
        Light("Reflections",new(.91f,.8f,-2.16f),new(603,588,712),.75f,6.6f);
        for (int side=-1;side<=1;side+=2)
        {
            string bank=side<0 ? "West" : "East";
            Light(bank+" garden",new(side*4.12f,1.21f,1.31f),new(851,367,227),.54f,5);
            Light(bank+" inn",new(side*3.59f,.27f,-1.34f),new(962,398,95),.54f,5.4f);
            Light(bank+" ridge",new(side*6.53f,2.76f,-5.13f),new(281,442,846),.65f,7.77f);
        }
        scene["lastId"]=Id(nodes.Count);
        Console.WriteLine($"Moonwake · {nodes.Count} authored objects · two physics bodies");
    }

    private static int Main(string[] args)
    {
        if (args.Length!=2)
        {
            Console.Error.WriteLine("MoonwakeSource PATH_TO_COSMICIMPORT NEW_ASSETS_DIRECTORY");
            return 2;
        }
        var scene=new Harbor();
        scene.Boat();
        scene.Lantern();
        scene.Signs();
        scene.Water();
        scene.Gardens();
        scene.Bridge();
        scene.Houses();
        scene.Mountains();
        scene.model.Create(args[0],args[1],scene.Author);
        return 0;
    }
}
