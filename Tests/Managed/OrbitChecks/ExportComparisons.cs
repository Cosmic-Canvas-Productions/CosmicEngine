using Cosmic.Studio;
using System.Diagnostics;
using System.Text.Json;
using SkiaSharp;

namespace Cosmic.OrbitChecks;

internal static partial class Checks
{
    // Use a real installed game host in a new directory. No project assembly
    // search paths or settings from the running editor are passed to it.
    private static async Task<object> ExportComparison(StudioWindow host,string output,string pass,int frames=60)
    {
        var s=host.Session;
        var project=s.Project;
        host.Dock.Show("game");
        s.Debugger.Begin(continuous:false,reference:true);
        int ticks=frames*4;
        for (int i=0;i<ticks;i+=240) s.Tools.Step(s.Tools.Status().Revision,Math.Min(240,ticks-i));
        s.Refresh();
        var revision=project.State.Revision;
        string world=project.WorldDigest(revision).ToString("x16");
        await Until(()=>host.Game.Failed || host.Game.Shown.Stamp==revision,"No paused game frame.");
        Require(!host.Game.Failed,"Game view unavailable.");
        string folder=Path.Combine(output,pass);
        string viewport=Path.Combine(folder,"PlayReference.png");
        using (var file=File.Create(viewport)) host.Game.SaveImage(file);
        s.PlayStop();
        var exported=await host.ExportTo(Path.Combine(folder,"Standalone"),s.Token);
        string screenshot=Path.Combine(folder,"Standalone.png");
        string std=Path.Combine(folder,"Standalone.log");
        var launch=new ProcessStartInfo(Path.Combine(exported.Directory,"Play.exe"))
        {
            WorkingDirectory=exported.Directory,UseShellExecute=false,CreateNoWindow=true,
            RedirectStandardOutput=true,RedirectStandardError=true
        };
        foreach (var item in new[]{"--frames",frames.ToString(),"--verify","--validation","--diagnostics","--raster",
            "--size","1280x720","--no-checkpoints","--capture",screenshot,"--pipeline-cache",Path.Combine(folder,"player.pipeline")})
            launch.ArgumentList.Add(item);
        using var player=Process.Start(launch) ?? throw new Exception("Standalone did not launch.");
        Task<string> text=player.StandardOutput.ReadToEndAsync(),errors=player.StandardError.ReadToEndAsync();
        try {await player.WaitForExitAsync(s.Token).WaitAsync(TimeSpan.FromMinutes(3));}
        catch {if (!player.HasExited) player.Kill(true);throw;}
        string log=await text+"\n"+await errors;
        File.WriteAllText(std,log);
        Require(player.ExitCode==0 && log.Contains($"world={world}") && log.Contains($"ticks={ticks}") &&
            log.Contains("Validation errors: 0") && log.Contains("droppedTicks=0") && log.Contains("Headless replay matched"),
            "Standalone game diverged. Expected "+world+" at "+ticks+" in "+std);
        using var a=SKBitmap.Decode(viewport);
        using var b=SKBitmap.Decode(screenshot);
        Require(a.Width==b.Width && a.Height==b.Height,"Different player size.");
        long square=0,absolute=0;
        int n=a.Width*a.Height,different=0;
        int[] hist=new int[256];
        var colors=new HashSet<SKColor>();
        for (int y=0;y<a.Height;y++)
        for (int x=0;x<a.Width;x++)
        {
            var lhs=a.GetPixel(x,y);
            var rhs=b.GetPixel(x,y);
            colors.Add(lhs);
            int dr=Math.Abs(lhs.Red-rhs.Red),dg=Math.Abs(lhs.Green-rhs.Green),db=Math.Abs(lhs.Blue-rhs.Blue);
            if (dr+dg+db>0) ++different;
            ++hist[Math.Max(dr,Math.Max(dg,db))];
            absolute+=dr+dg+db;
            square+=dr*dr+dg*dg+db*db;
        }
        int Rank(double f)
        {
            int required=(int)Math.Ceiling(n*f);
            for (int i=0;i<hist.Length;i++) if ((required-=hist[i])<=0) return i;
            throw new InvalidOperationException();
        }
        var result=new {world,ticks,frames,exported,n,different,colors=colors.Count,MAE=absolute/(3d*n),
            RMSE=Math.Sqrt(square/(3d*n)),median=Rank(.5),p99=Rank(.99),max=Rank(1)};
        File.WriteAllText(Path.Combine(folder,"Projection.json"),JsonSerializer.Serialize(result,Json));
        // Eight-sample independent snapshot vs continuously accumulated player.
        Require(result.colors>100 && result.MAE<3 && result.p99<30,"Large image discrepancy, inspect both captures.");
        return result;
    }
}
