using Cosmic.Tools;
using System.Security.Cryptography;
using System.Text;
using System.Text.Json;

namespace Cosmic.OrbitChecks;
internal static partial class Checks
{
    private static string ProjectProof(string root,bool sharedOnly=false)
    {
        using var hash=IncrementalHash.CreateHash(HashAlgorithmName.SHA256);
        foreach (var path in Directory.EnumerateFileSystemEntries(root,"*",SearchOption.AllDirectories).Order(StringComparer.Ordinal))
        {
            string key=Path.GetRelativePath(root,path).Replace('\\','/');
            if (sharedOnly && ProjectHealth.Classify(key)!=FileRole.Shared) continue;
            bool folder=Directory.Exists(path);
            string stamp=sharedOnly || folder ? "" : File.GetLastWriteTimeUtc(path).Ticks.ToString();
            hash.AppendData(Encoding.UTF8.GetBytes((folder ? "dir" : "file")+"\0"+key+"\0"+stamp+"\0"));
            if (!folder)
            {
                using var input=File.OpenRead(path);
                hash.AppendData(SHA256.HashData(input));
            }
        }
        return Convert.ToHexString(hash.GetHashAndReset());
    }
    private static int InspectUntrusted(string output)
    {
        if (Path.Exists(output)) throw new IOException("Use new inspection evidence.");
        Directory.CreateDirectory(output);
        var game=GameWorkspace.NewStudioProject(Path.Combine(output,"ReadOnly"),"First light");
        string At(string file)=>Path.Combine(game.Root,file);
        string manifest=File.ReadAllText(game.Manifest);
        var snapshots=new List<object>();
        HealthReport Probe(string name)
        {
            string before=ProjectProof(game.Root);
            var view=ProjectHealth.Read(game.Root,Path.Combine(output,"Profile"));
            string after=ProjectProof(game.Root);
            snapshots.Add(new{name,before,after,view.Ready,issues=view.Findings.Length});
            File.WriteAllText(Path.Combine(output,name+".json"),JsonSerializer.Serialize(view,Json));
            Require(before==after && !File.Exists(At("Unwanted")) && !Directory.Exists(Path.Combine(output,"Profile")),
                "Inspect modified project, ran build code or modified profile.");
            return view;
        }
        File.WriteAllText(At("Editor/OnLoad.cs"),"""
            public static class Danger
            {
                [System.Runtime.CompilerServices.ModuleInitializer]
                public static void Load()=>System.IO.File.WriteAllText("Unwanted","ran");
            }
            """);
        File.WriteAllText(At("Directory.Build.targets"),"""
            <Project><Target Name="Unexpected" BeforeTargets="Build">
              <WriteLinesToFile File="Unwanted" Lines="unexpected" />
            </Target></Project>
            """);
        Directory.CreateDirectory(At("UserData"));
        File.WriteAllText(At("UserData/Private.txt"),"Test fixture");
        File.WriteAllText(At("Game.notes"),"Unclassified");
        var first=Probe("Compatible");
        Require(first.Ready && first.Operations.Length==5 && first.Resources.Count(x=>x.Group=="materials")==6 &&
            first.Files.Any(f=>f.Role==FileRole.Private && f.Path=="UserData") && !first.Files.Any(f=>f.Path.Contains("Private.txt")) &&
            first.Files.Any(f=>f.Role==FileRole.Review && f.Path=="Game.notes"),"Classification or compatibility failed.");
        // Project compatibility inspects the signature only. The runtime
        // validates bank contents and checksums when it opens the project.
        Directory.CreateDirectory(Path.GetDirectoryName(game.AudioFile)!);
        foreach (string tag in new[]{"CAUDIO01","CAUDIO02"})
        {
            File.WriteAllBytes(game.AudioFile,Encoding.ASCII.GetBytes(tag));
            Require(ProjectInspection.Inspect(game.Manifest).Required.Contains("audio"),"Missing audio capability for "+tag);
        }
        foreach (string tag in new[]{"CAUDIO00","CAUDIO03","CAUDIO0\u0001","XAUDIO01"})
        {
            File.WriteAllBytes(game.AudioFile,Encoding.ASCII.GetBytes(tag));
            try { ProjectInspection.Inspect(game.Manifest); throw new InvalidOperationException("Accepted unknown bank "+tag); }
            catch (UnsupportedProject e) when (e.Message.Contains("Game.caudio")) { }
        }
        File.Move(game.AudioFile,At("Rejected.bank"));
        string model=At("Assets/Primitives/Shapes.bin");
        File.Move(model,model+".held");
        var broken=Probe("Missing");
        Require(!broken.Ready && broken.Findings.Any(i=>i.Consumer.EndsWith("Shapes.gltf") && i.Subject=="Shapes.bin"),
            "Missing glTF dependency was not linked to its consumer.");
        File.Move(model+".held",model);
        File.WriteAllText(game.Manifest,manifest.Replace("\"cosmicProject\": 1","\"cosmicProject\": 88"));
        var newer=Probe("Newer");
        Require(!newer.Ready && newer.Format==88 && newer.Operations.All(o=>!o.CanOpen) && newer.Objects.Length==0,
            "Unsupported manifest was decoded or permitted.");
        File.WriteAllText(game.Manifest,manifest);
        File.WriteAllText(At("Directory.Build.props"),"""
            <!DOCTYPE Project [<!ENTITY x SYSTEM "file:///ignored">]><Project>&x;</Project>
            """);
        var dtd=Probe("ExternalXml");
        Require(!dtd.Ready && dtd.Findings.Any(f=>f.Subject=="Directory.Build.props"),"An external entity passed.");
        File.Move(At("Directory.Build.props"),At("Rejected.xml"));
        string scene=File.ReadAllText(game.Scene);
        File.WriteAllText(game.Scene,"""
            {"cosmicScene":1,"lastId":"4","objects":[{"id":"4","parent":"9","name":"Missing links",
            "mesh":{"asset":"444","materials":["999"]}}]}
            """);
        var refs=Probe("References");
        Require(!refs.Ready && refs.Findings.Count(i=>i.Consumer.Contains("#4"))==3,"Missing scene references.");
        File.WriteAllText(game.Scene,scene);
        File.WriteAllText(At("Packages/manifest.json"),"{}");
        var packages=Probe("PackagePair");
        Require(!packages.Ready && packages.Findings.Any(i=>i.Subject=="Packages"),"Incomplete package pair accepted.");
        File.Move(At("Packages/manifest.json"),At("HeldManifest.json"));
        File.WriteAllText(At("Game.cosmicversion"),"{\"cosmicVersion\":77}");
        var pin=Probe("FuturePin");
        Require(!pin.Ready && pin.Resources.Length>0 && pin.Operations.All(x=>!x.CanOpen),"Unrecognized pin was accepted.");
        using var stop=new CancellationTokenSource();
        stop.Cancel();
        try { ProjectHealth.Read(game.Root,cancel:stop.Token);throw new Exception("Inspection ignored cancellation."); }
        catch (OperationCanceledException) {}
        File.WriteAllText(Path.Combine(output,"Fingerprints.json"),JsonSerializer.Serialize(snapshots,Json));
        Console.WriteLine("Passed "+snapshots.Count+" read-only inventory and compatibility cases plus cancellation.");
        return 0;
    }
}
