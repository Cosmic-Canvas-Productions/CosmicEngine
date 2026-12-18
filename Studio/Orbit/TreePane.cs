using Avalonia.Controls.Templates;
using Avalonia.Interactivity;

namespace Cosmic.Studio;

internal sealed class TreePane : IDisposable
{
    private readonly Session session;
    private readonly HashSet<ulong> collapsed=[];
    private Hierarchy? rows;
    private NameSearch? search;
    private ulong outline;
    private bool syncing;
    private ulong anchor;
    private bool extending;
    private readonly HashSet<ulong> selected=[];
    private event Action? RefreshRows;
    private readonly TextBlock matches=Label("",12,Muted);
    internal bool Searching=>search!=null;
    internal int Attached {get;private set;}
    internal int Created {get;private set;}
    private sealed class RowList(TreePane owner) : ListBox
    {
        protected override Type StyleKeyOverride=>typeof(ListBox);
        protected override Control CreateContainerForItemOverride(object? item,int index,object? recycleKey)
        {
            var container=new ListBoxItem {Padding=new(0)};
            container.Template=new FuncControlTemplate<ListBoxItem>((_,_)=>owner.Build(container,(TreeRow)item!));
            return container;
        }
    }

    internal readonly ListBox List;
    internal readonly TextBox Search=Entry(hint:"Search scene…");
    internal readonly Control Root;
    internal int Realized=>rows?.Items.Realized ?? 0;
    internal TreePane(Session session)
    {
        this.session=session;
        Search.Height=31;
        Search.FontSize=14*LabelScale;
        Search.InnerLeftContent=Surface(Icon("search",16,Muted),Brushes.Transparent,5);
        var filter=Across("*,34",Search,IconButton("add","Create empty object",()=>session.Try(()=>
            session.Edit((t,r)=>t.Create(r,"Object")))));
        filter.Margin=new(9,5,5,6);
        List=new RowList(this){Background=PanelBg,BorderThickness=new(0),AutoScrollToSelectedItem=false,
            ItemsPanel=new FuncTemplate<Panel?>(()=>new HierarchyPanel())};
        List.SelectionChanged+=(_,_)=>
        {
            if (!syncing && List.SelectedItem is TreeRow item)
                session.Try(()=>Choose(item.Row,KeyModifiers.None));
        };
        List.AddHandler(InputElement.KeyDownEvent,OnKey,RoutingStrategies.Tunnel);
        List.GotFocus+=(_,_)=>RefreshVisible();
        List.LostFocus+=(_,_)=>RefreshVisible();
        Search.TextChanged+=(_,_)=>Filter();
        Search.KeyDown+=(_,e)=>
        {
            if (e.Key is Key.Return or Key.Down && List.ItemCount>0)
            {
                List.SelectedIndex=0;
                List.Focus();
                e.Handled=true;
            }
            if (e.Key==Key.Escape) {Search.Text="";e.Handled=true;}
        };
        Search.Hint("Name, #ID or t:mesh, t:camera, t:light, t:script, t:body followed by an optional name");
        matches.Margin=new(12,1,6,6);
        matches.IsVisible=false;
        Root=Down("45,Auto,*",filter,matches,List);
        session.VisibilityChanged+=RefreshVisible;
        session.SceneReplaced+=Reset;
        session.Changed+=Refresh;
        Refresh();
    }

    // Each realized cell owns its handlers and vector drawings. Rebinding
    // replaces the data it acts on without rebuilding an Avalonia subtree.
    private sealed class Glyph : Control
    {
        private static readonly Dictionary<string,Geometry> shapes=[];
        private static readonly Pen outline=new(Fore,1.6,lineCap:PenLineCap.Round,lineJoin:PenLineJoin.Round);
        private string? name;
        internal void Show(string? value)
        {
            if (value==name) return;
            name=value;
            InvalidateVisual();
        }
        public override void Render(DrawingContext dc)
        {
            if (name==null) return;
            if (!shapes.TryGetValue(name,out var shape)) shapes[name]=shape=Geometry.Parse(Paths[name]);
            using var scale=dc.PushTransform(Matrix.CreateScale(Bounds.Width/24,Bounds.Height/24));
            dc.DrawGeometry(null,outline,shape);
        }
    }

    private Control Build(ListBoxItem container,TreeRow item)
    {
        ++Created;
        var icon=new Glyph{Width=17,Height=17};
        var arrow=new Glyph{Width=14,Height=14};
        var visibility=new Glyph{Width=15,Height=15};
        var label=Label("",14);
        var line=Across("29,*",icon,label);
        line.Name="SceneItem";
        line.Background=Brushes.Transparent;
        References.Source(line,session,()=>new Reference(RefKind.Object,item.Id,item.Label),(_,modifiers)=>session.Try(()=>
        {
            List.Focus();
            if (rows?.Items.IndexOf(item)==item.Row) Choose(item.Row,modifiers);
        }));
        var toggle=ActionButton(arrow,()=>Toggle(item.Id),"Toggle branch",true);
        toggle.Padding=new(1);
        toggle.MinWidth=16;
        toggle.Focusable=false;
        var eye=ActionButton(visibility,()=>session.Try(()=>session.ToggleVisibility(item.Id)),flat:true);
        eye.Padding=new(2);
        eye.MinWidth=19;
        eye.Focusable=false;
        var face=Across("19,*,22",toggle,line,eye);
        face.Margin=new(5,0);
        // Only the container needs the inherited context. Avoid notifying
        // every leaf in the template as the viewport scrolls.
        var body=new Border{DataContext=null,Child=face,BorderThickness=new(3,0,0,0),CornerRadius=new(4)};
        bool? previous=null;
        bool? wasSelected=null;
        DragDrop.SetAllowDrop(body,true);
        void Target(DragEventArgs e,bool accept)
        {
            e.Handled=true;
            e.DragEffects=DragDropEffects.None;
            if (session.State.Playing || References.Read(e,session) is not {Kind:RefKind.Object} source ||
                source.Id==item.Id || rows?.Items.IndexOf(item)!=item.Row) return;
            var targets=session.Selection.Contains(source.Id) ? session.Selection.ToArray() : [source.Id];
            if (targets.Contains(item.Id)) return;
            e.DragEffects=DragDropEffects.Link;
            body.BorderBrush=Fore;
            if (accept) session.Parent(session.Tools.Status().Revision,targets,item.Id,!e.KeyModifiers.HasFlag(KeyModifiers.Shift));
        }
        DragDrop.AddDragOverHandler(body,(_,e)=>session.Try(()=>Target(e,false)));
        DragDrop.AddDragLeaveHandler(body,(_,_)=>Update());
        DragDrop.AddDropHandler(body,(_,e)=>{session.Try(()=>Target(e,true));Update();});
        void SyncEye()
        {
            bool hidden=session.Hidden(item.Id);
            eye.IsVisible=!session.State.Playing;
            eye.Opacity=body.IsPointerOver || hidden ? 1 : .22;
            if (previous==hidden) return;
            previous=hidden;
            visibility.Show(hidden ? "hidden" : "eye");
            eye.Hint(!hidden ? "Hide this branch in Scene   H" : session.HiddenRoot(item.Id) ?
                "Show this branch in Scene   H" : "Hidden by a parent · show all with Shift+H");
            icon.Opacity=label.Opacity=hidden ? .48 : 1;
        }
        void Update()
        {
            SyncEye();
            bool active=selected.Contains(item.Id);
            body.BorderBrush=active ? session.Selection.LastOrDefault()==item.Id ? Fore : Dim : Brushes.Transparent;
            if (active==wasSelected) return;
            wasSelected=active;
            body.Background=active ? Active : body.IsPointerOver ? Group : Brushes.Transparent;
            label.Foreground=active ? Fore : Muted;
            label.FontWeight=active ? FontWeight.SemiBold : FontWeight.Normal;
        }
        void Bind(TreeRow row)
        {
            item=row;
            line.Tag=row;
            label.Text=item.Label;
            var node=session.Tree.Objects.TryGetValue(item.Id,out var found) ? found : default;
            var source=session.Placements.Origin(node.Id);
            icon.Show(source?.Root==node.Id ? "layers" : node.Camera ? "camera" : node.Light ? "light" :
                node.Mesh ? "cube" : node.Scripts ? "script" : "folder");
            toggle.IsVisible=item.Arrow.Length>0;
            arrow.Show(collapsed.Contains(item.Id) ? "right" : "down");
            body.Margin=item.Indent;
            body.Hint(source==null ? item.Tip : item.Tip+"\nPrefab · "+source.Asset+"   ·   Ctrl+P");
            Update();
        }
        container.DataContextChanged+=(_,_)=>{if (container.DataContext is TreeRow row) Bind(row);};
        void Hover() {wasSelected=null;Update();}
        body.PointerEntered+=(_,_)=>Hover();
        body.PointerExited+=(_,_)=>Hover();
        body.AttachedToVisualTree+=(_,_)=>{RefreshRows+=Update;++Attached;Update();};
        body.DetachedFromVisualTree+=(_,_)=>{RefreshRows-=Update;--Attached;};
        body.Height=HierarchyPanel.RowHeight;
        Bind(container.DataContext as TreeRow ?? item);
        return body;
    }
    private void Reset()
    {
        collapsed.Clear();
        anchor=0;
        Search.Text="";
        rows=null;
    }
    private void RefreshVisible()=>RefreshRows?.Invoke();
    internal void Choose(int row,KeyModifiers modifiers)
    {
        if (rows==null || !rows.Uses(session.Tree) || (uint)row>=rows.Items.Count)
            throw new InvalidOperationException("The Hierarchy changed. Choose a current row.");
        var id=rows.Items[row].Id;
        if (session.State.Playing) {session.Select(id);return;}
        bool add=modifiers.HasFlag(KeyModifiers.Control);
        int start=rows.Find(anchor);
        if (modifiers.HasFlag(KeyModifiers.Shift) && start>=0)
        {
            int length=Math.Abs(start-row)+1;
            if (length>4096) throw new InvalidOperationException("Select at most 4,096 objects at once.");
            int direction=row<start ? -1 : 1;
            var ids=Enumerable.Range(0,length).Select(i=>rows.Items[start+direction*i].Id);
            extending=true;
            try {session.SelectMany(ids,add);}
            finally {extending=false;}
        }
        else
        {
            anchor=id;
            session.Select(id,add);
        }
    }
    private void Toggle(ulong id)
    {
        if (!collapsed.Add(id)) collapsed.Remove(id);
        Filter();
    }
    private void OnKey(object? sender,KeyEventArgs e)
    {
        if (List.ItemCount==0) return;
        // A click on a row's drag source focuses the list, which can leave
        // the keyboard outside any ListBoxItem. Resolve navigation against
        // the current index in both cases, even after its cell was recycled.
        if (e.Key is Key.Up or Key.Down or Key.PageUp or Key.PageDown or Key.Home or Key.End &&
            (e.KeyModifiers==KeyModifiers.None || e.KeyModifiers.HasFlag(KeyModifiers.Shift)))
        {
            int page=Math.Max(1,(int)((List.Scroll?.Viewport.Height ?? List.Bounds.Height)/HierarchyPanel.RowHeight)-1);
            int pos=List.SelectedIndex;
            int next=Math.Clamp(e.Key switch
            {
                Key.Home=>0,
                Key.End=>List.ItemCount-1,
                Key.PageUp=>pos-page,
                Key.PageDown=>pos+page,
                Key.Up=>pos-1,
                _=>pos+1
            },0,List.ItemCount-1);
            session.Try(()=>
            {
                Choose(next,e.KeyModifiers);
                List.ScrollIntoView(next);
            });
            e.Handled=true;
            return;
        }
        if (List.SelectedItem is not TreeRow item) return;
        if (!session.State.Playing && e.Key==Key.A && e.KeyModifiers.HasFlag(KeyModifiers.Control))
        {
            e.Handled=true;
            session.Try(()=>session.SelectMany(rows!.Items.Select(x=>x.Id)));
            return;
        }
        if ((Search.Text?.Length ?? 0)!=0) return;
        if (e.Key==Key.Right)
        {
            if (collapsed.Contains(item.Id)) Toggle(item.Id);
            else if (session.Tree.HasChildren(item.Id)) List.SelectedIndex++;
            e.Handled=true;
        }
        if (e.Key==Key.Left)
        {
            if (!collapsed.Contains(item.Id) && session.Tree.HasChildren(item.Id)) Toggle(item.Id);
            else if (session.Tree.Objects.TryGetValue(item.Id,out var node) && node.Parent!=0)
                session.Try(()=>session.Select(node.Parent));
            e.Handled=true;
        }
    }

    private async void Filter()
    {
        search?.Cancel();
        search=null;
        var query=Search.Text?.Trim() ?? "";
        var tree=session.Tree;
        outline=tree.Version.Outline;
        VisibleRanks? results=null;
        string? kind=null;
        if (query.StartsWith("t:",StringComparison.OrdinalIgnoreCase))
        {
            var words=query.Split(' ',2,StringSplitOptions.RemoveEmptyEntries);
            kind=words[0][2..].ToLowerInvariant();
            query=words.Length==1 ? "" : words[1].Trim();
        }
        if (query.Length!=0 && !Hierarchy.IsExact(query,out _) && tree.Objects.Count>4000)
        {
            search=new(tree,query);
            var active=search;
            results=await Task.Run(active.Run);
            if (search!=active || results==null || session.Closed || tree!=session.Tree || tree.Version.Outline!=outline) return;
            search=null;
        }
        if (kind!=null)
        {
            var filtered=new VisibleRanks(tree.Objects.Count);
            bool exact=Hierarchy.IsExact(query,out ulong exactId);
            for (int i=0;i<tree.Objects.Count;i++)
            {
                if (results!=null && results.IndexOf(i)<0) continue;
                var node=tree.At(tree.Order(i).Slot);
                if (exact ? exactId!=node.Id : results==null && !node.Label.Contains(query,StringComparison.OrdinalIgnoreCase)) continue;
                if (kind switch {"mesh"=>node.Mesh,"light"=>node.Light,"camera"=>node.Camera,"script"=>node.Scripts,
                    "body"=>node.Body,"empty"=>!node.Mesh && !node.Light && !node.Camera && !node.Scripts && !node.Body,
                    _=>false}) filtered.Include(i);
            }
            results=filtered.Complete();
            query="t:"+kind;
        }
        syncing=true;
        try
        {
            rows=new(tree,collapsed,query,rows?.Items,results);
            matches.IsVisible=query.Length>0;
            matches.Text=rows.Items.Count==0 ? "No objects found" : $"{rows.Items.Count:N0} of {tree.Objects.Count:N0} objects";
            List.ItemsSource=rows.Items;
            // A fresh result list may still report the extent of the old
            // (even single-row) search. Scrolling to a distant selected
            // record then forces realization through every preceding row.
            if (List.Scroll is { } scroll) scroll.Offset=default;
            Sync(false);
            if (query.Length==0 && List.SelectedIndex>0)
            {
                List.UpdateLayout();
                List.ScrollIntoView(List.SelectedIndex);
            }
        }
        finally {syncing=false;}
    }
    private void Sync(bool reveal=true)
    {
        selected.Clear();
        selected.UnionWith(session.Selection);
        if (!extending && selected.Count==1) anchor=session.Selection[0];
        RefreshVisible();
        int position=rows?.Find(session.Selection.LastOrDefault()) ?? -1;
        if (List.SelectedIndex==position) return;
        List.SelectedIndex=position;
        if (reveal && position>=0) List.ScrollIntoView(position);
    }
    private void Refresh()
    {
        var tree=session.Tree;
        if (rows==null || !rows.Uses(tree) || outline!=tree.Version.Outline) {Filter();return;}
        syncing=true;
        try {Sync();} finally {syncing=false;}
    }
    public void Dispose()
    {
        search?.Cancel();
        session.Changed-=Refresh;
        session.SceneReplaced-=Reset;
        session.VisibilityChanged-=RefreshVisible;
    }
}
