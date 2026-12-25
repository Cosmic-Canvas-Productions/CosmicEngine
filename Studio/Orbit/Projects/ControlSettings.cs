using System.Globalization;
using Avalonia.Input;
using Avalonia.Interactivity;

namespace Cosmic.Studio;

internal sealed class ControlSettings : IDisposable
{
    private readonly StudioWindow host;
    private readonly Session s;
    private readonly TextBlock source=Label("",13,Muted),devices=Label("",13,Muted),analog=Label("",13,Muted);
    private readonly StackPanel rows=Column();
    private readonly Button add,open,launch,defaults,sticks,save,previous,next;
    private readonly TextBlock page=Label("",12,Muted);
    private readonly DispatcherTimer timer=new(){Interval=TimeSpan.FromMilliseconds(300)};
    private GameActions? displayed;
    private bool busy,editable,closed;
    private const int PageSize=20;
    private int first;
    internal readonly TextBox Filter=Entry(hint:"Find an action or control");
    internal readonly Control Root;
    internal RebindWindow? Editor {get;private set;}
    internal string Devices=>devices.Text ?? "";
    private Window Owner=>TopLevel.GetTopLevel(Root) as Window ?? host;
    internal ControlSettings(StudioWindow host,Func<Task> newAction)
    {
        this.host=host;
        s=host.Session;
        Button Act(string title,Func<Task> job)=>ActionButton(title,()=>_=s.TryAsync(job));
        add=Act("Add action…",newAction);
        open=Act("Load controls…",Load);
        launch=ActionButton("Restore launch settings",()=>s.Try(()=>s.UpdateControls(s.Tools.Controls,s.LaunchControls)));
        defaults=ActionButton("Use project defaults",()=>s.Try(()=>s.UpdateControls(s.Tools.Controls,ControlOverrides.Open(null))));
        save=Act("Save controls…",Save);
        sticks=Act("Gamepad settings…",EditDevices);
        previous=ActionButton("Previous",()=>{first=Math.Max(0,first-PageSize);Render();});
        next=ActionButton("Next",()=>{first+=PageSize;Render();});
        var commands=new WrapPanel();
        foreach (var item in new[]{open,save,launch,defaults,sticks,add})
        {
            item.Margin=new(0,0,6,6);
            commands.Children.Add(item);
        }
        source.TextWrapping=devices.TextWrapping=analog.TextWrapping=TextWrapping.Wrap;
        var body=Column(Label("Game input",16,Fore,true),source,commands,analog,devices,
            Across("*,Auto,Auto,Auto",Filter,page,previous,next),rows);
        body.Spacing=8;
        Root=Surface(body,PanelBg,14,5);
        Filter.TextChanged+=(_,_)=>{first=0;Render();};
        timer.Tick+=(_,_)=>{if (Root.IsEffectivelyVisible) Refresh(busy);};
        Root.AttachedToVisualTree+=(_,_)=>{if (!closed) timer.Start();};
        Root.DetachedFromVisualTree+=(_,_)=>timer.Stop();
    }
    private static string Layer(BindingOrigin layer)=>layer switch
    {
        BindingOrigin.BuiltIn=>"Built-in",BindingOrigin.Script=>"Gameplay C#",
        BindingOrigin.File=>"Controls file",BindingOrigin.Studio=>"Studio session",_=>"Running game"
    };
    internal void Refresh(bool working)
    {
        if (closed) return;
        busy=working;
        var active=s.Player.Stream.Controls();
        bool edit=!busy && s.Ready && !s.Compiling && !s.State.Playing && s.Activation.IsCompleted;
        open.IsEnabled=launch.IsEnabled=defaults.IsEnabled=sticks.IsEnabled=edit;
        add.IsEnabled=edit && s.Game!=null && !host.Extensions.Safe;
        save.IsEnabled=!busy && s.Ready && !s.Debugger.Replaying;
        if (displayed!=active || editable!=edit)
        {
            displayed=active;
            editable=edit;
            var file=s.InputControls.FileName;
            source.Text=(file==null ? "Project controls" : "Controls file · "+file)+
                "\nRebinding affects this session. Save a new file to use with --bindings in Studio or Player.";
            analog.Text=FormattableString.Invariant($"Dead zone {active.Analog.DeadZone:G4} · {Layer(active.DeadZoneSource)}     Left stick movement {(active.Analog.InjectLeftStick ? "on" : "off")} · {Layer(active.LeftStickSource)}")+
                "\nPlayer order "+string.Join(" → ",active.GamepadOrder)+" · "+Layer(active.OrderSource);
            Render();
        }
        var connections=s.Player.Stream.Connections();
        var note=s.Debugger.Replaying ? "Replay uses recorded input. Physical devices are ignored." :
            connections.Length>0 ? (s.Controllers?.Polling==true ? "Connected" : "Last sampled")+" · "+
                string.Join(", ",connections.Select(c=>$"Gamepad {c.Connection} → player {c.Player}")) :
            s.Controllers==null ? "Gamepads disabled · Enable controller input in Game." :
            s.Controllers.Polling ? "No connected gamepads." : "Focus Game during Play to sample devices.";
        if (devices.Text!=note) devices.Text=note;
    }
    private void Render()
    {
        if (displayed is not {} active) return;
        var query=Filter.Text?.Trim() ?? "";
        var all=active.Movement.Concat(active.Buttons).Where(a=>a.Name.Contains(query,StringComparison.OrdinalIgnoreCase) ||
            a.Controls.Any(c=>c.Contains(query,StringComparison.OrdinalIgnoreCase))).ToArray();
        first=Math.Clamp(first,0,Math.Max(0,all.Length-1)/PageSize*PageSize);
        previous.IsVisible=next.IsVisible=all.Length>PageSize;
        previous.IsEnabled=first>0;
        next.IsEnabled=first+PageSize<all.Length;
        page.Text=all.Length==0 ? "No matches" : $"  {first+1}–{Math.Min(first+PageSize,all.Length)} of {all.Length}  ";
        rows.Children.Clear();
        foreach (var action in all.Skip(first).Take(PageSize))
        {
            var origin=active.Origin(action.Name);
            var declared=s.Project.Actions;
            var project=declared.Movement.Concat(declared.Buttons).SingleOrDefault(a=>a.Name==action.Name);
            var label=Label(action.Name,13,Fore,true).Hint($"Action {action.Id} · Project defaults\n"+
                (project==null ? "Updating" : string.Join("\n",project.Controls)));
            var text=Label(action.Controls.Count==0 ? "Unbound" : string.Join("    ",action.Controls),13,Muted);
            text.TextWrapping=TextWrapping.Wrap;
            var edit=ActionButton("Rebind…",()=>_=s.TryAsync(()=>Rebind(active,action)));
            edit.IsEnabled=editable;
            rows.Children.Add(Across("155,*,Auto",Column(label,Label(Layer(origin),11,Muted)),text,edit));
        }
    }
    internal async Task Rebind(GameActions original,ActionDefinition action)
    {
        if (Editor!=null || !editable || original!=s.Tools.Controls)
            throw new InvalidOperationException("Stop Play and select a current binding.");
        Editor=new(original,action);
        try
        {
            if (await Editor.ShowDialog<RebindResult?>(Owner) is {} changed)
                s.UpdateControls(original,s.InputControls.Bind(action.Name,changed.Controls));
        }
        finally { Editor=null; }
    }
    private async Task Load()
    {
        var current=s.Tools.Controls;
        if (await Pick(Owner,"Load controls for this session","*.json") is not {} path) return;
        var changes=ControlOverrides.Open(path);
        s.UpdateControls(current,changes);
    }
    private async Task Save()
    {
        var active=s.Player.Stream.Controls();
        if (await Pick(Owner,"Save effective controls to a new file","*.json",true,"Controls.json") is not {} path) return;
        if (s.Player.Stream.Controls()!=active) throw new InvalidOperationException("Controls changed while choosing a file. Review again.");
        ControlOverrides.SaveNew(active,path);
        s.Report("Saved effective controls · "+path);
    }
    private async Task EditDevices()
    {
        var current=s.Tools.Controls;
        var initial=FormattableString.Invariant($"{current.Analog.DeadZone:R} {current.Analog.InjectLeftStick} ")+string.Join(" ",current.GamepadOrder);
        var text=await Prompt(Owner,"Gamepad settings","Dead zone, move with left stick, player slot order",initial,"Use for session");
        if (text==null) return;
        var parts=text.Split((char[]?)null,StringSplitOptions.RemoveEmptyEntries);
        if (parts.Length<2 || !float.TryParse(parts[0],NumberStyles.Float,CultureInfo.InvariantCulture,out float deadZone) ||
            !bool.TryParse(parts[1],out bool move)) throw new ArgumentException("Enter a dead zone below 1, true or false, and unique slots 0 to 7.");
        var order=parts.Skip(2).Select(v=>int.Parse(v,CultureInfo.InvariantCulture)).ToArray();
        s.UpdateControls(current,s.InputControls.Devices(new(deadZone,move),order));
    }
    public void Dispose() {closed=true;timer.Stop();Editor?.Close();}
}

internal sealed record RebindResult(string[]? Controls);
internal sealed class RebindWindow : Window
{
    internal readonly TextBox Fields;
    internal readonly Button Capture,Apply;
    internal readonly TextBlock Message=Label("",13,Warn);
    internal RebindWindow(GameActions original,ActionDefinition action)
    {
        Title="Rebind "+action.Name;
        Width=530;
        Background=PanelBg;
        ShowInTaskbar=false;
        SizeToContent=SizeToContent.Height;
        WindowStartupLocation=WindowStartupLocation.CenterOwner;
        Fields=Entry(string.Join(" ",action.Controls),"Blank leaves this action unbound");
        var controls=new ComboBox{ItemsSource=GameActions.PhysicalControls,SelectedIndex=0,HorizontalAlignment=HorizontalAlignment.Stretch};
        void Append(string name)
        {
            Fields.Text=((Fields.Text ?? "").Trim()+" "+name).Trim();
        }
        bool capturing=false;
        Fields.TextChanged+=(_,_)=>{if (!capturing) Message.Text="";};
        Capture=ActionButton("Listen for key",()=>{capturing=true;Message.Text="Press a key to add it. Use Shift+Esc to cancel.";});
        Apply=ActionButton("Use for session",()=>
        {
            try
            {
                var entries=(Fields.Text ?? "").Split([' ',',','\t','\n','\r'],StringSplitOptions.RemoveEmptyEntries);
                _=original.Rebind(action.Name,entries);
                Close(new RebindResult(entries));
            }
            catch (ArgumentException error) {Message.Text=error.Message;}
        });
        var add=ActionButton("Add",()=>{if (controls.SelectedItem is string name) Append(name);});
        var reset=ActionButton("Remove session override",()=>Close(new RebindResult(null)));
        reset.IsEnabled=original.Origin(action.Name)==BindingOrigin.Studio;
        Message.TextWrapping=TextWrapping.Wrap;
        var body=Column(Label(action.Name,16,Fore,true),Label("Separate physical controls with spaces. Clear the list to unbind.",13,Muted),
            Fields,Across("*,Auto,Auto",controls,add,Capture),Message,Row(ActionButton("Cancel",Close),reset,Apply));
        body.Spacing=10;
        Content=Surface(body,PanelBg,16);
        AddHandler(KeyDownEvent,(_,e)=>
        {
            if (!capturing)
            {
                if (e.Key==Key.Escape) {e.Handled=true;Close();}
                return;
            }
            e.Handled=true;
            if (e.Key==Key.Escape && e.KeyModifiers.HasFlag(KeyModifiers.Shift))
            {
                capturing=false;
                Message.Text="";
                return;
            }
            var key=e.PhysicalKey==PhysicalKey.None ? e.Key : e.PhysicalKey.ToQwertyKey();
            var name=GameActions.Control((int)WorldView.Source(key));
            if (name==null) {Message.Text="Choose a supported key or use the control list.";return;}
            capturing=false;
            Append(name);
            Message.Text="Added "+name;
        },RoutingStrategies.Tunnel);
    }
}
