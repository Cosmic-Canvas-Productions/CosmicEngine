using Cosmic.Studio;
using Cosmic.Tools;
using System.Diagnostics;
using System.Globalization;
using System.IO;
using System.Text;
using System.Text.Json;
using System.Windows;
using System.Windows.Controls;
using System.Windows.Threading;

namespace Cosmic.StudioChecks;

internal static partial class Checks
{
    // Keep a small, visible Orbit scene and add transform-only trees. This
    // separates scene and editor costs from the cost of adding geometry.
    private static void BurstScene(string root,string path,int count)
    {
        using var sample=JsonDocument.Parse(File.ReadAllBytes(Path.Combine(root,"Samples","Games","Orbit","Orbit.scene.json")));
        var original=sample.RootElement;
        Require(original.GetProperty("lastId").GetString()=="4" &&
            original.GetProperty("objects").GetArrayLength()==4,"Unexpected base scene");
        using var stream=new StreamWriter(new FileStream(path,FileMode.CreateNew),new UTF8Encoding(false));
        stream.Write("{\"cosmicScene\":1,\"lastId\":\""+(count+4)+"\",\"objects\":[");
        stream.Write(string.Join(",",original.GetProperty("objects").EnumerateArray().Select(v=>v.GetRawText())));
        for (int i=0;i<count;++i)
        {
            int parent=i%8==0 ? 0 : i-i%8+5;
            stream.Write(",{\"id\":\""+(i+5)+"\",\"parent\":\""+parent+"\",\"name\":\"Branch "+i+
                "\",\"local\":[1,0,0,0,0,1,0,0,0,0,1,0,0,0,0,1]}");
        }
        stream.Write("]}");
    }

    private static void BurstStudy(string root,string output,int count,int trials,bool render,bool automatic)
    {
        if (Directory.Exists(output) || trials is <1 or >64 || count is <256 or >262016 || count%8!=0)
            throw new ArgumentException("Expected a new folder, 256 to 262016 slots divisible by 8 and 1 to 64 trials");
        Directory.CreateDirectory(output);
        string scene=Path.Combine(output,"Branch.scene.json");
        BurstScene(root,scene,count);
        string catalog=Path.Combine(root,"Samples","Games","Orbit","Orbit.assets.json");
        using var project=new Project(scene,catalogFile:catalog);
        var tools=new SceneTools(project,null,null,project.Actions,null);
        var options=new Options(scene,catalog,null,null,false,null,null,
            Path.Combine(Path.GetDirectoryName(output)!,"StudioCache"),null,false,false,false);
        var app=new Application { ShutdownMode=ShutdownMode.OnExplicitShutdown };
        using var shell=new Shell(options,project,tools,periodicUpdates:render);
        const int w=1420,h=840;
        shell.Measure(new Size(w,h));
        shell.Arrange(new Rect(0,0,w,h));
        shell.UpdateLayout();
        var tree=(ListBox)shell.FindName("SceneTree");
        var rows=new List<object>();
        var utc=DateTime.UtcNow;
        long origin=Stopwatch.GetTimestamp();
        using var probe=new ReaderProbe(project,tools,app.Dispatcher);
        using var deadline=new CancellationTokenSource(TimeSpan.FromMinutes(8));
        Exception? failure=null;
        shell.Failed+=error=>{ failure=error; app.Shutdown(1); };
        async Task Frame()
        {
            if (!render) return;
            var expected=project.State.Revision;
            if (shell.ImageReady && shell.CurrentFrame.Stamp==expected) return;
            var shown=new TaskCompletionSource(TaskCreationOptions.RunContinuationsAsynchronously);
            void Receive()
            {
                if (shell.CurrentFrame.Stamp==expected) shown.TrySetResult();
            }
            shell.Presented+=Receive;
            try { await shown.Task.WaitAsync(TimeSpan.FromSeconds(90),deadline.Token); }
            finally { shell.Presented-=Receive; }
        }
        // Observe an ordinary window turn without polling the UI or
        // synchronously refreshing it. Each test group changes the
        // outline version, including a group that leaves no added rows.
        TaskCompletionSource<long>? refreshed=null;
        ulong priorVersion=0;
        void Observe(object? sender,DispatcherHookEventArgs e)
        {
            if (refreshed!=null && priorVersion!=shell.CurrentOutline.Version.Outline)
                refreshed.TrySetResult(Stopwatch.GetTimestamp());
        }
        if (automatic) app.Dispatcher.Hooks.OperationCompleted+=Observe;
        int cycle=0;
        string Revision()=>tools.Status().Revision;

        async Task Measure(string name,int delta,Action execute)
        {
            long managed=GC.GetAllocatedBytesForCurrentThread(),all=GC.GetTotalAllocatedBytes();
            int gen0=GC.CollectionCount(0),gen1=GC.CollectionCount(1),gen2=GC.CollectionCount(2);
            uint before=project.State.Count;
            var previous=shell.CurrentOutline;
            if (automatic)
            {
                priorVersion=previous.Version.Outline;
                refreshed=new(TaskCreationOptions.RunContinuationsAsynchronously);
            }
            var pauses=GC.GetTotalPauseDuration();
            long start=Stopwatch.GetTimestamp(),entered=0,done=0;
            probe.Begin(rows.Count);
            // Deliberately deliver each group between UI refreshes. Use
            // the actual SceneTools APIs, bypassing JSON and stdio here.
            await Task.Run(()=>
            {
                lock (tools.Commands)
                {
                    entered=Stopwatch.GetTimestamp();
                    execute();
                    done=Stopwatch.GetTimestamp();
                }
            });
            long synchronized;
            if (automatic)
            {
                synchronized=await refreshed!.Task.WaitAsync(TimeSpan.FromSeconds(10),deadline.Token);
                refreshed=null;
                Require(shell.CurrentOutline.Version.Outline==Outline.Read(project).Outline,
                    "Observed only a partial scene group");
            }
            else
            {
                shell.RefreshScene(false);
                synchronized=Stopwatch.GetTimestamp();
                shell.UpdateLayout();
            }
            long layout=automatic ? synchronized : Stopwatch.GetTimestamp();
            await Frame();
            await app.Dispatcher.InvokeAsync(()=>{},DispatcherPriority.ApplicationIdle);
            long end=Stopwatch.GetTimestamp();
            double gcPause=(GC.GetTotalPauseDuration()-pauses).TotalMilliseconds;
            probe.End();
            managed=GC.GetAllocatedBytesForCurrentThread()-managed;
            all=GC.GetTotalAllocatedBytes()-all;
            int realized=((IndexedItems<TreeRow>)tree.ItemsSource).Realized;
            var current=project.State;
            var outline=shell.CurrentOutline;
            rows.Add(new { row=rows.Count,cycle,name,render,automatic,count=current.Count,
                began=utc+Stopwatch.GetElapsedTime(origin,start),
                command=Stopwatch.GetElapsedTime(entered,done).TotalMilliseconds,
                sync=Stopwatch.GetElapsedTime(done,synchronized).TotalMilliseconds,
                layout=Stopwatch.GetElapsedTime(synchronized,layout).TotalMilliseconds,
                ready=Stopwatch.GetElapsedTime(start,layout).TotalMilliseconds,
                total=Stopwatch.GetElapsedTime(start,end).TotalMilliseconds,
                rebuilt=!ReferenceEquals(previous,outline),managed,all,realized,
                gcPause,gen0=GC.CollectionCount(0)-gen0,gen1=GC.CollectionCount(1)-gen1,
                gen2=GC.CollectionCount(2)-gen2 });
            Require(realized<2048 && tree.Items.Count==current.Count && current.Count==before+delta &&
                outline.Objects.Count==current.Count && outline.Version.Outline==Outline.Read(project).Outline,
                name+" changed the wrong number of rows");
            if (current.Selection!=0)
                Require(tree.SelectedItem is TreeRow item && item.Id==current.Selection,name+" lost selection");
            else Require(tree.SelectedIndex<0,name+" kept a deleted selection");
        }

        void Undo(int times)
        {
            for (int i=0;i<times;i++) tools.Undo(Revision());
        }
        void Compare()
        {
            var fresh=Outline.Load(project);
            var view=shell.CurrentOutline;
            Require(view.Objects.Count==count+4 && view.GroupCount==fresh.GroupCount &&
                view.RootCount==fresh.RootCount,"Incorrect tree size after replay");
            for (int i=0;i<fresh.Objects.Count;i++)
                if (fresh.At(i)!=view.At(i) || fresh.Order(i)!=view.Order(i) ||
                    fresh.Rank(i)!=view.Rank(i) || fresh.Labels[i]!=view.Labels[i])
                    throw new InvalidOperationException("Bad hierarchy mapping at "+i);
        }

        app.Startup+=async (_,_) =>
        {
            try
            {
                await Frame();
                string[] ids=new string[32];
                var drafts=Enumerable.Range(0,96).Select(i=>new Draft("Batch "+i)).ToArray();
                var last=(count+4).ToString(CultureInfo.InvariantCulture);
                var other=(count-3).ToString(CultureInfo.InvariantCulture);
                for (cycle=-1;cycle<trials;cycle++)
                {
                    string branch="";
                    await Measure("solo",1,()=>branch=tools.Create(Revision(),"New parent").Selection);
                    await Measure("child",0,()=>tools.Reparent(Revision(),branch,"5"));
                    await Measure("rename",0,()=>tools.Rename(Revision(),branch,"Mixer "+cycle));
                    await Measure("create32",32,()=>
                    {
                        for (int j=0;j<ids.Length;++j)
                            ids[j]=tools.Create(Revision(),"Sibling "+j,branch).Selection;
                    });
                    await Measure("labels32",0,()=>
                    {
                        for (int j=0;j<ids.Length;++j) tools.Rename(Revision(),ids[j],"Updated "+j);
                    });
                    await Measure("move16",0,()=>
                    {
                        for (int j=0;j<ids.Length;j+=2) tools.Reparent(Revision(),ids[j],other);
                    });
                    await Measure("undo16",0,()=>Undo(16));
                    await Measure("remove33",-33,()=>tools.Delete(Revision(),branch));
                    await Measure("restore33",33,()=>Undo(1));
                    await Measure("removeAgain",-33,()=>tools.Delete(Revision(),branch));
                    await Measure("mixed",8,()=>
                    {
                        for (int j=0;j<8;++j)
                        {
                            string id=tools.Create(Revision(),"Placed "+j).Selection;
                            tools.Rename(Revision(),id,"Tagged "+j);
                            tools.Reparent(Revision(),id,j%2==0 ? "5" : other);
                        }
                    });
                    await Measure("undoMixed",-8,()=>Undo(24));
                    await Measure("scatter",-9,()=>
                    {
                        tools.Reparent(Revision(),last,"5");
                        tools.Delete(Revision(),"5");
                    });
                    await Measure("undoScatter",9,()=>Undo(2));
                    await Measure("batch96",96,()=>tools.CreateBatch(Revision(),drafts));
                    await Measure("undoBatch",-96,()=>Undo(1));
                    await Measure("individual96",96,()=>
                    {
                        foreach (var draft in drafts) tools.Create(Revision(),draft.Name);
                    });
                    await Measure("undo96",-96,()=>Undo(96));
                    if (cycle<0 || cycle+1==trials) Compare();
                }
                probe.Report(output);
                File.WriteAllText(Path.Combine(output,"Bursts.json"),JsonSerializer.Serialize(rows));
                Console.WriteLine($"Editor bursts with {count+4} objects, {trials} measured cycles, {rows.Count} records, Vulkan={render}, automatic={automatic} passed.");
                app.Shutdown();
            }
            catch(Exception e) { failure=e; app.Shutdown(1); }
        };
        try { app.Run(); }
        finally { if (automatic) app.Dispatcher.Hooks.OperationCompleted-=Observe; }
        if (failure!=null) throw failure;
    }
}
