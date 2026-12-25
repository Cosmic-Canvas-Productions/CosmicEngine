using System.Globalization;
using System.Numerics;
using Cosmic.Tools;

namespace Cosmic.Studio;

internal sealed partial class PhysicsForm
{
    internal readonly StackPanel Root=Column();
    internal readonly Dictionary<string,TextBox> Inputs=[];
    internal readonly Dictionary<string,CheckBox> Options=[];
    internal readonly Dictionary<string,ComboBox> Choices=[];
    internal bool Changed {get;private set;}
    internal event Action? Edited;
    private readonly Dictionary<string,Grid> rows=[];
    private static readonly CultureInfo Inv=CultureInfo.InvariantCulture;
    private static Grid RowFor(string label,Control input)=>Across("129,*",Label(label,13,Muted),input);
    private void Dirty()
    {
        Changed=true;
        Update();
        Edited?.Invoke();
    }
    private void Add(string name,Control control)
    {
        var row=RowFor(name,control);
        rows[name]=row;
        Root.Children.Add(row);
    }
    private void Heading(string label)
    {
        var title=Label(label,13,Fore,true);
        title.Margin=new(0,7,0,3);
        Root.Children.Add(title);
    }
    private TextBox Input(string name,string text)
    {
        var input=Entry(text,name);
        Inputs.Add(name,input);
        input.PropertyChanged+=(_,e)=>{if (e.Property==TextBox.TextProperty) Dirty();};
        return input;
    }
    private void Scalar(string name,float value)=>Add(name,Input(name,value.ToString("R",Inv)));
    private void Count(string name,long value)=>Add(name,Input(name,value.ToString(Inv)));
    private float Read(string name)
    {
        if (float.TryParse(Inputs[name].Text,NumberStyles.Float,Inv,out var n) && float.IsFinite(n)) return n;
        throw new ArgumentException("Enter a finite number for "+name+".");
    }
    private uint Number(string name)=>uint.TryParse(Inputs[name].Text,NumberStyles.None,Inv,out uint n) ?
        n : throw new ArgumentException("Check the value of "+name+".");
    private void Vector(string label,Vector3 value)
    {
        var controls=Enumerable.Range(0,3).Select(i=>
        {
            var input=Input(label+" "+"XYZ"[i],value[i].ToString("R",Inv));
            input.Foreground=AxisColors[i];
            input.Margin=new(0,0,i==2 ? 0 : 4,0);
            return input;
        }).ToArray();
        Add(label,Across("*,*,*",controls));
    }
    private float[] Triple(string name)=>[Read(name+" X"),Read(name+" Y"),Read(name+" Z")];
    private void Vector(string label,float[] values)
    {
        for (int i=0;i<3;i++) Inputs[label+" "+"XYZ"[i]].Text=values[i].ToString("R",Inv);
    }
    private void Select(string label,string[] choices,int index)
    {
        var box=new ComboBox {ItemsSource=choices,SelectedIndex=index,FontSize=13,MinHeight=27,Padding=new(6,2),
            HorizontalAlignment=HorizontalAlignment.Stretch};
        Choices[label]=box;
        Add(label,box);
        box.SelectionChanged+=(_,_)=>Dirty();
    }
    private CheckBox Toggle(string name,bool value,string? tip=null)
    {
        var box=new CheckBox{Content=name,FontSize=13,IsChecked=value,Padding=new(4,0),MinHeight=25};
        if (tip!=null) box.Hint(tip);
        Options.Add(name,box);
        box.IsCheckedChanged+=(_,_)=>Dirty();
        return box;
    }
    private bool Flag(string name)=>Options[name].IsChecked==true;
    private void Update()
    {
        if (!Choices.ContainsKey("Motion") || !Options.ContainsKey("Start suspended")) return;
        var kind=(ColliderKind)(Choices["Shape"].SelectedIndex+1);
        bool moving=Choices["Motion"].SelectedIndex==2;
        rows["Half size · m"].IsVisible=kind==ColliderKind.Box;
        rows["Radius · m"].IsVisible=kind is ColliderKind.Sphere or ColliderKind.Capsule;
        UpdateGeometry(kind,moving);
        rows["Half length · m"].IsVisible=kind==ColliderKind.Capsule;
        foreach (var name in new[]{"Mass · kg","Velocity · m/s","Spin · rad/s","Gravity factor","Linear drag","Spin drag"})
            rows[name].IsVisible=moving;
        foreach (var name in new[]{"Lock rotation","Continuous","Never sleep"}) Options[name].IsEnabled=moving;
        Options["Continuous"].IsEnabled=moving || Flag("Sensor");
        rows["Velocity · m/s"].IsEnabled=!Flag("Start suspended");
        rows["Spin · rad/s"].IsEnabled=!Flag("Start suspended") && !Flag("Lock rotation");
    }

    private readonly Matrix4x4 basis;
    internal readonly bool Wrap;
    internal PhysicsForm(SceneObject item,Action<bool> fit,Action<bool,CollisionFitKind> bake,
        CharacterInfo? character,AnimationTarget[] branch)
    {
        var body=item.Body ?? BodyDefinition.Static(Collider.Box(new Vector3(.5f)));
        Wrap=!item.CanHostBody;
        basis=item.World;
        if (Wrap)
        {
            basis=Matrix4x4.CreateTranslation(item.World.Translation);
            if (Matrix4x4.Decompose(item.World,out _,out var rotation,out _) && rotation.LengthSquared() is >.9f and <1.1f)
                basis=Matrix4x4.CreateFromQuaternion(Quaternion.Normalize(rotation))*basis;
            var hint=Label("A new rigid root will preserve the visual’s world pose and replace its current parent.",12,Warn);
            hint.TextWrapping=TextWrapping.Wrap;
            Root.Children.Add(hint);
            Select("Pivot axes",["Object","World"],0);
            Vector("Pivot offset",Vector3.Zero);
        }
        Heading("Rigid body");
        Select("Motion",["Static","Kinematic","Dynamic"],(int)body.Motion);
        Select("Shape",["Box","Sphere","Capsule","Compound","Convex hull","Triangle mesh"],(int)body.Shape.Type-1);
        var size=body.Shape.Type>ColliderKind.Capsule ? new Vector3(.5f) : body.Shape.Size;
        Vector("Half size · m",body.Shape.Type==ColliderKind.Box ? size : new Vector3(size.X));
        Scalar("Radius · m",size.X);
        Scalar("Half length · m",body.Shape.Type==ColliderKind.Capsule ? size.Y : .5f);
        if (character!=null)
        {
            directSource=character.SourceFor(item.Mesh?.Asset ?? 0);
            fitClips=branch.Select(target=>target.Source).Distinct().OrderBy(source=>source.FirstClip)
                .SelectMany(source=>character.Clips.Skip(source.FirstClip).Take(source.Clips)).ToArray();
        }
        Geometry(body,bake);
        Add("Fit box",Row(ActionButton("Mesh",()=>fit(false)),ActionButton("Branch",()=>fit(true))));
        Scalar("Mass · kg",body.Motion==BodyMotion.Dynamic ? body.Mass : 1);
        Scalar("Friction",body.Friction);
        Scalar("Restitution",body.Restitution);
        Heading("Collision layers");
        Select("Layer",Enumerable.Range(0,PhysicsLimits.Layers).Select(i=>"Layer "+i).ToArray(),(int)body.Layer);
        var mask=new Grid{ColumnDefinitions=new("*,*,*,*"),RowDefinitions=new("Auto,Auto,Auto,Auto,Auto,Auto,Auto,Auto")};
        for (int i=0;i<PhysicsLimits.Layers;i++)
        {
            var box=Toggle(i.ToString(),(body.Mask&(1u<<i))!=0,"Collide with layer "+i+" when both masks allow the pair");
            Grid.SetColumn(box,i%4);Grid.SetRow(box,i/4);mask.Children.Add(box);
        }
        Add("Collide with",mask);
        void SetMask(uint value)
        {
            for (int i=0;i<PhysicsLimits.Layers;i++) Options[i.ToString()].IsChecked=(value&(1u<<i))!=0;
        }
        Add("Set mask",Row(ActionButton("All",()=>SetMask(PhysicsLimits.AllLayers)),
            ActionButton("0–7",()=>SetMask(PhysicsLimits.DefaultMask)),ActionButton("None",()=>SetMask(0))));
        Heading("Constraints and response");
        JointControls(body);
        bool Has(BodyFlags f)=>(body.Flags&f)!=0;
        Root.Children.Add(Across("*,*",Toggle("Sensor",Has(BodyFlags.Sensor),"Report overlap without pushing"),
            Toggle("Continuous",Has(BodyFlags.Continuous),"Sweep dynamic solids or detect complete sensor crossings within a tick")));
        Root.Children.Add(Across("*,*",Toggle("Lock rotation",Has(BodyFlags.LockRotation),"Constrain all three rotation axes and clear spin"),
            Toggle("Never sleep",Has(BodyFlags.NeverSleep))));
        Vector("Velocity · m/s",body.LinearVelocity);
        Vector("Spin · rad/s",body.AngularVelocity);
        Scalar("Gravity factor",body.GravityFactor);
        Scalar("Linear drag",body.LinearDamping);
        Scalar("Spin drag",body.AngularDamping);
        Root.Children.Add(Toggle("Start suspended",Has(BodyFlags.StartSuspended),
            "Disable collisions and clear launch velocities until resumed by script"));
        Update();
    }

    internal Matrix4x4 Frame()=>Wrap && Choices["Pivot axes"].SelectedIndex==1 ?
        Matrix4x4.CreateTranslation(basis.Translation) : basis;
    internal Matrix4x4 Pivot()
    {
        var frame=Frame();
        if (Wrap) frame.Translation+=Vector3.TransformNormal(new Vector3(Triple("Pivot offset")),frame);
        return frame;
    }
    internal void Fit(BoxSuggestion suggestion)
    {
        Choices["Shape"].SelectedIndex=0;
        Vector("Half size · m",suggestion.Collider.HalfExtents!);
        if (Wrap) Vector("Pivot offset",suggestion.Offset);
    }

    internal BodyDefinition Body()
    {
        bool moving=Choices["Motion"].SelectedIndex==2;
        bool suspended=Flag("Start suspended");
        bool spin=moving && !Flag("Lock rotation") && !suspended;
        uint mask=0;
        for (int i=0;i<PhysicsLimits.Layers;i++) if (Flag(i.ToString())) mask|=1u<<i;
        var shape=Shape();
        var body=Choices["Motion"].SelectedIndex switch
        {
            0=>BodyDefinition.Static(shape),
            1=>BodyDefinition.Kinematic(shape),
            _=>BodyDefinition.Dynamic(shape,Read("Mass · kg"))
        };
        var flags=(Flag("Sensor") ? BodyFlags.Sensor : 0) |
            ((moving || Flag("Sensor")) && Flag("Continuous") ? BodyFlags.Continuous : 0) |
            (moving && Flag("Lock rotation") ? BodyFlags.LockRotation : 0) |
            (moving && Flag("Never sleep") ? BodyFlags.NeverSleep : 0) |
            (suspended ? BodyFlags.StartSuspended : 0);
        return body.WithJoints(joints!.ReadAll()) with
        {
            Layer=(uint)Choices["Layer"].SelectedIndex,Mask=mask,Flags=flags,
            Friction=Read("Friction"),Restitution=Read("Restitution"),LinearDamping=Read("Linear drag"),
            AngularDamping=Read("Spin drag"),GravityFactor=Read("Gravity factor"),
            LinearVelocity=moving && !suspended ? new Vector3(Triple("Velocity · m/s")) : default,
            AngularVelocity=spin ? new Vector3(Triple("Spin · rad/s")) : default
        };
    }

    internal PhysicsForm(PhysicsValues settings)
    {
        Heading("Scene solver");
        Vector("Gravity · m/s²",new Vector3(settings.Gravity));
        Count("Workers",settings.Workers);
        Count("Substeps",settings.Substeps);
        Count("Body pairs",settings.MaxPairs);
        Count("Constraints",settings.MaxConstraints);
        Count("Contact events",settings.MaxContactEvents);
        Count("Commands",settings.MaxCommands);
        Count("Scratch bytes",settings.ScratchBytes);
        var hint=Label("Saved settings take precedence. Scripts can configure the solver when settings are cleared.",12,Muted);
        hint.TextWrapping=TextWrapping.Wrap;
        Root.Children.Add(hint);
    }
    internal PhysicsPatch Settings()=>new(Triple("Gravity · m/s²"),Number("Workers"),Number("Substeps"),
        Number("Body pairs"),Number("Constraints"),Number("Contact events"),Number("Scratch bytes"),
        checked((int)Number("Commands")));
}
