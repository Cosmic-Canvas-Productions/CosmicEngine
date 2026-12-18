using Avalonia.Interactivity;
using Avalonia.VisualTree;

namespace Cosmic.Studio;

internal sealed record Pane(string Id,string Title,string IconName,Control Content,Control? Tools=null,IDisposable? Owner=null);
internal sealed class DockNode
{
    public List<string> Tabs {get;set;}=[];
    public string? Selected {get;set;}
    public DockNode? First {get;set;}
    public DockNode? Second {get;set;}
    public bool Vertical {get;set;}
    public double Ratio {get;set;}=.5;
    internal static DockNode Group(params string[] ids)=>new(){Tabs=[..ids],Selected=ids.FirstOrDefault()};
    internal static DockNode Split(DockNode first,DockNode second,double ratio,bool vertical=false)=>
        new(){First=first,Second=second,Vertical=vertical,Ratio=ratio};
    internal IEnumerable<DockNode> Leaves()
    {
        if (First==null) {yield return this;yield break;}
        foreach (var group in First.Leaves()) yield return group;
        foreach (var group in Second!.Leaves()) yield return group;
    }
    internal DockNode? Without(string id)
    {
        if (First!=null)
        {
            First=First.Without(id);
            Second=Second!.Without(id);
            return First==null ? Second : Second==null ? First : this;
        }
        Tabs.Remove(id);
        if (Selected==id) Selected=Tabs.FirstOrDefault();
        return Tabs.Count==0 ? null : this;
    }
    internal DockNode Replacing(DockNode target,DockNode value)
    {
        if (this==target) return value;
        if (First!=null) {First=First.Replacing(target,value);Second=Second!.Replacing(target,value);}
        return this;
    }
}

internal sealed class Layout
{
    public DockNode Root {get;set;}=Default();
    public List<FloatGroup> Floating {get;set;}=[];
    internal static DockNode Default()=>DockNode.Split(DockNode.Group("hierarchy"),
        DockNode.Split(DockNode.Split(DockNode.Group("scene","game"),DockNode.Group("project","console"),.755,true),
            DockNode.Group("inspector"),.713),.176);
}
internal sealed class FloatGroup
{
    public DockNode Root {get;set;}=new();
    public string? Display {get;set;}
    public int? HomeX {get;set;}
    public int? HomeY {get;set;}
    public string? HomeDisplay {get;set;}
    public int? X {get;set;}
    public int? Y {get;set;}
    public double Width {get;set;}=860;
    public double Height {get;set;}=580;
}

internal sealed partial class DockWorkspace(StudioWindow main,Session session) : IDisposable
{
    private readonly Dictionary<string,Pane> panels=new();
    private readonly Dictionary<FloatGroup,Window> windows=[];
    // Keep unrelated panes attached. Reparenting an entire inspector on a
    // tab change needlessly resets focus and recreates its control templates.
    private sealed class Branch(DockNode node)
    {
        internal readonly Border Inner=new();
        private Grid? container;
        internal Grid Host=>container??=new Grid {ClipToBounds=true,Children={Inner}};
        internal readonly List<Action> Detach=[];
        internal DockNode? First=node.First,Second=node.Second;
        internal bool Locked;
        internal string? Selected;
        internal Pane?[] Tabs=[];
        internal void Clear()
        {
            foreach (var unbind in Detach) unbind();
            Detach.Clear();
            if (First!=null && Inner.Child is Grid grid) grid.Children.Clear();
            Inner.Child=null;
        }
    }
    private readonly Dictionary<DockNode,Branch> branches=[];
    internal readonly Border Host=new(){Background=Black};
    internal Layout Layout {get;private set;}=new();
    internal IEnumerable<Pane> Panels=>panels.Values;
    internal IEnumerable<Window> Windows=>windows.Values;
    internal bool Locked {get;set;}
    internal event Action? Changed;
    private bool closing;
    internal void Register(Pane pane)=>panels.Add(pane.Id,pane);
    internal void RegisterExtension(Pane pane)
    {
        if (!pane.Id.StartsWith("extension.",StringComparison.Ordinal))
            throw new InvalidOperationException("Reserved panel identity.");
        panels[pane.Id]=pane;
    }
    internal void Unregister(string id)
    {
        if (id.StartsWith("extension.",StringComparison.Ordinal)) panels.Remove(id);
    }
    private IEnumerable<DockNode> Groups()=>Layout.Root.Leaves().Concat(Layout.Floating.SelectMany(g=>g.Root.Leaves()));
    internal DockNode? Find(string id)=>Groups().FirstOrDefault(n=>n.Tabs.Contains(id));
    internal void Show(string id,string near="scene")
    {
        if (!panels.ContainsKey(id)) throw new InvalidOperationException("Missing panel "+id);
        main.Extensions.LoadWindow(id);
        var group=Find(id);
        if (group==null)
        {
            group=Find(near) ?? Layout.Root.Leaves().First();
            group.Tabs.Add(id);
        }
        Reveal(group);
        group.Selected=id;
        Render();
        if (session.Options.Check==null) (TopLevel.GetTopLevel(panels[id].Content) as Window)?.Activate();
    }
    internal void Float(string id)
    {
        Move([id],null,"float");
    }
    private void Remove(string id)
    {
        Layout.Root=Layout.Root.Without(id) ?? new();
        foreach (var group in Layout.Floating.ToArray())
        {
            var next=group.Root.Without(id);
            if (next==null) Layout.Floating.Remove(group);
            else group.Root=next;
        }
    }
    internal void Close(string id)
    {
        if (Locked) return;
        if (panels[id].Owner is InspectorPane && session.Edits.Drafts.Any(x=>x.Key.Panel==id))
            throw new InvalidOperationException("Finish or cancel this Inspector's drafts before closing its tab.");
        Remove(id);
        zoom.Clear();
        Render();
    }
    internal void Dock(string id,string near="scene",string edge="center")
    {
        if (Locked || id==near) return;
        Move([id],Find(near) ?? Layout.Root.Leaves().First(),edge);
    }
    internal void BringBack()
    {
        zoom.Clear();
        foreach (var group in Layout.Floating.ToArray()) Return(group,false);
        Render();
    }
    private void Return(FloatGroup group,bool render)
    {
        if (!Layout.Floating.Remove(group)) return;
        var near=Layout.Root.Leaves().OrderByDescending(n=>n.Tabs.Contains("scene")).First();
        foreach (var id in group.Root.Leaves().SelectMany(n=>n.Tabs)) near.Tabs.Add(id);
        if (render) Render();
    }
    internal void Reset()
    {
        Restore(new(),false);
    }
    private Window CreateWindow(FloatGroup group)
    {
        var window=new Window
        {
            Title="Cosmic Studio  ·  "+session.Title,Background=Black,Width=group.Width,Height=group.Height,
            MinWidth=280,MinHeight=180,FontSize=13,Foreground=Fore,ShowActivated=false
        };
        main.ConnectWindow(window);
        window.Closing+=(_,e)=>
        {
            if (closing || !Layout.Floating.Contains(group)) return;
            e.Cancel=true;
            Dispatch.UIThread.Post(()=>Return(group,true));
        };
        window.PositionChanged+=(_,e)=>
        {
            if (window.WindowState!=WindowState.Normal || e.Point.X<=-32000 || e.Point.Y<=-32000) return;
            group.X=e.Point.X;
            group.Y=e.Point.Y;
            if (window.IsVisible) group.Display=main.Screens.ScreenFromPoint(e.Point)?.DisplayName;
            Changed?.Invoke();
        };
        window.SizeChanged+=(_,e)=>
        {
            if (window.WindowState==WindowState.Normal && e.NewSize.Width>=200 && e.NewSize.Height>=100)
            {
                (group.Width,group.Height)=(e.NewSize.Width,e.NewSize.Height);
                Changed?.Invoke();
            }
        };
        Place(group,window);
        return window;
    }

    internal void Render()
    {
        var live=new HashSet<DockNode>();
        void Check(DockNode node)
        {
            if (!live.Add(node)) throw new InvalidDataException("A dock cannot own another copy of itself.");
            if (!branches.TryGetValue(node,out var branch)) branches.Add(node,branch=new(node));
            if (node.First!=null)
            {
                if (branch.First!=node.First || branch.Second!=node.Second || branch.Locked!=Locked)
                    branch.Clear();
                branch.First=node.First;
                branch.Second=node.Second;
                Check(node.First);
                Check(node.Second!);
            }
            else
            {
                var tabs=node.Tabs.Select(name=>panels.GetValueOrDefault(name)).ToArray();
                if (branch.Selected!=node.Selected || branch.Locked!=Locked || !tabs.SequenceEqual(branch.Tabs))
                    branch.Clear();
                branch.Selected=node.Selected;
                branch.Tabs=tabs;
            }
            branch.Locked=Locked;
        }
        Check(Visible(Layout.Root));
        foreach (var group in Layout.Floating) Check(Visible(group.Root));
        foreach (var node in branches.Keys.Where(n=>!live.Contains(n)).ToArray())
        {
            branches[node].Clear();
            branches.Remove(node);
        }
        if (Host.Child!=branches[Visible(Layout.Root)].Host) Host.Child=null;
        foreach (var (group,window) in windows.ToArray())
        {
            var displayed=Visible(group.Root);
            if (!live.Contains(displayed) || window.Content!=branches[displayed].Host) window.Content=null;
            if (Layout.Floating.Contains(group)) continue;
            windows.Remove(group);
            window.Close();
        }
        foreach (var (node,branch) in branches)
            branch.Inner.Child??=node.First==null ? Tabs(node,branch.Detach) : Split(node);
        Host.Child=branches[Visible(Layout.Root)].Host;
        foreach (var group in Layout.Floating)
        {
            if (!windows.TryGetValue(group,out var window))
                windows.Add(group,window=CreateWindow(group));
            window.Content=branches[Visible(group.Root)].Host;
            if (!window.IsVisible) window.Show();
        }
        Changed?.Invoke();
    }

    private Control Split(DockNode node)
    {
        var divider=new GridSplitter
        {
            Background=Black,ResizeDirection=node.Vertical ? GridResizeDirection.Rows : GridResizeDirection.Columns,
            ResizeBehavior=GridResizeBehavior.PreviousAndNext,IsEnabled=!Locked,
            HorizontalAlignment=HorizontalAlignment.Stretch,VerticalAlignment=VerticalAlignment.Stretch
        };
        var first=branches[node.First!].Host;
        var second=branches[node.Second!].Host;
        var sizes=FormattableString.Invariant($"{node.Ratio}*,4,{1-node.Ratio}*");
        var grid=node.Vertical ? Down(sizes,first,divider,second) : Across(sizes,first,divider,second);
        if (node.Vertical) grid.RowDefinitions[0].MinHeight=grid.RowDefinitions[2].MinHeight=90;
        else
        {
            double Minimum(DockNode part)
            {
                if (part.First==null)
                {
                    if (part.Tabs.Any(t=>t=="inspector" || t.StartsWith("inspector."))) return 329;
                    if (part.Tabs.Any(t=>t is "scene" or "game" || t.StartsWith("scene.") || t.StartsWith("game."))) return 382;
                    return 154;
                }
                var a=Minimum(part.First);
                var b=Minimum(part.Second!);
                return part.Vertical ? Math.Max(a,b) : a+b+4;
            }
            void Adjust(double width)
            {
                var a=Minimum(node.First!);
                var b=Minimum(node.Second!);
                var scale=Math.Clamp((width-4)/(a+b),0,1);
                grid.ColumnDefinitions[0].MinWidth=Math.Floor(a*scale);
                grid.ColumnDefinitions[2].MinWidth=Math.Floor(b*scale);
            }
            Adjust(800);
            grid.SizeChanged+=(_,e)=>Adjust(e.NewSize.Width);
        }
        divider.DragCompleted+=(_,_)=>
        {
            var ratio=node.Vertical ? first.Bounds.Height/(grid.Bounds.Height-4) : first.Bounds.Width/(grid.Bounds.Width-4);
            if (double.IsFinite(ratio)) node.Ratio=Math.Clamp(ratio,.05,.95);
            Changed?.Invoke();
        };
        return grid;
    }

    private Control Tabs(DockNode group,List<Action> detach)
    {
        var tabs=Row();
        tabs.Spacing=0;
        var chrome=Row();
        var body=new Border {Background=PanelBg};
        string? active=group.Selected ?? group.Tabs.FirstOrDefault();
        foreach (var id in group.Tabs)
        {
            if (!panels.TryGetValue(id,out var pane)) continue;
            bool selected=id==active;
            var tab=ActionButton(Row(Icon(pane.IconName,19),Label(pane.Title,15,selected ? Fore : Muted,selected)),
                ()=>{if (group.Selected!=id) {group.Selected=id;Render();}},pane.Title,true);
            tab.Padding=new(14,5);
            tab.Height=38;
            tab.CornerRadius=new(0);
            tab.Background=selected && group.Tabs.Count>1 ? Group : Brushes.Transparent;
            tab.BorderThickness=new(0,0,0,selected && group.Tabs.Count>1 ? 2 : 0);
            tab.BorderBrush=Fore;
            tab.ContextRequested+=(_,e)=>{Menu(id).Open(tab);e.Handled=true;};
            DragSource(tab,id,group);
            tabs.Children.Add(tab);
            if (!selected) continue;
            tab.AttachedToVisualTree+=(_,_)=>Dispatch.UIThread.Post(()=>tab.BringIntoView(),DispatcherPriority.Loaded);
            body.Child=pane.Content;
            detach.Add(()=>body.Child=null);
            if (pane.Tools!=null)
            {
                chrome.Children.Add(pane.Tools);
                detach.Add(()=>chrome.Children.Remove(pane.Tools));
            }
        }
        var more=IconButton("more","Panel options · Ctrl-drag a tab to move its group",()=>{});
        more.Click+=(_,_)=>{if (active!=null) Menu(active).Open(more);};
        chrome.Children.Add(more);
        var header=Surface(Across("*,Auto",new ScrollViewer
        {
            Content=tabs,HorizontalScrollBarVisibility=Avalonia.Controls.Primitives.ScrollBarVisibility.Hidden,
            VerticalScrollBarVisibility=Avalonia.Controls.Primitives.ScrollBarVisibility.Disabled
        },chrome),Strip);
        header.BorderBrush=Brush("#343437");
        header.BorderThickness=new(0,0,0,1);
        return Down("39,*",header,body);
    }

    private ContextMenu Menu(string id)
    {
        var menu=new ContextMenu();
        void Add(string title,Action action,bool available=true)
        {
            var item=new MenuItem{Header=title,IsEnabled=available};
            item.Click+=(_,_)=>session.Try(action);
            menu.Items.Add(item);
        }
        var node=Find(id)!;
        if (node.Tabs.Count>1)
        {
            var list=new MenuItem{Header="Switch tab"};
            foreach (var name in node.Tabs) list.Items.Add(Option(panels[name].Title,()=>Show(name)));
            menu.Items.Add(list);
        }
        Add(zoom.ContainsValue(node) ? "Restore group" : "Maximize group",()=>Maximize(id));
        Add("Float",()=>Float(id),!Locked);
        if (node.Tabs.Count>1) Add("Float group",()=>Move(node.Tabs.ToArray(),null,"float"),!Locked);
        Add("Dock back",()=>Back(id),!Locked);
        MoreTargets(menu,id);
        if (panels[id].Owner is InspectorPane inspector) InspectorOptions(menu,inspector);
        var peer=Find(id)?.Tabs.FirstOrDefault(x=>x!=id);
        if (peer!=null)
        {
            Add("Split right",()=>Dock(id,peer,"right"),!Locked);
            Add("Split below",()=>Dock(id,peer,"bottom"),!Locked);
        }
        Add("Close panel",()=>Close(id),!Locked);
        return menu;
    }

    public void Dispose()
    {
        closing=true;
        EndDrag();
        foreach (var window in windows.Values) window.Close();
        foreach (var panel in panels.Values) panel.Owner?.Dispose();
    }
}
