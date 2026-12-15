using Cosmic.Tools;
using System.Windows;
using System.Windows.Controls;
using System.Windows.Input;

namespace Cosmic.Studio;

internal sealed record PrefabSocket(int Row,string Name,string Source,string Value,string Color,string Tip) : IRow
{
    public string Access=>"Choose target for "+Name;
}

internal partial class PrefabForm
{
    private const int NoPicker=-2, ParentPicker=-1;
    private int picking=NoPicker,remaining;
    private ulong parent;
    private ulong[] targets=[];
    private IndexedItems<PrefabSocket>? slots;
    private NameSearch? pending;
    private bool Picking=>picking!=NoPicker;

    private void WirePicker()
    {
        ClearParent.Click+=(_,_)=>SetParent(0);
        PickParent.Click+=(_,_)=>Pick(ParentPicker);
        Lookup.TextChanged+=async (_,_)=>await FindTargets();
        Lookup.PreviewKeyDown+=(_,key)=>
        {
            if (key.Key==Key.Down && Results.Items.Count!=0)
            {
                key.Handled=true;
                Results.SelectedIndex=Math.Max(0,Results.SelectedIndex);
                Results.Focus();
            }
            else if (key.Key==Key.Enter)
            {
                key.Handled=true;
                if (!key.IsRepeat) ChooseTarget();
            }
        };
        Results.SelectionChanged+=(_,_)=>Buttons();
        Results.MouseDoubleClick+=(_,args)=>
        {
            if (args.ChangedButton==MouseButton.Left && args.OriginalSource is DependencyObject source &&
                ItemsControl.ContainerFromElement(Results,source) is ListBoxItem) ChooseTarget();
        };
        Results.PreviewKeyDown+=(_,key)=>
        {
            if (key.Key!=Key.Enter) return;
            key.Handled=true;
            if (!key.IsRepeat) ChooseTarget();
        };
    }

    private void SetParent(ulong id)
    {
        bool attached=id!=0 && shell.CurrentOutline.Objects.TryGetValue(id,out _);
        parent=attached ? id : 0;
        ParentLabel.Text=attached ? ItemName(id) : "Scene root";
        ParentLabel.ToolTip=ParentLabel.Text;
        ClearParent.IsEnabled=attached;
    }

    private string ItemName(ulong id)=>shell.CurrentOutline.Objects.TryGetValue(id,out var item) ?
        Label(id,item.Label) : $"Missing #{id}";

    private PrefabSocket Socket(int index)
    {
        var input=layout!.Inputs[index];
        string name=input.Name.Length==0 ? $"Input {index+1}" : input.Name;
        ulong target=targets[index];
        string source=input.Source.Length==0 ? $"#{input.Object}" : input.Source;
        string hint=$"{source}   ·   field {input.Field}";
        string value=target==0 ? "Choose target…" : ItemName(target);
        return new(index,name,hint,value,target==0 ? "#9ABFFC" : "#77E4C8",
            $"{name}\n{hint}   ·   script {input.Script}   ·   {Plural(input.Uses,"reference")}\n{value}");
    }

    private void SetupTargets(PlacementLayout asset,bool preserve)
    {
        SetParent(preserve ? parent : 0);
        remaining=asset.Inputs.Count;
        if (!preserve) targets=new ulong[remaining];
        else
        {
            var map=shell.CurrentOutline.Objects;
            for (int i=0;i<targets.Length;++i)
                if (targets[i]!=0 && map.TryGetValue(targets[i],out _)) --remaining;
                else targets[i]=0;
        }
        Links.Visibility=targets.Length==0 ? Visibility.Collapsed : Visibility.Visible;
        Sockets.ItemsSource=slots=new IndexedItems<PrefabSocket>(targets.Length,Socket);
        DescribeLinks();
    }

    private void DescribeLinks()=>Linked.Text=remaining!=0 ?
        $"{remaining:N0} to choose" : $"All {targets.Length:N0} assigned";

    private void BindTarget(object sender,RoutedEventArgs args)
    {
        if (sender is Button { DataContext:PrefabSocket slot }) Pick(slot.Row);
    }

    internal void Pick(int input)
    {
        if (stale || Busy || mode!=Mode.Place || layout==null ||
            input<ParentPicker || input>=targets.Length || input==ParentPicker && layout.HasBody) return;
        picking=input;
        PlacePage.Visibility=Visibility.Collapsed;
        Picker.Visibility=Visibility.Visible;
        PickTitle.Text=input==ParentPicker ? "Choose a parent" : "Connect "+Socket(input).Name;
        PickTitle.ToolTip=PickTitle.Text;
        PickHint.Text="Find an object by name or enter its exact ID with #. Double-click to choose.";
        if (Lookup.Text.Length==0) ShowTargets("",null);
        else Lookup.Clear();
        Lookup.Focus();
        Message(input==ParentPicker ? "The copy will use this object’s local coordinates." :
            "Every copy will use the selected scene object for this reference.");
        Buttons();
    }

    // Reuse the hierarchy's rank masks and virtual item source. Never
    // materialize a full scene list per input or per keystroke.
    internal async Task FindTargets()
    {
        if (!Picking || disposed || stale) return;
        string query=Lookup.Text.Trim();
        pending?.Cancel();
        pending=null;
        if (query.Length==0 || Hierarchy.IsExact(query,out _))
        {
            ShowTargets(query,null);
            return;
        }
        Results.ItemsSource=null;
        Matches.Text="Searching…";
        var search=pending=new NameSearch(shell.CurrentOutline,query);
        try
        {
            var ranks=await Task.Run(search.Run);
            if (pending==search && ranks!=null) ShowTargets(query,ranks);
        }
        catch (Exception error)
        {
            if (pending==search) Message(error.Message,true);
        }
        finally { if (pending==search) pending=null; }
    }

    private void ShowTargets(string query,VisibleRanks? ranks)
    {
        var tree=new Hierarchy(shell.CurrentOutline,[],query,results:ranks);
        var count=tree.Items.Count;
        Results.ItemsSource=tree.Items;
        Matches.Text=count==0 ? "No objects found" : Plural(count,"object");
        var id=picking==ParentPicker ? parent : targets[picking];
        int row=count==1 && query.Length!=0 ? 0 : id==0 ? -1 : tree.Find(id);
        Results.SelectedIndex=row;
        if (row>=0) Results.ScrollIntoView(tree.Items[row]);
        Buttons();
    }

    private void ChooseTarget()
    {
        if (stale || !Picking || Results.SelectedItem is not TreeRow item) return;
        if (picking==ParentPicker) SetParent(item.Id);
        else
        {
            if (targets[picking]==0) --remaining;
            targets[picking]=item.Id;
            slots!.Update(picking);
            DescribeLinks();
        }
        EndPicker();
        Message("Selected "+Label(item.Id,item.Label));
    }

    private void EndPicker()
    {
        pending?.Cancel();
        pending=null;
        picking=NoPicker;
        Results.ItemsSource=null;
        Picker.Visibility=Visibility.Collapsed;
        if (mode==Mode.Place) PlacePage.Visibility=Visibility.Visible;
        Buttons();
    }
}
