using Cosmic.Tools;
using System.IO;
using System.Numerics;
using System.Text.Json;
using System.Text.Json.Nodes;

namespace Cosmic.StudioChecks;

internal static partial class Checks
{
    // Replace one slot of the staged source. Keep all other glTF resources,
    // the logical mesh ID and material assignment intact. No sample art is
    // generated or modified in the checkout.
    private static void ReplaceSampleSurface(GameWorkspace game,bool platform)
    {
        string stem=Path.Combine(game.Root,"Assets","Source",game.Name);
        var document=JsonNode.Parse(File.ReadAllBytes(stem+".gltf"))!;
        var mesh=document["meshes"]!.AsArray().Single(m=>m!["name"]!.GetValue<string>()==
            (platform ? "Departure" : "Tidal basin"))!;
        var primitive=mesh["primitives"]![0]!;
        List<Vector3> positions=[],normals=[];
        List<Vector2> uvs=[];
        List<uint> indices=[];

        void Face(Vector3 center,Vector3 u,Vector3 v)
        {
            var n=Vector3.Normalize(Vector3.Cross(u,v));
            uint start=(uint)positions.Count;
            positions.AddRange([center-u-v,center+u-v,center+u+v,center-u+v]);
            normals.AddRange([n,n,n,n]);
            uvs.AddRange([Vector2.Zero,Vector2.UnitX,Vector2.One,Vector2.UnitY]);
            indices.AddRange([start,start+1,start+2,start,start+2,start+3]);
        }
        if (platform)
        {
            // Twelve separate beams form a deeper departure deck. Its
            // walkable box is edited independently in the scene below.
            for (int i=0;i<12;i++)
            {
                var center=new Vector3(-2.2f+.4f*i,0,0);
                var x=.198f*Vector3.UnitX;
                var y=.30f*Vector3.UnitY;
                var z=1.64f*Vector3.UnitZ;
                Face(center+x,y,z); Face(center-x,z,y);
                Face(center+y,z,x); Face(center-y,x,z);
                Face(center+z,x,y); Face(center-z,y,x);
            }
        }
        else
        {
            // A new wavy channel, sampled on a different grid from the
            // original tiled surface. This mesh never drives the catch logic.
            const uint wide=29,deep=17;
            for (uint j=0;j<=deep;j++)
            for (uint i=0;i<=wide;i++)
            {
                float u=i/(float)wide,v=j/(float)deep;
                float x=(u-.5f)*19,z=14*v-9.5f;
                float phase=1.3f*x-.85f*z;
                positions.Add(new(x,-1.89f+.04f*MathF.Sin(phase),z));
                normals.Add(Vector3.Normalize(new(-.052f*MathF.Cos(phase),1,.034f*MathF.Cos(phase))));
                uvs.Add(new(u,v));
                if (i==wide || j==deep) continue;
                uint a=j*(wide+1)+i,b=a+wide+1;
                indices.AddRange([a,b,a+1,a+1,b,b+1]);
            }
        }

        string binary=stem+".bin";
        Require(document["buffers"]![0]!["uri"]!.GetValue<string>()==Path.GetFileName(binary),
            "Unexpected sample buffer");
        using var stream=new FileStream(binary,FileMode.Append,FileAccess.Write);
        using var writer=new BinaryWriter(stream);
        var views=document["bufferViews"]!.AsArray();
        var accessors=document["accessors"]!.AsArray();
        int Store(string type,int component,int count,Action write)
        {
            while (stream.Position%4!=0) writer.Write((byte)0);
            long start=stream.Position;
            write();
            views.Add(JsonSerializer.SerializeToNode(new {buffer=0,byteOffset=start,byteLength=stream.Position-start}));
            var accessor=new JsonObject {["bufferView"]=views.Count-1,["componentType"]=component,
                ["count"]=count,["type"]=type};
            accessors.Add(accessor);
            return accessors.Count-1;
        }
        int Vectors(List<Vector3> values)=>Store("VEC3",5126,values.Count,()=>
        {
            foreach (var v in values) { writer.Write(v.X); writer.Write(v.Y); writer.Write(v.Z); }
        });
        int p=Vectors(positions);
        var min=positions.Aggregate(Vector3.Min);
        var max=positions.Aggregate(Vector3.Max);
        accessors[p]!["min"]=new JsonArray(min.X,min.Y,min.Z);
        accessors[p]!["max"]=new JsonArray(max.X,max.Y,max.Z);
        var attributes=primitive["attributes"]!;
        attributes["POSITION"]=p;
        attributes["NORMAL"]=Vectors(normals);
        attributes["TEXCOORD_0"]=Store("VEC2",5126,uvs.Count,()=>
        {
            foreach (var v in uvs) { writer.Write(v.X); writer.Write(v.Y); }
        });
        primitive["indices"]=Store("SCALAR",5125,indices.Count,()=>
        {
            foreach (uint index in indices) writer.Write(index);
        });
        document["buffers"]![0]!["byteLength"]=stream.Length;
        File.WriteAllText(stem+".gltf",document.ToJsonString());
    }

    private sealed record RevisedLevel(ulong Mesh,uint Triangles,ulong Camera,Matrix4x4 View,ulong World)
    {
        public void Check(Project project)
        {
            Require(project.Origin(AssetKind.Mesh,Mesh).Mesh?.Triangles==Triangles &&
                project.Find(Camera).Local==View && project.WorldDigest(project.State.Revision)==World,
                "The saved layout, camera or replacement mesh did not survive the round trip");
        }
    }

    private static RevisedLevel ReviseSample(GameWorkspace game,string output)
    {
        bool platform=game.Name=="Highline";
        using var project=Project.OpenEditable(game.Id,game.Scene,game.Assets,game.Cache);
        Revision Now()=>project.State.Revision;
        SceneObject Find(Func<SceneObject,bool> condition)=>Enumerable.Range(0,(int)project.State.Count)
            .Select(i=>project.At((uint)i)).Single(condition);
        var target=Find(row=>row.Name==(platform ? "Departure" : "Tidal basin"));
        var camera=Find(row=>row.Camera!=null);
        ulong mesh=target.Mesh!.Asset;
        var before=project.Origin(AssetKind.Mesh,mesh);
        string previous=project.Library.Digest;
        ulong initial=project.WorldDigest(Now());
        ReplaceSampleSurface(game,platform);
        project.ReloadAssets(Now());
        var changed=project.Origin(AssetKind.Mesh,mesh);
        Require(before.Mesh!.Triangles!=changed.Mesh!.Triangles && previous!=project.Library.Digest &&
            before.Materials.SequenceEqual(changed.Materials) && initial==project.WorldDigest(Now()),
            "Artwork reload must change the geometry and preserve the scene and bindings");
        void Move(SceneObject obj,Vector3 delta)
        {
            var local=obj.Local;
            local.Translation+=delta;
            project.Transform(Now(),obj.Id,obj.Parent,local);
        }
        if (platform)
        {
            var body=target.Body!.Value;
            project.SetBody(Now(),target.Id,body with {Shape=Collider.Box(body.Shape.Size with {Z=1.64f})});
        }
        else
        {
            Move(Find(row=>row.Name=="Port"),new(-.45f,0,-.8f));
            Move(Find(row=>row.Name=="Starboard"),new(.45f,0,.4f));
            Move(Find(row=>row.Name=="Ferry"),new(.35f,0,.15f));
        }
        Move(camera,new(.21f,.31f,1.08f));
        var level=new RevisedLevel(mesh,changed.Mesh.Triangles,camera.Id,project.Find(camera.Id).Local,
            project.WorldDigest(Now()));
        Require(level.View!=camera.Local && level.World!=initial,"Camera or layout unchanged");
        SaveSample(game,project,output);
        Console.WriteLine($"{game.Name} mesh {mesh}, {before.Mesh.Triangles} to {level.Triangles} triangles. "+
            $"Camera {camera.Local.Translation} to {level.View.Translation}");
        File.WriteAllText(Path.Combine(output,"Revision.json"),JsonSerializer.Serialize(new
        {
            previous,changed=project.Library.Digest,mesh,before=before.Mesh.Triangles,after=level.Triangles,
            camera=camera.Id,original=camera.Local.Translation,edited=level.View.Translation
        },new JsonSerializerOptions{IncludeFields=true}));
        return level;
    }

    private static void CheckNewLayout(string game,Project play)
    {
        if (game=="Highline")
        {
            var start=play.Find(8);
            var probes=new PhysicsHit[2];
            play.Raycast(play.State.Revision,[new(new(0,1,1.5f),new(0,-2,0),mask:1),
                new(new(0,1,1.85f),new(0,-2,0),mask:1)],probes);
            Require(probes[0].ObjectId==start.Id && !probes[1].Hit,"The replacement deck kept its old footprint");
        }
        else
        {
            var ferry=play.Find(1);
            Require(ferry.Local.Translation==new Vector3(.35f,-1.28f,.15f) &&
                new Pier(play).Read().Position==.35f,"Ferry did not start in the revised channel");
        }
    }
}
