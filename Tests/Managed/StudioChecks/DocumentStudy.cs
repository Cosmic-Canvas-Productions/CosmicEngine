using Cosmic.Tools;
using Cosmic.Studio;
using System.IO;
using System.Diagnostics;
using System.Globalization;
using System.Text;
using System.Text.Json;
using System.Windows;
using System.Windows.Controls;
using System.Windows.Threading;

namespace Cosmic.StudioChecks;

internal static partial class Checks
{
    // An independent observer samples the two locks and queues at most
    // one dispatcher callback. No spin loop, RPC encoding or unbounded
    // UI job backlog. Report blocked readers separately from end-to-end
    // wall time, including the frame that follows the editor operation.
    private sealed class ReaderProbe : IDisposable
    {
        private readonly Thread watcher;
        private readonly AutoResetEvent changed=new(false);
        private readonly List<(int Row,string Name,double Ms)> reads=new(60000),ui=new(30000);
        private volatile int row=-1;
        private volatile bool stop;
        private long queued;
        private int queuedRow;
        internal ReaderProbe(Project project,SceneTools tools,Dispatcher dispatcher)
        {
            void Present()
            {
                var before=Volatile.Read(ref queued);
                ui.Add((queuedRow,"dispatcher",Stopwatch.GetElapsedTime(before).TotalMilliseconds));
                Volatile.Write(ref queued,0);
            }
            Action delivered=Present;
            watcher=new Thread(()=>
            {
                using var wake=new PlayDeadline(changed);
                while (!stop)
                {
                    wake.Wait(1000000);
                    int current=row;
                    if (current<0) continue;
                    long start=Stopwatch.GetTimestamp();
                    if (Volatile.Read(ref queued)==0)
                    {
                        queuedRow=current;
                        Volatile.Write(ref queued,start);
                        dispatcher.InvokeAsync(delivered,DispatcherPriority.Background);
                    }
                    long entered,read;
                    start=Stopwatch.GetTimestamp();
                    lock (tools.Commands)
                    {
                        entered=Stopwatch.GetTimestamp();
                        _=project.State;
                        read=Stopwatch.GetTimestamp();
                    }
                    reads.Add((current,"commands",Stopwatch.GetElapsedTime(start,entered).TotalMilliseconds));
                    reads.Add((current,"project",Stopwatch.GetElapsedTime(entered,read).TotalMilliseconds));
                }
            }) { Name="Studio read probe",IsBackground=true };
            watcher.Start();
        }
        internal void Begin(int number)=>row=number;
        internal void End()=>row=-1;
        private void Finish()
        {
            stop=true;
            changed.Set();
            watcher.Join();
        }
        internal void Report(string output)
        {
            Finish();
            var samples=reads.Concat(ui).GroupBy(v=>(v.Row,v.Name));
            var summary=samples.Select(group=>
            {
                var sorted=group.Select(v=>v.Ms).Order().ToArray();
                return new { row=group.Key.Row,group.Key.Name,count=sorted.Length,
                    p99=sorted[(sorted.Length*99-1)/100],worst=sorted[^1],
                    late=sorted.Count(v=>v>1000.0/60) };
            });
            File.WriteAllText(Path.Combine(output,"Waiting.json"),JsonSerializer.Serialize(summary));
            using var log=new StreamWriter(Path.Combine(output,"Waiting.csv"),false,new UTF8Encoding(false));
            log.WriteLine("Row,Name,Milliseconds");
            foreach (var sample in reads.Concat(ui))
                log.WriteLine(FormattableString.Invariant($"{sample.Row},{sample.Name},{sample.Ms:F6}"));
        }
        public void Dispose()
        {
            if (!stop) Finish();
            changed.Dispose();
        }
    }

    private static void DocumentStudy(string root,string source,string output,int trials)
    {
        if (Directory.Exists(output) || trials is <1 or >32) throw new ArgumentException("Expected a fresh directory and 1-32 trials");
        Directory.CreateDirectory(output);
        string scene=Path.Combine(root,"Samples","Games","Orbit","Orbit.scene.json");
        string catalog=Path.Combine(root,"Samples","Games","Orbit","Orbit.assets.json");
        using var project=new Project(scene,catalogFile:catalog);
        var tools=new SceneTools(project,null,null,project.Actions,null);
        var options=new Options(scene,catalog,null,null,false,null,null,
            Path.Combine(Path.GetDirectoryName(output)!,"StudioCache"),null,false,false,false);
        var app=new Application { ShutdownMode=ShutdownMode.OnExplicitShutdown };
        using var shell=new Shell(options,project,tools);
        const int w=1420,h=840;
        shell.Measure(new Size(w,h));
        shell.Arrange(new Rect(0,0,w,h));
        shell.UpdateLayout();
        var tree=(ListBox)shell.FindName("SceneTree");
        var search=(TextBox)shell.FindName("Search");
        var rows=new List<object>();
        using var probe=new ReaderProbe(project,tools,app.Dispatcher);
        using var deadline=new CancellationTokenSource(TimeSpan.FromMinutes(8));
        Exception? failure=null;
        shell.Failed+=error=>{ failure=error; app.Shutdown(1); };
        async Task Until(Func<bool> ready)
        {
            while (!ready()) await Task.Delay(1,deadline.Token);
        }
        Task Frame()=>Until(()=>shell.ImageReady && shell.CurrentFrame.Stamp==project.State.Revision);
        async Task Measure(string name,int iteration,Func<Task> run)
        {
            long managed=GC.GetAllocatedBytesForCurrentThread(),all=GC.GetTotalAllocatedBytes();
            int gen0=GC.CollectionCount(0),gen2=GC.CollectionCount(2);
            long start=Stopwatch.GetTimestamp();
            probe.Begin(rows.Count);
            await run();
            shell.UpdateLayout();
            double returned=Stopwatch.GetElapsedTime(start).TotalMilliseconds;
            await Frame();
            await app.Dispatcher.InvokeAsync(()=>{},DispatcherPriority.ApplicationIdle);
            probe.End();
            double ms=Stopwatch.GetElapsedTime(start).TotalMilliseconds;
            managed=GC.GetAllocatedBytesForCurrentThread()-managed;
            all=GC.GetTotalAllocatedBytes()-all;
            int labels=((IndexedItems<TreeRow>)tree.ItemsSource).Realized;
            Require(labels<256 && shell.RealizedParents<512,"Document change materialized unrelated objects");
            rows.Add(new { row=rows.Count,name,iteration,count=project.State.Count,returned,ms,managed,all,
                labels,parents=shell.RealizedParents,
                gen0=GC.CollectionCount(0)-gen0,gen2=GC.CollectionCount(2)-gen2 });
        }
        app.Startup+=async (_,_) =>
        {
            try
            {
                await Frame();
                for(int i=0;i<trials;i++)
                {
                    await Measure("open",i,async ()=>
                        Require(await shell.Document(Shell.FileAction.Open,source),"Open failed"));
                    int count=(int)project.State.Count;
                    Require(count>1 && tree.Items.Count==count && !shell.Unsaved,"Wrong loaded hierarchy");
                    ulong id=(ulong)count;
                    string target=id.ToString(CultureInfo.InvariantCulture);
                    await Measure("lookup",i,async ()=>
                    {
                        search.Text="#"+target;
                        await Until(()=>tree.Items.Count==1 && ((TreeRow)tree.Items[0]).Id==id);
                    });
                    await Measure("filter",i,async ()=>
                    {
                        search.Text="NODE \u03a9 "+(count-1);
                        await Until(()=>tree.Items.Count==1 && ((TreeRow)tree.Items[0]).Id==id-1);
                    });
                    await Measure("clear",i,async ()=>
                    {
                        search.Clear();
                        await Until(()=>tree.Items.Count==count);
                    });
                    await Measure("rename",i,async ()=>
                    {
                        tools.Rename(tools.Status().Revision,target,"Revised");
                        await Until(()=>((TreeRow)tree.Items[count-1]).Label=="Revised");
                    });
                    Require(shell.Unsaved,"An edit bypassed the saved marker");
                    string copy=Path.Combine(output,"Copy"+i+".scene.json");
                    await Measure("save",i,async ()=>
                        Require(await shell.Document(Shell.FileAction.SaveAs,copy),"Save As failed"));
                    Require(!shell.Unsaved,"Saved version lost");
                    using (var test=new Project(copy))
                        Require(test.State.Count==count && test.Find(id).Name=="Revised","Bad saved copy");
                    Console.WriteLine($"Completed {count} objects, iteration {i+1}/{trials}");
                }
                probe.Report(output);
                File.WriteAllText(Path.Combine(output,"Costs.json"),JsonSerializer.Serialize(rows));
                // The user and an agent can both change the tree while a
                // search is running. Use the same command path as the real
                // MCP server, and wait for the UI to observe the edit.
                string last=project.State.Count.ToString(CultureInfo.InvariantCulture);
                search.Text="Relabeled";
                var previous=shell.Filtered;
                tools.Rename(tools.Status().Revision,last,"Relabeled");
                await Until(()=>shell.Unsaved && tree.Items.Count==1 &&
                    ((TreeRow)tree.Items[0]).Label=="Relabeled");
                await previous;
                await shell.Filtered;
                Require(tree.Items.Count==1 && ((TreeRow)tree.Items[0]).Id==project.State.Count,
                    "Agent rename and pending search disagreed");
                tools.Undo(tools.Status().Revision);
                await Until(()=>!shell.Unsaved && tree.Items.Count==0);
                search.Text="Node";
                previous=shell.Filtered;
                Require(await shell.Document(Shell.FileAction.New),"Failed to change scenes during filtering");
                await previous;
                await shell.Filtered;
                Require(search.Text=="" && tree.Items.Count==1 && project.State.Count==1 &&
                    ((TreeRow)tree.Items[0]).Id==project.At(0).Id,"Old results reached a new document");
                Console.WriteLine("Large scene filtering, concurrent rename, undo and scene replacement passed");
                app.Shutdown();
            }
            catch(Exception e) { failure=e; app.Shutdown(1); }
        };
        app.Run();
        if (failure!=null) throw failure;
    }
}
