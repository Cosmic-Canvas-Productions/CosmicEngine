using Cosmic.Tools;
using System.Diagnostics;
using System.IO;
using System.Security.Cryptography;
using System.Text;
using System.Text.Json.Nodes;

namespace Cosmic.StudioChecks;

internal static partial class Checks
{
    private static Task<string> RunCourse(string root,string output,CancellationToken cancel,
                                           string stage,bool ok,params string[] controls)=>
        RunStandalonePlayer(Path.Combine(root,"Play.exe"),output,cancel,stage,ok,controls);

    private static async Task<string> RunStandalonePlayer(string executable,string output,CancellationToken cancel,
                                                          string stage,bool ok,params string[] controls)
    {
        var launch=new ProcessStartInfo(executable)
        {
            WorkingDirectory=output,UseShellExecute=false,CreateNoWindow=true,
            RedirectStandardInput=true,RedirectStandardOutput=true,RedirectStandardError=true,
            StandardOutputEncoding=Encoding.UTF8,StandardErrorEncoding=Encoding.UTF8
        };
        foreach (string item in controls) launch.ArgumentList.Add(item);
        var result=await ProjectCompiler.Execute(launch,"streaming check",TimeSpan.FromMinutes(2),cancel);
        File.WriteAllText(Path.Combine(output,stage+".log"),result.Output);
        Require((result.ExitCode==0)==ok && !result.Output.Contains("VUID-",StringComparison.Ordinal) &&
            !result.Output.Contains("Unhandled exception",StringComparison.Ordinal),
            $"Unexpected player result for {stage}. {result.Output}");
        return result.Output;
    }

    private static string CopyCourse(string build,string root)
    {
        Require(!Path.Exists(root),"Expected a clean course test directory");
        foreach (string input in Directory.EnumerateFiles(build,"*",SearchOption.AllDirectories))
        {
            string target=Path.Combine(root,Path.GetRelativePath(build,input));
            Directory.CreateDirectory(Path.GetDirectoryName(target)!);
            File.Copy(input,target);
        }
        return root;
    }

    private static async Task TestCourse(string build,string output,string cache,string expected,CancellationToken cancel)
    {
        // Only alter a detached test copy. Compare its on-demand mode with the
        // installed preloaded mode using one recording and one Studio result.
        string root=CopyCourse(build,Path.Combine(output,"Standalone"));
        Task<string> Run(string stage,bool ok,params string[] controls)=>RunCourse(root,output,cancel,stage,ok,controls);

        string manifest=Path.Combine(root,"Game.cosmicbuild");
        byte[] original=File.ReadAllBytes(manifest);
        JsonNode NewManifest()=>JsonNode.Parse(original)!;
        void Save(JsonNode value)=>File.WriteAllText(manifest,value.ToJsonString());
        string index=Path.Combine(root,"Assets","Game.cindex");
        var first=await Run("Verify",true,"--verify-build");
        Require(first.Contains("Verified indexed assets levels=2") && first.Contains("preload=1") &&
            first.Contains("Verified 1 additional levels"),"Incomplete build verification");

        var predicted=JsonNode.Parse(File.ReadAllBytes(Path.Combine(output,"Publisher","Estimate.json")))!;
        Require(first.Contains("largest="+predicted["largestBytes"]) && first.Contains("overlap="+predicted["overlapBytes"]) &&
            first.Contains("maxUpload="+predicted["uploadBytes"]) && first.Contains("together="+predicted["togetherBytes"]),
            "The player measured different costs from Studio");
        string[] controls=["--verify","--no-checkpoints","--diagnostics","--validation","--size","480x270",
            "--raster","--pipeline-cache",cache];
        string recording=Path.Combine(output,"Course.creplay");
        async Task<string> Play(string stage,bool preload,params string[] playback)
        {
            string image=Path.Combine(output,stage+".png");
            string log=await Run(stage,true,[..controls,"--capture",image,..playback]);
            var lines=log.Split('\n',StringSplitOptions.TrimEntries);
            var assets=lines.Where(s=>s.StartsWith("Level assets ",StringComparison.Ordinal)).ToArray();
            Require(lines.Any(s=>s.EndsWith("droppedTicks=0 world="+expected,StringComparison.Ordinal)) &&
                log.Contains("Game level id=1 tick=60 result=Entered") &&
                log.Contains("Game level id=0 tick=180 result=Entered") &&
                log.Contains("Managed fixed callback bytes=0") && log.Contains("Validation errors: 0") &&
                assets.Length==3 && assets.All(s=>s.EndsWith(preload ? "preload=1" : "preload=0",
                    StringComparison.Ordinal) && s.Contains(" resident=0 ")==preload) &&
                assets.Skip(1).All(s=>s.Contains(" read=0 ") && s.Contains(" upload=0 ")),
                $"The player, its residency or Studio disagreed at {stage}. {log}");
            return Convert.ToHexString(SHA256.HashData(File.ReadAllBytes(image)));
        }
        string frame=await Play("Preload",true,"--frames","60","--record",recording);
        var demand=NewManifest();
        demand["streaming"]!["preloadMiB"]=0;
        Save(demand);
        Require(frame==await Play("Demand",false,"--replay",recording),
            "Preload changed playback of the same installed bindings");
        File.WriteAllBytes(manifest,original);

        // Startup must check the index even without an explicit full-pack audit.
        foreach (string option in new[] { "stream-index","asset-limit-mib","upload-limit-mib","gpu-limit-mib","preload-limit-mib" })
        {
            string log=await Run(option,false,"--frames","1","--"+option,"1");
            Require(log.Contains("contents of an exported game are fixed"),"A player override reached setup");
        }
        foreach (string test in new[] { "OldVersion","NoBudget","MissingLimit","NoMemory","NoUpload","UnknownKey" })
        {
            var changed=NewManifest();
            var limits=changed["streaming"]!.AsObject();
            switch (test)
            {
                case "OldVersion": changed["cosmicBuild"]=2; break;
                case "NoBudget": changed.AsObject().Remove("streaming"); break;
                case "MissingLimit": limits.Remove("preloadMiB"); break;
                case "NoMemory": limits["assetMiB"]=0; break;
                case "NoUpload": limits["uploadMiB"]=1; break;
                case "UnknownKey": limits["extra"]=true; break;
            }
            Save(changed);
            await Run(test,false,"--verify-build");
        }
        File.WriteAllBytes(manifest,original);

        byte[] bytes=File.ReadAllBytes(index);
        var damaged=(byte[])bytes.Clone();
        damaged[^1]^=1;
        try
        {
            File.WriteAllBytes(index,damaged);
            var message=await Run("BadIndex",false,"--frames","1","--no-checkpoints");
            Require(message.Contains("Game file check failed for Assets/Game.cindex"),"Skipped the index digest");
            var changed=NewManifest();
            changed["files"]!.AsArray().Single(row=>row!["path"]!.GetValue<string>()=="Assets/Game.cindex")!
                ["sha256"]=Convert.ToHexStringLower(SHA256.HashData(damaged));
            Save(changed);
            message=await Run("BadFooter",false,"--verify-build");
            Require(message.Contains("checksum"),"The native reader missed the damaged footer");
        }
        finally
        {
            File.WriteAllBytes(manifest,original);
            File.WriteAllBytes(index,bytes);
        }
        Require(first==await Run("Restored",true,"--verify-build"),"The repaired build changed identity");
        Console.WriteLine($"Streamed model game matched Studio at 240 ticks with two crossings. "+
            $"Rejected 8 export requests and 13 player changes. World {expected}, frame {frame}");
    }
}
