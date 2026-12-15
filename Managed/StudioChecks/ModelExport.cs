using Cosmic.Tools;
using System.Diagnostics;
using System.IO;
using System.Security.Cryptography;
using System.Text;
using System.Text.Json;

namespace Cosmic.StudioChecks;

internal static partial class Checks
{
    // This fixture fits in one page. Compute the pose digest directly
    // from the matrices the editor returned over the protocol.
    private static string ModelWorld(JsonElement page,string revision)
    {
        var items=page.GetProperty("objects");
        Require(page.GetProperty("state").GetProperty("revision").GetString()==revision &&
            items.GetArrayLength()==15,"The three-dimensional scene changed during inspection");
        ulong hash=14695981039346656037;
        foreach (var item in items.EnumerateArray())
        {
            var matrix=item.GetProperty("world");
            Require(matrix.GetArrayLength()==16,"Missing world pose");
            foreach (var v in matrix.EnumerateArray())
                hash=unchecked((hash^BitConverter.SingleToUInt32Bits(v.GetSingle()))*1099511628211);
        }
        return hash.ToString("x16");
    }

    private static void DetachModelGame(GameWorkspace game,string output,JsonElement receipt)
    {
        string relative=receipt.GetProperty("directory").GetString()!;
        string path=Path.GetFullPath(relative,game.Root);
        Require(relative=="Builds/"+Path.GetFileName(path) && Path.GetDirectoryName(path)==game.ExportFolder &&
                !File.GetAttributes(path).HasFlag(FileAttributes.ReparsePoint) &&
                receipt.GetProperty("packed").GetBoolean(),"Expected a new packed project in Builds");
        string manifest=Path.Combine(path,"Game.cosmicbuild");
        string digest=Convert.ToHexString(SHA256.HashData(File.ReadAllBytes(manifest)));
        Require(digest.Equals(receipt.GetProperty("manifest").GetString(),StringComparison.OrdinalIgnoreCase),
                "Model build manifest receipt differs");
        var files=Directory.EnumerateFiles(path,"*",SearchOption.AllDirectories).ToArray();
        Require(files.Length==receipt.GetProperty("files").GetInt32() &&
                files.Count(f=>Path.GetExtension(f)==".cpack")==1 &&
                files.All(f=>Path.GetExtension(f) is not (".gltf" or ".glb" or ".cs" or ".bak" or ".cosmicprefab")),
                "Incorrect exported dependency closure");
        Directory.Move(path,Path.Combine(output,"Standalone"));
        File.WriteAllText(Path.Combine(output,"Build.json"),receipt.GetRawText());
    }

    private static async Task VerifyModelGame(string output,string cache,string world,CancellationToken cancel)
    {
        string game=Path.Combine(output,"Standalone");
        string recording=Path.Combine(output,"Game.creplay"),input=Path.Combine(output,"Move.json");
        File.WriteAllText(input,"[{\"ticks\":92,\"horizontal\":1}]");
        async Task<string> Play(string name,params string[] control)
        {
            string picture=Path.Combine(output,name+".png");
            var run=new ProcessStartInfo(Path.Combine(game,"Play.exe"))
            {
                WorkingDirectory=output,UseShellExecute=false,CreateNoWindow=true,
                RedirectStandardInput=true,RedirectStandardOutput=true,RedirectStandardError=true,
                StandardOutputEncoding=Encoding.UTF8,StandardErrorEncoding=Encoding.UTF8
            };
            foreach (var arg in new[]{"--verify","--validation","--diagnostics","--size","1920x1080",
                "--pipeline-cache",cache,"--capture",picture}.Concat(control))
                run.ArgumentList.Add(arg);
            var report=await ProjectCompiler.Execute(run,"model export test",TimeSpan.FromMinutes(2),cancel);
            File.WriteAllText(Path.Combine(output,name+".log"),report.Output);
            Require(report.ExitCode==0 && report.Output.Contains("world="+world,StringComparison.Ordinal) &&
                    report.Output.Contains("world matrices at tick 92",StringComparison.Ordinal) &&
                    report.Output.Contains("Validation errors: 0",StringComparison.Ordinal) &&
                    !report.Output.Contains("VUID-",StringComparison.Ordinal),
                    "Standalone model game differs from Studio. "+report.Output);
            return Convert.ToHexString(SHA256.HashData(File.ReadAllBytes(picture)));
        }
        string frame=await Play("Player","--frames","23","--input",input,"--record",recording);
        Require(frame==await Play("Playback","--replay",recording),"Exported model replay changed pixels");
        Console.WriteLine($"Packed model and replay matched Studio world {world} at tick 92. Frame {frame}.");
    }
}
