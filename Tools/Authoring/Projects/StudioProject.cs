using System.Numerics;
using System.Text.Json;

namespace Cosmic.Tools;

internal sealed partial class GameWorkspace
{
    // Both Studio and the camera-only starter use the same editable source
    // library. An existing project keeps its original provider when opened.
    internal static GameWorkspace NewStudioProject(string destination,string name,bool allowApproximation=false,
        int textureSize=512,float chartDensity=16,CancellationToken cancel=default,bool camera=false)
    {
        if (textureSize is <4 or >ModelImport.MaximumTextureSize || !float.IsFinite(chartDensity) ||
            chartDensity!=0 && chartDensity is <.125f or >256)
            throw new ArgumentOutOfRangeException(nameof(textureSize),$"Choose 4–{ModelImport.MaximumTextureSize} working pixels and 0 or 0.125–256 chart texels per metre.");
        cancel.ThrowIfCancellationRequested();
        using var pending=new Creation(destination,name,true);
        var game=pending.Game;
        var folder=Path.Combine(game.AssetRoot,"Primitives");
        Directory.CreateDirectory(folder);
        if (camera) Install("Empty.json",game.Scene);
        else File.WriteAllBytes(game.Scene,"""{"cosmicScene":1,"lastId":"0","objects":[]}"""u8);
        var shapes=new PrimitiveSource();
        shapes.Box();
        shapes.Plane();
        shapes.Sphere();
        shapes.Write(folder,game.Assets,textureSize,chartDensity,allowApproximation);
        InitializeWorkspace(game);
        return pending.Publish(cancel);
    }

    private static void InitializeWorkspace(GameWorkspace game)
    {
        // Package locks and authored dependencies pin exact bytes. Preserve
        // their contents across checkouts regardless of core.autocrlf.
        File.WriteAllText(Path.Combine(game.Root,".gitattributes"),"* -text\n");
        foreach (var path in new[]{"Editor","Assets/UI","ProjectSettings","Incoming","Prefabs","Packages"})
        {
            Directory.CreateDirectory(Path.Combine(game.Root,path));
            File.WriteAllBytes(Path.Combine(game.Root,path,".gitkeep"),[]);
        }
        File.WriteAllBytes(Path.Combine(game.Root,WindowsFile),JsonSerializer.SerializeToUtf8Bytes(WindowsSettings.Starter,SettingsFormat));
    }

    // Standard glTF, with named resources and editable PBR materials.
    // The user's own objects follow the very same import and cook paths.
    private sealed class PrimitiveSource
    {
        private readonly MemoryStream binary=new();
        private readonly List<object> views=[],accessors=[],meshes=[],bindings=[];
        private readonly List<(Vector3 P,Vector3 N,Vector2 T)> vertices=[];
        private readonly List<int> indices=[];
        private static readonly JsonSerializerOptions pretty=new(){WriteIndented=true};
        internal void Box()
        {
            foreach (var n in new[]{Vector3.UnitX,Vector3.UnitY,Vector3.UnitZ,-Vector3.UnitX,-Vector3.UnitY,-Vector3.UnitZ})
                Quad(n*.5f,n);
            Flush("Cube");
        }
        internal void Plane()
        {
            Quad(Vector3.Zero,Vector3.UnitY);
            Flush("Plane");
        }
        private void Quad(Vector3 center,Vector3 normal)
        {
            var a=Vector3.Cross(normal,normal.Y==0 ? Vector3.UnitY : Vector3.UnitZ)*.5f;
            var b=Vector3.Cross(normal,a);
            int i=vertices.Count;
            vertices.Add((center-a-b,normal,new(0,1)));
            vertices.Add((center+a-b,normal,new(1,1)));
            vertices.Add((center+a+b,normal,new(1,0)));
            vertices.Add((center-a+b,normal,new(0,0)));
            indices.AddRange([i,i+1,i+2,i,i+2,i+3]);
        }
        internal void Sphere()
        {
            const int wide=32,high=16;
            for (int j=0;j<=high;j++)
            for (int i=0;i<=wide;i++)
            {
                var uv=new Vector2((float)i/wide,(float)j/high);
                var (y,x)=MathF.SinCos(uv.Y*MathF.PI);
                var (s,c)=MathF.SinCos((i%wide)*(2*MathF.PI/wide));
                var normal=j==0 ? Vector3.UnitY : j==high ? -Vector3.UnitY : new Vector3(c*y,x,s*y);
                int p=vertices.Count,q=p+wide+1;
                vertices.Add((normal*.5f,normal,uv));
                if (i==wide || j==high) continue;
                if (j>0) indices.AddRange([p,p+1,q]);
                if (j<high-1) indices.AddRange([p+1,q+1,q]);
            }
            Flush("Sphere");
        }
        private void Flush(string name)
        {
            using var writer=new BinaryWriter(binary,System.Text.Encoding.UTF8,true);
            int channel=accessors.Count;
            void V3(Vector3 v) {writer.Write(v.X);writer.Write(v.Y);writer.Write(v.Z);}
            void Stream(string type,Action write,int count,int componentType=5126)
            {
                long start=binary.Position;
                write();
                var bufferView=views.Count;
                views.Add(new{buffer=0,byteOffset=start,byteLength=binary.Position-start});
                if (channel==accessors.Count)
                {
                    var lo=vertices[0].P;
                    var hi=lo;
                    foreach (var v in vertices) {lo=Vector3.Min(lo,v.P);hi=Vector3.Max(hi,v.P);}
                    accessors.Add(new{bufferView,count,componentType,type,min=new[]{lo.X,lo.Y,lo.Z},max=new[]{hi.X,hi.Y,hi.Z}});
                }
                else accessors.Add(new{bufferView,count,componentType,type});
            }
            Stream("VEC3",()=>{foreach (var v in vertices) V3(v.P);},vertices.Count);
            Stream("VEC3",()=>{foreach (var v in vertices) V3(v.N);},vertices.Count);
            Stream("VEC2",()=>{foreach (var v in vertices) {writer.Write(v.T.X);writer.Write(v.T.Y);}},vertices.Count);
            Stream("SCALAR",()=>{foreach (int index in indices) writer.Write(index);},indices.Count,5125);
            var attributes=new{POSITION=channel,NORMAL=channel+1,TEXCOORD_0=channel+2};
            meshes.Add(new{name,primitives=new[]{new{attributes,indices=channel+3,material=0}}});
            bindings.Add(new{id=meshes.Count.ToString(),name,select=name,materials=new[]{"1"}});
            vertices.Clear();
            indices.Clear();
        }
        internal void Write(string folder,string recipe,int textureSize,float chartDensity,bool approximate)
        {
            var colors=new (string Name,float R,float G,float B,float Rough,float Metal)[]{
                ("Porcelain",.79f,.84f,.88f,.28f,0),("Basalt",.041f,.055f,.077f,.68f,.03f),
                ("Jade",.022f,.36f,.25f,.31f,0),("Copper",.91f,.38f,.17f,.27f,.96f),
                ("Marine",.047f,.196f,.52f,.42f,.09f),("Saffron",.94f,.48f,.071f,.44f,.05f)};
            var materials=colors.Select(c=>new{name=c.Name,pbrMetallicRoughness=new
                {baseColorFactor=new[]{c.R,c.G,c.B,1},roughnessFactor=c.Rough,metallicFactor=c.Metal}}).ToArray();
            var buffers=new[]{new{byteLength=binary.Length,uri="Shapes.bin"}};
            var nodes=meshes.Select((_,mesh)=>new{mesh}).ToArray();
            var gltf=new{asset=new{version="2.0",generator="Cosmic Studio"},buffers,bufferViews=views,accessors,materials,
                meshes,nodes,scene=0,scenes=new[]{new{nodes=Enumerable.Range(0,nodes.Length).ToArray()}}};
            File.WriteAllBytes(Path.Combine(folder,"Shapes.bin"),binary.ToArray());
            File.WriteAllBytes(Path.Combine(folder,"Shapes.gltf"),JsonSerializer.SerializeToUtf8Bytes(gltf,pretty));
            var source=new{file="Primitives/Shapes.gltf",meshes=bindings,
                materials=colors.Select((c,i)=>new{id=(i+1).ToString(),name=c.Name,select=c.Name}).ToArray()};
            File.WriteAllBytes(recipe,JsonSerializer.SerializeToUtf8Bytes(
                new{cosmicLibrary=1,textureSize,chartDensity,approximate,sources=new[]{source}},pretty));
        }
    }

    internal IDisposable ContentLease()
    {
        var guard=Lease();
        try {CheckModelProject();return guard;}
        catch {guard.Dispose();throw;}
    }
}
