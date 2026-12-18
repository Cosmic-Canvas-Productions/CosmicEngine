using Cosmic.Tools;
using System.Diagnostics;
using System.IO;
using System.Security.Cryptography;
using System.Text;
using System.Text.Json;

namespace Cosmic.StudioChecks;

internal static partial class Checks
{
    private static async Task RunExportedRoute(string root,string output,string cache,
        Dictionary<int,string> expected,CancellationToken cancel)
    {
        // Work only on a detached copy under the private check directory.
        // Leave the original export and game sources available for comparison.
        string folder=Path.Combine(output,"Standalone");
        Require(!Path.Exists(folder),"Choose a fresh route check directory");
        foreach (string source in Directory.EnumerateFiles(root,"*",SearchOption.AllDirectories))
        {
            string target=Path.Combine(folder,Path.GetRelativePath(root,source));
            Directory.CreateDirectory(Path.GetDirectoryName(target)!);
            File.Copy(source,target);
        }
        async Task<string> Run(string name,bool valid,params string[] control)
        {
            var run=new ProcessStartInfo(Path.Combine(folder,"Play.exe"))
            {
                WorkingDirectory=output,UseShellExecute=false,CreateNoWindow=true,
                RedirectStandardInput=true,RedirectStandardOutput=true,RedirectStandardError=true,
                StandardOutputEncoding=Encoding.UTF8,StandardErrorEncoding=Encoding.UTF8
            };
            foreach (var arg in control) run.ArgumentList.Add(arg);
            if (control is ["--verify-build"]) run.Environment["COSMIC_CHECK_NO_PASSAGE"]="1";
            var report=await ProjectCompiler.Execute(run,"route export test",TimeSpan.FromMinutes(2),cancel);
            File.WriteAllText(Path.Combine(output,name+".log"),report.Output);
            Require((report.ExitCode==0)==valid && !report.Output.Contains("VUID-",StringComparison.Ordinal) &&
                !report.Output.Contains("Constructed during verification",StringComparison.Ordinal),
                $"Unexpected player result for {name}. {report.Output}");
            return report.Output;
        }

        string[] options=["--verify","--validation","--diagnostics","--pipeline-cache",cache];
        async Task<string> Play(string name,int total,params string[] control)
        {
            string image=Path.Combine(output,name+".png");
            string profile=Path.Combine(output,name+".csv");
            var log=await Run(name,true,[..options,"--capture",image,"--profile","scripts","--profile-csv",profile,..control]);
            var windows=log.Split('\n',StringSplitOptions.TrimEntries)
                .Where(line=>line.StartsWith("Live replay presented window size=",StringComparison.Ordinal)).ToArray();
            Require(control.Contains("--replay-live")
                    ? windows.Length==1 && windows[0].EndsWith(" tick=0",StringComparison.Ordinal)
                    : windows.Length==0,
                $"Unexpected first replay presentation for {name}. {log}");
            Require(log.Contains("world="+expected[total]) && log.Contains("Game level id=1 tick=60 result=Entered") &&
                (total<180 || log.Contains("Game level id=0 tick=180 result=Entered")) &&
                log.Contains($"Headless replay matched all {(total<180 ? 95 : 94)} world matrices at tick {total}") &&
                log.Contains("Managed fixed callback bytes=0") && log.Contains("Validation errors: 0"),
                $"Studio and {name} disagree. {log}");
            var records=File.ReadAllLines(profile);
            Require(records.Length==total+1,"The profiler did not record every committed tick");
            var header=records[0].Split(',');
            int sequence=Array.IndexOf(header,"Sequence"),tick=Array.IndexOf(header,"Tick"),
                generation=Array.IndexOf(header,"Generation"),failure=Array.IndexOf(header,"FailedStage"),
                allocated=Array.IndexOf(header,"ManagedBytes");
            var visited=new HashSet<string>();
            string? last=null;
            for (int i=1;i<=total;++i)
            {
                string[] row=records[i].Split(',');
                int local=i-(i<=60 ? 0 : i<=180 ? 60 : 180);
                Require(row[sequence]==i.ToString() && row[tick]==local.ToString() && row[failure]=="Complete" &&
                    row[allocated]=="0" && (local==1 ? visited.Add(row[generation]) : last==row[generation]),
                    $"The sequence or local clock diverged at {i} in {name}");
                last=row[generation];
            }
            return Convert.ToHexString(SHA256.HashData(File.ReadAllBytes(image)));
        }

        string start=await Run("Verify",true,"--verify-build");
        Require(start.Contains("Verified 1 additional levels with one asset provider"),"Missing level verification");
        string Record(int total)=>Path.Combine(output,"Play"+total+".creplay");
        string Input(int total)=>Path.Combine(output,"Input"+total+".json");
        var images=new Dictionary<int,string>();
        foreach (int total in new[] {60,108,180,240})
        {
            File.WriteAllText(Input(total),"[{\"ticks\":"+total+",\"horizontal\":1}]");
            string image=await Play("Player"+total,total,"--frames",(total/4).ToString(),"--input",Input(total),
                "--record",Record(total));
            images.Add(total,image);
        }
        Require(images[60]!=images[180] && images[240]==await Play("Playback",240,"--replay",Record(240)),
            "A camera failed to change or replay changed the final image");
        // Live presentation cadence and accumulated lighting may differ.
        // The script sequence, visitation order and poses must be identical.
        await Play("LastEntry",60,"--replay-live",Record(60));
        await Play("Through",240,"--replay-live",Record(240));
        await Run("InvalidTiming",false,"--replay-live",Record(60),"--benchmark-csv",Path.Combine(output,"Bad.csv"));
        Require(!Path.Exists(Path.Combine(output,"Bad.csv")),"Mixed clocks wrote a frame report");

        var protectedSlot=await RouteSaves(folder,output,cache,Run);
        var savedVersion=protectedSlot.Revision;

        string levels=Path.Combine(folder,"Assets","Levels");
        string level=Path.Combine(levels,"1.scene.json");
        string index=Path.Combine(folder,"Assets","Game.levels.json");
        string manifest=Path.Combine(folder,"Game.cosmicbuild");
        string extra=Path.Combine(levels,"2.scene.json");
        try
        {
            File.Copy(level,extra);
            await Run("ExtraLevel",false,"--verify-build");
        }
        finally { File.Delete(extra); }
        var original=File.ReadAllBytes(level);
        try
        {
            File.WriteAllBytes(level,original.AsSpan(1));
            await Run("ShortLevel",false,"--verify-build");
            var broken=(byte[])original.Clone();
            broken[^1]^=1;
            File.WriteAllBytes(level,broken);
            await Run("ChangedBytes",false,"--verify-build");
            string damaged=Path.Combine(output,"DamagedResume.png");
            await Run("RejectedResume",false,[..options,"--frames","1","--capture",damaged,
                "--checkpoint-directory",protectedSlot.Folder,"--use-save-profile"]);
            Require(!File.Exists(damaged) && protectedSlot.Slot.Read().Revision==savedVersion,
                "A damaged level published a frame or overwrote progress on resume");
            // Ordinary startup checks lengths. At the point of entry the
            // digest must reject these bytes before the parser reads them.
            string kept=await Run("KeptHome",true,[..options,"--frames","15","--input",Input(60)]);
            Require(kept.Contains("Game level id=1 tick=60 result=LoadFailed") &&
                kept.Contains("Headless replay matched all 94 world matrices at tick 60") &&
                kept.Contains("Validation errors: 0") && !kept.Contains("world="+expected[60]),
                "A damaged destination replaced the current world or replay identity");
            string refused=Path.Combine(output,"Refused.png");
            var mismatch=await Run("ReplayRejected",false,[..options,"--replay",Record(60),"--capture",refused]);
            Require(!File.Exists(refused) && mismatch.Contains("Replay diverged"),"An invalid replay published a frame");
        }
        finally { File.WriteAllBytes(level,original); }
        string saved=File.ReadAllText(index);
        string digest=JsonSerializer.Deserialize<JsonElement>(saved).GetProperty("levels")[0].GetProperty("sha256").GetString()!;
        string replacement=(digest[0]=='A' ? 'B' : 'A')+digest[1..];
        try
        {
            File.WriteAllText(index,saved.Replace(digest,replacement,StringComparison.Ordinal));
            await Run("WrongDestination",false,"--verify-build");
            File.WriteAllText(index,saved.Replace("Night shift","Dayxx shift",StringComparison.Ordinal));
            await Run("ChangedName",false,"--verify-build");
        }
        finally { File.WriteAllText(index,saved); }
        string originalBuild=File.ReadAllText(manifest);
        try
        {
            string changed=originalBuild.Replace("Assets/Levels/1.scene.json","Assets/Levels/2.scene.json",StringComparison.Ordinal);
            Require(changed!=originalBuild,"The build did not cover the registered file");
            File.WriteAllText(manifest,changed);
            await Run("MalformedManifest",false,"--verify-build");
        }
        finally { File.WriteAllText(manifest,originalBuild); }
        Require(start==await Run("Recovered",true,"--verify-build"),"Restored game did not verify identically");
        string restored=await Run("RecoveredResume",true,[..options,"--frames","1",
            "--checkpoint-directory",protectedSlot.Folder,"--checkpoint-slot","0","--resume-checkpoint"]);
        Require(restored.Contains("Headless replay matched all 95 world matrices at tick 4") &&
            protectedSlot.Slot.Read().Revision==savedVersion,"Read-only recovery did not restore the second level");
        File.WriteAllText(Path.Combine(output,"Expected.json"),JsonSerializer.Serialize(expected));
        Console.WriteLine($"Shift export matched four Studio worlds, two live replays and a scripted replay. " +
            $"Six damaged builds refused, home retained, recovery verified. Final world={expected[240]}");
    }
}
