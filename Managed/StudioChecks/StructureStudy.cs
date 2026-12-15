using Cosmic.Tools;
using Cosmic.Studio;
using System.Diagnostics;
using System.IO;
using System.Text;
using System.Text.Json;
using System.Windows;
using System.Windows.Controls;

namespace Cosmic.StudioChecks;

internal static partial class Checks
{
    // Exercise WPF's recycled containers as well as the data model.
    // Compare every visible row and sampled entries at the beginning,
    // middle and end against an independent hierarchy instance.
    private static void VerifyMembershipUI(Shell shell,ListBox tree,Project project,SceneTools tools)
    {
        int visible=0,steps=0;
        var hint=(TextBlock)shell.FindName("InspectorHint");
        var panel=(StackPanel)shell.FindName("Properties");
        void Check()
        {
            ++steps;
            shell.RefreshScene(false);
            shell.UpdateLayout();
            int rows=tree.Items.Count;
            var expected=new Hierarchy(shell.CurrentOutline,[],"");
            Require(rows==expected.Items.Count && rows==project.State.Count,"Stale visible row count");
            Require((hint.Visibility==Visibility.Visible)==(project.State.Selection==0) &&
                (panel.Visibility==Visibility.Visible)==(project.State.Selection!=0),"Stale inspector mode");
            int active=expected.Find(project.State.Selection);
            Require(tree.SelectedIndex==active,"Wrong selected rank");
            var list=(IndexedItems<TreeRow>)tree.ItemsSource;
            foreach (int i in new int[]{0,1,6,7,8,15,16,rows/2,rows-2,rows-1,active})
                if (i>=0 && i<rows)
                    Require(list[i]==expected.Items[i] && list.IndexOf(list[i])==i,"Stale materialized row "+i);
            void Walk(DependencyObject parent)
            {
                if (parent is HierarchyCell cell)
                {
                    int at=tree.ItemContainerGenerator.IndexFromContainer(cell);
                    if (at>=0)
                    {
                        Require(cell.Content is TreeRow row && row==expected.Items[at] &&
                            ReferenceEquals(row,list[at]) && cell.IsSelected==(at==active),"Wrong recycled item at "+at);
                        ++visible;
                    }
                    return;
                }
                int children=System.Windows.Media.VisualTreeHelper.GetChildrenCount(parent);
                for (int i=0;i<children;++i) Walk(System.Windows.Media.VisualTreeHelper.GetChild(parent,i));
            }
            Walk(tree);
        }

        string Revision()=>tools.Status().Revision;
        tree.SelectedIndex=0;
        Require(shell.NavigateBranch(System.Windows.Input.Key.Left),"Could not fold branch");
        var added=tools.Create(Revision(),"Nested","1").Selection;
        Check();
        Require(tree.SelectedIndex==8,"A newly created child was hidden in a folded branch");
        tools.Reparent(Revision(),added,"2");
        Check();
        tools.Reparent(Revision(),added,"0");
        Check();
        for (int i=0;i<3;i++) { tools.Undo(Revision()); Check(); }
        tree.SelectedIndex=1;
        Check();
        for (int i=0;i<4;i++)
        {
            tools.Delete(Revision(),"1");
            Check();
            tools.Undo(Revision());
            Check();
            tools.Reparent(Revision(),"2","9");
            Check();
            tools.Undo(Revision());
            Check();
            tools.Duplicate(Revision(),"9");
            Check();
            tools.Undo(Revision());
            Check();
        }
        // Force both a range wider than the notification budget and two
        // changes arriving before the next refresh.
        project.CreateBatch(project.State.Revision,Enumerable.Range(0,17).Select(i=>new NewObject("More "+i)).ToArray());
        Check();
        tools.Undo(Revision());
        Check();
        tools.Create(Revision(),"Incoming");
        tools.Create(Revision(),"Two commands");
        Check();
        Require(visible>=steps*3,"The virtualized list did not display enough rows for the test");
        Console.WriteLine($"Membership UI validated {visible} container bindings over {steps} layouts, including folded parents, undo, missed edits and large batches.");
    }

    // Same command gate, selection, inspector and virtualized list as
    // Studio. Do not start a GPU or the real-time clock for this test.
    private static void StructureStudy(string output,int count,int rounds)
    {
        if (Directory.Exists(output) || count is <128 or >262120 || count%8!=0 || rounds is <1 or >500)
            throw new ArgumentException("Choose a new folder, a multiple of eight and 1 to 500 trials");
        Directory.CreateDirectory(output);
        string scene=Path.Combine(output,"Branch.scene.json");
        WriteHierarchy(scene,count);
        using var project=new Project(scene);
        var tools=new SceneTools(project,null,null,project.Actions,null);
        var options=new Options(scene,null,null,null,false,null,null,null,null,false,false,false);
        var app=new Application { ShutdownMode=ShutdownMode.OnExplicitShutdown };
        using var shell=new Shell(options,project,tools,periodicUpdates:false);
        const int w=1420,h=840;
        shell.Measure(new Size(w,h));
        shell.Arrange(new Rect(0,0,w,h));
        shell.UpdateLayout();
        var tree=(ListBox)shell.FindName("SceneTree");
        var search=(TextBox)shell.FindName("Search");
        var rows=new List<object>();
        string middle=(count/16*8+1).ToString();
        int iteration=0;
        Snapshot Step(string action,Func<string,Snapshot> command,int delta)
        {
            var before=tools.Status();
            long old=GC.GetAllocatedBytesForCurrentThread();
            int gen0=GC.CollectionCount(0),gen2=GC.CollectionCount(2);
            long start=Stopwatch.GetTimestamp();
            var result=command(before.Revision);
            long change=Stopwatch.GetTimestamp();
            shell.RefreshScene(false);
            long sync=Stopwatch.GetTimestamp();
            shell.UpdateLayout();
            long end=Stopwatch.GetTimestamp();
            long allocated=GC.GetAllocatedBytesForCurrentThread()-old;
            var realized=((IndexedItems<TreeRow>)tree.ItemsSource).Realized;
            rows.Add(new {Iteration=iteration,Action=action,Count=count,
                Command=Stopwatch.GetElapsedTime(start,change).TotalMilliseconds,
                Synchronize=Stopwatch.GetElapsedTime(change,sync).TotalMilliseconds,
                Layout=Stopwatch.GetElapsedTime(sync,end).TotalMilliseconds,
                Total=Stopwatch.GetElapsedTime(start,end).TotalMilliseconds,
                Bytes=allocated,Realized=realized,Gen0=GC.CollectionCount(0)-gen0,Gen2=GC.CollectionCount(2)-gen2});
            Require(result.ObjectCount==before.ObjectCount+delta && project.State.Count==result.ObjectCount &&
                tree.Items.Count==result.ObjectCount && result.Revision!=before.Revision,action+" count or stamp");
            if (result.Selection=="0") Require(tree.SelectedIndex<0,action+" retained a missing selection");
            else Require(tree.SelectedItem is TreeRow selected && selected.Id.ToString()==result.Selection,
                action+" UI selection");
            Require(realized<2048,"WPF materialized the scene while changing membership");
            return result;
        }

        void Match()
        {
            var expected=Outline.Load(project);
            var observed=shell.CurrentOutline;
            Require(observed.Objects.Count==count && expected.RootCount==observed.RootCount &&
                expected.GroupCount==observed.GroupCount,"Branch accounting differs");
            for (int i=0;i<count;i++)
                if (observed.At(i)!=expected.At(i) || observed.Rank(i)!=expected.Rank(i) ||
                    observed.Order(i)!=expected.Order(i) || observed.Labels[i]!=expected.Labels[i])
                    throw new InvalidOperationException("Bad hierarchy mapping at slot "+i);
        }

        for (iteration=-1;iteration<rounds;iteration++)
        {
            string added=Step("Create",r=>tools.Create(r,"Meter Ω"),1).Selection;
            Step("Parent",r=>tools.Reparent(r,added,middle),0);
            Require(project.Find(ulong.Parse(added)).Parent==ulong.Parse(middle) &&
                ((TreeRow)tree.SelectedItem!).Indent.Left>0,"Parent did not change");
            Step("Detach",r=>tools.Reparent(r,added,"0"),0);
            string copy=Step("Duplicate",r=>tools.Duplicate(r,middle),8).Selection;
            Step("DeleteTail",r=>tools.Delete(r,copy),-8);
            Step("RestoreTail",tools.Undo,8);
            Step("UndoDuplicate",tools.Undo,-8);
            Step("UndoDetach",tools.Undo,0);
            Step("UndoParent",tools.Undo,0);
            Step("UndoCreate",tools.Undo,-1);
            Step("RedoCreate",tools.Redo,1);
            Step("DropCreate",tools.Undo,-1);
            Step("DeleteMiddle",r=>tools.Delete(r,middle),-8);
            Step("RestoreMiddle",tools.Undo,8);
            if (iteration<0 || iteration+1==rounds) Match();
        }
        // Keep a background query in flight as a matching row appears,
        // moves in depth-first order, then disappears again.
        search.Text="Branch test";
        var id=tools.Create(tools.Status().Revision,"Branch test").Selection;
        shell.RefreshScene(false);
        FinishSearch(shell);
        Require(tree.Items.Count==1 && ((TreeRow)tree.Items[0]).Id.ToString()==id,"New row missing from search");
        search.Text="Node";
        tools.Reparent(tools.Status().Revision,id,"1");
        shell.RefreshScene(false);
        search.Text="Branch test";
        tools.Delete(tools.Status().Revision,id);
        shell.RefreshScene(false);
        FinishSearch(shell);
        Require(tree.Items.Count==0,"A removed row remained visible");
        search.Clear();
        Match();
        VerifyMembershipUI(shell,tree,project,tools);
        File.WriteAllText(Path.Combine(output,"Structure.json"),JsonSerializer.Serialize(rows));
        Console.WriteLine($"Membership {count} objects, {rounds} measured cycles, {rows.Count} records and search races passed");
    }
}
