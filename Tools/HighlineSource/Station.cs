using System.Globalization;
using System.Numerics;
using System.Text.Json;
using System.Text.Json.Nodes;
using MeridianSource;

namespace HighlineSource;

// Regenerate the source art and corresponding editable scene in one pass.
// Every mesh remains a regular glTF asset, every platform a Studio body.
internal sealed partial class Station
{
    private readonly Model model=new("Highline",20);
    private readonly Dictionary<string,Vector3> origin=new(StringComparer.Ordinal)
    {
        ["Courier"]=new(0,.58f,0)
    };
    private readonly Dictionary<string,string> parents=new(StringComparer.Ordinal);
    private readonly Dictionary<string,JsonNode> bodies=new(StringComparer.Ordinal);
    private readonly Dictionary<string,JsonArray> fields=new(StringComparer.Ordinal);
    private static string Id(int n)=>n.ToString(CultureInfo.InvariantCulture);
    private static JsonNode Data(object value)=>JsonSerializer.SerializeToNode(value)!;
    private static JsonNode Matrix(Matrix4x4 m)=>Data(new float[]
    {
        m.M11,m.M12,m.M13,m.M14,m.M21,m.M22,m.M23,m.M24,
        m.M31,m.M32,m.M33,m.M34,m.M41,m.M42,m.M43,m.M44
    });
    private static JsonNode Position(Vector3 origin)=>Matrix(Matrix4x4.CreateTranslation(origin));

    private void Place(Mesh mesh,Vector3 position,int script=0,float angle=0,string? name=null)
    {
        name??=mesh.Name;
        model.Place(mesh,position.X,position.Y,position.Z,angle,script,name);
        origin.Add(name,position);
    }

    private void Part(Mesh mesh,string parent,Vector3 offset,int script,string? name=null,float angle=0)
    {
        name??=mesh.Name;
        Place(mesh,origin[parent]+offset,script,angle,name);
        parents.Add(name,parent);
    }

    private void Body(string key,object definition)=>bodies.Add(key,Data(definition));
    private void Floor(string name,float length,bool moving)=>Body(name,new
    {
        motion=moving ? "kinematic" : "static",
        collider=new {type="box",halfExtents=new[]{length/2,.30f,DeckDepth/2}},
        layer=0, mask=2
    });

    private void SetField(string key,int script,int id,int value)=>
        fields.Add(key,new JsonArray(Data(new {script=Id(script),id,type="int",value})));

    private void Author(JsonObject scene)
    {
        scene["cosmicScene"]=4;
        scene["physics"]=new JsonObject {["substeps"]=2};
        var nodes=scene["objects"]!.AsArray();
        for (int i=nodes.Count-1;i>=0;--i)
            if (nodes[i]!["light"]!=null) nodes.RemoveAt(i);

        var root=Data(new {name="Courier",parent="0",scripts=new[]{"7301"}});
        root["local"]=Position(origin["Courier"]);
        nodes.Insert(0,root);
        Body("Courier",new {motion="kinematic",collider=new {type="capsule",radius=.26f,halfCylinderLength=.32f},
            layer=1,mask=4});
        var ids=new Dictionary<string,string>(StringComparer.Ordinal);
        for (int i=0;i<nodes.Count;++i)
        {
            var node=nodes[i]!;
            var name=node["name"]!.GetValue<string>();
            node["id"]=Id(i+1);
            ids.Add(name,Id(i+1));
            if (parents.TryGetValue(name,out var parent))
            {
                node["parent"]=ids[parent];
                if (node["scripts"]?[0]?.GetValue<string>() is "7307" or "7308")
                {
                    var script=node["scripts"]![0]!.GetValue<string>();
                    node["scriptFields"]=new JsonArray(Data(new {script,id=1,type="object",value=ids[parent]}));
                }
                var offset=origin[name]-origin[parent];
                var matrix=node["local"]!.AsArray();
                matrix[12]=offset.X;
                matrix[13]=offset.Y;
                matrix[14]=offset.Z;
            }
            if (bodies.TryGetValue(name,out var body)) node["body"]=body;
            if (fields.TryGetValue(name,out var style)) node["scriptFields"]=style;
        }
        var camera=nodes.Single(n=>n!["camera"]!=null)!;
        camera["name"]="Follow camera";
        camera["local"]=Matrix(Matrix4x4.CreateWorld(new(1.37f,2.38f,7.23f),new(0,-1.34f,-7.23f),Vector3.UnitY));
        camera["camera"]!["verticalFovRadians"]=.641f;
        camera["scripts"]=new JsonArray("7311");

        void Light(string name,Vector3 point,Vector3 intensity,float radius,float range)
        {
            var lamp=Data(new {id=Id(nodes.Count+1),name,parent="0",
                light=new {intensity=new[]{intensity.X,intensity.Y,intensity.Z},radius,range}});
            lamp["local"]=Position(point);
            nodes.Add(lamp);
        }
        for (int i=0;i<6;++i)
        {
            float x=i*5.5f;
            float y=i switch {0=>0,1 or 2=>.76f,3=>2,4=>1.52f,_=>.95f};
            Light("Canopy "+(i+1),new(x-1.6f,y+4.36f,3.8f),new(4020,3010,1960),.743f,8.5f);
            Light("Sky rim "+(i+1),new(x+1.6f,y+3.68f,-2.16f),new(639,1802,3030),.581f,7.5f);
            Light("Arc lamps "+(i+1),new(x+1.3f,y+.023f,3.56f),new(595,552,608),.51f,6.6f);
            Light("Dome light "+(i+1),new(x-.61f,2.13f,-4.47f),new(512,553,1102),.68f,6.3f);
        }
        scene["lastId"]=Id(nodes.Count);
        Console.WriteLine($"Highline · {nodes.Count} objects · {bodies.Count} physics bodies");
    }

    private static int Main(string[] args)
    {
        if (args.Length!=2)
        {
            Console.Error.WriteLine("HighlineSource PATH_TO_COSMICIMPORT NEW_ASSETS_DIRECTORY");
            return 2;
        }
        var scene=new Station();
        scene.Courier();
        scene.Crossing();
        scene.Signals();
        scene.Horizon();
        scene.model.Create(args[0],args[1],scene.Author);
        return 0;
    }
}
