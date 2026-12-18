using System.Diagnostics;
using System.Numerics;
using System.Security.Cryptography;
using System.Text.Json;
using Cosmic.Studio;

namespace Cosmic.OrbitChecks;

internal static partial class Checks
{
    private static async Task BlenderContent(string repo,string folder,StudioWindow host,Action checkArt,
        ulong root,Action<string,object> log)
    {
        var s=host.Session;
        var project=s.Project;
        var operations=host.ProjectPane.Operations;
        var dcc=Path.Combine(repo,"out","Phase3","External","DCC01");
        using var report=JsonDocument.Parse(File.ReadAllBytes(Path.Combine(dcc,"Fidelity.json")));
        var game=s.Game!;
        double? initial=null;
        foreach (var (phase,path) in new[]{("before","First"),("after","Second")})
        {
            var revision=report.RootElement.GetProperty(phase);
            var file=Path.Combine(dcc,path,"Beacon.gltf");
            var started=Stopwatch.GetTimestamp();
            if (initial==null)
            {
                var move=await operations.Transfer(project.ModelAt(0).File,"Blender",file,default);
                Require(move.Library.Warning==null,"Blender asset switch failed.");
            }
            else
            {
                // In-place replacement by the DCC. The only changed files
                // live in the isolated test project.
                foreach (var input in new[]{"Beacon.bin","Beacon.gltf"})
                    File.Copy(Path.Combine(dcc,path,input),Path.Combine(game.Root,"Assets","Blender",input),true);
                await operations.Reload(default);
            }
            double elapsed=Stopwatch.GetElapsedTime(started).TotalMilliseconds;
            checkArt();
            foreach (var input in revision.GetProperty("files").EnumerateObject())
            {
                var asset=Path.Combine(game.Root,"Assets","Blender",input.Name);
                Require(File.Exists(asset) && Convert.ToHexStringLower(SHA256.HashData(File.ReadAllBytes(asset)))==
                    input.Value.GetString(),"Blender dependency mismatch "+input.Name);
            }
            var observations=new List<object>();
            for (int n=0;n<3;n++)
            {
                var mesh=project.Find(root+2+(ulong)n);
                var geometry=project.Origin(AssetKind.Mesh,mesh.Mesh!.Asset);
                var expected=revision.GetProperty("objects")[n];
                var min=expected.GetProperty("minimum");
                var max=expected.GetProperty("maximum");
                Vector3 ToWorld(float x,float y,float z)=>Vector3.Transform(new Vector3(x,z,-y),project.Find(root).World);
                var low=ToWorld(min[0].GetSingle(),max[1].GetSingle(),min[2].GetSingle());
                var high=ToWorld(max[0].GetSingle(),min[1].GetSingle(),max[2].GetSingle());
                var bounds=project.Bounds(project.State.Revision,mesh.Id,false);
                var error=Math.Max(Vector3.Distance(low,bounds.Minimum),Vector3.Distance(high,bounds.Maximum));
                var width=bounds.Maximum.X-bounds.Minimum.X;
                Require(expected.GetProperty("name").GetString()==mesh.Name &&
                    geometry.Mesh!.Triangles==expected.GetProperty("triangles").GetUInt32() &&
                    geometry.Materials.Length==1 && error<.0001f,$"DCC fidelity {mesh.Name} distance {error}");
                if (n==0)
                {
                    if (initial==null) initial=width;
                    else Require(Math.Abs(width/initial.Value-1.125)<.00001,"Blender geometry edit not reflected");
                }
                observations.Add(new{mesh.Name,geometry.Mesh!.Triangles,error,width,mesh.Mesh.Materials});
            }
            log("Blender "+phase,new{elapsed,observations,project.Library});
            s.Select(root);
            host.Scene.FrameSelected();
            await Until(()=>host.Scene.Displayed==host.Scene.CameraVersion && host.Scene.Shown.Stamp==project.State.Revision,
                "Blender model did not render.");
            await Flush();
            StudioWindow.Capture(host.Shell,Path.Combine(folder,"Blender-"+phase+".png"));
        }
    }
}
