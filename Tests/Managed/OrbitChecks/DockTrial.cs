using System.Diagnostics;
using System.Text.Json;
using Avalonia;
using Avalonia.Controls;
using Cosmic.Studio;
namespace Cosmic.OrbitChecks;

internal static partial class Checks
{
    private static async Task DockTrial(StudioWindow w)
    {
        w.Session.Select(13);
        var field=new Property(PropertyKind.Position,0);
        ((TextBox)w.Inspector.Fields[field]).Text=".52";
        var controls=w.Play.TranslatePoint(default,w);
        var times=new List<double>();
        var bytes=new List<long>();
        var dock=w.Dock;
        var json=JsonSerializer.Serialize(dock.Layout);
        Require(JsonSerializer.Deserialize<Layout>(json)?.Root.Leaves().SelectMany(n=>n.Tabs).Count()==6,"Dock serialization.");
        for (int i=-3;i<30;i++)
        {
            long start=Stopwatch.GetTimestamp();
            long baseline=GC.GetAllocatedBytesForCurrentThread();
            dock.Float("game");
            w.UpdateLayout();
            dock.Windows.Single().UpdateLayout();
            dock.Dock("game","scene");
            w.UpdateLayout();
            long allocated=GC.GetAllocatedBytesForCurrentThread()-baseline;
            double ms=Stopwatch.GetElapsedTime(start).TotalMilliseconds;
            await Task.Delay(35);
            Require(!dock.Windows.Any() && dock.Find("game")==dock.Find("scene") &&
                w.Play.TranslatePoint(default,w)==controls && w.Session.Edits.Pending==1 &&
                ((TextBox)w.Inspector.Fields[field]).Text==".52","Lost a dock, draft or Play.");
            if (i>=0) {times.Add(ms);bytes.Add(allocated);}
        }
        times.Sort();bytes.Sort();
        var result=new {samples=times.Count,median=times[15],worst=times[^1],allocated=bytes[15],layout=json.Length};
        Console.WriteLine(JsonSerializer.Serialize(result));
        File.WriteAllText(Path.Combine(w.Session.Options.Check!,"Dock.json"),JsonSerializer.Serialize(result,Json));
    }
}
