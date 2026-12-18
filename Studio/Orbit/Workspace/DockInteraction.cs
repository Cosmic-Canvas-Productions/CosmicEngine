using Avalonia.Interactivity;
using Avalonia.VisualTree;
using Cosmic.Editor.UI;
using Screen=Avalonia.Platform.Screen;

namespace Cosmic.Studio;

internal sealed partial class DockWorkspace
{
    private readonly Dictionary<DockNode,DockNode> zoom=[];
    private readonly Border preview=new()
    {
        Background=Brush("#395D91B4"),BorderBrush=Brush("#b5dfff"),BorderThickness=new(2),
        IsHitTestVisible=false,ZIndex=30
    };
    private sealed record DragOperation(string Id,DockNode Source,PixelPoint Start,IPointer Pointer,bool Group);
    private sealed record Destination(DockNode? Node,string Edge,int Index=-1);
    private DragOperation? drag;
    private Destination? pending;
    internal bool Dragging=>pending!=null;
    internal bool OffersDisplayRestore=>Layout.Floating.Any(g=>g.HomeX.HasValue);
    internal string? ContextOf(Visual? visual)
    {
        if (visual==null) return null;
        foreach (var group in Groups())
            if (group.Selected!=null && branches.TryGetValue(group,out var branch) &&
                (branch.Host==visual || branch.Host.IsVisualAncestorOf(visual))) return group.Selected;
        return null;
    }
    private DockNode RootOf(DockNode leaf)=>Layout.Floating.Select(g=>g.Root)
        .FirstOrDefault(n=>n==leaf || n.Leaves().Contains(leaf)) ?? Layout.Root;
    private DockNode Visible(DockNode root)=>zoom.TryGetValue(root,out var leaf) && root.Leaves().Contains(leaf) ? leaf : root;
    private void Reveal(DockNode leaf)
    {
        var root=RootOf(leaf);
        if (Visible(root)!=leaf) zoom.Remove(root);
    }
    internal void Maximize(string id)
    {
        var node=Find(id) ?? throw new InvalidOperationException("This panel is closed.");
        var root=RootOf(node);
        if (!zoom.Remove(root)) zoom[root]=node;
        node.Selected=id;
        Render();
    }
    internal void Restore(Layout layout,bool locked)
    {
        EndDrag();
        session.Player.Stream.Cancel();
        zoom.Clear();
        Layout=layout;
        Locked=locked;
        Render();
    }
    internal void Back(string id)
    {
        if (Locked) return;
        var target=Layout.Root.Leaves().OrderByDescending(g=>g.Tabs.Contains("scene"))
            .FirstOrDefault(n=>!n.Tabs.Contains(id));
        if (target!=null) Move([id],target,"center");
    }
    internal void Move(string[] ids,DockNode? target,string edge,PixelPoint? position=null,int index=-1)
    {
        if (Locked || ids.Length==0) return;
        if (ids.Any(id=>!panels.ContainsKey(id)) || ids.Distinct().Count()!=ids.Length)
            throw new InvalidOperationException("Unknown or duplicate panel.");
        if (edge is not ("float" or "center" or "left" or "right" or "top" or "bottom"))
            throw new InvalidOperationException("Unknown dock edge.");
        bool floating=edge=="float";
        if (!floating && (target==null || !Groups().Contains(target) && target!=Layout.Root &&
            !Layout.Floating.Any(g=>g.Root==target))) throw new InvalidOperationException("The drop target moved.");
        if (!floating && target!.Leaves().All(g=>g.Tabs.All(ids.Contains)) && target.Leaves().Any(g=>g.Tabs.Count!=0)) return;
        if (floating && Layout.Floating.Count>=12) throw new InvalidOperationException("Return a floating window before opening another.");
        var active=Find(ids[0])?.Selected;
        if (active==null || !ids.Contains(active)) active=ids[0];
        var window=Layout.Floating.FirstOrDefault(g=>g.Root==target);
        bool outer=target?.First!=null;
        if (index>0 && target!=null) index-=target.Tabs.Take(index).Count(ids.Contains);
        var previous=StudioProfile.Copy(Layout);
        zoom.Clear();
        try
        {
            foreach (var id in ids) Remove(id);
            var addition=DockNode.Group(ids);
            addition.Selected=active;
            if (floating)
            {
                Layout.Floating.Add(new(){Root=addition,X=position?.X,Y=position?.Y});
            }
            else
            {
                if (outer) target=window?.Root ?? Layout.Root;
                else if (target==null || !Groups().Contains(target)) target=Layout.Root.Leaves().First();
                if (edge=="center" || target.First==null && target.Tabs.Count==0)
                {
                    if (target.First!=null) target=target.Leaves().First();
                    target.Tabs.InsertRange(index<0 ? target.Tabs.Count : Math.Min(index,target.Tabs.Count),ids);
                    target.Selected=active;
                }
                else
                {
                    bool before=edge=="left" || edge=="top";
                    var split=DockNode.Split(before ? addition : target,before ? target : addition,.5,edge=="top" || edge=="bottom");
                    Layout.Root=Layout.Root.Replacing(target,split);
                    foreach (var group in Layout.Floating) group.Root=group.Root.Replacing(target,split);
                }
            }
            new SavedLayout(Layout,new()).Validate();
            Render();
        }
        catch {Restore(previous,Locked);throw;}
    }

    private void DragSource(Button tab,string id,DockNode group)
    {
        tab.Tag=id;
        tab.AddHandler(InputElement.PointerPressedEvent,(_,e)=>
        {
            if (!e.GetCurrentPoint(tab).Properties.IsLeftButtonPressed) return;
            e.Handled=true;
            if (e.ClickCount==2)
            {
                session.Try(()=>Maximize(id));
                return;
            }
            EndDrag();
            drag=new(id,group,tab.PointToScreen(e.GetPosition(tab)),e.Pointer,e.KeyModifiers.HasFlag(KeyModifiers.Control));
            e.Pointer.Capture(tab);
        },RoutingStrategies.Tunnel);
        tab.AddHandler(InputElement.PointerMovedEvent,(_,e)=>
        {
            if (Locked || drag is not { } held || e.Pointer!=held.Pointer) return;
            var point=tab.PointToScreen(e.GetPosition(tab));
            if (pending==null && Math.Abs(point.X-held.Start.X)+Math.Abs(point.Y-held.Start.Y)<8) return;
            pending=Locate(point);
            e.Handled=true;
        },RoutingStrategies.Tunnel);
        tab.AddHandler(InputElement.PointerReleasedEvent,(_,e)=>
        {
            if (drag is not { } held || held.Pointer!=e.Pointer) return;
            e.Handled=true;
            var point=tab.PointToScreen(e.GetPosition(tab));
            var drop=pending==null ? null : Locate(point);
            EndDrag();
            session.Try(()=>
            {
                if (Find(id)!=held.Source) throw new InvalidOperationException("This tab moved during the gesture.");
                if (drop==null) Show(id);
                else Move(held.Group ? group.Tabs.ToArray() : [id],drop.Node,drop.Edge,
                    new PixelPoint(point.X-64,point.Y-14),drop.Index);
            });
        },RoutingStrategies.Tunnel);
        tab.PointerCaptureLost+=(_,e)=>{if (drag?.Pointer==e.Pointer) EndDrag();};
    }
    internal void EndDrag()
    {
        var held=drag;
        drag=null;pending=null;
        if (preview.Parent is Grid grid) grid.Children.Remove(preview);
        held?.Pointer.Capture(null);
    }
    private Destination Locate(PixelPoint point)
    {
        if (preview.Parent is Grid parent) parent.Children.Remove(preview);
        foreach (var root in windows.Where(pair=>pair.Value.WindowState!=WindowState.Minimized)
                     .OrderByDescending(pair=>pair.Value.IsActive).Select(pair=>pair.Key.Root).Append(Layout.Root))
        {
            var visible=Visible(root);
            if (!branches.TryGetValue(visible,out var tree)) continue;
            Point local=tree.Host.PointToClient(point);
            if (!new Rect(tree.Host.Bounds.Size).Contains(local)) continue;
            string Edge(Point pos,Size size,double dx,double dy)
                =>pos.X<dx ? "left" : pos.X>size.Width-dx ? "right" : pos.Y<dy ? "top" :
                    pos.Y>size.Height-dy ? "bottom" : "center";
            Destination ShowDrop(DockNode node,Grid surface,string edge,int slot=-1)
            {
                var size=surface.Bounds.Size;
                preview.Margin=new Thickness(edge=="right" ? size.Width/2 : 0,edge=="bottom" ? size.Height/2 : 0,
                    edge=="left" ? size.Width/2 : 0,edge=="top" ? size.Height/2 : 0);
                surface.Children.Add(preview);
                return new(node,edge,slot);
            }
            string outer=Edge(local,tree.Host.Bounds.Size,12,10);
            if (outer!="center") return ShowDrop(visible,tree.Host,outer);
            foreach (var group in visible.Leaves())
            {
                var surface=branches[group].Host;
                var pos=surface.PointToClient(point);
                var size=surface.Bounds.Size;
                if (!new Rect(size).Contains(pos)) continue;
                if (pos.Y<=35)
                {
                    var tab=surface.GetVisualDescendants().OfType<Button>().FirstOrDefault(b=>
                        b.Tag is string id && group.Tabs.Contains(id) && new Rect(b.Bounds.Size).Contains(b.PointToClient(point)));
                    int index=tab==null ? group.Tabs.Count : group.Tabs.IndexOf((string)tab.Tag!)+
                        (tab.PointToClient(point).X>tab.Bounds.Width/2 ? 1 : 0);
                    return ShowDrop(group,surface,"center",index);
                }
                return ShowDrop(group,surface,Edge(pos,size,Math.Min(125,size.Width*.23),Math.Min(110,size.Height*.26)));
            }
        }
        return new(null,"float");
    }

    private void Place(FloatGroup group,Window window)
    {
        var primary=main.Screens.ScreenFromWindow(main) ?? main.Screens.Primary;
        if (primary==null) return;
        var at=new PixelPoint(group.X ?? primary.WorkingArea.X+65,group.Y ?? primary.WorkingArea.Y+75);
        var screen=main.Screens.All.FirstOrDefault(s=>s.WorkingArea.Contains(at) &&
            (group.Display==null || group.Display==s.DisplayName));
        if (screen==null)
        {
            group.HomeX??=group.X;
            group.HomeY??=group.Y;
            group.HomeDisplay??=group.Display;
            screen=primary;
            at=new(screen.WorkingArea.X+40,screen.WorkingArea.Y+55);
            session.Report("A display is unavailable. Recovered its tools here. Use Restore displays when it returns.");
        }
        var bounds=screen.WorkingArea;
        var scale=screen.Scaling;
        var width=Math.Clamp(group.Width,280,Math.Max(280,bounds.Width/scale-16));
        var height=Math.Clamp(group.Height,180,Math.Max(180,bounds.Height/scale-50));
        int left=Math.Clamp(at.X,bounds.X,Math.Max(bounds.X,bounds.Right-(int)(width*scale)));
        int top=Math.Clamp(at.Y,bounds.Y,Math.Max(bounds.Y,bounds.Bottom-(int)((height+36)*scale)));
        window.Width=group.Width=width;
        window.Height=group.Height=height;
        group.X=left;group.Y=top;
        group.Display=screen.DisplayName;
        window.Position=new(left,top);
    }
    internal void EnsureVisible()
    {
        main.ReleaseViews();
        foreach (var pane in Panels)
            if (pane.Owner is WorldView view) view.RecoverDisplay(main.Screens.All);
        foreach (var (group,window) in windows)
            if (!main.Screens.All.Any(screen=>screen.WorkingArea.Contains(window.Position) &&
                (group.Display==null || group.Display==screen.DisplayName))) Place(group,window);
    }
    internal void RestoreDisplays()
    {
        foreach (var (group,window) in windows)
        {
            if (group.HomeX is not int x || group.HomeY is not int y ||
                !main.Screens.All.Any(screen=>screen.WorkingArea.Contains(new PixelPoint(x,y)) &&
                    (group.HomeDisplay==null || screen.DisplayName==group.HomeDisplay))) continue;
            group.X=x;group.Y=y;group.Display=group.HomeDisplay;
            group.HomeX=group.HomeY=null;group.HomeDisplay=null;
            Place(group,window);
        }
        Changed?.Invoke();
    }
    internal void ToDisplay(string id,Screen display)
    {
        if (Locked) return;
        if (Layout.Root.Leaves().Any(n=>n.Tabs.Contains(id))) Float(id);
        var group=Layout.Floating.Single(g=>g.Root.Leaves().Any(n=>n.Tabs.Contains(id)));
        group.X=display.WorkingArea.X+32;group.Y=display.WorkingArea.Y+42;
        group.Display=display.DisplayName;
        group.HomeX=group.HomeY=null;group.HomeDisplay=null;
        Place(group,windows[group]);
        Changed?.Invoke();
    }
    private MenuItem Option(string title,Action action,bool enabled=true)
    {
        var item=new MenuItem{Header=title,IsEnabled=enabled};
        item.Click+=(_,_)=>session.Try(action);
        return item;
    }
    private void MoreTargets(ContextMenu menu,string id)
    {
        var move=new MenuItem {Header="Move to group",IsEnabled=!Locked};
        foreach (var node in Groups().Where(n=>!n.Tabs.Contains(id)))
        {
            var label=string.Join(" · ",node.Tabs.Select(name=>panels[name].Title));
            move.Items.Add(Option(label=="" ? "Main window" : label,()=>Move([id],node,"center")));
        }
        if (move.Items.Count>0) menu.Items.Add(move);
        var screens=new MenuItem {Header="Move to display",IsEnabled=!Locked};
        foreach (var display in main.Screens.All)
            screens.Items.Add(Option($"{display.DisplayName}   {display.Bounds.Width} × {display.Bounds.Height}   {display.Scaling:P0}",
                ()=>ToDisplay(id,display)));
        menu.Items.Add(screens);
    }
    private void InspectorOptions(ContextMenu menu,InspectorPane inspector)
    {
        var local=new MenuItem {Header="Inspector implementation"};
        var other=new MenuItem {Header="Open alongside",IsEnabled=!Locked};
        var defaults=new MenuItem {Header="Default for this checkout"};
        string LabelChoice(string? id,string? selected,string text)=>(selected==id ? "✓  " : "    ")+text;
        void Add(string? key,string title)
        {
            local.Items.Add(Option(LabelChoice(key,inspector.Provider,title),()=>inspector.ChooseProvider(key),!Locked));
            other.Items.Add(Option(title,()=>main.Workspaces.Add("inspector",inspector.Id,key)));
            defaults.Items.Add(Option(LabelChoice(key,main.Extensions.InspectorDefault,title),()=>main.Extensions.DefaultInspector(key)));
        }
        Add(null,"Follow default");
        Add("builtin","Component Stack");
        foreach (var entry in main.Extensions.Tools.Where(x=>x.Provider is IInspectorPanel or ICustomInspector).OrderBy(x=>x.Key))
            Add(entry.Key,entry.Title+" · "+entry.Origin);
        menu.Items.Add(local);menu.Items.Add(other);menu.Items.Add(defaults);
        foreach (var group in main.Extensions.Tools.GroupBy(ExtensionService.ScriptId).Where(g=>g.Key!=0))
        {
            var forScript=new MenuItem{Header="Component #"+group.Key};
            forScript.Items.Add(Option("Default",()=>main.Extensions.DefaultInspector(null,group.Key)));
            forScript.Items.Add(Option("Built in",()=>main.Extensions.DefaultInspector("builtin",group.Key)));
            foreach (var entry in group)
                forScript.Items.Add(Option(entry.Title+" · "+entry.Origin,()=>main.Extensions.DefaultInspector(entry.Key,group.Key)));
            menu.Items.Add(forScript);
        }
    }
}
