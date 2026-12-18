using Avalonia.Controls.Templates;
using Avalonia.Interactivity;

namespace Cosmic.Studio;
internal sealed record DisplayPreferences(bool HighContrast=false,double TextScale=1,double Navigation=1,bool QuietPlay=true);

internal sealed class PreferencesPane
{
    private readonly StudioWindow host;
    private readonly Session s;
    private CommandProfiles Actions=>host.Actions;
    private readonly TextBox query=Entry(hint:"Find a command or package…");
    private readonly ListBox commands=new(){Background=Inset};
    private readonly ListBox order=new(){Background=Inset,Height=136};
    private readonly ComboBox profiles=new(){MinWidth=130};
    private readonly ComboBox menus=new(){MinWidth=140};
    private readonly ComboBox target=new(){MinWidth=122};
    private readonly TextBox keys=Entry(hint:"Ctrl+Alt+L, F8");
    private readonly TextBox section=Entry(hint:"Optional submenu");
    private readonly TextBlock owner=Label("",13,Muted),description=Label("",14,Fore,true);
    private readonly TextBlock feedback=Label("",13,Warn);
    private readonly StackPanel options=Column();
    private readonly StackPanel display=Column();
    private Command? Selected=>commands.SelectedItem as Command;
    private string? Menu=>menus.SelectedItem as string;
    private string? Panel=>target.SelectedItem as string;
    private string? selectedKey,sourcePanel;
    private bool syncing,initialized;
    private string PathName=>Path.Combine(s.Profile.Root,"Appearance.json");
    internal DisplayPreferences Values {get;private set;}
    internal readonly Control Root;
    private Window Window=>TopLevel.GetTopLevel(Root) as Window ?? host;
    internal PreferencesPane(StudioWindow host)
    {
        this.host=host;
        s=host.Session;
        Values=StudioProfile.Recover(PathName,()=>new DisplayPreferences(),Validate,m=>s.Report(m,true),out _);
        Theme.Apply(Values);
        var header=Row(ActionButton("Commands",()=>Switch(true)),ActionButton("Appearance & input",()=>Switch(false)));
        header.Margin=new(10,4);
        Root=Down("42,*,Auto",Surface(header,Strip),new Grid{Children={options,display}},Surface(feedback,PanelBg,8));
        options.Orientation=Orientation.Vertical;
        display.IsVisible=false;
        feedback.TextWrapping=TextWrapping.Wrap;
        Root.AttachedToVisualTree+=(_,_)=>Edit(null,sourcePanel);
        Actions.Changed+=()=>{if (initialized && TopLevel.GetTopLevel(Root)!=null) Refresh();};
    }

    private static void Validate(DisplayPreferences settings)
    {
        if (settings.Navigation is <.2 or >5 || settings.TextScale is <.85 or >1.35)
            throw new InvalidDataException("Invalid preference value.");
    }
    private void Switch(bool editing)
    {
        options.IsVisible=editing;
        display.IsVisible=!editing;
    }
    private void Change(Action change)=>Run(()=>{change();return Task.CompletedTask;});
    private async void Run(Func<Task> action)
    {
        feedback.Text="";
        try {await action();}
        catch (Exception e) {feedback.Text=e.Message;s.Error(e);}
    }
    private static WrapPanel Wrap(params Control[] controls)
    {
        var row=new WrapPanel();
        foreach (var item in controls) {item.Margin=new(0,0,6,6);row.Children.Add(item);}
        return row;
    }
    private void Appearance()
    {
        var contrast=new CheckBox{Content="High contrast charcoal",IsChecked=Values.HighContrast};
        var quiet=new CheckBox{Content="Quiet notifications in Play",IsChecked=Values.QuietPlay};
        var scale=new Slider{Minimum=.85,Maximum=1.35,Value=Values.TextScale,TickFrequency=.05,IsSnapToTickEnabled=true};
        var speed=new Slider{Minimum=.2,Maximum=5,Value=Values.Navigation,TickFrequency=.1,IsSnapToTickEnabled=true};
        var scaleText=Label(Values.TextScale.ToString("P0"));
        var speedText=Label(Values.Navigation.ToString("F1")+"×");
        scale.ValueChanged+=(_,_)=>scaleText.Text=scale.Value.ToString("P0");
        speed.ValueChanged+=(_,_)=>speedText.Text=speed.Value.ToString("F1")+"×";
        void Set(DisplayPreferences next)
        {
            Validate(next);
            StudioProfile.Store(PathName,next);
            Values=next;
            Theme.Apply(next);
            contrast.IsChecked=next.HighContrast;quiet.IsChecked=next.QuietPlay;scale.Value=next.TextScale;speed.Value=next.Navigation;
            feedback.Text="Saved locally. Reopen Studio to rescale all labels and text fields.";
        }
        var body=Column(Label("Orbit Dark",17,Fore,true),contrast,quiet,
            Across("215,*,60",Label("Label and input size"),scale,scaleText),
            Across("215,*,60",Label("Scene navigation sensitivity"),speed,speedText),
            Wrap(ActionButton("Save",()=>Change(()=>Set(new(contrast.IsChecked==true,scale.Value,speed.Value,quiet.IsChecked==true)))),
                ActionButton("Restore defaults",()=>Change(()=>Set(new()))),
                ActionButton("Export appearance…",()=>Run(async ()=>
                {
                    if (await Pick(Window,"Appearance","*.appearance.json",true,"Orbit.appearance.json") is not { } path) return;
                    if (Path.Exists(path)) throw new IOException("Use a new filename.");
                    StudioProfile.Store(path,Values);
                })),
                ActionButton("Import…",()=>Run(async ()=>
                {
                    if (await Pick(Window,"Appearance","*.appearance.json") is not { } path) return;
                    Set(StudioProfile.Read<DisplayPreferences>(path) ?? throw new InvalidDataException("Empty settings."));
                }))));
        body.Spacing=12;
        body.Margin=new(18);
        display.Children.Add(Scroll(body));
    }
    private void Setup()
    {
        initialized=true;
        Appearance();
        commands.ItemTemplate=new FuncDataTemplate<Command>((c,_)=>c==null ? null :
            Surface(Column(Label(c.Title,13.5,Fore,true),Label(c.Owner+" · "+c.Scope,12,Muted)),Brushes.Transparent,4));
        commands.SelectionChanged+=(_,_)=>
        {
            if (syncing) return;
            selectedKey=Selected?.Key;
            UpdateSelection();
        };
        query.TextChanged+=(_,_)=>Search();
        profiles.SelectionChanged+=(_,_)=>{if (!syncing && profiles.SelectedItem is string name) Change(()=>Actions.Use(name));};
        menus.SelectionChanged+=(_,_)=>{if (!syncing) ShowOrder();};
        order.ItemTemplate=new FuncDataTemplate<CommandLink>((entry,_)=>entry==null ? null :
            Label((entry.Section==null ? "" : entry.Section+"  /  ")+(Actions.Resolve(entry.Key)?.Title ?? "Unavailable · "+entry.Key)));
        Button Act(string caption,Action run)=>ActionButton(caption,()=>Change(run));
        Button Async(string caption,Func<Task> run)=>ActionButton(caption,()=>Run(run));
        Command Choose()=>Selected ?? throw new InvalidOperationException("Choose a command.");
        var bind=Column(Label("Shortcut profile",14,Fore,true),Wrap(profiles,
            Async("Duplicate…",async ()=>
            {
                if (await Prompt(Window,"Duplicate shortcuts","Profile name","Custom") is { } name) Actions.Duplicate(name);
            }),
            Async("Reset profile…",async ()=>
            {
                if (await Ask(Window,"Reset shortcuts","Restore all default bindings in this profile?","Cancel","Reset")==2) Actions.Reset();
            }),
            Async("Export…",async ()=>
            {
                if (await Pick(Window,"Shortcut profile","*.keys.json",true,"Studio.keys.json") is { } path) Actions.Export(path);
            }),
            Async("Import…",async ()=>
            {
                if (await Pick(Window,"Shortcut profile","*.keys.json") is { } path &&
                    await Prompt(Window,"Import shortcuts","Profile name","Imported") is { } name) Actions.Import(path,name);
            })),
            description,owner,keys);
        keys.AddHandler(InputElement.KeyDownEvent,(_,e)=>
        {
            if (e.Key is Key.Tab or Key.Escape or Key.Back or Key.Delete or Key.Enter or Key.LeftCtrl or Key.RightCtrl or
                Key.LeftAlt or Key.RightAlt or Key.LeftShift or Key.RightShift || e.KeyModifiers==KeyModifiers.None && e.Key<Key.F1) return;
            e.Handled=true;
            var value=new KeyGesture(e.Key,e.KeyModifiers).ToString();
            keys.Text=value;
            var assigned=Actions.Lookup(e.Key,e.KeyModifiers,Selected?.Scope ?? "Global");
            feedback.Text=assigned==null ? "Available" : value+" · "+assigned.Title+" · "+assigned.Scope;
        },RoutingStrategies.Tunnel);
        bind.Children.Add(Wrap(Act("Apply keys",()=>Actions.Assign(Choose(),
            (keys.Text ?? "").Split(',',StringSplitOptions.TrimEntries|StringSplitOptions.RemoveEmptyEntries))),
            Act("Add key",()=>Actions.Assign(Choose(),Actions.Gestures(Choose()).Select(x=>x.ToString()).Append(keys.Text ?? "").ToArray())),
            Act("Unbind",()=>Actions.Assign(Choose())),Act("Default",()=>Actions.Assign(Choose(),null))));
        bind.Children.AddRange([Label("Toolbar",14,Fore,true),
            Wrap(target,Act("Pin left",()=>Actions.Pin(Choose(),Panel,false)),Act("Pin right",()=>Actions.Pin(Choose(),Panel,true)),
                Act("Unpin",()=>Actions.Customize(p=>{p.Left.RemoveAll(x=>x.Key==Choose().Key);p.Right.RemoveAll(x=>x.Key==Choose().Key);})))]);
        var groups=Column(Label("Personal menus",14,Fore,true),Wrap(menus,
            Async("Create…",async ()=>
            {
                if (await Prompt(Window,"New personal menu","Menu name","My tools") is not { } name) return;
                Actions.Customize(p=>p.Menus.Add(name,[]));menus.SelectedItem=name;
            }),
            Async("Rename…",async ()=>
            {
                if (Menu is not { } old || await Prompt(Window,"Rename personal menu","Menu name",old) is not { } name || name==old) return;
                Actions.Customize(p=>{p.Menus.Add(name,p.Menus[old]);p.Menus.Remove(old);});menus.SelectedItem=name;
            }),
            Async("Remove…",async ()=>
            {
                if (Menu is { } old && await Ask(Window,"Remove menu","Commands and bindings will remain available.","Cancel","Remove")==2)
                    Actions.Customize(p=>p.Menus.Remove(old));
            })),
            Across("*,Auto",section,Act("Add command",()=>
            {
                var command=Choose();
                if (Menu==null) throw new InvalidOperationException("Create a personal menu first.");
                var link=new CommandLink(command.Key,command.IsView ? Panel : null,string.IsNullOrWhiteSpace(section.Text) ? null : section.Text.Trim());
                Actions.Customize(p=>{if (!p.Menus[Menu].Contains(link)) p.Menus[Menu].Add(link);});
            })),order,Wrap(Act("Move up",()=>Shift(-1)),Act("Move down",()=>Shift(1)),Act("Remove entry",()=>Shift(0))));
        bind.Spacing=9;groups.Spacing=8;
        var editor=Column(bind,groups);editor.Spacing=18;editor.Margin=new(15,10);
        var container=Across("0.36*,0.64*",Down("40,*",Surface(query,Inset,5),commands),Scroll(editor));
        options.Children.Add(container);
        Root.SizeChanged+=(_,e)=>container.Height=Math.Max(125,e.NewSize.Height-82);
    }
    private void Shift(int direction)
    {
        if (Menu is not { } menu || order.SelectedItem is not CommandLink entry) return;
        int index=order.SelectedIndex;
        Actions.Customize(p=>
        {
            var list=p.Menus[menu];
            list.RemoveAt(index);
            if (direction!=0) list.Insert(Math.Clamp(index+direction,0,list.Count),entry);
        });
        if (direction!=0) order.SelectedItem=entry;
    }
    private void ShowOrder()=>order.ItemsSource=Menu is { } name ? Actions.Items.Menus.GetValueOrDefault(name) : null;
    private void UpdateSelection()
    {
        if (Selected is not { } c) {description.Text=owner.Text=keys.Text="";return;}
        description.Text=c.Title;
        owner.Text=c.Owner+"   ·   "+c.Scope+(c.Protected ? "   ·   Protected" : "");
        keys.Text=string.Join(", ",Actions.Gestures(c).Select(k=>k.ToString()));
        keys.IsEnabled=!c.Protected;
        target.IsEnabled=c.IsView;
    }
    private void Search()
    {
        syncing=true;
        var list=Actions.Search(query.Text ?? "",sourcePanel,4096);
        commands.ItemsSource=list;
        commands.SelectedItem=list.FirstOrDefault(c=>c.Key==selectedKey) ?? list.FirstOrDefault();
        if (commands.SelectedIndex>=0) commands.ScrollIntoView(commands.SelectedIndex);
        syncing=false;
        UpdateSelection();
    }
    private void Refresh()
    {
        syncing=true;
        var menu=Menu;
        profiles.ItemsSource=Actions.Bindings.Profiles.Keys.ToArray();
        profiles.SelectedItem=Actions.Bindings.Active;
        var names=Actions.Items.Menus.Keys.ToArray();
        menus.ItemsSource=names;
        menus.SelectedItem=names.Contains(menu) ? menu : names.FirstOrDefault();
        var views=host.Dock.Panels.Where(x=>x.Owner is WorldView {Game:false} && host.Dock.Find(x.Id)!=null).Select(x=>x.Id).ToArray();
        target.ItemsSource=views;
        target.SelectedItem=views.Contains(sourcePanel) ? sourcePanel : views.FirstOrDefault();
        syncing=false;
        Search();
        ShowOrder();
    }
    internal void Edit(Command? c,string? from)
    {
        if (!initialized) Setup();
        sourcePanel=from;
        if (c!=null) {selectedKey=c.Key;query.Text="";Switch(true);}
        Refresh();
    }
}

internal static class Theme
{
    internal static void Apply(DisplayPreferences preferences)
    {
        ApplyColors(preferences.HighContrast);
        LabelScale=preferences.TextScale;
        NavigationSensitivity=preferences.Navigation;
    }
}
