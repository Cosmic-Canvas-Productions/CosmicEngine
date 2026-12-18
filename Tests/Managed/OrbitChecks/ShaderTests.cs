using System.Text.Json;
using Cosmic.Studio;
namespace Cosmic.OrbitChecks;

internal static partial class Checks
{
    private static async Task<int> ShaderTests(string texture,string output)
    {
        if (Path.Exists(output)) throw new IOException("Please use a new GPU check directory.");
        Directory.CreateDirectory(output);
        var map=GraphMap.Read(texture);
        var inputs=new Dictionary<string,GraphMap>{{map.Digest,map}};
        var original=SurfaceGraph.New("Signal");
        try { original.Connect(3,0,3);throw new Exception("Cycle accepted."); }
        catch (InvalidDataException ex) when (ex.Message.Contains("Cycle")) {}
        try { original.Remove(2).Order();throw new Exception("Dangling edge accepted."); }
        catch (InvalidDataException ex) when (ex.Message.Contains("Connect")) {}
        var combined=original with
        {
            Nodes=[..original.Nodes,
                new(7,SurfaceOp.Texture,"Filigree",0,0,[],1.5f,Map:map.Digest),
                new(8,SurfaceOp.Multiply,"Metal sheen",0,0,[7,3]),
                new(9,SurfaceOp.Gradient,"Ramp",0,0,[],279),
                new(10,SurfaceOp.Invert,"Variation",0,0,[9]),
                new(11,SurfaceOp.Blend,"Blend",0,0,[8,1,10]),
                new(12,SurfaceOp.Channel,"Blue",0,0,[7],2),
                new(13,SurfaceOp.Add,"Mix",0,0,[12,4]),
                new(14,SurfaceOp.Texture,"Normals",0,0,[],2,Map:map.Digest,Linear:true)]
        };
        combined=combined.Connect(6,0,11).Connect(6,1,13).Connect(6,3,14);
        foreach (var (name,graph) in new[]{("Glaze",original),("Image",combined)})
        {
            var pipeline=new SurfaceProgram(graph,0,inputs);
            File.WriteAllText(Path.Combine(output,name+".slang"),pipeline.Slang(128));
            var proof=await pipeline.CheckShader(true,default);
            var result=pipeline.Bake(256,default);
            File.WriteAllBytes(Path.Combine(output,name+".png"),GraphMap.Encode(result.Base,256));
            File.WriteAllText(Path.Combine(output,name+".json"),JsonSerializer.Serialize(proof,Json));
            Console.WriteLine($"{name} · {proof.Instructions} instructions, max error {proof.MaximumError:G6}.");
        }
        Console.WriteLine("Passed material CPU and Slang GPU comparison.");
        return 0;
    }
}
