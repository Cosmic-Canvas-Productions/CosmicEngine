using System.Globalization;
using Avalonia.Automation;
using Avalonia.Interactivity;
using Cosmic.Tools;
using Sdk=Cosmic.Editor.UI;

namespace Cosmic.Studio;
internal sealed partial class ExtensionService
{
    internal Sdk.Presentation? Drawer(ulong script,Member member,Member[] schema)
    {
        Sdk.Presentation? result=null;
        foreach (var registration in tools.Values)
        {
            if (registration.Provider is not Sdk.IPropertyDrawer drawer) continue;
            try
            {
                if (drawer.Script!=script || drawer.Field!=member.Field.ToString()) continue;
                if (result!=null) throw new InvalidDataException("Multiple property drawers target this field.");
                result=drawer.Describe(new(member.Field.ToString(),member.Name,member.Type,member.Minimum,member.Maximum));
                if (result==null || !Enum.IsDefined(result.Kind) || result.Unit?.Length>24 || result.Help?.Length>1024 ||
                    result.Header?.Length>120 || result.Kind==Sdk.Drawer.Multiline && member.Type!="text" ||
                    result.Kind==Sdk.Drawer.Slider && (member.Type is not ("integer" or "number") ||
                        member.Minimum==null || member.Maximum==null || !(member.Maximum>member.Minimum)) ||
                    result.DisplayWhen is {} whenField && !schema.Any(m=>m.Field.ToString()==whenField.BooleanField &&
                        m.Field!=member.Field && m.Type=="boolean"))
                    throw new InvalidDataException("Drawer does not match the exposed metadata.");
            }
            catch (Exception e)
            {
                s.Report("Using built-in field · "+registration.Id+" · "+e.Message,true);
                return null;
            }
        }
        return result;
    }
}

internal sealed partial class InspectorPane
{
    internal Control? SliderFor(Property property)=>current.Sliders.GetValueOrDefault(property);
    private Control SliderField(Member field,Property property,TextBox box)
    {
        var minimum=field.Minimum!.Value;
        var maximum=field.Maximum!.Value;
        bool whole=field.Type=="integer";
        var slider=new Slider{Minimum=minimum,Maximum=maximum,IsSnapToTickEnabled=whole,
            TickFrequency=whole ? 1 : (maximum-minimum)/100,SmallChange=whole ? 1 : (maximum-minimum)/100,
            LargeChange=whole ? 1 : (maximum-minimum)/10,Height=40,MinWidth=16,Margin=new(0,0,7,0)};
        slider.Hint(field.Name+" · drag once to set, Esc to cancel");
        AutomationProperties.SetName(slider,field.Name);
        current.Sliders[property]=slider;
        FieldEdit? start=null;
        bool changing=false,wasPending=false;
        void Sync()
        {
            changing=true;
            try
            {
                bool numeric=double.TryParse(box.Text,NumberStyles.Float,CultureInfo.InvariantCulture,out var number) &&
                    double.IsFinite(number);
                slider.Value=numeric ? Math.Clamp(number,minimum,maximum) : minimum;
                slider.Opacity=numeric ? 1 : .55;
            }
            finally {changing=false;}
        }
        void Begin()
        {
            if (start!=null) return;
            start=s.Edits.Bind(Id,items,property);
            wasPending=s.Edits.PendingField(start);
        }
        void Finish(bool cancel)
        {
            var original=start;
            start=null;
            if (original==null) return;
            if (cancel)
            {
                s.Edits.Discard(original);
                if (wasPending) s.Edits.Propose(original,original.Text);
                lastRevision=null;
                Refresh();
                return;
            }
            s.Try(()=>s.Edits.Commit(original));
            Sync();
        }
        Sync();
        current.Rebind.Add(()=>
        {
            if (start!=null && !ids.SequenceEqual(start.Objects)) start=null;
            Sync();
        });
        box.PropertyChanged+=(_,e)=>{if (e.Property==TextBox.TextProperty && start==null) Sync();};
        slider.ValueChanged+=(_,_)=>
        {
            if (changing || start==null || !ids.SequenceEqual(start.Objects)) return;
            box.Text=whole ? Math.Round(slider.Value).ToString(CultureInfo.InvariantCulture) :
                EditService.Number((float)slider.Value);
        };
        slider.AddHandler(InputElement.PointerPressedEvent,(_,e)=>
        {
            if (e.GetCurrentPoint(slider).Properties.IsLeftButtonPressed) Begin();
        },RoutingStrategies.Tunnel,true);
        slider.AddHandler(InputElement.PointerReleasedEvent,(_,_)=>Finish(false),RoutingStrategies.Tunnel,true);
        slider.AddHandler(InputElement.KeyDownEvent,(_,e)=>
        {
            if (e.Key==Key.Escape && start!=null) {Finish(true);e.Handled=true;}
            else if (e.Key is Key.Left or Key.Right or Key.Up or Key.Down or Key.Home or Key.End or Key.PageUp or Key.PageDown) Begin();
        },RoutingStrategies.Tunnel,true);
        slider.AddHandler(InputElement.KeyUpEvent,(_,_)=>Finish(false),RoutingStrategies.Bubble,true);
        slider.LostFocus+=(_,_)=>Finish(true);
        slider.PointerCaptureLost+=(_,_)=>Finish(true);
        return Across("*,70",slider,box);
    }
    private void ScriptRow(StackPanel body,string title,Control editor,Sdk.Presentation? display,
        Member field,Property property,ulong script,string? help)
    {
        bool bounded=field.Type is "number" or "integer" && field.Minimum is double min && field.Maximum is double max &&
            max>min && double.IsFinite(max-min) && (field.Type!="integer" ||
            min>=int.MinValue && max<=int.MaxValue && min==Math.Truncate(min) && max==Math.Truncate(max));
        if ((display?.Kind==Sdk.Drawer.Slider || display==null && bounded) && editor is TextBox number)
            editor=SliderField(field,property,number);
        if (!string.IsNullOrWhiteSpace(display?.Unit))
        {
            var unit=Label("  "+display.Unit,12,Muted);
            unit.MaxWidth=60;
            editor=Across("*,Auto",editor,unit);
        }
        if (display?.ReadOnly==true) editor.IsEnabled=false;
        var hint=display?.Help ?? help;
        if (hint!=null) editor.Hint(hint);
        int start=body.Children.Count;
        Line(body,title,editor);
        if (body.Children.Count==start) return;
        if (!string.IsNullOrWhiteSpace(display?.Header))
        {
            var header=Label(display.Header,12,Muted,true);
            header.Margin=new(0,6,0,1);
            body.Children.Insert(start,header);
        }
        if (display?.DisplayWhen is not {} condition) return;
        var group=body.Children.Skip(start).ToArray();
        uint marker=uint.Parse(condition.BooleanField,CultureInfo.InvariantCulture);
        void Visible()
        {
            var flag=s.Edits.Bind(Id,items,new(PropertyKind.Script,Script:script,Field:marker));
            bool visible=!bool.TryParse(flag.Text,out bool actual) || actual==condition.EqualsValue ||
                s.Edits.PendingField(s.Edits.Bind(Id,items,property));
            foreach (var part in group) part.IsVisible=visible;
        }
        Visible();
        current.Rebind.Add(Visible);
    }

    private Control ScriptVector(Property property,Member field)
    {
        var group=Across("*,*,*");
        var bound=s.Edits.Bind(Id,items,property);
        var cells=new TextBox[3];
        bool changing=false;
        void Show()
        {
            changing=true;
            try
            {
                bound=s.Edits.Bind(Id,items,property);
                var parts=bound.Text.Split(',',StringSplitOptions.TrimEntries);
                bool mixed=bound.Originals.Any(x=>x!=bound.Originals[0]);
                for (int i=0;i<cells.Length;i++)
                {
                    cells[i].IsUndoEnabled=false;
                    cells[i].Text=i<parts.Length ? parts[i] : "";
                    cells[i].PlaceholderText=mixed ? "Mixed" : "Default";
                    cells[i].IsUndoEnabled=true;
                    cells[i].BorderBrush=s.Edits.PendingField(bound) ? Warn : Rule;
                }
            }
            finally {changing=false;}
        }
        for (int i=0;i<3;i++)
        {
            var cell=cells[i]=Entry();
            cell.Padding=new(4,1);
            cell.MinWidth=0;
            cell.TextAlignment=TextAlignment.Center;
            cell.Hint(field.Name+" "+"XYZ"[i]+" · enter all three coordinates for an override");
            var part=Across("16,*",Label("XYZ"[i].ToString(),12,AxisColors[i]),cell);
            Grid.SetColumn(part,i);
            group.Children.Add(part);
            cell.PropertyChanged+=(_,e)=>
            {
                if (changing || e.Property!=TextBox.TextProperty) return;
                s.Edits.Propose(bound,string.Join(", ",cells.Select(c=>c.Text)));
                cell.BorderBrush=s.Edits.PendingField(bound) ? Warn : Fore;
            };
            cell.AddHandler(InputElement.KeyDownEvent,(_,e)=>
            {
                if (e.Key==Key.Return) {e.Handled=true;s.Try(()=>s.Edits.Commit(bound));}
                if (e.Key==Key.Escape) {e.Handled=true;s.Edits.Discard(bound);Show();}
            },RoutingStrategies.Tunnel);
        }
        Show();
        current.Rebind.Add(Show);
        return Fields[property]=group;
    }
}
