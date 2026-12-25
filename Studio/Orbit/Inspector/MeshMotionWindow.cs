using ModelContextProtocol;
using System.Globalization;
using System.Numerics;
using Avalonia.Automation;

namespace Cosmic.Studio;

internal sealed partial class InspectorPane
{
    private void MotionSection()
    {
        Section("Wind and cloth","move",body=>
        {
            var title=Label("");
            void Bind() => title.Text=s.Project.ReadMeshMotion(s.Project.State.Revision,Target)?.Kind.ToString() ?? "Rigid";
            Bind();
            current.Rebind.Add(Bind);
            var edit=ActionButton("Configure…",()=>_=s.TryAsync(async ()=>
            {
                if (TopLevel.GetTopLevel(body) is not Window parent) return;
                ulong id=Target;
                var expected=stamp;
                var state=s.Project.State;
                if (s.Tools.Status().Revision!=expected || state.Playing)
                    throw new InvalidOperationException("The selected object changed. Select it again in Edit mode.");
                var dialog=new MeshMotionWindow(s.Project.ReadMeshMotion(state.Revision,id),value=>
                {
                    if (Target!=id || stamp!=expected) throw new InvalidOperationException("Selection changed. Reopen the settings.");
                    s.Edit((tools,_)=>tools.Change(expected,revision=>s.Project.SetMeshMotion(revision,id,value)));
                });
                await dialog.ShowDialog(parent);
            }));
            edit.IsEnabled=s.Project.HasLibrary;
            edit.Hint(edit.IsEnabled ? "Set motion for this placement. Press Play to simulate." :
                "Make an editable copy of this catalog project to configure mesh motion.");
            Line(body,"Motion",Across("*,Auto",title,edit));
        });
    }
}

// One revision and one undo operation, including all pins and contacts.
internal sealed class MeshMotionWindow : Window
{
    internal readonly ComboBox Mode=new() {ItemsSource=new[] {"Rigid","Wind","Cloth"},HorizontalAlignment=HorizontalAlignment.Stretch};
    internal readonly VectorEntry Axis,Wind,Gravity;
    internal readonly TextBox Pins;
    internal readonly TextBlock Message=Label("",13,ErrorBrush);
    internal readonly Button Confirm;
    internal readonly CheckBox Weather=new() {Content="Add the scene wind in world X and Z"};
    internal readonly CheckBox Weld=new() {Content="Join matching positions across UV and material seams"};
    private readonly Dictionary<string,TextBox> numbers=[];
    private readonly StackPanel surfaces=Column();
    private readonly List<Func<FabricContact>> contacts=[];
    private readonly Action<MeshMotion?> commit;
    private readonly MeshMotion original;

    internal MeshMotionWindow(MeshMotion? value,Action<MeshMotion?> apply)
    {
        commit=apply;
        original=value ?? new() {Kind=MeshMotionKind.Wind,Wind=new(2,0,1),Gust=.35f};
        Title="Mesh motion";
        Width=550;
        Height=710;
        MinHeight=400;
        MinWidth=480;
        WindowStartupLocation=WindowStartupLocation.CenterOwner;
        Background=PanelBg;
        ShowInTaskbar=false;
        Mode.SelectedIndex=value==null ? 0 : (int)value.Kind+1;
        AutomationProperties.SetName(Mode,"Mesh motion");
        Weather.IsChecked=original.SceneWind;
        Weld.IsChecked=original.Weld;
        Wind=new("Wind (m/s)",original.Wind);
        Axis=new("Local axis",original.Axis);
        Gravity=new("Gravity (m/s²)",original.Gravity);
        Pins=Entry(string.Join(", ",original.Pins),"Optional vertex numbers, starting at zero");
        AutomationProperties.SetName(Pins,"Pinned vertex numbers");

        static TextBlock HintText(string text)
        {
            var label=Label(text,12,Muted);
            label.TextWrapping=TextWrapping.Wrap;
            label.TextTrimming=TextTrimming.None;
            return label;
        }
        Control Number(string title,float initial,string unit="")
        {
            var box=Entry(initial.ToString("R",CultureInfo.InvariantCulture),title);
            AutomationProperties.SetName(box,title);
            numbers.Add(title,box);
            return Across("172,*,80",Label(title),box,Label(unit,12,Muted));
        }
        var anchor=Column(Label("Anchors",15,Fore,true),
            HintText("The local axis points from the pinned edge toward the free edge. A tree typically grows along +Y. Use −Y for hanging fabric."),
            Axis.Row,Number("Fixed fraction",original.Anchored,"0 to <1"),
            HintText("Use 0 for the edge alone or −1 for just the numbered pins below."),Pins);
        var wind=Column(Label("World wind",15,Fore,true),Wind.Row,Weather,
            Number("Gust fraction",original.Gust,"0 to 1"),Number("Frequency",original.Frequency,"Hz"),
            Number("Wavelength",original.Wavelength,"m"));
        var bend=Column(Label("Bending",15,Fore,true),Number("Flexibility",original.Flexibility,"s"),
            Number("Falloff exponent",original.Exponent));
        var cloth=Column(Label("Fabric",15,Fore,true),Gravity.Row,Weld,
            Number("Mass per area",original.MassPerArea,"kg/m²"),Number("Stretch stiffness",original.Stretch,"N/m"),
            Number("Bend stiffness",original.Bending,"N m"),Number("Damping",original.Damping,"1/s"),
            Number("Pressure coefficient",original.Pressure),Number("Surface drag",original.SkinFriction),
            Label("World contacts",15,Fore,true),
            HintText("Plane offsets follow the unit normal. Sphere centers and radii use world meters."),
            Row(ActionButton("Add plane",()=>AddContact(FabricContact.Plane(Vector3.UnitY,0))),
                ActionButton("Add sphere",()=>AddContact(FabricContact.Sphere(Vector3.Zero,1)))),surfaces);
        foreach (var contact in original.Contacts) AddContact(contact);
        void ChangeMode()
        {
            anchor.IsVisible=wind.IsVisible=Mode.SelectedIndex!=0;
            bend.IsVisible=Mode.SelectedIndex==1;
            cloth.IsVisible=Mode.SelectedIndex==2;
        }
        ChangeMode();
        Mode.SelectionChanged+=(_,_)=>ChangeMode();
        Message.TextWrapping=TextWrapping.Wrap;
        Message.TextTrimming=TextTrimming.None;
        Confirm=ActionButton("Apply",Accept);
        var buttons=Row(ActionButton("Cancel",Close),Confirm);
        buttons.HorizontalAlignment=HorizontalAlignment.Right;
        var fields=Column(anchor,wind,bend,cloth);
        fields.Spacing=18;
        var header=Column(Across("110,*",Label("Motion",15,Fore,true),Mode),
            HintText("Changes apply to this placement only. Enter Play mode to see motion."));
        Content=Surface(Down("Auto,12,*,Auto,Auto",header,new Border(),Scroll(fields),Message,buttons),PanelBg,18);
        KeyDown+=(_,e)=>{if (e.Key==Key.Escape) {e.Handled=true; Close();}};
    }

    internal void AddContact(FabricContact item)
    {
        if (contacts.Count>=256) {Message.Text="This sheet already has 256 contacts.";return;}
        bool ball=item.Radius.HasValue;
        var point=new VectorEntry(ball ? "Center" : "Normal",ball ? item.Center!.Value : item.Normal!.Value);
        string name=ball ? "Radius" : "Offset";
        var size=Entry((item.Radius ?? item.Offset!.Value).ToString("R",CultureInfo.InvariantCulture),name);
        var friction=Entry(item.Friction.ToString("R",CultureInfo.InvariantCulture),"Friction");
        AutomationProperties.SetName(size,name);
        AutomationProperties.SetName(friction,"Friction");
        FabricContact ReadContact()
        {
            var vector=point.Read();
            float n=Parse(size,name);
            var shape=ball ? FabricContact.Sphere(vector,n) : FabricContact.Plane(vector,n);
            return shape with {Friction=Parse(friction,"Friction")};
        }
        var card=Column();
        var remove=ActionButton("Remove",()=>
        {
            contacts.Remove(ReadContact);
            surfaces.Children.Remove(card);
        });
        card.Children.Add(Across("*,Auto",Label(ball ? "Sphere" : "Plane",14,Fore,true),remove));
        card.Children.Add(point.Row);
        card.Children.Add(Across("108,*,80,*",Label(name),size,Label("Friction"),friction));
        contacts.Add(ReadContact);
        surfaces.Children.Add(card);
    }

    private static float Parse(TextBox field,string label)
    {
        if (!float.TryParse(field.Text,NumberStyles.Float,CultureInfo.InvariantCulture,out float value) ||
            !float.IsFinite(value)) throw new FormatException($"Enter a finite number for {label}.");
        return value;
    }

    internal MeshMotion? Read()
    {
        if (Mode.SelectedIndex==0) return null;
        float N(string name) => Parse(numbers[name],name);
        var pins=(Pins.Text ?? "").Split([',',' ','\r','\n','\t'],StringSplitOptions.RemoveEmptyEntries)
            .Select(text=>uint.TryParse(text,NumberStyles.None,CultureInfo.InvariantCulture,out var id) ? id :
                throw new FormatException("Enter nonnegative vertex numbers separated by commas or spaces.")).Order().ToArray();
        var value=original with
        {
            Kind=Mode.SelectedIndex==1 ? MeshMotionKind.Wind : MeshMotionKind.Cloth,
            Axis=Axis.Read(),Anchored=N("Fixed fraction"),Pins=pins,Wind=Wind.Read(),SceneWind=Weather.IsChecked==true,
            Gust=N("Gust fraction"),Frequency=N("Frequency"),Wavelength=N("Wavelength")
        };
        return value.Kind==MeshMotionKind.Wind ?
            value with {Flexibility=N("Flexibility"),Exponent=N("Falloff exponent"),Contacts=[]} :
            value with {Gravity=Gravity.Read(),Weld=Weld.IsChecked==true,MassPerArea=N("Mass per area"),
                Stretch=N("Stretch stiffness"),Bending=N("Bend stiffness"),Damping=N("Damping"),
                Pressure=N("Pressure coefficient"),SkinFriction=N("Surface drag"),
                Contacts=contacts.Select(read=>read()).ToArray()};
    }

    internal void Accept()
    {
        try {commit(Read());Close();}
        catch (Exception error) when (error is FormatException or ArgumentException or InvalidOperationException or
                                      IOException or InvalidDataException or McpException)
        {
            Message.Text=error.Message;
        }
    }
}
