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
        var masked=original with {Cutoff=1.125f};
        masked.Order();
        if (new SurfaceProgram(masked,0,inputs).Bake(8,default).Cutoff!=masked.Cutoff)
            throw new Exception("Graph baking clamped the authored mask.");
        foreach (var value in new[]{-1f,float.PositiveInfinity,float.NaN})
        {
            try { (original with {Cutoff=value}).Order(); throw new Exception("Invalid alpha cutoff accepted."); }
            catch (InvalidDataException) {}
        }
        try { original.Connect(3,0,3);throw new Exception("Cycle accepted."); }
        catch (InvalidDataException ex) when (ex.Message.Contains("Cycle")) {}
        try { original.Remove(2).Order();throw new Exception("Dangling edge accepted."); }
        catch (InvalidDataException ex) when (ex.Message.Contains("Connect")) {}
        var text=JsonSerializer.Serialize(original,SurfaceGraph.Format);
        var legacy=JsonSerializer.Deserialize<SurfaceGraph>(text,SurfaceGraph.Format)!;
        if (legacy.Profile(0)!=SurfaceProfile.Default || text.Contains("\"surface\""))
            throw new Exception("Legacy graph format changed.");
        foreach (var model in Enum.GetValues<SurfaceModel>())
        {
            var profile=SurfaceProfile.New(model);
            var graph=legacy.AddInstance("Child").WithProfile(0,profile);
            graph.Order();
            if (graph.Profile(1)!=profile || !profile.Matches(profile.ToRecipe()) ||
                new SurfaceProgram(graph,1,inputs).Bake(8,default).Profile!=profile)
                throw new Exception("Surface model did not propagate.");
            var other=graph.WithProfile(1,SurfaceProfile.Default);
            if (other.Profile(1)!=SurfaceProfile.Default || other.WithProfile(1,null).Profile(1)!=profile)
                throw new Exception("Surface model override changed the wrong material.");
        }
        var glass=SurfaceProfile.New(SurfaceModel.Glass);
        var unlit=SurfaceProfile.New(SurfaceModel.Unlit);
        (new SurfaceChannels{Blend=1}).Validate(0,unlit,null);
        (new SurfaceChannels{Blend=1}).Validate(0,SurfaceProfile.New(SurfaceModel.UnlitFront),null);
        foreach (var invalid in new[]{new SurfaceChannels{Red=1},new SurfaceChannels{Lighting=1}})
        {
            try
            {
                invalid.Validate(0,unlit,invalid.Lighting==0 ? null : new string('A',64));
                throw new Exception("Lighting inputs on an unlit graph were accepted.");
            }
            catch (InvalidDataException) {}
        }
        foreach (var invalid in new[]{glass with {Ior=0},glass with {OpticalDepth=float.NaN},
            unlit with {Weight=.25f},
            glass with {Weight=.3f},SurfaceProfile.Default with {Weight=float.PositiveInfinity},
            SurfaceProfile.Default with {Model=(SurfaceModel)100}})
        {
            try {original.WithProfile(0,invalid).Order();throw new Exception("Invalid surface profile accepted.");}
            catch (InvalidDataException) {}
        }
        try
        {
            (original.AddInstance("Window").WithProfile(1,glass) with {Cutoff=.25f}).Order();
            throw new Exception("Masked glass accepted.");
        }
        catch (InvalidDataException) {}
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
