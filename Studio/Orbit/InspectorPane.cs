using System.Numerics;
using Avalonia.Automation;
using Avalonia.Interactivity;
using Cosmic.Tools;

namespace Cosmic.Studio;

internal sealed partial class InspectorPane : IDisposable
{
    internal readonly string Id;
    private readonly Session s;
    private readonly Thumbnails pictures;
    private readonly HashSet<string> folded=[];
    private readonly TextBox filter=Entry(hint:"Find a property…");
    private StackPanel? matchingSection;
    // Keep a small number of bound component layouts. No cache grows with
    // scene size. A change of target clears local text undo before rebinding.
    private sealed class Form
    {
        internal readonly StackPanel Sections=Column();
        internal readonly Border Name=Surface(new Border());
        internal readonly ScrollViewer Scroll;
        internal readonly Grid Page;
        internal readonly Dictionary<Property,Control> Fields=[];
        internal readonly Dictionary<Property,Slider> Sliders=[];
        internal readonly List<Slot> Slots=[];
        internal readonly List<Action> Rebind=[];
        internal readonly Dictionary<Property,Action> RebindField=[];
        internal readonly List<(string Key,string Title,Control Card)> Cards=[];
        internal Form()
        {
            Scroll=Ui.Scroll(Sections);
            Sections.Spacing=9;
            Sections.Margin=new(0,6,0,10);
            Page=Down("Auto,*",Name,Scroll);
        }
    }
    private readonly Grid pages=new();
    private readonly Dictionary<string,Form> forms=[];
    private Form current=new();
    private StackPanel sections=>current.Sections;
    private Border name=>current.Name;
    private readonly Button pin;
    private readonly TextBlock message=Label("",12,Warn);
    private string? lastRevision;
    private ulong[]? locked;
    private ulong[] ids=[];
    private SceneObject[] items=[];
    private string stamp="";
    internal readonly Control Root;
    internal readonly Control Header;
    internal Dictionary<Property,Control> Fields=>current.Fields;
    internal List<Slot> Slots=>current.Slots;
    internal ulong Target=>ids.LastOrDefault();
    internal bool Locked=>s.State.Playing ? liveLock!=null : locked!=null;

    internal InspectorPane(Session session,string id,Thumbnails pictures)
    {
        (s,Id)=(session,id);
        this.pictures=pictures;
        pin=IconButton("unlock","Lock Inspector to this selection",Lock);
        filter.IsVisible=false;
        filter.TextChanged+=(_,_)=>Refresh(true);
        filter.KeyDown+=(_,e)=>
        {
            if (e.Key!=Key.Escape) return;
            filter.Text="";
            filter.IsVisible=false;
            pin.Focus();
            e.Handled=true;
        };
        Header=Row(IconButton("search","Search components",()=>
        {
            filter.IsVisible=!filter.IsVisible;
            if (filter.IsVisible) filter.Focus(); else filter.Text="";
        }),pin);
        message.IsVisible=false;
        message.Margin=new(3,3);
        var page=Down("Auto,Auto,*",filter,message,pages);
        page.Margin=new(8,3,7,0);
        Root=page;
        s.Changed+=Changed;
        s.Tick+=LiveTick;
        s.SceneReplaced+=ReleaseLock;
        s.Edits.DraftChanged+=ShowDrafts;
        s.Edits.Discarded+=Discarded;
        Refresh();
    }
    internal void Lock()
    {
        if (!Locked && ids.Length>1024)
        {
            s.Report("Select up to 1,024 objects to pin their Inspector.");
            return;
        }
        if (s.State.Playing)
        {
            if (liveLock==null && ids.Length==0) return;
            liveLock=liveLock==null ? ids.ToArray() : null;
            UpdatePin();
            Refresh(true);
            return;
        }
        if (locked==null && ids.Length==0) return;
        locked=locked==null ? ids.ToArray() : null;
        pin.Content=Icon(locked==null ? "unlock" : "lock");
        pin.Background=locked==null ? Brushes.Transparent : Active;
        Refresh(true);
        SettingsChanged?.Invoke();
    }

    private void ReleaseLock()
    {
        locked=null;
        pin.Content=Icon("unlock");
        pin.Background=Brushes.Transparent;
        lastRevision=null;
        SettingsChanged?.Invoke();
    }

    private void Changed()=>Refresh();
    internal void RefreshProviders()
    {
        var focused=Fields.FirstOrDefault(pair=>pair.Value.IsFocused);
        var old=focused.Value as TextBox;
        int start=old?.SelectionStart ?? 0,end=old?.SelectionEnd ?? 0;
        Refresh(true);
        if (old==null || !Fields.TryGetValue(focused.Key,out var field) || field is not TextBox replacement ||
            old.Text!=replacement.Text || !replacement.IsEffectivelyVisible) return;
        replacement.Focus();
        replacement.SelectionStart=start;
        replacement.SelectionEnd=end;
    }
    private void ShowDrafts()
    {
        var pending=s.Edits.Drafts.Where(d=>d.Key.Panel==Id).ToArray();
        message.IsVisible=pending.Length!=0;
        if (pending.Length!=0) message.Text=$"{pending.Length} pending on #{pending[0].Key.Objects} · Edit → Review pending input";
    }
    private void Discarded(DraftKey key)
    {
        if (!s.State.Playing && key.Panel==Id && key.Objects==string.Join(',',ids) &&
            current.RebindField.TryGetValue(key.Property,out var rebind)) rebind();
    }
    internal void Refresh(bool force=false)
    {
        if (s.State.Playing && liveWorld!=s.State.Revision.Generation)
        {
            liveWorld=s.State.Revision.Generation;
            liveLock=s.State.InLevel ? null : locked;
            UpdatePin();
        }
        else if (!s.State.Playing && liveWorld!=null)
        {
            liveWorld=null;
            liveLock=null;
            TuningBoxes.Clear();
            liveUpdate=null;
            UpdatePin();
        }
        var next=(s.State.Playing ? liveLock : locked) ?? s.Selection.ToArray();
        var status=s.Tools.Status();
        if (!force && lastRevision==status.Revision && ids.SequenceEqual(next) && !status.Playing) return;
        bool newTarget=!ids.SequenceEqual(next);
        ids=next;
        stamp=lastRevision=status.Revision;
        if (force)
        {
            pages.Children.Clear();
            forms.Clear();
        }
        ShowDrafts();
        liveUpdate=null;
        if (!s.State.Playing && ids.Length>1024)
        {
            BindForm("summary",true);
            name.Child=Surface(Column(Label($"{ids.Length:N0} objects selected",14,Fore,true),
                Label("Use Scene handles for the whole selection. Inspect up to 1,024 at once.",13,Muted)),PanelBg,10);
            return;
        }
        if (ids.Length==0 || ids.Any(id=>!s.Tree.Objects.TryGetValue(id,out _)))
        {
            BindForm("empty",true);
            name.Child=Surface(Label(ids.Length==0 ? "Select an object to inspect" : "Locked target unavailable",13,Muted),PanelBg,10);
            return;
        }
        try
        {
            lock (s.Tools.Commands)
            {
                var now=s.Tools.Status();
                if (now.Playing!=s.State.Playing || s.Project.State.Revision.Generation!=s.State.Revision.Generation ||
                    !now.Playing && now.Revision!=stamp) {s.Invalidate();return;}
                if (now.Playing)
                {
                    stamp=lastRevision=now.Revision;
                    RuntimeForm(newTarget);
                    return;
                }
                items=ids.Select(s.Project.Find).ToArray();
                var item=items[0];
                lightProfile=items.Length==1 && item.Light!=null ? s.Tools.LampProfile(stamp,item.Id) : default;
                var scripts=item.Scripts.Where(id=>items.All(x=>x.Scripts.Contains(id))).ToArray();
                var fields=scripts.Select(script=>s.Tools.ScriptFields(script.ToString(),Target.ToString())).ToArray();
                var signature=string.Join('|',fields.Select(f=>$"{f.Script}.{f.Registered}."+
                    string.Join(',',f.Schema.Select(x=>$"{x.Field}.{x.Type}.{x.Name}.{x.Minimum}.{x.Maximum}"))));
                bool basis=items.All(x=>Matrix4x4.Decompose(x.Local,out _,out _,out _));
                bool emitter=items.Length==1 && item.Particles!=null;
                variantGroups=ReadVariantGroups();
                string key=$"{ids.Length}|{status.Playing}|{basis}|{items.Any(x=>x.Body!=null)}|{item.Mesh?.Materials.Length}|"+
                    $"{item.Camera!=null}|{item.Light!=null}|{lightProfile.IsSpot}|{lightProfile.IsDirectional}|{lightProfile.Shape}|{emitter}|{signature}";
                if (variantGroups.Length!=0)
                    key+=$"|variants {s.Versions.Assets} "+string.Join(',',variantGroups.Select(g=>g.Id));
                if (BindForm(key,newTarget))
                {
                    foreach (var update in current.Rebind) update();
                    sections.IsEnabled=!status.Playing && s.Ready;
                    name.IsEnabled=sections.IsEnabled;
                    return;
                }
                var heading=Across("39,*",Icon("cube",23),items.Length==1 ?
                    Field(new(PropertyKind.Name),"Object name") : Label($"{items.Length} objects selected",14,Fore,true));
                heading.Height=44;
                name.Child=heading;
                Transform(item);
                if (items.Length==1)
                {
                    if (item.Mesh!=null) Mesh(item.Mesh);
                    VariantSection();
                    if (item.Camera!=null) CameraSection();
                    if (item.Light!=null) LightSection();
                    if (emitter) ParticleSection();
                    if (item.Body!=null) Physics(item);
                }
                for (int i=0;i<scripts.Length;i++) Script(scripts[i],fields[i]);
                ArrangeCards();
                if (items.Length==1 && !status.Playing)
                {
                    var add=ActionButton(Row(Icon("add",18),Label("Add Component",15)),()=>s.Try(OpenComponents));
                    add.HorizontalAlignment=HorizontalAlignment.Stretch;
                    add.Height=36;
                    add.Margin=new(3,6,3,0);
                    add.Hint("Add Component");
                    sections.Children.Add(add);
                }
                sections.IsEnabled=!status.Playing && s.Ready;
                name.IsEnabled=sections.IsEnabled;
            }
        }
        catch (Exception e)
        {
            sections.Children.Add(Label(e.Message,12,ErrorBrush));
            s.Error(e);
        }
    }
    private void CameraSection()
    {
        Section("Camera","camera",body=>
        {
            var output=new ComboBox {ItemsSource=Enum.GetValues<CameraOutput>(),FontSize=13,MinHeight=27,Padding=new(6,2),
                HorizontalAlignment=HorizontalAlignment.Stretch};
            output.Hint("The highest priority Primary renders first. Overlays draw from low to high priority. Automatic is the fallback.");
            AutomationProperties.SetName(output,"Camera output");
            bool changing=false;
            void BindOutput()
            {
                changing=true;
                try {output.SelectedItem=items[0].Camera!.Settings.Output;}
                finally {changing=false;}
            }
            BindOutput();
            current.Rebind.Add(BindOutput);
            output.SelectionChanged+=(_,_)=>
            {
                if (changing || output.SelectedItem is not CameraOutput next || next==items[0].Camera!.Settings.Output) return;
                s.Try(()=>s.Edit((tools,_)=>
                {
                    var id=Target.ToString();
                    var parts=tools.Get(id).Objects[0].Components;
                    var camera=parts.Camera!;
                    return tools.SetComponents(stamp,id,parts with {Camera=camera with {Settings=camera.Settings with {Output=next}}});
                }));
                BindOutput();
            };
            Line(body,"Output",output);
            Line(body,"Priority",Field(new(PropertyKind.CameraPriority),"Camera priority"));
            Line(body,"Vertical FOV",Field(new(PropertyKind.CameraFov),"Field of view, degrees"));
            Line(body,"Ortho height",Field(new(PropertyKind.CameraOrthographicHeight),"World height for orthographic, 0 for perspective"));
            Line(body,"Near clip",Field(new(PropertyKind.CameraNearClip),"Near plane in world units"));
            Line(body,"Far clip",Field(new(PropertyKind.CameraFarClip),"Far plane in world units"));
            Line(body,"Aspect",Field(new(PropertyKind.CameraAspectRatio),"Authored width divided by height, 0 to match output"));
            Line(body,"View width",Field(new(PropertyKind.CameraWidth),"Fraction of display width"));
            Line(body,"View height",Field(new(PropertyKind.CameraHeight),"Fraction of display height"));
            Line(body,"View left",Field(new(PropertyKind.CameraX),"Horizontal offset from the left as a fraction of display width"));
            Line(body,"View top",Field(new(PropertyKind.CameraY),"Vertical offset from the top as a fraction of display height"));
        },"Camera");
    }

    private bool BindForm(string key,bool resetScroll)
    {
        bool reused=forms.TryGetValue(key,out var form);
        if (!reused)
        {
            if (forms.Count==4)
            {
                var oldest=forms.First(p=>p.Value!=current);
                pages.Children.Remove(oldest.Value.Page);
                forms.Remove(oldest.Key);
            }
            form=forms[key]=new Form();
            pages.Children.Add(form.Page);
        }
        if (current!=form)
        {
            current.Page.IsVisible=false;
            current=form!;
            current.Page.IsVisible=true;
        }
        if (resetScroll) current.Scroll.Offset=default;
        return reused;
    }
    private void Section(string title,string icon,Action<StackPanel> build,string? removable=null)
    {
        string key=removable ?? title;
        bool collapsed=folded.Contains(key) && string.IsNullOrEmpty(filter.Text);
        var content=Column();
        content.Margin=new(11,7,10,9);
        if (!collapsed)
        {
            if (!string.IsNullOrEmpty(filter.Text) && title.Contains(filter.Text,StringComparison.OrdinalIgnoreCase))
                matchingSection=content;
            try {build(content);}
            finally {matchingSection=null;}
        }
        if (!string.IsNullOrEmpty(filter.Text) && content.Children.Count==0 &&
            !title.Contains(filter.Text,StringComparison.OrdinalIgnoreCase)) return;
        var heading=ActionButton(Row(Icon(collapsed ? "right" : "down",15),Icon(icon,19),Label(title,15,Fore,true)),()=>
        {
            if (!folded.Add(key)) folded.Remove(key);
            Refresh(true);
        },title,true);
        heading.HorizontalAlignment=HorizontalAlignment.Stretch;
        heading.HorizontalContentAlignment=HorizontalAlignment.Left;
        heading.Height=34;
        heading.Padding=new(6,0);
        var head=Across("*,Auto",heading);
        if (removable!=null && items.Length==1)
        {
            var button=IconButton("more","Component options",()=>{});
            var remove=new MenuItem{Header="Remove "+title};
            ulong id=0;
            string expected="";
            remove.Click+=(_,_)=>s.Try(()=>s.Edits.Component(expected,id,removable,true));
            button.ContextMenu=new(){ItemsSource=new[]{remove}};
            button.ContextMenu.Opening+=(_,_)=>{id=Target;expected=stamp;};
            button.Click+=(_,_)=>button.ContextMenu.Open(button);
            Grid.SetColumn(button,1);
            head.Children.Add(button);
        }
        var header=Surface(head,Group);
        var card=Surface(collapsed ? header : Down("Auto,Auto",header,content),Strip,0,6);
        current.Cards.Add((key,title,card));
        sections.Children.Add(card);
    }
    private void Line(StackPanel body,string title,Control value)
    {
        if (body!=matchingSection && !string.IsNullOrEmpty(filter.Text) && !title.Contains(filter.Text,StringComparison.OrdinalIgnoreCase)) return;
        var label=Label(title,14);
        label.Hint(title);
        var row=Across("0.38*,1*",label,value);
        row.MinHeight=27;
        bool compact=false;
        row.SizeChanged+=(_,e)=>
        {
            bool narrow=e.NewSize.Width<283 && e.NewSize.Width>0;
            if (narrow==compact) return;
            compact=narrow;
            row.RowDefinitions=new(compact ? "20,Auto" : "Auto");
            row.ColumnDefinitions=new(compact ? "*" : "0.38*,1*");
            Grid.SetRow(value,compact ? 1 : 0);
            Grid.SetColumn(value,compact ? 0 : 1);
        };
        body.Children.Add(row);
    }
    private void VectorLine(StackPanel body,string title,PropertyKind kind,bool enabled=true)
    {
        string channels=kind==PropertyKind.Intensity ? "RGB" : "XYZ";
        var vector=new Grid {ColumnDefinitions=new("*,*,*")};
        for (int i=0;i<3;i++)
        {
            var axis=Label(channels[i].ToString(),13,AxisColors[i],true);
            axis.HorizontalAlignment=HorizontalAlignment.Center;
            var value=Field(new(kind,i),title+" "+channels[i]);
            value.IsEnabled=enabled;
            var part=Across("18,*",axis,value);
            Grid.SetColumn(part,i);
            vector.Children.Add(part);
        }
        Line(body,title,vector);
    }
    private void Transform(SceneObject item)
    {
        Section("Transform","move",body=>
        {
            bool basis=items.All(x=>Matrix4x4.Decompose(x.Local,out _,out _,out _));
            VectorLine(body,"Position",PropertyKind.Position);
            VectorLine(body,"Rotation",PropertyKind.Rotation,basis);
            VectorLine(body,"Scale",PropertyKind.Scale,basis && items.All(x=>x.Body==null));
        });
    }
    private Control Field(Property p,string title,string? placeholder=null,bool multiline=false)
    {
        var edit=s.Edits.Bind(Id,items,p);
        bool mixed=edit.Originals.Any(x=>x!=edit.Originals[0]);
        var box=Entry(edit.Text,mixed ? "Mixed" : placeholder);
        box.Hint(title+" · Enter to commit, Esc to revert");
        AutomationProperties.SetName(box,title);
        box.Padding=new(4,1);
        box.Height=p.Kind==PropertyKind.Name ? 32 : 27;
        box.FontSize=(p.Kind switch {PropertyKind.Name=>15,PropertyKind.Intensity=>12,_=>13.5})*LabelScale;
        box.MinWidth=0;
        if (multiline)
        {
            box.AcceptsReturn=true;
            box.TextWrapping=TextWrapping.Wrap;
            box.Height=82;
            box.VerticalContentAlignment=VerticalAlignment.Top;
            box.Hint(title+" · Ctrl+Enter to commit, Esc to revert");
        }
        if (p.Kind is PropertyKind.Position or PropertyKind.Scale or PropertyKind.Rotation or PropertyKind.Intensity)
            box.TextAlignment=TextAlignment.Center;
        if (p.Kind==PropertyKind.Name) {box.Height=30;box.FontSize=14;}
        bool changing=false;
        void Flag()
        {
            box.BorderBrush=s.Edits.PendingField(edit) ? Warn : box.IsFocused ? Fore : Rule;
        }
        void Rebind()
        {
            var next=s.Edits.Bind(Id,items,p);
            changing=true;
            try
            {
                if (edit.Key!=next.Key || box.Text!=next.Text)
                {
                    box.IsUndoEnabled=false;
                    try { box.Text=next.Text; } finally { box.IsUndoEnabled=true; }
                    box.PlaceholderText=next.Originals.Any(x=>x!=next.Originals[0]) ? "Mixed" : placeholder;
                }
                edit=next;
                Flag();
            }
            finally {changing=false;}
        }
        current.Rebind.Add(Rebind);
        current.RebindField[p]=Rebind;
        Flag();
        box.LostFocus+=(_,_)=>Flag();
        box.GotFocus+=(_,_)=>box.SelectAll();
        box.PropertyChanged+=(_,e)=>
        {
            if (changing || e.Property!=TextBox.TextProperty) return;
            s.Edits.Propose(edit,box.Text ?? "");
            Flag();
        };
        box.AddHandler(InputElement.KeyDownEvent,(_,e)=>
        {
            if (e.Key==Key.Return && (!multiline || e.KeyModifiers.HasFlag(KeyModifiers.Control)))
            {
                e.Handled=true;
                s.Try(()=>
                {
                    s.Edits.Commit(edit);
                    Refresh();
                });
            }
            if (e.Key==Key.Escape)
            {
                e.Handled=true;
                s.Edits.Discard(edit);
                lastRevision=null;
                Refresh();
            }
        },RoutingStrategies.Tunnel);
        Fields[p]=box;
        return box;
    }

    private void Mesh(MeshComponent mesh)
    {
        Section("Mesh Filter","cube",body=>Line(body,"Mesh",RefField(new(Target,stamp,RefKind.Mesh),mesh.Asset)),"Mesh");
        MotionSection();
        Section("Mesh Renderer","grid",body=>
        {
            const string key="Mesh.Materials";
            bool searching=!string.IsNullOrEmpty(filter.Text);
            if (!searching)
            {
                bool closed=folded.Contains(key);
                var fold=ActionButton(Row(Icon(closed ? "right" : "down",14),Label("Materials",14)),()=>
                {
                    if (!folded.Add(key)) folded.Remove(key);
                    Refresh(true);
                },"Toggle material slots",true);
                fold.HorizontalAlignment=HorizontalAlignment.Left;
                fold.Padding=new(0,1);
                body.Children.Add(fold);
                if (closed) return;
            }
            for (int i=0;i<mesh.Materials.Length;i++)
            {
                int before=body.Children.Count;
                var title=searching && "Materials".Contains(filter.Text!,StringComparison.OrdinalIgnoreCase) ? "Material "+i : "Element "+i;
                Line(body,title,RefField(new(Target,stamp,RefKind.Material,i),mesh.Materials[i]));
                if (body.Children.Count>before) body.Children[^1].Margin=new(20,0,0,0);
            }
        });
    }

    private Control RefField(Slot slot,ulong assigned)
    {
        if (slot.Kind is RefKind.Object or RefKind.Sound && ids.Length>1) slot=slot with {Group=ids.ToArray()};
        int index=Slots.Count;
        Slots.Add(slot);
        var kind=slot.Kind;
        string icon=ReferenceIcon(kind);
        string Resolve(ulong assigned)=>assigned==0 ? "None" : kind==RefKind.Object ?
            (s.Tree.Objects.TryGetValue(assigned,out var node) ? node.Label : $"Missing #{assigned}") :
            kind==RefKind.Sound ? (s.Project.Sounds?.TryFind(assigned,out var clip)==true ? clip.Name : $"Missing #{assigned}") :
            (s.Assets.FirstOrDefault(x=>x.Id==assigned && x.Kind==(kind==RefKind.Mesh ? AssetKind.Mesh : AssetKind.Material))?.Name
                ?? $"Missing #{assigned}");
        string text=Resolve(assigned);
        var circle=IconButton("pick","Choose "+kind,()=>s.Try(()=>OpenPicker(slot)),17);
        circle.Padding=new(5,1);
        var label=Label($"{text} ({kind})",13);
        var art=new Border{Margin=new(0,0,4,0)};
        var catalog=s.Assets;
        void UpdateArt()
        {
            catalog=s.Assets;
            art.Child=kind==RefKind.Material && catalog.FirstOrDefault(x=>x.Kind==AssetKind.Material && x.Id==assigned) is { } asset
                ? pictures.Tile(asset,23) : Icon(icon,17);
        }
        UpdateArt();
        var row=Across("27,*,28",art,label,circle);
        row.Margin=new(5,0,0,0);
        var field=Surface(row,Inset,0,4);
        field.BorderBrush=Rule;
        field.BorderThickness=new(1);
        field.Hint($"{text} ({kind}) · #{assigned}");
        References.Target(field,s,slot);
        current.Rebind.Add(()=>
        {
            slot=slot with { Object=Target,Revision=stamp,Group=ids.Length>1 ? ids.ToArray() : null };
            field.Tag=Slots[index]=slot;
            ulong id=slot.Kind switch
            {
                RefKind.Mesh=>items[0].Mesh!.Asset,
                RefKind.Material=>items[0].Mesh!.Materials[slot.Index],
                RefKind.Sound=>SoundId(s.Project.GetScriptFields(Target,slot.Script).FirstOrDefault(v=>v.Id==slot.Field).Text),
                _=>s.Project.GetScriptFields(Target,slot.Script).FirstOrDefault(v=>v.Id==slot.Field).Target
            };
            if (id==assigned && catalog==s.Assets && kind!=RefKind.Object && text==Resolve(id)) return;
            assigned=id;
            text=Resolve(id);
            if (kind==RefKind.Material) UpdateArt();
            label.Text=$"{text} ({kind})";
            field.Hint($"{text} ({kind}) · #{assigned}");
        });
        if (kind is RefKind.Object or RefKind.Sound && items.Length>1)
        {
            void ShowGroup()
            {
                var previous=s.Edits.Bind(Id,items,new(PropertyKind.Script,Script:slot.Script,Field:slot.Field)).Originals;
                if (previous.Any(v=>v!=previous[0]))
                {
                    label.Text=$"Mixed ({kind})";
                    field.Hint("Assign a reference across this selection");
                }
            }
            ShowGroup();
            current.Rebind.Add(ShowGroup);
        }
        return field;
    }

    private static string ReferenceIcon(RefKind kind)=>kind switch
    {
        RefKind.Material=>"material", RefKind.Sound=>"audio", _=>"cube"
    };
    private static ulong SoundId(string? value)=>ulong.TryParse(value,out var id) ? id : 0;

    internal Picker<Reference> ReferencePicker(Slot slot)
    {
        var picker=new Picker<Reference>("Choose "+slot.Kind,()=>
            s.Edits.Compatible(slot).Select(x=>new Choice<Reference>(x.Label,$"{x.Kind}  #{x.Id}",x,
                ReferenceIcon(x.Kind))),r=>s.Try(()=>s.Edits.Assign(slot,r)),
            slot.Kind==RefKind.Object ? Objects : null);
        void Check()
        {
            if (s.Tools.Status().Revision!=slot.Revision || Target!=slot.Object)
                picker.Stale("Selection or scene changed. Reopen this picker.");
        }
        picker.Opened+=(_,_)=>{s.Changed+=Check;Check();};
        picker.Closed+=(_,_)=>s.Changed-=Check;
        return picker;
    }
    internal async Task<System.Collections.IList> Objects(string query,CancellationToken token)
    {
        var tree=s.Tree;
        var version=tree.Version.Outline;
        VisibleRanks? results=null;
        bool exact=Hierarchy.IsExact(query,out ulong id);
        int single=exact && tree.Objects.TryGetValue(id,out var found) ? tree.Rank(found.Slot) : -1;
        if (!exact && query.Length>0)
        {
            var filter=new NameSearch(tree,query);
            using var cancel=token.Register(filter.Cancel);
            results=tree.Objects.Count>4000 ? await Task.Run(filter.Run,token) : filter.Run();
            token.ThrowIfCancellationRequested();
            if (tree!=s.Tree || tree.Version.Outline!=version) throw new InvalidOperationException("The Hierarchy changed.");
        }
        int offset=(exact && id==0 || !exact && "None".Contains(query,StringComparison.OrdinalIgnoreCase)) ? 1 : 0;
        int count=exact ? single<0 ? 0 : 1 : results?.Count ?? tree.Objects.Count;
        return new IndexedItems<Choice<Reference>>(count+offset,row=>
        {
            if (row<offset) return new("None","Clear object reference",new(RefKind.Object,0,"None"),Row:row);
            int rank=exact ? single : results?.At(row-offset) ?? (row-offset);
            var node=tree.At(tree.Order(rank).Slot);
            return new(node.Label,$"Object  #{node.Id}",new(RefKind.Object,node.Id,node.Label),
                node.Camera ? "camera" : node.Light ? "light" : "cube",row);
        });
    }
    private void OpenPicker(Slot slot)=>ReferencePicker(slot).Show((Window)TopLevel.GetTopLevel(Root)!);

    private void Script(ulong script,Cosmic.Tools.Inspector schema)
    {
        var id=script.ToString();
        string title=s.Project.ScriptTypes.FirstOrDefault(x=>x.Id==script).Name?.Split('.').Last() ?? $"Missing #{id}";
        var custom=schema.Registered ? s.Extensions?.Describe(script,title,schema.Schema,ScriptChoice(script)) : null;
        Section(custom?.Title ?? title+" (Script)","script",body=>
        {
            if (!schema.Registered) body.Children.Add(Label("Unregistered · saved values retained",12,Warn));
            if (custom?.Description is { } description)
            {
                var info=Label(description,12,Muted);
                info.TextWrapping=TextWrapping.Wrap;
                body.Children.Add(info);
            }
            var ordered=custom==null ? schema.Schema : custom.Fields.Select(p=>schema.Schema.Single(f=>f.Field.ToString()==p.Id));
            foreach (var field in ordered)
            {
                var customField=custom?.Fields.Single(p=>p.Id==field.Field.ToString());
                var value=schema.Values.FirstOrDefault(x=>x.Field==field.Field);
                var property=new Property(PropertyKind.Script,Script:script,Field:field.Field);
                var display=ScriptChoice(script)=="builtin" ? null : s.Extensions?.Drawer(script,field,schema.Schema);
                Control editor;
                if (field.Asset==nameof(AssetKind.Sound))
                    editor=RefField(new(Target,stamp,RefKind.Sound,Script:script,Field:field.Field),SoundId(value?.Text));
                else if (field.Type=="target")
                    editor=RefField(new(Target,stamp,RefKind.Object,Script:script,Field:field.Field),ulong.Parse(value?.Target ?? "0"));
                else if (field.Type=="vector") editor=ScriptVector(property,field);
                else if (field.Type=="boolean")
                {
                    var bound=s.Edits.Bind(Id,items,property);
                    var check=new CheckBox {IsChecked=bound.Text.Length==0 ? null : bool.Parse(bound.Text),
                        Content=ToggleLabel(bound),MinHeight=22,Height=25,FontSize=12};
                    static string? ToggleLabel(FieldEdit edit)=>edit.Text.Length==0 ?
                        edit.Originals.Any(x=>x!=edit.Originals[0]) ? "Mixed" : "Default" : null;
                    current.Rebind.Add(()=>
                    {
                        bound=s.Edits.Bind(Id,items,property);
                        check.IsChecked=bound.Text.Length==0 ? null : bool.Parse(bound.Text);
                        check.Content=ToggleLabel(bound);
                    });
                    check.Click+=(_,_)=>s.Try(()=>
                    {
                        s.Edits.Propose(bound,check.IsChecked==true ? "true" : "false");
                        s.Edits.Commit(bound);
                    });
                    editor=Fields[property]=check;
                }
                else editor=Field(property,field.Name,"Default",display?.Kind==Cosmic.Editor.UI.Drawer.Multiline);
                if (field.Minimum!=null || field.Maximum!=null)
                    editor.Hint($"{field.Name} · {field.Minimum} … {field.Maximum}");
                var reset=new MenuItem {Header="Use script default"};
                string expected="";
                ComponentPatch[] targets=[];
                reset.Click+=(_,_)=>s.Try(()=>s.Edit((tools,_)=>tools.PatchScriptFields(expected,targets)));
                editor.ContextMenu=new(){ItemsSource=new[]{reset}};
                editor.ContextMenu.Opening+=(_,_)=>
                {
                    expected=stamp;
                    targets=ids.Select(o=>new ComponentPatch(o.ToString(),id,Reset:[field.Field])).ToArray();
                    reset.IsEnabled=!s.Edits.PendingField(s.Edits.Bind(Id,items,property));
                };
                ScriptRow(body,customField?.Label ?? field.Name,editor,display,field,property,script,customField?.Help);
            }
        },id);
    }

    private void Physics(SceneObject item)
    {
        var body=s.Tools.Get(item.Id.ToString()).Objects[0].Body!;
        Section("Rigid Body","cube",panel=>
        {
            var motion=Label(body.Motion);
            var collider=Label(body.Collider.Type);
            var friction=Label(EditService.Number(body.Friction));
            Line(panel,"Motion",motion);
            Line(panel,"Collider",collider);
            Line(panel,"Friction",friction);
            panel.Children.Add(ActionButton("Edit physics…",()=>s.InspectPhysics?.Invoke(Target)));
            current.Rebind.Add(()=>
            {
                var currentBody=s.Tools.Get(Target.ToString()).Objects[0].Body!;
                motion.Text=currentBody.Motion;
                collider.Text=currentBody.Collider.Type;
                friction.Text=EditService.Number(currentBody.Friction);
            });
        },"Rigid body");
    }
    internal Picker<string> ComponentPicker()
    {
        var target=items[0];
        var expected=stamp;
        bool emitter=target.Particles!=null;
        IEnumerable<Choice<string>> Choices()
        {
            if (target.Camera==null) yield return new("Camera","Built-in","Camera","camera");
            if (!emitter) yield return new("GPU particles","Built-in","Particles","move");
            if (target.Light==null)
            {
                yield return new("Point light","Built-in","Light","light");
                yield return new("Spotlight","Built-in","Spotlight","light");
            }
            if (target.Mesh==null && s.Assets.Any(x=>x.Kind==AssetKind.Mesh) && s.Assets.Any(x=>x.Kind==AssetKind.Material))
                yield return new("Mesh Renderer","Built-in","Mesh");
            if (target.Body==null && target.CanHostBody) yield return new("Rigid body","Physics","Rigid body");
            foreach (var t in s.Project.ScriptTypes.Where(t=>!target.Scripts.Contains(t.Id)))
                yield return new(t.Name,"C# script",t.Id.ToString(),"script");
        }
        return new("Add Component",Choices,key=>s.Try(()=>s.Edits.Component(expected,target.Id,key)));
    }
    private void OpenComponents()=>ComponentPicker().Show((Window)TopLevel.GetTopLevel(Root)!);
    public void Dispose()
    {
        s.Changed-=Changed;
        s.Tick-=LiveTick;
        s.SceneReplaced-=ReleaseLock;
        s.Edits.DraftChanged-=ShowDrafts;
        s.Edits.Discarded-=Discarded;
    }
}
