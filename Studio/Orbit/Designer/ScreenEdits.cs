using Avalonia.Controls.Templates;
using Avalonia.Interactivity;
using Cosmic.UI;
using System.Globalization;
using System.Xml.Linq;
using Component=Cosmic.UI.Component;

namespace Cosmic.Studio;

internal sealed partial class DesignerPane
{
    private sealed record Drag(DesignerPane Owner,ScreenDraft Draft,long Version,Kind Kind);
    private static readonly DataFormat<Drag> DragFormat=DataFormat.CreateInProcessFormat<Drag>("cosmic.screen");
    private bool syncing,fields;
    private static string Number(float value)=>value.ToString("0.###",CultureInfo.InvariantCulture);
    private void Palette()
    {
        foreach (var (kind,icon) in new[]{(Kind.Panel,"layers"),(Kind.Label,"file"),(Kind.Button,"select"),
            (Kind.TextInput,"textInput"),(Kind.Progress,"scale"),(Kind.AssetPicker,"pick")})
        {
            var control=IconButton(icon,"Add or drag "+kind,()=>s.Try(()=>Add(kind)),15);
            control.MinWidth=25;
            control.Padding=new(4);
            palette.Children.Add(control);
            PointerPressedEventArgs? press=null;
            Point point=default;
            control.AddHandler(InputElement.PointerPressedEvent,(_,e)=>
            {
                if (Editable && e.GetCurrentPoint(control).Properties.IsLeftButtonPressed) {press=e;point=e.GetPosition(control);}
            },RoutingStrategies.Tunnel);
            control.AddHandler(InputElement.PointerReleasedEvent,(_,_)=>press=null,RoutingStrategies.Tunnel);
            control.PointerCaptureLost+=(_,_)=>press=null;
            control.AddHandler(InputElement.PointerMovedEvent,async (_,e)=>
            {
                if (!Editable || press==null || !e.GetCurrentPoint(control).Properties.IsLeftButtonPressed ||
                    ((Vector)(e.GetPosition(control)-point)).Length<5) return;
                var start=press;
                press=null;
                using var data=new DataTransfer();
                data.Add(DataTransferItem.Create(DragFormat,new Drag(this,Current,Version,kind)));
                try {await DragDrop.DoDragDropAsync(start,data,DragDropEffects.Copy);}
                catch (Exception ex) {s.Error(ex);}
            },RoutingStrategies.Tunnel);
        }
        outline.ItemTemplate=new FuncDataTemplate<Choice<string>>((item,_)=>
        {
            if (item==null) return null;
            var row=Across("20,*",Icon(item.Icon,13,Muted),Label(item.Name,12));
            row.Height=23;
            row.Margin=new(Math.Min(54,item.Row*8),0,0,0);
            return row.Hint(item.Detail);
        });
        outline.SelectionChanged+=(_,_)=>{if (!syncing && outline.SelectedItem is Choice<string> item) Select(item.Value);};
    }
    private void BindDrop()
    {
        var canvas=Preview.Handles;
        DragDrop.SetAllowDrop(canvas,true);
        void Inspect(DragEventArgs args,bool drop)
        {
            var data=args.DataTransfer.TryGetValue(DragFormat);
            bool valid=Editable && data?.Owner==this && data.Draft==Document && data.Version==Version;
            args.DragEffects=valid ? DragDropEffects.Copy : DragDropEffects.None;
            args.Handled=true;
            if (drop && valid)
            {
                var point=args.GetPosition(canvas);
                s.Try(()=>Add(data!.Kind,point));
            }
        }
        DragDrop.AddDragOverHandler(canvas,(_,e)=>Inspect(e,false));
        DragDrop.AddDropHandler(canvas,(_,e)=>Inspect(e,true));
    }
    private Component? outlined;
    private void Outline()
    {
        var c=Component;
        syncing=true;
        try
        {
            if (outlined!=c)
            {
                var rows=new List<Choice<string>>();
                var ends=new Stack<int>();
                if (c!=null) for (int i=0;i<c.Count;i++)
                {
                    while (ends.Count!=0 && ends.Peek()<=i) ends.Pop();
                    var id=c.Id(i);
                    var icon=c.Control(i) switch {Kind.Label=>"file",Kind.Panel=>"layers",Kind.Button=>"select",
                        Kind.TextInput=>"textInput",Kind.Progress=>"scale",_=>"pick"};
                    rows.Add(new(id[(id.LastIndexOf('.')+1)..],id+" · "+c.Control(i),id,icon,ends.Count));
                    ends.Push(c.After(i));
                }
                outline.ItemsSource=rows;
                outlined=c;
            }
            if (c!=null && Selected!="")
            {
                int index=c.Index(Selected);
                outline.SelectedIndex=index;
                if (Visible) outline.ScrollIntoView(index);
            }
        }
        finally {syncing=false;}
    }
    internal void Change(Func<UiDocument,string> update,string? select=null)
    {
        if (!Editable) throw new InvalidOperationException("Finish testing or text editing before changing the layout.");
        Current.Apply(update,select);
        alert=null;
        Refresh();
    }
    internal void Move(string id,Box bounds,float x,float y,bool resize,long version)
    {
        s.Try(()=>
        {
            if (version!=Version || Selected!=id) throw new InvalidOperationException("Layout changed during the gesture.");
            var doc=Current.Live;
            var rule=doc.Component.Rule(doc.Component.Index(id));
            if (resize)
                Change(d=>d.Set(id,shared,("width",Number(Math.Max(1,bounds.Width+x))),
                    ("height",Number(Math.Max(1,bounds.Height+y))),("grow","0")));
            else Change(d=>d.Set(id,shared,("x",Number(rule.X+x)),("y",Number(rule.Y+y))));
        });
    }
    internal void Remove()=>s.Try(()=>
    {
        if (drafts.Count!=0) throw new InvalidOperationException("Finish pending fields before deleting.");
        Change(d=>d.Delete(Selected,shared));
    });
    private void Order(int step)=>Change(d=>d.Reorder(Selected,shared,step));
    private void PickParent()
    {
        var doc=Current.Live;
        string original=Selected;
        bool editShared=shared;
        var panels=doc.Origins.Where(x=>x.Value.Node.Name=="Panel").Select(x=>new Choice<string>(x.Key,
            "Panel",x.Key,"layers")).ToArray();
        new Picker<string>("Choose parent",()=>panels,target=>s.Try(()=>
        {
            if (doc!=Current.Live || original!=Selected) throw new IOException("Layout selection changed.");
            Change(d=>d.Reparent(original,editShared,target));
        })).Show(Owner);
    }
    private string NextId(string basis)
    {
        var used=Current.Live.Xml.Descendants().Attributes("id").Select(a=>a.Value).ToHashSet(StringComparer.Ordinal);
        for (int i=1;i<=8193;i++) if (!used.Contains(basis+i)) return basis+i;
        throw new InvalidOperationException("No available control ID.");
    }
    internal void Add(Kind kind,Point? drop=null,string? name=null)
    {
        if (drop.HasValue) Preview.Stage.UpdateLayout();
        var doc=Current.Live;
        var c=doc.Component;
        int target=c.Index(Selected);
        int parent=-1;
        for (int i=0;i<c.Count;i++)
        {
            if (c.Control(i)!=Kind.Panel || !shared && doc.Origins[c.Id(i)].Use!=null) continue;
            bool valid=drop is {} p ? Preview.Region(i).Visible.Contains((float)p.X,(float)p.Y) : i<=target && target<c.After(i);
            if (valid) parent=i;
        }
        if (parent<0) throw new InvalidOperationException("Select a panel or choose Template mode.");
        var rule=c.Rule(parent);
        var area=Preview.Region(parent).Area.Inset(rule.Padding);
        string id=name ?? NextId(kind.ToString().ToLowerInvariant());
        var node=new XElement(kind.ToString(),new XAttribute("id",id));
        void Set(string key,object value)=>node.SetAttributeValue(key,value);
        Set("width",kind==Kind.Panel ? 240 : 154);
        Set("height",kind switch {Kind.Panel=>160,Kind.Progress=>10,_=>38});
        if (drop is {} point)
        {
            Set("x",Math.Round(point.X-area.X));
            Set("y",Math.Round(point.Y-area.Y));
            if (rule.Flow!=Flow.Anchor) Set("overlay",true);
        }
        else if (rule.Flow==Flow.Anchor) {Set("x",20);Set("y",20);}
        if (kind!=Kind.Label) {Set("fill",kind==Kind.Button ? "#236568" : "#1B3448");Set("radius",7);}
        switch (kind)
        {
            case Kind.Label: Set("text","Label");break;
            case Kind.Button: Set("text","Activate");Set("action",s.Project.Actions.Buttons.FirstOrDefault()?.Id ?? 1);break;
            case Kind.AssetPicker: Set("text","Select asset");break;
            case Kind.Progress: Set("value",.62);Set("ink","#EDBC6B");break;
        }
        string container=c.Id(parent);
        Change(d=>d.Insert(container,shared,node),container[..(container.LastIndexOf('.')+1)]+id);
    }
    private async Task MakeTemplate()
    {
        var doc=Current.Live;
        string id=Selected;
        string? value=await Prompt(Owner,"Copy as template","Reusable template name","card","Copy");
        if (value==null || doc!=Current.Live) return;
        Change(d=>d.Template(id,value));
    }
    private void UseTemplate()
    {
        var doc=Current.Live;
        string parent=Selected;
        var list=doc.TemplateNames.Select(t=>new Choice<string>(t,"Template",t,"grid")).ToArray();
        if (list.Length==0) throw new InvalidOperationException("Make a template from a panel first.");
        new Picker<string>("Add template",()=>list,value=>s.Try(()=>
        {
            if (doc!=Current.Live || parent!=Selected) throw new IOException("Layout changed.");
            Change(d=>d.Insert(parent,shared,new XElement("Use",new XAttribute("id",NextId("instance")),new XAttribute("template",value))));
        })).Show(Owner);
    }

    private async Task AnimateElement()
    {
        var doc=Current.Live;
        string id=Selected;
        var kind=doc.Component.Control(doc.Component.Index(id));
        string? value=await Prompt(Owner,"Animate "+id,"Property, start, end, duration in ticks",kind switch
        {Kind.Progress=>"Value 0 1 120",Kind.Label=>"InkOpacity 0.4 1 120",_=>"FillOpacity 0.3 1 120"},"Ping-pong");
        if (value==null || doc!=Current.Live) return;
        string[] fields=value.Split(' ',StringSplitOptions.RemoveEmptyEntries);
        if (fields.Length!=4 || !Enum.TryParse<AnimatedValue>(fields[0],out var property) ||
            !float.TryParse(fields[1],NumberStyles.Float,CultureInfo.InvariantCulture,out float from) ||
            !float.TryParse(fields[2],NumberStyles.Float,CultureInfo.InvariantCulture,out float to) ||
            !int.TryParse(fields[3],out int duration))
            throw new InvalidDataException("Expected Value, InkOpacity, FillOpacity or Radius with numeric values and ticks.");
        Change(d=>d.Animate(id,property,from,to,duration,true,true));
    }
    private void Inspect()
    {
        fields=true;
        try {Populate();}
        finally {fields=false;}
    }
    private void Populate()
    {
        var items=properties.Children;
        items.Clear();
        if (Component is not {} c || Selected=="") return;
        int i=c.Index(Selected);
        Kind kind=c.Control(i);
        var id=Selected;
        items.Add(Label(kind.ToString(),15,Fore,true));
        items.Add(Label(id,12,Muted).Hint(id));
        if (custom!=null)
        {
            var style=c.Style(i);
            items.Add(Label("C# preview",13,Warn,true));
            items.Add(Label(style.Text).Hint(style.Text));
            items.Add(Label($"Action {style.Action}   ·   {style.Binding}",12,Muted));
            var area=Preview.Region(i).Area;
            items.Add(Label($"{Number(area.Width)} × {Number(area.Height)}",12));
            return;
        }
        if (Document is not {LastGood:{} doc}) return;
        if (doc.Origins[id].Use!=null)
        {
            share.Content=shared ? "Editing template" : "Editing instance";
            items.Add(share);
        }
        if (kind==Kind.Panel) items.Add(Row(Job("Template…",MakeTemplate),Tool("Use…",UseTemplate)));
        items.Add(Job("Animate…",AnimateElement));
        void Section(string label)
        {
            var title=Label(label,13,Fore,true);
            title.Margin=new(0,7,0,3);
            items.Add(title);
        }
        bool edit=shared;
        void Input(string name)
        {
            string original=doc.Property(id,name,edit) ?? "";
            var key=(id,name,edit);
            string hint=doc.Origins[id].Style?.Attribute(name)?.Value ?? "inherit";
            var entry=Entry(drafts.GetValueOrDefault(key,original),hint);
            entry.Name=name;
            entry.IsReadOnly=Document.Error!=null || Busy;
            entry.Hint("Enter applies. Escape restores. Empty removes the property.");
            entry.TextChanged+=(_,_)=>
            {
                if (fields || !entry.IsEffectivelyVisible || doc!=Document?.LastGood) return;
                if ((entry.Text ?? "")!=original) drafts[key]=entry.Text ?? "";
                else drafts.Remove(key);
                entry.BorderBrush=drafts.ContainsKey(key) ? Warn : Rule;
                Caption();
            };
            entry.KeyDown+=(_,e)=>
            {
                if (e.Key is not (Key.Return or Key.Escape)) return;
                e.Handled=true;
                if (e.Key==Key.Escape) {entry.Text=original;drafts.Remove(key);Caption();return;}
                s.Try(()=>
                {
                    if (doc!=Current.LastGood || id!=Selected || edit!=shared) throw new IOException("Select the original field again.");
                    string value=entry.Text ?? "";
                    Change(d=>d.Set(id,edit,(name,value=="" ? null : value)));
                    drafts.Remove(key);
                    Caption();
                });
            };
            items.Add(Across("74,*",Label(name,12,Muted),entry));
        }
        Section("Content");
        if (kind is Kind.Label or Kind.Button or Kind.AssetPicker or Kind.TextInput) Input("text");
        if (kind==Kind.Button) {Input("action");Input("shortcut");}
        if (i==0) Input("minHeight");
        if (kind==Kind.Progress) Input("value");
        Input("bind");
        Input("style");
        if (i!=0)
        {
            Section("Placement");
            foreach (var key in new[]{"x","y","width","height","anchorX","anchorY","pivotX","pivotY","overlay","margin","grow","aspect",
                "minWidth","maxWidth","minHeight","maxHeight"}) Input(key);
        }
        if (kind==Kind.Panel)
        {
            Section("Children");
            foreach (var key in new[]{"flow","columns","padding","gap","clip"}) Input(key);
        }
        Section("Appearance");
        if (kind!=Kind.Label) {Input("fill");Input("radius");}
        if (kind!=Kind.Panel) Input("ink");
        if (kind is Kind.Button or Kind.Label or Kind.AssetPicker or Kind.TextInput) {Input("size");Input("font");}
        if (kind==Kind.TextInput) Input("rtl");
        if (kind==Kind.Label) {Input("align");Input("wrap");Input("rtl");}
        Input("focus");
    }
}
