using Cosmic.Tools;
using Cosmic.Studio;
using System.IO;
using System.Diagnostics;
using System.Numerics;
using System.Text;
using System.Text.Json;
using System.Windows;
using System.Windows.Controls;

namespace Cosmic.StudioChecks;

internal static partial class Checks
{
    // Sample the host call and the test loop separately. Runtime compilation
    // of the loop can happen between reads, even with no other UI activity.
    [System.Runtime.CompilerServices.MethodImpl(System.Runtime.CompilerServices.MethodImplOptions.NoInlining)]
    private static void CheckVersionPolling(Project project,Versions original,int count)
    {
        const int steps=100_000;
        long inRead=0, firstIn=-1, firstOut=-1;
        long start=Stopwatch.GetTimestamp();
        long bytes=GC.GetAllocatedBytesForCurrentThread(), last=bytes;
        for (int i=0;i<steps;i++)
        {
            long before=GC.GetAllocatedBytesForCurrentThread();
            var value=Outline.Read(project);
            long after=GC.GetAllocatedBytesForCurrentThread();
            if (firstIn<0 && after!=before) firstIn=i;
            if (firstOut<0 && before!=last) firstOut=i;
            inRead+=after-before;
            last=after;
            Require(value==original,"Outline mutated while reading");
        }
        long total=GC.GetAllocatedBytesForCurrentThread()-bytes;
        var duration=Stopwatch.GetElapsedTime(start);
        Console.WriteLine($"Outline rows={count} metadataRead100k={duration.TotalMilliseconds:F3} ms " +
            $"readBytes={inRead} firstRead={firstIn} otherBytes={total-inRead} firstOther={firstOut}");
        Require(inRead==0,"Metadata read allocated "+inRead);
    }

    private static void PollingTest(string scene,int rounds)
    {
        using var project = new Project(scene);
        var original=Outline.Read(project);
        for (int i=0;i<rounds;i++) CheckVersionPolling(project,original,checked((int)project.State.Count));
    }

    private static void WriteHierarchy(string scene,int count)
    {
        using (var stream=new StreamWriter(new FileStream(scene,FileMode.CreateNew),new UTF8Encoding(false)))
        {
            stream.Write("{\"cosmicScene\":1,\"lastId\":\""+count+"\",\"objects\":[");
            for (int i=1;i<=count;i++)
            {
                if (i>1) stream.Write(',');
                stream.Write("{\"id\":\""+i+"\",\"parent\":\""+((i%8)==1 ? 0 : i-(i-1)%8)+
                    "\",\"name\":\"Node \u03a9 "+i+"\",\"local\":[1,0,0,0,0,1,0,0,0,0,1,0,0,0,0,1]}");
            }
            stream.Write("]}");
        }
    }

    private static void OutlineStudy(string output,int count)
    {
        if (count is < 128 or >262144) throw new ArgumentOutOfRangeException(nameof(count));
        Directory.CreateDirectory(output);
        var scene=Path.Combine(output,"Outline.scene.json");
        WriteHierarchy(scene,count);
        using var project = new Project(scene);
        var tools = new SceneTools(project,output,null,project.Actions,null);
        var options = new Options(scene,null,null,null,false,null,output,null,null,false,false,false);

        var snapshot=Outline.Load(project);
        Require(snapshot.Objects.Count==count && snapshot.RootCount==(count+7)/8,"Wrong hierarchy shape");
        for (int i=0;i<count;i++)
        {
            var obj=project.At((uint)i);
            var row=snapshot.Objects[obj.Id];
            Require(row.Name==obj.Name && row.Parent==obj.Parent && row.Flags==0,"Bad outline row");
        }
        var original=Outline.Read(project);
        CheckVersionPolling(project,original,count);

        var outputRows=new List<object>();
        void Measure(string name,int iteration,Action operation)
        {
            long managed=GC.GetAllocatedBytesForCurrentThread();
            int gen0=GC.CollectionCount(0),gen2=GC.CollectionCount(2);
            long start=Stopwatch.GetTimestamp();
            operation();
            var span=Stopwatch.GetElapsedTime(start);
            managed=GC.GetAllocatedBytesForCurrentThread()-managed;
            outputRows.Add(new { count,name,iteration,ms=span.TotalMilliseconds,managed,
                gen0=GC.CollectionCount(0)-gen0,gen2=GC.CollectionCount(2)-gen2 });
        }
        int rounds=count>65536 ? 5 : 12;
        void All()
        {
            var rows=new Dictionary<ulong,SceneObject>();
            var children=new Dictionary<ulong,List<ulong>>();
            for (uint i=0;i<count;i++)
            {
                var item=project.At(i);
                rows.Add(item.Id,item);
                if (!children.TryGetValue(item.Parent,out var list)) children.Add(item.Parent,list=[]);
                list.Add(item.Id);
            }
            Require(rows.Count==count && children.Count==snapshot.GroupCount+1,"Baseline lost nodes");
        }
        void Index() => Require(Outline.Load(project).Objects.Count==count,"Batched read lost nodes");
        for (int i=0;i<rounds;i++)
        {
            if (i%2==0) Measure("full",i,All);
            Measure("outline",i,Index);
            if (i%2!=0) Measure("full",i,All);
        }
        var app=new Application { ShutdownMode=ShutdownMode.OnExplicitShutdown };
        Shell? test=null;
        Measure("initial",0,()=>
        {
            test=new Shell(options,project,tools,periodicUpdates:false);
            test.Measure(new Size(1400,850));
            test.Arrange(new Rect(0,0,1400,850));
            test.UpdateLayout();
        });
        using (var shell=test!)
        {
            var tree=(ListBox)shell.FindName("SceneTree");
            var list=(IndexedItems<TreeRow>)tree.ItemsSource;
            Require(tree.Items.Count==count && !shell.Unsaved,"Initial tree mismatch");
            int initial=list.Realized;
            Require(tree.ItemContainerGenerator.ContainerFromIndex(0) is HierarchyCell firstCell &&
                firstCell.Disclosure(new(10,10)) && !firstCell.Disclosure(new(38,10)) &&
                System.Windows.Automation.AutomationProperties.GetName(firstCell)==list[0].Tip,
                "The hierarchy lost its disclosure arrow or accessible label");
            for (int i=0;i<128;i++)
            {
                int index=(i*7919+2)%count;
                Measure("select",i,()=>
                {
                    tree.SelectedIndex=index;
                    shell.UpdateLayout();
                });
                Require(!shell.Unsaved && ReferenceEquals(list,tree.ItemsSource) && project.State.Selection==(ulong)(index+1),
                    "Selection rebuilt or dirtied the hierarchy");
            }
            Console.WriteLine($"Realized {initial} initial rows, {list.Realized} after 128 selections and {shell.RealizedParents} parent choices");
            if (count>=65536)
                Require(initial<256 && list.Realized<count/2 && shell.RealizedParents<512,
                    "The controls materialized unrelated scene objects");
            var item=project.Find(project.State.Selection);
            var search=(TextBox)shell.FindName("Search");
            var oldFirst=list[0];
            Measure("lookup",0,()=> { search.Text="#"+item.Id; shell.UpdateLayout(); });
            Require(tree.Items.Count==1 && tree.SelectedItem is TreeRow row && row.Id==item.Id &&
                ((System.Collections.IList)tree.ItemsSource).IndexOf(oldFirst)<0,"A filtered list retained a stale row");
            Measure("lookup",1,()=> { search.Text="NODE \u03a9 "+count; FinishSearch(shell); shell.UpdateLayout(); });
            Require(tree.Items.Count==1 && ((TreeRow)tree.Items[0]).Id==(ulong)count,"Unicode name filter failed");
            search.Text="";
            shell.UpdateLayout();
            Require(project.State.Selection==item.Id && tree.SelectedItem is TreeRow current && current.Id==item.Id,
                "Filtering changed the authored selection");
            var folded=new Hierarchy(snapshot,[1],"");
            Require(folded.Items.Count==count-7 && folded.Find(2)<0 && folded.Find(1)==0 &&
                folded.Find(9)==1 && folded.Items[0].Arrow.Length!=0,"Collapsed branch lost its position");
            var filtered=new Hierarchy(snapshot,[1],"#2");
            Require(filtered.Find(2)==0 && filtered.Items.Count==1 && filtered.Items[0].Id==2,"Filter missed a collapsed object");
            tree.SelectedIndex=0;
            var left=System.Windows.Input.Key.Left;
            var right=System.Windows.Input.Key.Right;
            Require(shell.NavigateBranch(left) && tree.Items.Count==count-7 && !shell.NavigateBranch(left),
                "Keyboard collapse lost the root");
            Require(shell.NavigateBranch(right) && tree.Items.Count==count && shell.NavigateBranch(right) &&
                project.State.Selection==2 && shell.NavigateBranch(left) && project.State.Selection==1,
                "Keyboard child or parent selection failed");
            Require(shell.NavigateBranch(System.Windows.Input.Key.F2) && !shell.Unsaved,"F2 dirtied the document");
            tree.SelectedIndex=(int)item.Id-1;
            project.Transform(project.State.Revision,item.Id,item.Parent,Matrix4x4.CreateTranslation(3,2,1));
            var moved=Outline.Read(project);
            Require(moved.Outline==original.Outline && moved.Content!=original.Content,"Pose invalidated the hierarchy");
            project.Undo(project.State.Revision);
            Require(Outline.Read(project).SavedState==original.SavedState,"Saved marker lost on undo");
            project.Rename(project.State.Revision,item.Id,"Revised");
            Require(Outline.Read(project).Outline!=original.Outline && Outline.Load(project).Objects[item.Id].Name=="Revised",
                "Rename missed by outline");
        }
        app.Shutdown();
        File.WriteAllText(Path.Combine(output,"Outline.json"),JsonSerializer.Serialize(outputRows));
        Console.WriteLine($"Outline validated {count} names, parents, Unicode, identity, 128 UI selections and undo");
    }
}
