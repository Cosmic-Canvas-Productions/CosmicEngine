using System.Security.Cryptography;
using System.Text.Json;
using System.Text.Json.Nodes;
using SkiaSharp;

namespace Cosmic.OrbitChecks;

internal static partial class Checks
{
    private sealed record ImageDelta(string A,string B,int Width,int Height,int Different,double Mean,int Median,int P99,int Worst);
    private static ImageDelta CrossingImage(string first,string other,bool allowLarge=false)
    {
        using var a=SKBitmap.Decode(first);
        using var b=SKBitmap.Decode(other);
        bool large=allowLarge && (a.Width,a.Height) is (2560,1440) or (3840,2160);
        Require(a.Width==b.Width && a.Height==b.Height && (large || a.Height==720 && a.Width==1280),
            "Expected matching render sizes.");
        int n=a.Width*a.Height;
        var hist=new int[256];
        long total=0;
        var colors=new HashSet<SKColor>();
        for (int y=0;y<a.Height;y++)
        for (int x=0;x<a.Width;x++)
        {
            SKColor c=a.GetPixel(x,y),d=b.GetPixel(x,y);
            colors.Add(c);
            int r=Math.Abs(c.Red-d.Red),g=Math.Abs(c.Green-d.Green),blue=Math.Abs(c.Blue-d.Blue);
            hist[Math.Max(r,Math.Max(g,blue))]++;
            total+=r+g+blue;
        }
        int Rank(double q)
        {
            int target=(int)Math.Ceiling(q*n);
            for (int i=0;i<hist.Length;i++) if ((target-=hist[i])<=0) return i;
            throw new InvalidOperationException();
        }
        Require(colors.Count>2000,"Empty or unexpectedly flat frame.");
        return new(first,other,a.Width,a.Height,n-hist[0],total/(3d*n),Rank(.5),Rank(.99),Rank(1));
    }

    private static int CompareFrames(string reference,string actual,string report)
    {
        static string[] Names(string directory)=>Directory.EnumerateFiles(directory,"*.png")
            .Select(f=>Path.GetFileName(f)).Order(StringComparer.Ordinal).ToArray();
        var names=Names(reference);
        Require(names.Length>0 && names.SequenceEqual(Names(actual)),"Capture sets differ.");
        var pairs=names.Select(name=>CrossingImage(Path.Combine(reference,name),Path.Combine(actual,name),allowLarge:true)).ToArray();
        using (var file=File.Open(report,FileMode.CreateNew,FileAccess.Write))
            JsonSerializer.Serialize(file,pairs,Json);
        Console.WriteLine($"{pairs.Length} frame pairs, {pairs.Count(p=>p.Different==0)} exact RGB matches, "+
            $"largest mean {pairs.Max(p=>p.Mean):F5}, max p99 {pairs.Max(p=>p.P99)}, worst {pairs.Max(p=>p.Worst)}.");
        Require(pairs.All(p=>p.Mean<=.10 && p.P99<=1),"Visual comparison failed. Review "+report);
        return 0;
    }

    private static int MatchCrossings(string studio,string agent,string dest)
    {
        if (Path.Exists(dest)) throw new IOException("Choose a fresh comparison report.");
        static string Hash(string file)
        {
            using var stream=File.OpenRead(file);
            return Convert.ToHexString(SHA256.HashData(stream));
        }
        static JsonObject Source(string path)=>JsonNode.Parse(File.ReadAllText(path))!.AsObject();
        static (JsonObject Scene,string Screen) Level(string run)
        {
            var scene=Source(Path.Combine(run,"Bellwater/Assets/Game.scene.json"));
            var camera=scene["objects"]!.AsArray()[0]!;
            string screen=camera["scripts"]![0]!.GetValue<string>();
            var code=File.ReadAllText(Path.Combine(run,"Bellwater/Scripts/Screen_Voyage.cs"));
            Require(code.Contains("[Script("+screen+"UL)]") && camera["camera"]!=null,"Missing generated screen.");
            camera["scripts"]![0]="Screen_Voyage";
            return (scene,screen);
        }
        static object Validate(string run)
        {
            var export=Source(Path.Combine(run,"Reopen/Export.json"));
            string Player(string path)=>Path.Combine(run,"Reopen/Player",path);
            var log=File.ReadAllText(Player("Player.log"));
            string Key(string field)=>export[field]!.GetValue<string>();
            var player=Path.GetFullPath(Key("player"));
            string folder=Path.GetDirectoryName(player)!;
            var files=Directory.EnumerateFiles(folder,"*",SearchOption.AllDirectories).ToArray();
            string[] exclude=["Avalonia","Cosmic.Editor","Cosmic.Studio","Cosmic.Transport","Cosmic.Tools","Cosmic.Authoring","ModelContextProtocol","CosmicGuard"];
            Require(File.Exists(player) && files.Length>8 && files.All(f=>exclude.All(x=>!Path.GetFileName(f).StartsWith(x,StringComparison.OrdinalIgnoreCase))) &&
                !Directory.Exists(Path.Combine(folder,"Packages")) && !Directory.Exists(Path.Combine(folder,"Editor")),"Editor code in player.");
            Require(log.Contains("droppedTicks=0 droppedEvents=0") && log.Contains("1200 retries=0 droppedTicks=0 world="+Key("world")) &&
                log.Contains("Validation errors: 0") && log.Contains("Game UI tick=1200 hash="+Key("hud")) &&
                log.Contains("Headless audio matched through tick 1200 hash="+export["mix"]!["hash"]!.GetValue<string>()) &&
                log.Contains("Headless replay matched all 349 world matrices at tick 1200") && log.Contains("clipped=0 ignored=0"),"Standalone divergence.");
            return new{player,world=Key("world"),ui=Key("hud"),mix=export["mix"],files=files.Length,bytes=files.Sum(x=>new FileInfo(x).Length)};
        }
        var a=Level(studio);var b=Level(agent);
        string A(string path)=>Path.Combine(studio,"Reopen",path);
        string B(string path)=>Path.Combine(agent,"Reopen",path);
        var files=new[]{"Crossing.creplay","Player/Crossing.wav","Player/Win.png","../Bellwater/Assets/UI/Voyage.cui",
            "../Bellwater/ProjectSettings/Windows.json","../Bellwater/Assets/Audio/Game.caudio"}.Select(path=>new{path,a=Hash(A(path)),b=Hash(B(path))}).ToArray();
        var shots=new List<ImageDelta>();
        foreach (var label in new[]{"StartFrame","RacingFrame","WinFrame","ReplayFrame","Player/Win"})
            shots.Add(CrossingImage(A(label+".png"),B(label+".png")));
        var local=CrossingImage(A("WinFrame.png"),A("Player/Win.png"));
        var remote=CrossingImage(B("WinFrame.png"),B("Player/Win.png"));
        var data=new{studio=Validate(studio),agent=Validate(agent),screens=new[]{a.Screen,b.Screen},
            sameAuthoredData=JsonNode.DeepEquals(a.Scene,b.Scene),inputs=files,shots,local,remote};
        File.WriteAllText(dest,JsonSerializer.Serialize(data,Json));
        Require(a.Screen!=b.Screen && data.sameAuthoredData,"Scene mismatch beyond per-project screen identity.");
        Require(files.Where(f=>f.path!="Player/Win.png").All(f=>f.a==f.b),"Different recording, audio, HUD sources or settings.");
        Require(shots.Last().Mean<=.05 && shots.Last().P99<=1,"Standalone renders disagree.");
        Console.WriteLine("Passed independent authors, native replay, runtime dependency and image comparisons.");
        return 0;
    }
}
