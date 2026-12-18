using SkiaSharp;
using System.Text.Json;

namespace Cosmic.OrbitChecks;

internal static partial class Checks
{
    // Inventory is right-anchored, 45 percent of its safe width, with
    // radius 16 and opaque fill. Exclude the rounded corners and camera
    // background. Count a strict RGB difference on every interior pixel.
    private static int CompareScreen(string editorPng,string playerPng,string resultFile)
    {
        if (Path.Exists(resultFile)) throw new IOException("Use a new report file.");
        using var a=SKBitmap.Decode(editorPng);
        using var b=SKBitmap.Decode(playerPng);
        Require(a.Width==b.Width && a.Height==b.Height && a.Height==720 && a.Width is 1280 or 1680,"Expected two matching 720p frames.");
        int left=(int)Math.Ceiling(a.Width-22-Math.Clamp((a.Width-44)*.45,470,740))+17,right=a.Width-22-17;
        int top=209,bottom=511,pixels=0,different=0;
        double square=0,absolute=0;
        int[] histogram=new int[256];
        var colors=new HashSet<SKColor>();
        for (int y=top;y<bottom;y++)
        for (int x=left;x<right;x++)
        {
            SKColor u=a.GetPixel(x,y),v=b.GetPixel(x,y);
            colors.Add(u);
            int dr=Math.Abs(u.Red-v.Red),dg=Math.Abs(u.Green-v.Green),db=Math.Abs(u.Blue-v.Blue);
            ++pixels;
            if (dr+dg+db!=0) ++different;
            ++histogram[Math.Max(dr,Math.Max(dg,db))];
            square+=dr*dr+dg*dg+db*db;
            absolute+=dr+dg+db;
        }
        int Rank(double quantile)
        {
            int n=(int)Math.Ceiling(pixels*quantile);
            for (int i=0;i<256;i++) if ((n-=histogram[i])<=0) return i;
            throw new InvalidOperationException();
        }
        var result=new {editorPng,playerPng,a.Width,a.Height,left,top,right,bottom,pixels,different,colors=colors.Count,
            MAE=absolute/(3*pixels),RMSE=Math.Sqrt(square/(3*pixels)),median=Rank(.5),p99=Rank(.99),worst=Rank(1)};
        File.WriteAllText(resultFile,JsonSerializer.Serialize(result,Json));
        Console.WriteLine(JsonSerializer.Serialize(result));
        Require(colors.Count>150 && result.MAE<=.05 && result.p99<=1 && result.worst<=3,
            "The player and UI designer differ. Check the two captures.");
        return 0;
    }
}
