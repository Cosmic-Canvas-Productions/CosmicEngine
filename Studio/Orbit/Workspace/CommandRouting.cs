using Avalonia.Controls.Templates;
using Avalonia.Controls.Primitives;
using Avalonia.Interactivity;
using Avalonia.VisualTree;

namespace Cosmic.Studio;
internal sealed partial class StudioWindow
{
    internal readonly CommandProfiles Actions;
    private readonly StackPanel leftPins=Row(),rightPins=Row();
    private readonly Dictionary<MenuItem,(CommandLink Link,Command? Command)> entries=[];
    private string? invokingPanel;
    private bool compact;
    private int personalLimit=-1,leftLimit=-1,rightLimit=-1;
    internal Window ActiveWindow()=>Dock.Windows.FirstOrDefault(x=>x.IsActive) ?? this;

    internal CommandTarget Origin(string? explicitPanel=null)
    {
        lock (Session.Tools.Commands)
        {
            var revision=Session.Project.State;
            return new(Session.Tools.Status().Revision,revision.Revision.Generation,revision.Playing,
                Session.Selection.ToArray(),explicitPanel ?? panelContext);
        }
    }
    private WorldView SceneFor(string? panel)
    {
        var views=Dock.Panels.Where(p=>p.Owner is WorldView {Game:false} && Dock.Find(p.Id)!=null).ToArray();
        if (views.FirstOrDefault(p=>p.Id==panel)?.Owner is WorldView view) return view;
        if (views.Length==1) return (WorldView)views[0].Owner!;
        throw new InvalidOperationException("Choose a Scene view as the command target.");
    }
    internal void Run(Invocation action)
    {
        var c=action.Definition;
        var target=action.Target;
        if (!ReferenceEquals(Actions.Resolve(c.Key),c))
            throw new InvalidOperationException("The selected command changed during review. Choose it again.");
        var state=Session.Project.State;
        if (state.Playing!=target.Playing || state.Revision.Generation!=target.Generation ||
            !Session.Selection.SequenceEqual(target.Objects) ||
            !state.Playing && Session.Tools.Status().Revision!=target.Revision)
            throw new InvalidOperationException("The target changed. Reopen this action for the new selection.");
        if (target.Panel is { } id && (c.IsView || c.Id.StartsWith("layout.",StringComparison.Ordinal)) &&
            Dock.Find(id)==null) throw new InvalidOperationException("The target tab closed.");
        if (!c.Enabled) throw new InvalidOperationException(c.Title+" · "+c.Reason);
        var previous=invokingPanel;
        var previousContext=panelContext;
        invokingPanel=target.Panel;
        if (target.Panel!=null) panelContext=target.Panel;
        try
        {
            c.Run();
            Actions.Used(c);
        }
        finally
        {
            invokingPanel=previous;
            if (panelContext==target.Panel) panelContext=previousContext;
        }
    }
    internal void Execute(Invocation action)=>Session.Try(()=>
    {
        if (action.Definition.IsView && CommandProfiles.Context(action.Target.Panel)!="Scene")
        {
            var candidates=Dock.Panels.Where(p=>p.Owner is WorldView {Game:false} && Dock.Find(p.Id)!=null).ToArray();
            if (candidates.Length>1)
            {
                new Picker<string>("Choose target",()=>candidates.Select(x=>new Choice<string>(x.Title,x.Id,x.Id)),
                    id=>Execute(action with {Target=action.Target with {Panel=id}})).Show(ActiveWindow());
                return;
            }
        }
        // Capture validation and synchronous document edits share the command gate.
        if (action.Definition.Group is "File" or "Window" or "Help" || action.Definition.Id is "palette" or "preferences")
            Run(action);
        else lock (Session.Tools.Commands) Run(action);
    });
    private void RegisterViewActions()
    {
        void SceneCommand(string id,string label,string key,Action<WorldView> run)
            =>Commands.Add(id,new(id,"Tools",label,()=>run(SceneFor(invokingPanel)),KeyGesture.Parse(key),
                ()=>Dock.Panels.Any(p=>p.Owner is WorldView {Game:false} && Dock.Find(p.Id)!=null),Scope:"Scene",
                Help:"Open a Scene view to use this action."));
        SceneCommand("scene.frame","Frame selection","F",view=>view.FrameSelected());
        SceneCommand("scene.home","Reset Scene camera","Home",view=>view.SetCamera(null));
        SceneCommand("scene.snap","Toggle snapping","G",view=>view.ToggleSnap());
        SceneCommand("scene.grid","Toggle grid","Shift+G",view=>view.Configure(view.Settings with {Grid=!view.Settings.Grid}));
        SceneCommand("scene.orthographic","Switch projection","O",view=>view.Projection(!view.Settings.Parallel));
        SceneCommand("scene.isolate","Isolate selection","I",view=>view.Isolate());
        SceneCommand("scene.bookmark","Bookmark Scene camera","Ctrl+Alt+B",view=>view.Bookmark());
        SceneCommand("scene.recall","Recall Scene camera","Alt+B",view=>view.Recall());
        SceneCommand("scene.preview","Preview selected camera","Shift+C",view=>view.PreviewCamera());
        foreach (var (tool,key) in new[]{(Tool.Select,"Q"),(Tool.Move,"W"),(Tool.Rotate,"E"),(Tool.Scale,"R")})
            SceneCommand("scene."+tool,tool+" tool",key,view=>view.ChooseTool(tool));
    }
    private MenuItem ActionItem(CommandLink link,CommandTarget? target=null,bool track=false)
    {
        var c=Actions.Resolve(link.Key);
        var item=new MenuItem{Header=c?.Title ?? "Unavailable · "+link.Key.Split('|').Last(),
            InputGesture=c!=null ? Actions.Gestures(c).FirstOrDefault() : null,IsEnabled=c?.Enabled==true};
        if (target!=null) item.Tag=target;
        if (c!=null)
        {
            item.Click+=(_,_)=>Execute(new(c,((item.Tag as CommandTarget) ?? Origin()) with
                { Panel=link.Panel ?? (item.Tag as CommandTarget)?.Panel ?? panelContext }));
            if (track) entries.Add(item,(link,c));
            item.Hint(c.Enabled ? c.Owner+" · "+c.Title : c.Reason);
        }
        return item;
    }
    private void BuildMenus()
    {
        entries.Clear();
        menu.Items.Clear();
        MenuItem Heading(string name)
        {
            var heading=new MenuItem{Header=name,Padding=new(9,5)};
            heading.SubmenuOpened+=(_,_)=>RefreshMenu(heading);
            return heading;
        }
        var extra=Heading(compact ? "Menu" : "More");
        foreach (var group in CommandProfiles.Standard)
        {
            var heading=Heading(group);
            void Fill(MenuItem owner,IEnumerable<Command> commands)
            {
                foreach (var c in commands) owner.Items.Add(ActionItem(new(c.Key),track:true));
            }
            var groupItems=Commands.Values.Where(c=>c.Group==group).ToArray();
            Fill(heading,groupItems.Where(c=>c.Owner=="Studio"));
            foreach (var package in groupItems.Where(c=>c.Owner!="Studio").GroupBy(c=>c.Owner).OrderBy(g=>g.Key))
            {
                var submenu=Heading(package.Key);
                Fill(submenu,package.OrderBy(c=>c.Key));
                heading.Items.Add(submenu);
            }
            if (compact) extra.Items.Add(heading);
            else menu.Items.Add(heading);
        }
        int count=0;
        foreach (var (title,links) in Actions.Items.Menus)
        {
            var heading=Heading(title);
            heading.MaxWidth=123;
            heading.Hint(title);
            foreach (var part in links.GroupBy(x=>x.Section))
            {
                var parent=part.Key==null ? heading : Heading(part.Key);
                foreach (var link in part) parent.Items.Add(ActionItem(link,track:true));
                if (parent!=heading) heading.Items.Add(parent);
            }
            if (heading.Items.Count==0) heading.Items.Add(new MenuItem{Header="Add commands in Preferences",IsEnabled=false});
            if (compact || count++>=personalLimit) extra.Items.Add(heading);
            else menu.Items.Add(heading);
        }
        if (extra.Items.Count>0) menu.Items.Add(extra);
    }
    private void RefreshMenu(MenuItem parent)
    {
        var origin=Origin();
        foreach (var item in parent.Items.OfType<MenuItem>())
        {
            if (!entries.TryGetValue(item,out var data) || data.Command is not { } c) continue;
            item.Tag=origin;
            item.IsEnabled=c.Enabled && (data.Link.Panel==null || Dock.Find(data.Link.Panel)!=null);
            item.Hint(item.IsEnabled ? c.Owner+" · "+c.Title : c.Reason);
        }
    }

    internal ContextMenu SelectionMenu(string panel,bool selected)
    {
        var popup=new ContextMenu();
        var origin=Origin(panel);
        if (selected) popup.Items.Add(new MenuItem{Header=origin.Objects.Length+" selected",IsEnabled=false});
        foreach (var c in Commands.Values)
        {
            if (c.Id=="empty" || selected && c.Id is "duplicate" or "child" or "delete" or "group" or "parent" or "unparent" or "prefabs" ||
                c.IsView && CommandProfiles.Context(panel)=="Scene" ||
                selected && c.Owner!="Studio" && c.Group=="Tools")
                popup.Items.Add(ActionItem(new(c.Key),origin));
        }
        return popup;
    }
    internal void SelectionContext(Control control,string panel)
    {
        control.ContextRequested+=(sender,e)=>
        {
            if (e.Handled || e.Source is TextBox) return;
            bool selected=Session.Selection.Count>0;
            if (panel=="hierarchy" && e.Source is Visual visual)
            {
                var item=(visual as ListBoxItem ?? visual.FindAncestorOfType<ListBoxItem>())?.DataContext as TreeRow;
                if (item!=null && !Session.Selection.Contains(item.Id)) Session.Select(item.Id);
                selected=item!=null || !e.TryGetPosition(control,out _) && selected;
            }
            var menu=SelectionMenu(panel,selected);
            menu.Open(e.Source as Control ?? control);
            e.Handled=true;
        };
    }
    private void SizeCommands(double width,bool force=false)
    {
        bool collapse=width<1180;
        int budget=(int)Math.Max(0,width/2-82);
        int fixedPixels=collapse ? 110 : width>1440 ? 616 : 460;
        int headers=collapse ? 0 : Math.Max(0,(budget-fixedPixels)/123);
        if (headers>0 && Actions.Items.Menus.Count>headers && budget-fixedPixels-headers*123<58) --headers;
        int left=Math.Max(0,(budget-fixedPixels-Math.Min(headers,Actions.Items.Menus.Count)*123-
            (!collapse && headers<Actions.Items.Menus.Count ? 58 : 0))/108);
        int right=Math.Max(0,(budget-(width>1240 ? 456 : 215))/108);
        if (!force && leftLimit==left && rightLimit==right && personalLimit==headers && compact==collapse) return;
        (compact,personalLimit,leftLimit,rightLimit)=(collapse,headers,left,right);
        BuildMenus();
        void Fill(StackPanel row,List<CommandLink> pins,int available)
        {
            row.Children.Clear();
            foreach (var pin in pins.Take(available))
            {
                var c=Actions.Resolve(pin.Key);
                var caption=Label(c?.Title ?? "Unavailable",12.5);
                caption.MaxWidth=82;
                var button=ActionButton(caption,()=>
                {
                    if (c!=null) Execute(new(c,Origin(pin.Panel)));
                },c?.Title+"   "+(pin.Panel ?? c?.Owner));
                button.IsEnabled=c!=null && !c.Protected;
                var remove=new MenuItem {Header="Unpin"};
                remove.Click+=(_,_)=>Session.Try(()=>Actions.Customize(p=>(row==rightPins ? p.Right : p.Left).Remove(pin)));
                button.ContextMenu=new(){ItemsSource=new[]{remove}};
                row.Children.Add(button);
            }
            if (pins.Count<=available) return;
            var overflow=IconButton("more","More toolbar commands",()=>{});
            overflow.Click+=(_,_)=>
            {
                var popup=new ContextMenu();
                var target=Origin();
                foreach (var pin in pins.Skip(available)) popup.Items.Add(ActionItem(pin,target));
                popup.Open(overflow);
            };
            row.Children.Add(overflow);
        }
        Fill(leftPins,Actions.Items.Left,left);
        Fill(rightPins,Actions.Items.Right,right);
    }

    internal void Shortcuts(object? sender,KeyEventArgs e)
    {
        if (e.Handled) return;
        if (e.Key==Key.Escape && Dock.Dragging) {Dock.EndDrag();e.Handled=true;return;}
        string? target=Dock.ContextOf(e.Source as Visual) ?? panelContext;
        bool text=e.Source is TextBox or AvaloniaEdit.TextEditor || (e.Source as Visual)?.FindAncestorOfType<TextBox>()!=null ||
            (e.Source as Visual)?.FindAncestorOfType<AvaloniaEdit.TextEditor>()!=null;
        if (target=="scripts" && e.Key==Key.S && e.KeyModifiers==KeyModifiers.Control)
        {e.Handled=true;_=Session.TryAsync(()=>Scripts.Save(false));return;}
        if (target=="designer")
        {
            if (e.KeyModifiers==KeyModifiers.Control && (e.Key==Key.S || !text && e.Key is Key.Z or Key.Y))
            {
                e.Handled=true;
                if (e.Key==Key.S) Session.Try(Designer.Save);
                else Session.Try(()=>Designer.Undo(e.Key==Key.Y));
                return;
            }
            if (e.KeyModifiers==KeyModifiers.None && e.Key is Key.Delete or Key.Space or Key.F or Key.Insert or Key.Escape) return;
        }
        if (target=="timeline" && !text)
        {
            if (e.KeyModifiers==KeyModifiers.Control && e.Key is Key.Z or Key.Y or Key.S)
            {
                e.Handled=true;
                if (e.Key==Key.S) _=Session.TryAsync(Timeline.Publish);
                else Timeline.Undo(e.Key==Key.Y);
                return;
            }
            if (e.Key is Key.Delete or Key.Space or Key.F or Key.Insert) return;
        }
        if (target=="materials" && !text && e.KeyModifiers==KeyModifiers.Control && e.Key is Key.Z or Key.Y or Key.S)
        {
            e.Handled=true;
            if (e.Key==Key.S) _=Session.TryAsync(Materials.Publish);
            else Materials.Undo(e.Key==Key.Y);
            return;
        }
        if (target=="materials" && !text && e.KeyModifiers==KeyModifiers.None && e.Key is Key.Delete or Key.F) return;
        if (text && e.Key!=Key.F1 && (e.KeyModifiers==KeyModifiers.None || e.KeyModifiers==KeyModifiers.Shift ||
            e.Key is Key.Delete or Key.Back or Key.Z or Key.Y or Key.Return or Key.Escape or Key.C or Key.V or Key.X or Key.A)) return;
        if (e.Key==Key.Escape && Session.State.Playing) {e.Handled=true;Invoke("play");return;}
        var command=Actions.Lookup(e.Key,e.KeyModifiers,text ? "Global" : CommandProfiles.Context(target));
        if (command==null) return;
        e.Handled=true;
        Execute(new(command,Origin(target)));
    }
    private void Palette()
    {
        var owner=ActiveWindow();
        var focus=owner.FocusManager?.GetFocusedElement();
        var target=Origin();
        var popup=new CommandPalette(this,target);
        popup.Closed+=(_,_)=>{if (!popup.Accepted && focus is Control {IsEffectivelyVisible:true} control) control.Focus();};
        popup.Show(owner);
    }
}

internal sealed class CommandPalette : Window
{
    internal readonly TextBox Search=Entry(hint:"Find a command by name, package or ID…");
    internal readonly ListBox Results=new(){Background=PanelBg};
    internal bool Accepted {get;private set;}
    private readonly StudioWindow host;
    private readonly CommandTarget origin;
    internal CommandPalette(StudioWindow host,CommandTarget origin)
    {
        this.host=host;
        this.origin=origin;
        Title="Commands";
        Background=Inset;
        Width=630;Height=495;MinWidth=405;MinHeight=240;
        WindowStartupLocation=WindowStartupLocation.CenterOwner;
        ShowInTaskbar=false;
        var subtitle=Label("",13,Muted);
        string Last(Command c)=>c.Enabled ? c.Owner+"   ·   "+(c.IsView ? origin.Panel ?? "Choose a Scene" : c.Group) : c.Reason;
        Results.ItemTemplate=new FuncDataTemplate<Command>((c,_)=>c==null ? null :
            Surface(Across("*,Auto",Column(Label(c.Title,14,c.Enabled ? Fore : Muted,true),
                Label(Last(c),12,c.Enabled ? Muted : Warn)),Label(string.Join("   ",host.Actions.Gestures(c).Select(x=>x.ToString())),12.5)),
                Brushes.Transparent,5));
        void Filter()
        {
            Results.ItemsSource=host.Actions.Search(Search.Text ?? "",origin.Panel);
            Results.SelectedIndex=Results.ItemCount>0 ? 0 : -1;
        }
        Search.TextChanged+=(_,_)=>Filter();
        Results.SelectionChanged+=(_,_)=>subtitle.Text=Results.SelectedItem is Command c ? c.Id : "No results";
        Results.DoubleTapped+=(_,_)=>Accept();
        AddHandler(InputElement.KeyDownEvent,(_,e)=>
        {
            if (e.Key==Key.Escape) {e.Handled=true;Close();}
            if (e.Key==Key.Enter) {e.Handled=true;Accept();}
            if (e.Key is Key.Up or Key.Down && Results.ItemCount>0)
            {
                Results.SelectedIndex=Math.Clamp(Results.SelectedIndex+(e.Key==Key.Up ? -1 : 1),0,Results.ItemCount-1);
                Results.ScrollIntoView(Results.SelectedIndex);
                e.Handled=true;
            }
        },RoutingStrategies.Tunnel);
        void Action(Action<Command> run)
        {
            if (Results.SelectedItem is not Command command) return;
            Accepted=true;
            Close();
            host.Session.Try(()=>run(command));
        }
        var actions=Across("*,Auto,Auto",subtitle,ActionButton("Pin",()=>Action(c=>host.Actions.Pin(c,origin.Panel,true))),
            ActionButton("Bindings & menus…",()=>Action(c=>host.Customize(c,origin.Panel))));
        Search.Height=35;
        Content=Surface(Down("45,*,39",Search,Results,actions),Inset,12);
        Opened+=(_,_)=>Search.Focus();
        Filter();
    }
    internal void Accept()
    {
        if (Accepted || Results.SelectedItem is not Command c || !c.Enabled) return;
        Accepted=true;
        Close();
        host.Execute(new(c,origin));
    }
}
