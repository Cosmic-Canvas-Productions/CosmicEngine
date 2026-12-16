using Cosmic.Tools;
using System.Globalization;
using System.Numerics;
using System.Windows;
using System.Windows.Controls;
using System.Windows.Controls.Primitives;
using System.Windows.Input;
using System.Windows.Media;

namespace Cosmic.Studio;

public partial class Shell
{
    private sealed record Choice(ulong Id,string Label,int Row=-1) : IRow
    {
        public override string ToString() => Label;
    }

    private readonly Dictionary<string,TextBlock[]> observed = [];
    private TextBlock? liveTransform,liveVisibility;
    private IndexedItems<Choice>? parentChoices;
    internal int RealizedParents => parentChoices?.Realized ?? 0;
    private static IndexedItems<Choice> Parents(Outline outline) => new(outline.Objects.Count+1,i=>
    {
        if (i==0) return new Choice(0,"Scene root",i);
        var node=outline.At(i-1);
        return new Choice(node.Id,node.Label+"   #"+node.Id,i);
    });
    private static string Num(float f) => f.ToString("G7",Inv);
    private static string Triplet(Vector3 v) => $"{Num(v.X)}, {Num(v.Y)}, {Num(v.Z)}";
    private static float Scalar(string text)
    {
        if (!float.TryParse(text,NumberStyles.Float,Inv,out var n) || !float.IsFinite(n))
            throw new ArgumentException("Enter a finite number using a decimal point");
        return n;
    }

    private TextBlock Label(string text, double size=12, bool muted=true) =>
        new() { Text=text, FontSize=size, Foreground=muted ? (Brush)FindResource("Soft") : Foreground,
            ToolTip=text, VerticalAlignment=VerticalAlignment.Center, TextTrimming=TextTrimming.CharacterEllipsis };

    private StackPanel Section(string heading,string symbol)
    {
        var stack = new StackPanel();
        var container=new Border { BorderBrush=(Brush)FindResource("Rule"), BorderThickness=new(0,1,0,0),
            Padding=new(13,11,13,13), Child=stack };
        Properties.Children.Add(container);
        var head=new DockPanel { Margin=new(0,0,0,7) };
        head.Children.Add(new TextBlock { Text=symbol, VerticalAlignment=VerticalAlignment.Center, FontSize=14,
            FontFamily=new("Segoe MDL2 Assets"), Foreground=(Brush)FindResource("Mint"), Width=23 });
        head.Children.Add(new TextBlock { Text=heading, ToolTip=heading, Style=(Style)FindResource("Header") });
        stack.Children.Add(head);
        return stack;
    }

    private void Row(Panel panel, string title, UIElement field, double width=70)
    {
        var line=new DockPanel { Margin=new(0,3,0,2) };
        var label=Label(title);
        label.Width=width;
        line.Children.Add(label);
        line.Children.Add(field);
        panel.Children.Add(line);
        if (field is FrameworkElement control) System.Windows.Automation.AutomationProperties.SetName(control,title);
    }

    private static Button ButtonFor(string caption,Action action,string? tooltip=null)
    {
        var button=new Button { Content=caption, MinHeight=26, Padding=new(8,3,8,3), ToolTip=tooltip ?? caption, FontSize=12 };
        button.Click+=(_,_) => action();
        return button;
    }
    private static void Buttons(Panel container, params Button[] buttons)
    {
        var line=new UniformGrid { Rows=1, Columns=buttons.Length, Margin=new(-2,6,-2,0) };
        foreach (var b in buttons) { b.Margin=new(2,0,2,0); line.Children.Add(b); }
        container.Children.Add(line);
    }

    private static TextBox Entry(string value, Action? enter=null,Action? revert=null)
    {
        var box=new TextBox { Text=value, FontSize=12.5, ToolTip="Enter to apply    ·    Esc to revert" };
        box.GotKeyboardFocus+=(_,_) => box.SelectAll();
        box.KeyDown+=(_,e) =>
        {
            if (e.Key==Key.Enter && enter!=null) { enter(); e.Handled=true; }
            if (e.Key==Key.Escape) { box.Text=box.Tag as string ?? value; revert?.Invoke(); box.SelectAll(); e.Handled=true; }
        };
        return box;
    }
    private static ComboBox Menu(IEnumerable<Choice> values,ulong? initial)
    {
        var list=values.ToList();
        var menu=new ComboBox { ItemsSource=list, FontSize=12.5 };
        if (initial.HasValue) menu.SelectedItem=list.FirstOrDefault(c=>c.Id==initial.Value);
        else if (list.Count!=0) menu.SelectedIndex=0;
        return menu;
    }
    private static ulong Chosen(ComboBox menu) =>
        menu.SelectedItem is Choice choice ? choice.Id : throw new InvalidOperationException("Choose a value first");

    private sealed class TransformEditor
    {
        private readonly Shell owner;
        private readonly InspectorValue name;
        private readonly ComboBox parent;
        private readonly InspectorValue[] pos,angles,size;
        private SceneObject? item;
        private readonly InspectorSection rename,pose;
        private ulong parentId;
        private bool decomposed;
        private Vector3 scale,euler;
        private Quaternion rotation;

        internal TransformEditor(Shell owner)
        {
            this.owner=owner;
            var line=new DockPanel { Margin=new(13,0,13,12) };
            owner.Properties.Children.Add(line);
            var accept=ButtonFor("\uE73E",Rename,"Rename object   Enter");
            accept.FontFamily=new("Segoe MDL2 Assets");
            accept.Margin=new(5,0,0,0);
            DockPanel.SetDock(accept,Dock.Right);
            line.Children.Add(accept);
            name=new("Object name","",Rename,true);
            line.Children.Add(name);
            var transform=owner.Section("Transform","\uE7C2");
            parent=new ComboBox { FontSize=12.5 };
            owner.Row(transform,"Parent",parent);
            pos=owner.Triple(transform,"Position",Vector3.Zero,Apply);
            angles=owner.Triple(transform,"Rotation °",Vector3.Zero,Apply);
            size=owner.Triple(transform,"Scale",Vector3.One,Apply);
            Buttons(transform,ButtonFor("Apply transform",Apply));
            rename=new("Name",line,()=>name.Modified,PrepareName);
            pose=new("Transform",transform,PoseChanged,PreparePose);
            parent.SelectionChanged+=(_,_) =>
            {
                if (!owner.switching && !owner.bindingInspector && parent.SelectedItem is Choice choice)
                    parentId=choice.Id;
            };
        }

        internal void Bind(SceneObject selection)
        {
            item=selection;
            owner.Register(rename);
            owner.Register(pose);
            parentId=item.Parent;
            parent.IsEnabled=!item.Body.HasValue;
            parent.ToolTip=item.Body.HasValue ? "A rigid body must remain a root." : null;
            name.Reset(item.Name);
            parent.IsDropDownOpen=false;
            RefreshParent();
            decomposed=Matrix4x4.Decompose(item.Local,out scale,out rotation,out _);
            euler=decomposed ? Euler(rotation) : default;
            for (int i=0;i<3;i++)
            {
                pos[i].Reset(Num(item.Local.Translation[i]));
                angles[i].Reset(decomposed ? Num(euler[i]) : "—");
                size[i].Reset(decomposed ? Num(scale[i]) : "—");
                angles[i].IsEnabled=decomposed;
                size[i].IsEnabled=decomposed && !item.Body.HasValue;
            }
        }

        internal void Unbind()
        {
            item=null;
            parentId=0;
            parent.IsDropDownOpen=false;
            parent.SelectedIndex=-1;
            parent.ItemsSource=null;
        }

        internal bool FocusName()
        {
            if (!name.IsEnabled) return false;
            name.Edit();
            return true;
        }

        private void Rename()=>owner.ApplySection(rename);
        private void Apply()=>owner.ApplySection(pose);

        private Proposal PrepareName(SceneObject latest)
        {
            string desired=name.Text;
            string? conflict=latest.Name==item!.Name || latest.Name==desired ? null :
                $"Current   {Brief(latest.Name)}\nDraft   {Brief(desired)}";
            return new(token=>owner.tools.Rename(token,Number(latest.Id),desired),conflict);
        }

        internal bool PosePending=>pose.Dirty;
        private bool PoseChanged()=>item!=null && (parentId!=item.Parent ||
            Changed(pos) || Changed(angles) || Changed(size));
        private static bool Changed(InspectorValue[] group)=>group[0].Modified || group[1].Modified || group[2].Modified;

        internal void RefreshParent()
        {
            if (item==null) return;
            owner.parentChoices??=Parents(owner.index);
            if (!ReferenceEquals(parent.ItemsSource,owner.parentChoices))
            {
                parent.IsDropDownOpen=false;
                parent.SelectedIndex=-1;
                parent.ItemsSource=owner.parentChoices;
            }
            parent.SelectedIndex=parentId==0 ? 0 :
                owner.index.Objects.TryGetValue(parentId,out var match) ? match.Slot+1 : -1;
        }

        private Proposal PreparePose(SceneObject latest)
        {
            var original=item!;
            // Position has three independent values. Preserve the exact
            // untouched floats even if the display rounded them. Treat
            // rotation and scale together as one basis (including shear).
            var local=latest.Local;
            bool overlap=false;
            bool editBasis=decomposed && (Changed(angles) || Changed(size));
            if (editBasis)
            {
                var radians=Parse(angles,euler)*(MathF.PI/180);
                var q=Changed(angles) ? Quaternion.CreateFromYawPitchRoll(radians.Y,radians.X,radians.Z) : rotation;
                var m=Matrix4x4.CreateFromQuaternion(q);
                if (original.Body==null) m=Matrix4x4.CreateScale(Parse(size,scale))*m;
                var source=original.Local;
                source.Translation=local.Translation;
                m.Translation=local.Translation;
                overlap=source!=local && local!=m;
                local=m;
            }
            var translation=Parse(pos,latest.Local.Translation);
            for (int i=0;i<3;i++)
                overlap|=pos[i].Modified && latest.Local.Translation[i]!=original.Local.Translation[i] &&
                    latest.Local.Translation[i]!=translation[i];
            local.Translation=translation;
            // A new parent changes the space in which all local values
            // were entered. Review that change explicitly.
            ulong newParent=Chosen(parent);
            overlap|=latest.Parent!=original.Parent && latest.Parent!=newParent ||
                newParent!=original.Parent && latest.Local!=original.Local && latest.Local!=local;
            string? conflict=null;
            if (overlap)
            {
                static string DescribePose(Matrix4x4 m,ulong p)
                {
                    string text="Parent #"+Number(p)+"   Position "+Triplet(m.Translation);
                    if (Matrix4x4.Decompose(m,out var scale,out var rotation,out _))
                        text+="\nRotation "+Triplet(Euler(rotation))+"   Scale "+Triplet(scale);
                    else text+="\n"+m;
                    return text;
                }
                conflict="Current   "+DescribePose(latest.Local,latest.Parent)+"\n\nDraft   "+DescribePose(local,newParent);
            }
            return new(token=>owner.CommitPose(token,latest.Id,newParent,local),conflict);
        }
    }

    private Snapshot CommitPose(string revision,ulong id,ulong parent,Matrix4x4 local)
    {
        float[] values=[local.M11,local.M12,local.M13,local.M14,local.M21,local.M22,local.M23,local.M24,
            local.M31,local.M32,local.M33,local.M34,local.M41,local.M42,local.M43,local.M44];
        return tools.TransformBatch(revision,[new(Number(id),Number(parent),values)]);
    }

    private TransformEditor? general;
    private object? simpleScripts;
    private void ShowInspector()
    {
        bodyEditor=null;
        liveBody=liveSpeed=liveSpin=null;
        livePool=null;
        animationName=animationClock=animationBlend=null;
        previousAnimation=null;
        if (inspected is not { } item)
        {
            // Deleting a selection and undoing it should not reconstruct
            // every text editor. Drop data bindings and live component
            // controls, then reuse the inert common controls on selection.
            ObjectId.Text="";
            Properties.Visibility=Visibility.Collapsed;
            InspectorHint.Visibility=Visibility.Visible;
            general?.Unbind();
            if (general==null) Properties.Children.Clear();
            else if (simpleScripts==null && Properties.Children.Count>2)
                Properties.Children.RemoveRange(2,Properties.Children.Count-2);
            return;
        }
        InspectorHint.Visibility=Visibility.Collapsed;
        Properties.Visibility=Visibility.Visible;
        var expected=stamp.Revision;
        string id=Number(item.Id);
        ObjectId.Text="#"+id;
        bool simple=item.Body==null && item.Mesh==null && item.Light==null && item.Camera==null && item.Scripts.Length==0;
        if (state.Playing)
        {
            general=null;
            simpleScripts=null;
            Properties.Children.Clear();
            var label=Label(objects[item.Id].Label,14,false);
            label.FontWeight=FontWeights.SemiBold;
            label.Margin=new(13,0,13,12);
            Properties.Children.Add(label);
            var transform=Section("Transform","\uE7C2");
            liveTransform=Label(Triplet(item.World.Translation),12,false);
            Row(transform,"World",liveTransform);
            liveVisibility=Label(VisibilityText(item),12,false);
            liveVisibility.ToolTip="Meshes and lights follow this branch. Cameras, scripts and physics keep running.";
            Row(transform,"Display",liveVisibility);
            InspectSpawn(item.Id);
        }
        else
        {
            if (general==null)
            {
                Properties.Children.Clear();
                general=new TransformEditor(this);
            }
            general.Bind(item);
            if (simple && simpleScripts!=null && ReferenceEquals(simpleScripts,scriptTypes))
            {
                OfferBody();
                return;
            }
            simpleScripts=simple ? scriptTypes : null;
            if (Properties.Children.Count>2) Properties.Children.RemoveRange(2,Properties.Children.Count-2);
        }
        bodyButton=null;
        InspectAnimation(item);
        if (state.Playing) ShowMotion(item);
        else if (item.Body!=null) bodyEditor=new(this,item);
        if (item.Mesh!=null || item.Light!=null || item.Camera!=null) ComponentsOf(item,expected);
        foreach (var script in item.Scripts) Component(item,script,expected);
        if (state.Playing) ReadLive();
        else AddComponents(item);
    }

    private void AddComponents(SceneObject item)
    {
        var add=Section("Add component","\uE710");
        componentMenu=add;
        var choices=scripts.Where(p=>!item.Scripts.Contains(p.Key)).Select(p=>new Choice(p.Key,p.Value)).ToList();
        if (choices.Count!=0)
        {
            var menu=Menu(choices,null);
            Row(add,"C# script",menu);
            Buttons(add,ButtonFor("Attach script",()=>Act(()=>Attach(inspected!,Chosen(menu),stamp.Revision))));
        }
        if (options.Workspace!=null)
            Buttons(add,ButtonFor("New C# script…",()=>_ = NewScript()),
                ButtonFor("Edit scripts…",()=>_ = OpenCode()));
        List<Button> parts=[];
        if (item.Light==null) parts.Add(ButtonFor("+ Light",()=>Change(()=>
            tools.SetComponents(stamp.Revision,Number(selected),tools.Get(Number(selected)).Objects[0].Components
                with { Light=new([12,12,12],5,.1f) }),"Added light")));
        if (item.Camera==null) parts.Add(ButtonFor("+ Camera",()=>Change(()=>
            tools.SetComponents(stamp.Revision,Number(selected),tools.Get(Number(selected)).Objects[0].Components
                with { Camera=new(.85f) }),"Added camera")));
        if (parts.Count>0) Buttons(add,parts.ToArray());
        if (item.Body==null)
        {
            bodyButton=ButtonFor("+ Rigid body",StartBody);
            Buttons(add,bodyButton);
            OfferBody();
        }
    }

    private static Vector3 Euler(Quaternion q)
    {
        float s=2*(q.W*q.X-q.Z*q.Y);
        var v=MathF.Abs(s)>=.999999f ? new Vector3(MathF.CopySign(MathF.PI/2,s),2*MathF.Atan2(q.Y,q.W),0) :
            new Vector3(MathF.Asin(s),MathF.Atan2(2*(q.X*q.Z+q.Y*q.W),1-2*(q.X*q.X+q.Y*q.Y)),
                MathF.Atan2(2*(q.X*q.Y+q.Z*q.W),1-2*(q.X*q.X+q.Z*q.Z)));
        return v*(180/MathF.PI);
    }

    private InspectorValue[] Triple(Panel parent,string title,Vector3 value,Action apply)
    {
        var cells=new UniformGrid { Columns=3, Rows=1, Margin=new(-2,0,-2,0) };
        var inputs=new InspectorValue[3];
        Brush[] axes=[Brushes.IndianRed,Brushes.MediumSeaGreen,Brushes.CornflowerBlue];
        for (int i=0;i<3;i++)
        {
            var box=new InspectorValue(title+" "+"XYZ"[i],Num(value[i]),apply);
            cells.Children.Add(new Border { BorderBrush=axes[i], BorderThickness=new(0,0,0,1),
                Margin=new(2,0,2,0), CornerRadius=new(3), Child=box });
            inputs[i]=box;
        }
        Row(parent,title,cells);
        return inputs;
    }
    private static Vector3 Parse(InspectorValue[] cells,Vector3 original)
    {
        for (int i=0;i<3;i++)
            if (cells[i].Modified) original[i]=Scalar(cells[i].Text);
        return original;
    }

    private void ComponentsOf(SceneObject item,string expected)
    {
        string id=Number(item.Id);
        var parts=tools.Get(id).Objects[0].Components;
        void Set(Components next)=>Change(()=>tools.SetComponents(expected,id,next),"Removed component");

        InspectorSection Part<T>(string name,Panel panel,Func<bool> dirty,Func<Components,T?> get,
            Func<T,ReviewFields,T> build,Func<Components,T,Components> put) where T:class
        {
            var form=new InspectorSection(name,panel,dirty,_=>
            {
                var current=tools.Get(id).Objects[0].Components;
                var latest=get(current) ?? throw new InvalidOperationException(name+" was removed. Copy your fields before discarding the draft.");
                var changes=new ReviewFields();
                var next=build(latest,changes);
                var revised=put(current,next);
                return new(token=>tools.SetComponents(token,id,revised),changes.Summary);
            });
            if (!state.Playing) Register(form);
            panel.IsEnabled=!state.Playing;
            return form;
        }

        if (item.Mesh is { } mesh)
        {
            var box=Section("Mesh renderer","\uF158");
            var shape=Menu(assets.Where(a=>a.Kind==AssetKind.Mesh && a.Slots==mesh.Materials.Length)
                .Select(a=>new Choice(a.Id,a.Name)),mesh.Asset);
            Row(box,"Mesh",shape);
            var choices=assets.Where(a=>a.Kind==AssetKind.Material).Select(a=>new Choice(a.Id,a.Name)).ToList();
            var materials=mesh.Materials.Take(32).Select(m=>Menu(choices,m)).ToArray();
            for (int i=0;i<materials.Length;i++) Row(box,i==0?"Material":"Slot "+i,materials[i]);
            bool Changed()
            {
                if (shape.SelectedItem is Choice choice && choice.Id!=mesh.Asset) return true;
                for (int i=0;i<materials.Length;i++)
                    if (materials[i].SelectedItem is Choice m && m.Id!=mesh.Materials[i]) return true;
                return false;
            }
            Model Build(Model latest,ReviewFields changes)
            {
                if (latest.Materials.Length!=mesh.Materials.Length)
                    throw new InvalidOperationException("The mesh layout changed. Review the current slots before editing.");
                var ids=(string[])latest.Materials.Clone();
                for (int i=0;i<materials.Length;i++)
                {
                    ulong material=Chosen(materials[i]);
                    if (material!=mesh.Materials[i])
                        ids[i]=changes.Changed("Material "+i,Number(mesh.Materials[i]),ids[i],Number(material));
                }
                ulong asset=Chosen(shape);
                return new(asset==mesh.Asset ? latest.Asset :
                    changes.Changed("Mesh",Number(mesh.Asset),latest.Asset,Number(asset)),ids);
            }
            var form=Part<Model>("Mesh",box,Changed,c=>c.Mesh,Build,(c,m)=>c with { Mesh=m });
            Buttons(box,ButtonFor("Apply mesh",()=>ApplySection(form)),RemoveControl("Remove",()=>Set(parts with { Mesh=null })));
        }

        if (item.Camera is { } camera)
        {
            var box=Section("Camera","\uE722");
            InspectorSection form=null!;
            string original=Num(camera.VerticalFovRadians*180/MathF.PI);
            var fov=Entry(original,()=>ApplySection(form));
            Row(box,"FOV °",fov);
            form=Part<CameraComponent>("Lens",box,()=>fov.Text!=original,c=>c.Camera,
                (lens,changes)=>
                {
                    float next=Scalar(fov.Text)*MathF.PI/180;
                    if (lens.VerticalFovRadians!=camera.VerticalFovRadians && lens.VerticalFovRadians!=next)
                        changes.Add("Vertical FOV °",Num(lens.VerticalFovRadians*180/MathF.PI),fov.Text);
                    return new(next);
                },(c,lens)=>c with { Camera=lens });
            Buttons(box,ButtonFor("Apply lens",()=>ApplySection(form)),RemoveControl("Remove",()=>Set(parts with { Camera=null })));
        }

        if (item.Light is { } light)
        {
            var box=Section("Point light","\uEA80");
            InspectorSection form=null!;
            void Apply()=>ApplySection(form);
            var rgb=Triple(box,"RGB  cd",light.Intensity,Apply);
            string startRange=Num(light.Range),startRadius=Num(light.Radius);
            var range=Entry(startRange,Apply);
            var radius=Entry(startRadius,Apply);
            Row(box,"Range",range);
            Row(box,"Radius",radius);
            bool Changed()=>range.Text!=startRange || radius.Text!=startRadius || rgb.Any(c=>c.Modified);
            Lamp Build(Lamp latest,ReviewFields changes)
            {
                var intensity=(float[])latest.Intensity.Clone();
                for (int i=0;i<3;i++)
                    if (rgb[i].Modified)
                        intensity[i]=changes.Changed("RGB"[i]+" intensity",light.Intensity[i],intensity[i],Scalar(rgb[i].Text));
                return new(intensity,
                    range.Text==startRange ? latest.Range : changes.Changed("Range",light.Range,latest.Range,Scalar(range.Text)),
                    radius.Text==startRadius ? latest.Radius : changes.Changed("Radius",light.Radius,latest.Radius,Scalar(radius.Text)));
            }
            form=Part<Lamp>("Light",box,Changed,c=>c.Light,Build,(c,lamp)=>c with { Light=lamp });
            Buttons(box,ButtonFor("Apply light",Apply),RemoveControl("Remove",()=>Set(parts with { Light=null })));
        }
    }

    private static string Format(Setting value)
    {
        if (value.Boolean is bool flag) return flag ? "true" : "false";
        if (value.Integer is int i) return i.ToString(Inv);
        if (value.Number is float f) return f.ToString("R",Inv);
        if (value.Vector is { } v) return string.Join(", ",v.Select(n=>n.ToString("R",Inv)));
        return value.Text ?? value.Target ?? "";
    }
    private static Setting ParseField(Member field,string text) => field.Type switch
    {
        "boolean" when bool.TryParse(text,out bool b) => new(field.Field,Boolean:b),
        "integer" when int.TryParse(text,NumberStyles.Integer,Inv,out int i) => new(field.Field,Integer:i),
        "number" => new(field.Field,Number:Scalar(text)),
        "vector" when text.Split(',') is { Length:3 } values => new(field.Field,Vector:values.Select(Scalar).ToArray()),
        "target" => new(field.Field,Target:text.Trim()),
        "text" => new(field.Field,Text:text),
        _ => throw new ArgumentException($"Enter {field.Type} for {field.Name}")
    };

    private void Component(SceneObject item,ulong script,string expected)
    {
        string key=Number(script),id=Number(item.Id);
        var title=scripts.GetValueOrDefault(script) ?? "Missing script  #"+key;
        var panel=Section(title,"\uE943");
        if (!state.Playing && poolSizes!=null && poolSizes.TryGetValue(script,out int capacity))
        {
            var slots=Label(capacity==1 ? "1 instance" : Number((ulong)capacity)+" instances",12,false);
            slots.ToolTip="Play reserves this branch, including the original. It starts hidden. "+
                          "Use a scene root with no camera and set its rigid body to Start suspended.";
            Row(panel,"Pool size",slots,92);
        }
        var info=tools.ScriptFields(key,id);
        if (state.Playing)
        {
            var fields=new TextBlock[info.Observations.Length];
            for (int i=0;i<fields.Length;i++)
            {
                var cell=Label("…",12,false);
                Row(panel,info.Observations[i].Name,cell,92);
                fields[i]=cell;
            }
            if (fields.Length!=0) observed.Add(key,fields);
            else panel.Children.Add(Label("No observed fields"));
            return;
        }
        var values=new List<(Member Field,TextBox Box,string Original,CheckBox Override,Setting? Saved)>();
        bool Changed()=>values.Any(s=>s.Override.IsChecked!=(s.Saved!=null) ||
            s.Override.IsChecked==true && s.Box.Text!=s.Original);
        Proposal Prepare(SceneObject latest)
        {
            if (!latest.Scripts.Contains(script))
                throw new InvalidOperationException("This behaviour was detached. Copy your edits before discarding the draft.");
            var current=tools.ScriptFields(key,id);
            if (!info.Schema.SequenceEqual(current.Schema))
                throw new InvalidOperationException("The behaviour schema changed. Review its new fields before reapplying these values.");
            // Preserve a concurrent edit to a different property, including
            // object references, explicit empty strings and reset defaults.
            var existing=current.Values.ToDictionary(s=>s.Field);
            var assignments=new List<Setting>();
            var reset=new List<uint>();
            var changes=new ReviewFields();
            foreach (var row in values)
            {
                bool active=row.Override.IsChecked==true;
                if (active==(row.Saved!=null) && (!active || row.Box.Text==row.Original)) continue;
                existing.TryGetValue(row.Field.Field,out var previous);
                var update=active ? ParseField(row.Field,row.Box.Text) : null;
                if (!SameField(row.Saved,previous) && !SameField(previous,update))
                {
                    static string Display(Setting? value)=>value==null ? "Default" : Brief(Format(value));
                    changes.Add(row.Field.Name,Display(previous),Display(update));
                }
                if (update!=null) assignments.Add(update);
                else reset.Add(row.Field.Field);
            }
            var patch=new ComponentPatch(id,key,assignments.ToArray(),reset.ToArray());
            return new(token=>tools.PatchScriptFields(token,[patch]),changes.Summary);
        }
        var form=new InspectorSection(title,panel,Changed,Prepare);
        Register(form);
        void Apply()=>ApplySection(form);
        foreach (var member in info.Schema)
        {
            var setting=info.Values.FirstOrDefault(v=>v.Field==member.Field);
            string original=setting==null ? "" : Format(setting);
            var active=new CheckBox { IsChecked=setting!=null,VerticalAlignment=VerticalAlignment.Center,Margin=new(0,0,7,0),
                ToolTip="Override the script initializer. Clear and apply to restore it." };
            var box=Entry(original,Apply,()=>{ active.IsChecked=setting!=null; });
            string hint=member.Type=="vector" ? "x, y, z" : member.Type=="target" ? "Object ID" : member.Type;
            if (member.Minimum!=null || member.Maximum!=null)
                hint+="  "+member.Minimum?.ToString("G5",Inv)+" … "+member.Maximum?.ToString("G5",Inv);
            box.ToolTip=hint;
            var grid=new Grid();
            var placeholder=Label("Default  ·  "+hint,11);
            placeholder.IsHitTestVisible=false;
            placeholder.Margin=new(8,0,5,0);
            void Hint() => placeholder.Visibility=active.IsChecked==true || box.IsKeyboardFocused ? Visibility.Hidden : Visibility.Visible;
            box.TextChanged+=(_,_)=>{ active.IsChecked=true; Hint(); };
            active.Checked+=(_,_)=>Hint();
            active.Unchecked+=(_,_)=>Hint();
            active.Click+=(_,_)=>{ if (active.IsChecked==false) { box.Text=""; active.IsChecked=false; } Hint(); };
            box.GotFocus+=(_,_)=>Hint();
            box.LostFocus+=(_,_)=>Hint();
            Hint();
            grid.Children.Add(box);
            grid.Children.Add(placeholder);
            var row=new DockPanel();
            row.Children.Add(active);
            row.Children.Add(grid);
            Row(panel,member.Name,row,member.Name.Length>12 ? 116 : 82);
            values.Add((member,box,original,active,setting));
        }
        var detach=RemoveControl("Detach",()=>Change(()=>tools.Scripts(expected,id,
            item.Scripts.Where(v=>v!=script).Select(Number).ToArray()),"Detached "+title));
        if (values.Count>0) Buttons(panel,ButtonFor("Apply settings",Apply),detach);
        else Buttons(panel,detach);
        if (info.Observations.Length!=0)
        {
            var label=Label(info.Observations.Length==1 ? "1 live field available during play" :
                $"{info.Observations.Length} live fields available during play",11.5);
            label.Margin=new(0,8,0,0);
            panel.Children.Add(label);
        }
    }

    private static string VisibilityText(SceneObject item) =>
        item.VisibleInHierarchy ? "Visible" : item.Visible ? "Hidden by parent" : "Hidden here";

    private void ReadLive()
    {
        if (InspectorPending) return;
        if (!state.Playing || selected==0 || project.State.Revision!=state.Revision) return;
        if (liveTransform!=null)
        {
            var item=project.Find(selected);
            liveTransform.Text=Triplet(item.World.Translation);
            if (liveVisibility!=null) liveVisibility.Text=VisibilityText(item);
        }
        if (livePool!=null && project.TryReadSpawn(state.Revision,selected,out var instance,out var stats))
            livePool.Update(in instance,in stats);
        RefreshAnimation();
        if (liveBody!=null && project.TryReadBody(state.Revision,selected,out var pose)) RefreshMotion(in pose);
        var latest=tools.Status();
        foreach (var (script,fields) in observed)
        {
            var values=tools.Observe(latest.Revision,Number(selected),script);
            for (int i=0;i<fields.Length;i++)
            {
                var text=Format(values.Fields[i].Value);
                fields[i].Text=text;
                fields[i].ToolTip=text;
            }
        }
    }
}
