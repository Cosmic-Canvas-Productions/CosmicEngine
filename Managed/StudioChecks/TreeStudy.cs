using Cosmic.Tools;
using Cosmic.Studio;
using System.IO;
using System.Diagnostics;
using System.Text.Json;
using System.Windows;
using System.Windows.Controls;
using System.Windows.Media;
using System.Windows.Media.Imaging;
using System.Windows.Threading;

namespace Cosmic.StudioChecks;

internal static partial class Checks
{
    private static void FinishSearch(Shell shell)
    {
        var request=shell.Filtered;
        if (!request.IsCompleted)
        {
            var frame=new DispatcherFrame();
            using var timeout=new CancellationTokenSource(TimeSpan.FromSeconds(30));
            using var limit=timeout.Token.Register(()=>frame.Continue=false);
            request.ConfigureAwait(false).GetAwaiter().OnCompleted(()=>frame.Continue=false);
            Dispatcher.PushFrame(frame);
            Require(request.IsCompleted,"Hierarchy search timed out");
        }
        request.GetAwaiter().GetResult();
    }

    // Deliberately do not start the renderer or play clock. Time WPF
    // synchronization and layout for filter changes on a live index.
    private static void TreeStudy(string source,string output,int trials)
    {
        if (Directory.Exists(output) || trials is <1 or >1000) throw new ArgumentException("Use a new report directory and 1-1000 trials");
        Directory.CreateDirectory(output);
        using var project=new Project(source);
        var tools=new SceneTools(project,null,null,project.Actions,null);
        var options=new Options(source,null,null,null,false,null,null,null,null,false,false,false);
        var app=new Application { ShutdownMode=ShutdownMode.OnExplicitShutdown };
        using var shell=new Shell(options,project,tools,periodicUpdates:false);
        const int w=1420,h=840;
        shell.Measure(new Size(w,h));
        shell.Arrange(new Rect(0,0,w,h));
        shell.UpdateLayout();
        var tree=(ListBox)shell.FindName("SceneTree");
        var search=(TextBox)shell.FindName("Search");
        var rows=new List<object>();
        int count=(int)project.State.Count;
        Require(count>=65536,"Use a large outline study fixture");
        tree.SelectedIndex=8;
        shell.UpdateLayout();
        var version=project.State;
        // Force competing searches before the dispatcher receives any
        // completions. A late worker must not override a newer query.
        var earlier=new List<Task>();
        for (int i=0;i<128;i++)
        {
            search.Text=i%2==0 ? "Node" : "Absent";
            earlier.Add(shell.Filtered);
        }
        search.Text="#"+count;
        var until=Stopwatch.StartNew();
        while (earlier.Any(job=>!job.IsCompleted))
        {
            var frame=new DispatcherFrame();
            shell.Dispatcher.BeginInvoke(DispatcherPriority.ApplicationIdle,new Action(()=>frame.Continue=false));
            Dispatcher.PushFrame(frame);
            Require(until.Elapsed.TotalSeconds<30,"Search cancellation timed out");
        }
        Task.WhenAll(earlier).GetAwaiter().GetResult();
        Require(tree.Items.Count==1 && ((TreeRow)tree.Items[0]).Id==(ulong)count && project.State==version,
            "Obsolete search replaced a direct lookup");
        search.Clear();
        shell.UpdateLayout();
        var bitmap=new RenderTargetBitmap(260,560,96,96,PixelFormats.Pbgra32);
        void Query(int iteration,string name,string text,int minimum,int? one=null)
        {
            long managed=GC.GetAllocatedBytesForCurrentThread();
            int gen0=GC.CollectionCount(0),gen2=GC.CollectionCount(2);
            long start=Stopwatch.GetTimestamp();
            search.Text=text;
            long handler=Stopwatch.GetTimestamp();
            FinishSearch(shell);
            long settled=Stopwatch.GetTimestamp();
            shell.UpdateLayout();
            long layout=Stopwatch.GetTimestamp();
            bitmap.Render(tree);
            long end=Stopwatch.GetTimestamp();
            managed=GC.GetAllocatedBytesForCurrentThread()-managed;
            int realized=((IndexedItems<TreeRow>)tree.ItemsSource).Realized;
            int length=tree.Items.Count;
            if (name=="absent") Require(length==0,"A missing label matched a row");
            if (name=="many")
            {
                Require(((TreeRow)tree.Items[0]).Id==2 && ((TreeRow)tree.Items[length-1]).Label.StartsWith(
                    "Node \u03a9 2",StringComparison.Ordinal),"Incorrect dense result order");
            }
            Require(length>=minimum && realized<=256 && project.State==version,"Bad filter result or eager view");
            if (one is int id)
                Require(length==1 && ((TreeRow)tree.Items[0]).Id==(ulong)id,"Expected a single match");
            if (text=="") Require(length==count && tree.SelectedItem is TreeRow item &&
                item.Id==version.Selection,"Filter lost selection");
            rows.Add(new { count,iteration,name,realized,length,managed,
                handler=Stopwatch.GetElapsedTime(start,handler).TotalMilliseconds,
                data=Stopwatch.GetElapsedTime(start,settled).TotalMilliseconds,
                layout=Stopwatch.GetElapsedTime(settled,layout).TotalMilliseconds,
                paint=Stopwatch.GetElapsedTime(layout,end).TotalMilliseconds,
                ms=Stopwatch.GetElapsedTime(start,end).TotalMilliseconds,
                gen0=GC.CollectionCount(0)-gen0,gen2=GC.CollectionCount(2)-gen2 });
        }
        for (int i=0;i<trials;++i)
        {
            int id=count-i;
            Query(i,"id","#"+id,1,id);
            Query(i,"name","NODE \u03a9 "+(id-1),1,id-1);
            Query(i,"clear","",count);
            Query(i,"absent","No match",0);
            Query(i,"many","Node \u03a9 2",100);
            Query(i,"all","Node",count);
            Query(i,"again","",count);
        }
        app.Shutdown();
        File.WriteAllText(Path.Combine(output,"Tree.json"),JsonSerializer.Serialize(rows));
        Console.WriteLine($"Hierarchy filtered {count} rows {rows.Count} times. IDs, Unicode, restoration, selection and virtualized rows passed.");
    }
}
