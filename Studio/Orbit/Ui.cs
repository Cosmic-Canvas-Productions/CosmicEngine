global using Avalonia;
global using Avalonia.Controls;
global using Avalonia.Input;
global using Avalonia.Layout;
global using Avalonia.Media;
global using Avalonia.Threading;
global using static Cosmic.Studio.Ui;
global using Dispatch = Avalonia.Threading.Dispatcher;
global using Panel = Avalonia.Controls.Panel;
global using Button = Avalonia.Controls.Button;
global using Image = Avalonia.Controls.Image;
using Avalonia.Automation;
using Avalonia.Controls.Primitives;
using Avalonia.Platform.Storage;
using Avalonia.Styling;

namespace Cosmic.Studio;

internal static class Ui
{
    internal static readonly SolidColorBrush Black=new(),PanelBg=new(),Strip=new(),Group=new(),Inset=new(),
        Rule=new(),Fore=new(),Muted=new(),Dim=new(),Active=new(),Warn=new(),ErrorBrush=new();
    static Ui()=>ApplyColors(false);
    internal static void ApplyColors(bool high)
    {
        Black.Color=Color.Parse(high ? "#000000" : "#101012");
        PanelBg.Color=Color.Parse(high ? "#111111" : "#202022");
        Strip.Color=Color.Parse(high ? "#181818" : "#252527");
        Group.Color=Color.Parse(high ? "#262626" : "#2d2d30");
        Inset.Color=Color.Parse(high ? "#050505" : "#171719");
        Rule.Color=Color.Parse(high ? "#949499" : "#424247");
        Fore.Color=Color.Parse(high ? "#ffffff" : "#f4f4f5");
        Muted.Color=Color.Parse(high ? "#e1e1ea" : "#bdbdc4");
        Dim.Color=Color.Parse(high ? "#c9c9d0" : "#9b9ba0");
        Active.Color=Color.Parse(high ? "#434349" : "#414147");
        Warn.Color=Color.Parse(high ? "#ffdf74" : "#ffc495");
        ErrorBrush.Color=Color.Parse(high ? "#ffabab" : "#ff9898");
    }
    internal static double LabelScale {get;set;}=1;
    internal static double NavigationSensitivity {get;set;}=1;
    internal static readonly IBrush[] AxisColors=[Brush("#ff6259"),Brush("#70df67"),Brush("#63bcff")];
    internal static IBrush Brush(string hex)=>new SolidColorBrush(Color.Parse(hex)).ToImmutable();
    internal static T Hint<T>(this T control,string text) where T:Control
    {
        ToolTip.SetTip(control,text);
        AutomationProperties.SetName(control,text);
        return control;
    }
    internal static TextBlock Label(string text,double size=13,IBrush? color=null,bool bold=false)=>new()
    {
        Text=text,FontSize=size*LabelScale,Foreground=color ?? Fore,FontWeight=bold ? FontWeight.SemiBold : FontWeight.Normal,
        VerticalAlignment=VerticalAlignment.Center,TextTrimming=TextTrimming.CharacterEllipsis
    };
    internal static StackPanel Row(params Control[] items)
    {
        var row=new StackPanel {Orientation=Orientation.Horizontal,Spacing=5,VerticalAlignment=VerticalAlignment.Center};
        row.Children.AddRange(items);
        return row;
    }
    internal static StackPanel Column(params Control[] items)
    {
        var column=new StackPanel {Spacing=5};
        column.Children.AddRange(items);
        return column;
    }
    internal static Grid Across(string columns,params Control[] items)
    {
        var grid=new Grid {ColumnDefinitions=new ColumnDefinitions(columns)};
        for (int i=0;i<items.Length;i++) { Grid.SetColumn(items[i],i); grid.Children.Add(items[i]); }
        return grid;
    }
    internal static Grid Down(string rows,params Control[] items)
    {
        var grid=new Grid {RowDefinitions=new RowDefinitions(rows)};
        for (int i=0;i<items.Length;i++) { Grid.SetRow(items[i],i); grid.Children.Add(items[i]); }
        return grid;
    }
    internal static Border Surface(Control content,IBrush? background=null,double padding=0,double radius=0)=>new()
    {
        Background=background ?? PanelBg,Child=content,Padding=new(padding),CornerRadius=new(radius),ClipToBounds=true
    };
    internal static Button ActionButton(object label,Action action,string? tip=null,bool flat=false)
    {
        var button=new Button
        {
            Content=label,MinHeight=25,MinWidth=24,FontSize=13,Padding=new(8,3),CornerRadius=new(4),
            VerticalContentAlignment=VerticalAlignment.Center,HorizontalContentAlignment=HorizontalAlignment.Center,
            BorderThickness=new(flat ? 0 : 1),BorderBrush=Rule,Background=flat ? Brushes.Transparent : Group,
            Foreground=Fore,VerticalAlignment=VerticalAlignment.Center
        };
        button.Click+=(_,_)=>action();
        if (tip!=null) button.Hint(tip);
        return button;
    }
    internal static TextBox Entry(string? text=null,string? hint=null)
    {
        var input=new TextBox
        {
            Text=text ?? "",PlaceholderText=hint,MinHeight=25,Height=27,FontSize=13*LabelScale,Padding=new(6,2),
            Foreground=Fore,Background=Inset,BorderBrush=Rule,BorderThickness=new(1),
            CornerRadius=new(4),VerticalContentAlignment=VerticalAlignment.Center,
            SelectionBrush=Brush("#606066"),CaretBrush=Fore
        };
        input.GotFocus+=(_,_)=>input.BorderBrush=Fore;
        input.LostFocus+=(_,_)=>input.BorderBrush=Rule;
        if (hint!=null) AutomationProperties.SetName(input,hint);
        return input;
    }
    internal static ScrollViewer Scroll(Control child)=>new()
    {
        Content=child,HorizontalScrollBarVisibility=ScrollBarVisibility.Disabled,VerticalScrollBarVisibility=ScrollBarVisibility.Auto
    };
    internal static Control Icon(string name,double size=16,IBrush? color=null)
    {
        var path=new Avalonia.Controls.Shapes.Path
        {
            Data=Geometry.Parse(Paths[name]),Stroke=color ?? Fore,StrokeThickness=1.6,
            StrokeLineCap=PenLineCap.Round,StrokeJoin=PenLineJoin.Round,Width=24,Height=24,
            Fill=name is "play" or "stop" or "pause" ? color ?? Fore : null
        };
        return new Viewbox {Width=size,Height=size,Child=path,VerticalAlignment=VerticalAlignment.Center};
    }
    internal static Button IconButton(string name,string tip,Action action,double size=16)
        =>ActionButton(Icon(name,size),action,tip,true);
    internal static readonly Dictionary<string,string> Paths=new()
    {
        ["magnet"]="M3 3 H8 V13 A4 4 0 0 0 16 13 V3 H21 V13 A9 9 0 0 1 3 13 Z M3 8 H8 M16 8 H21",
        ["guide"]="M12 6 Q7 3 2 5 V19 Q7 17 12 20 Q17 17 22 19 V5 Q17 3 12 6 V20",
        ["orbit"]="M16 3 A10 10 0 1 0 21 16 M20 4 a1.6 1.6 0 1 0 .01 0 M22 10 a.65 .65 0 1 0 .01 0",
        ["cube"]="M12 2 L22 7 22 17 12 22 2 17 2 7 Z M2 7 L12 12 22 7 M12 12 V22",
        ["folder"]="M2 5 Q2 3 4 3 H10 L13 6 H20 Q22 6 22 8 V19 Q22 21 20 21 H4 Q2 21 2 19 Z M2 9 H22",
        ["tree"]="M9 2 H15 V8 H9 Z M12 8 V12 M5 16 V12 H19 V16 M2 16 H8 V22 H2 Z M16 16 H22 V22 H16 Z",
        ["inspect"]="M2 5 H6 M10 5 H22 M2 12 H14 M18 12 H22 M2 19 H8 M12 19 H22 M6 5 a2 2 0 1 0 4 0 a2 2 0 1 0 -4 0 M14 12 a2 2 0 1 0 4 0 a2 2 0 1 0 -4 0 M8 19 a2 2 0 1 0 4 0 a2 2 0 1 0 -4 0",
        ["search"]="M16 16 L22 22 M18 10 a8 8 0 1 0 -16 0 a8 8 0 1 0 16 0",
        ["lock"]="M5 10 H19 V21 H5 Z M8 10 V7 A4 4 0 0 1 16 7 V10 M12 14 V17",
        ["eye"]="M2 12 Q12 -3 22 12 Q12 27 2 12 Z M15 12 A3 3 0 1 0 9 12 A3 3 0 1 0 15 12",
        ["hidden"]="M2 12 Q5 8 7 7 M10 5 Q16 4 22 12 L20 15 M17 18 Q9 23 2 12 M3 3 L21 21",
        ["unlock"]="M5 10 H19 V21 H5 Z M8 10 V7 A4 4 0 0 1 16 7 M12 14 V17",
        ["add"]="M12 4 V20 M4 12 H20",
        ["undo"]="M8 4 L3 9 L8 14 M3 9 H14 A6 6 0 0 1 14 21 H9",
        ["move"]="M12 2 V22 M2 12 H22 M9 5 L12 2 15 5 M9 19 L12 22 15 19 M5 9 L2 12 5 15 M19 9 L22 12 19 15",
        ["rotate"]="M13 3 A9 9 0 1 0 21 12 M10 1 L14 3 11 7 M17 7 H23 M20 4 V10",
        ["scale"]="M3 9 V21 H15 M9 3 H21 V15 M5 19 L21 3 M14 3 H21 V10 M3 15 H9 V21",
        ["select"]="M5 2 L21 13 13 14 9 22 Z",
        ["play"]="M6 3 L21 12 6 21 Z",
        ["pause"]="M6 4 H9 V20 H6 Z M15 4 H18 V20 H15 Z",
        ["step"]="M4 4 L16 12 4 20 Z M19 4 V20",
        ["stop"]="M5 5 H19 V19 H5 Z",
        ["game"]="M8 5 H16 Q20 5 21 11 L23 18 Q22 22 18 19 L15 16 H9 L6 19 Q2 22 1 18 L3 11 Q4 5 8 5 M6 11 H10 M8 9 V13 M15 12 H15.6 M18 10 H18.6",
        ["camera"]="M2 6 H16 V18 H2 Z M16 10 L22 6 V18 L16 14",
        ["light"]="M9 17 C9 14 5 13 5 9 A7 7 0 0 1 19 9 C19 13 15 14 15 17 Z M10 20 H14 M11 22 H13",
        ["script"]="M8 6 L2 12 8 18 M16 6 L22 12 16 18 M14 3 L10 21",
        ["audio"]="M3 9 H7 L12 5 V19 L7 15 H3 Z M15 8 Q19 12 15 16 M18 5 Q25 12 18 19",
        ["material"]="M22 12 A10 10 0 1 0 2 12 A10 10 0 1 0 22 12 M4 14 Q11 16 16 4 M7 20 Q18 18 20 9",
        ["down"]="M5 9 L12 16 19 9",["right"]="M9 5 L16 12 9 19",
        ["pick"]="M22 12 A10 10 0 1 0 2 12 A10 10 0 1 0 22 12 M15 12 A3 3 0 1 0 9 12 A3 3 0 1 0 15 12",
        ["check"]="M3 12 L9 18 21 5", ["close"]="M5 5 L19 19 M19 5 L5 19",
        ["float"]="M4 9 H15 V20 H4 Z M11 4 H20 V13 M10 14 L20 4",
        ["layers"]="M2 8 L12 2 22 8 12 14 Z M2 12 L12 18 22 12 M2 16 L12 22 22 16",
        ["list"]="M4 5 H5 M9 5 H21 M4 12 H5 M9 12 H21 M4 19 H5 M9 19 H21",
        ["file"]="M5 2 H14 L20 8 V22 H5 Z M14 2 V8 H20 M8 13 H17 M8 17 H15",
        ["textInput"]="M13 5 H3 V19 H13 M18 5 H21 V19 H18 M13 2 H18 M15.5 2 V22 M13 22 H18 M6 9 H11 M8.5 9 V15",
        ["star"]="M12 2 L15 8.5 22 9.5 17 14.5 18 21 12 18 6 21 7 14.5 2 9.5 9 8.5 Z",
        ["alert"]="M12 3 L22 21 H2 Z M12 9 V14 M12 17 H12.5",
        ["import"]="M12 2 V15 M7 10 L12 15 17 10 M3 15 V21 H21 V15",
        ["grid"]="M3 3 H10 V10 H3 Z M14 3 H21 V10 H14 Z M3 14 H10 V21 H3 Z M14 14 H21 V21 H14 Z",
        ["console"]="M3 6 L9 12 3 18 M12 18 H21",["more"]="M4 12 h1 M12 12 h1 M20 12 h1"
    };

    internal static async Task<string?> Pick(Window owner,string title,string pattern,bool save=false,string? suggested=null,params string[] alternatives)
    {
        FilePickerFileType[] types=[new(title){Patterns=[pattern,..alternatives]}];
        if (save)
        {
            var file=await owner.StorageProvider.SaveFilePickerAsync(new()
            {Title=title,FileTypeChoices=types,SuggestedFileName=suggested,ShowOverwritePrompt=true});
            return file?.TryGetLocalPath();
        }
        var files=await owner.StorageProvider.OpenFilePickerAsync(new(){Title=title,FileTypeFilter=types});
        return files.FirstOrDefault()?.TryGetLocalPath();
    }
    internal static async Task<string?> Prompt(Window owner,string title,string label,string initial="",string confirm="Save")
    {
        var box=new Window {Title=title,Width=435,SizeToContent=SizeToContent.Height,Background=PanelBg,
            WindowStartupLocation=WindowStartupLocation.CenterOwner,CanResize=false,ShowInTaskbar=false};
        var field=Entry(initial,label);
        void Accept()
        {
            if (!string.IsNullOrWhiteSpace(field.Text)) box.Close(field.Text.Trim());
            else field.Focus();
        }
        var actions=Row(ActionButton("Cancel",box.Close),ActionButton(confirm,Accept));
        actions.HorizontalAlignment=HorizontalAlignment.Right;
        var body=Column(Label(label,14,Fore,true),field,actions);
        body.Spacing=12;
        box.Content=Surface(body,PanelBg,16);
        box.Opened+=(_,_)=>{field.Focus();field.SelectAll();};
        box.KeyDown+=(_,e)=>{if (e.Key==Key.Escape) box.Close();else if (e.Key==Key.Enter) Accept();};
        return await box.ShowDialog<string?>(owner);
    }
    internal static async Task<int> Ask(Window owner,string title,string detail,params string[] choices)
    {
        var box=new Window {Title=title,Width=465,SizeToContent=SizeToContent.Height,Background=PanelBg,
            WindowStartupLocation=WindowStartupLocation.CenterOwner,CanResize=false,ShowInTaskbar=false};
        var buttons=Row();
        buttons.HorizontalAlignment=HorizontalAlignment.Right;
        for (int i=0;i<choices.Length;i++)
        {
            int value=i+1;
            buttons.Children.Add(ActionButton(choices[i],()=>box.Close(value)));
        }
        var message=Label(detail,14);
        message.TextWrapping=TextWrapping.Wrap;
        message.Margin=new(0,0,0,14);
        var text=Scroll(message);
        text.MaxHeight=440;
        box.Content=Surface(Column(text,buttons),PanelBg,18);
        return await box.ShowDialog<int>(owner);
    }
}
