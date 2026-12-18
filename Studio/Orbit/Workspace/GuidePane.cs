using Avalonia.Controls.Documents;
using Avalonia.Controls.Templates;
using Avalonia.VisualTree;
using System.Text.RegularExpressions;

namespace Cosmic.Studio;

// Reads the same source as the shipped guides. Only fixed embedded resources
// and built-in commands are used. Examples, paths and links remain inert text.
internal sealed partial class GuidePane
{
    internal sealed record Topic(string Book,string Title,string[] Lines)
    {
        internal readonly string Index=Book+"\n"+Title+"\n"+string.Join('\n',Lines);
    }

    private readonly StudioWindow host;
    internal readonly Border Root=new(){Background=PanelBg};
    internal readonly TextBox Search=Entry(hint:"Find a topic or shortcut…");
    internal readonly ListBox Topics=new(){BorderThickness=new(0),Background=PanelBg};
    private readonly List<Topic> chapters=[];
    private readonly StackPanel page=new(){Margin=new(18,14,18,24),Spacing=12,MaxWidth=820};
    private readonly ScrollViewer reader;
    private readonly TextBlock matches=Label("",12,Muted);
    private readonly Grid body=new();
    private bool ready,filtering,compact;
    private static readonly FontFamily Mono=new("Consolas");

    internal GuidePane(StudioWindow host)
    {
        this.host=host;
        reader=Scroll(page);
        Root.AttachedToVisualTree+=(_,_)=>Load();
    }
    private void Load()
    {
        if (ready) return;
        ready=true;
        Import("Studio");
        Import("Packages");
        Import("Bellwater");
        Topics.ItemTemplate=new FuncDataTemplate<Topic>((topic,_)=>
        {
            if (topic==null) return null;
            var title=Label(topic.Title,13).Hint(topic.Book+" · "+topic.Title);
            title.TextWrapping=TextWrapping.Wrap;
            int position=Topics.Items.IndexOf(topic);
            var entry=position>0 && Topics.Items[position-1] is Topic previous && previous.Book==topic.Book
                ? Column(title) : Column(Label(topic.Book.ToUpperInvariant(),11,Muted,true),title);
            entry.Margin=new(8,6,6,6);
            return entry;
        });
        Topics.SelectionChanged+=(_,_)=>{if (!filtering) Show();};
        var toolbar=Across("*,Auto,32",Search,matches,IconButton("close","Clear search",()=>
        {
            Search.Text="";
            Find();
        }));
        matches.Margin=new(10,0);
        toolbar.Margin=new(10,8);
        body.Children.Add(Topics);
        body.Children.Add(reader);
        body.SizeChanged+=(_,e)=>Size(e.NewSize.Width);
        Root.Child=Down("Auto,*",Surface(toolbar,Strip),body);
        Search.TextChanged+=(_,_)=>Filter();
        Search.KeyDown+=(_,e)=>
        {
            if (e.Key==Key.Escape) Search.Text="";
            else if (e.Key==Key.Return && Topics.SelectedIndex>=0) reader.Focus();
            else if (e.Key is Key.Up or Key.Down && Topics.ItemCount>0)
                Topics.SelectedIndex=Math.Clamp(Topics.SelectedIndex+(e.Key==Key.Down ? 1 : -1),0,Topics.ItemCount-1);
            else return;
            e.Handled=true;
        };
        reader.Focusable=true;
        Size(0,true);
        Filter();
    }

    internal void Find()
    {
        Dispatch.UIThread.Post(()=>
        {
            if (!Search.IsAttachedToVisualTree()) return;
            Search.Focus();
            Search.SelectAll();
        },DispatcherPriority.Loaded);
    }

    private void Size(double width,bool force=false)
    {
        bool narrow=width<620;
        if (!force && narrow==compact) return;
        compact=narrow;
        body.ColumnDefinitions=new(narrow ? "*" : "220,*");
        body.RowDefinitions=new(narrow ? "100,*" : "*");
        Grid.SetRow(reader,narrow ? 1 : 0);
        Grid.SetColumn(reader,narrow ? 0 : 1);
    }

    private void Import(string name)
    {
        using var resource=typeof(GuidePane).Assembly.GetManifestResourceStream("Guide."+name)
            ?? throw new InvalidDataException("Missing Studio guide · "+name);
        using var source=new StreamReader(resource);
        string? title=null;
        var lines=new List<string>();
        bool code=false;
        void Publish()
        {
            if (title!=null && lines.Count>0) chapters.Add(new(name,title,lines.ToArray()));
            lines.Clear();
        }
        while (source.ReadLine() is { } line)
        {
            if (line.StartsWith("```",StringComparison.Ordinal)) code=!code;
            if (!code && line.StartsWith("# ",StringComparison.Ordinal))
            {
                if (name=="Bellwater") title=line[2..];
                continue;
            }
            if (!code && line.StartsWith("## ",StringComparison.Ordinal))
            {
                Publish();
                title=line[3..];
                continue;
            }
            if (title!=null && (code || line.Length!=0)) lines.Add(line);
        }
        Publish();
    }

    private void Filter()
    {
        var terms=(Search.Text ?? "").Split((char[]?)null,StringSplitOptions.RemoveEmptyEntries);
        int Rank(Topic topic)=>terms.Sum(word=>topic.Title.Contains(word,StringComparison.OrdinalIgnoreCase) ? 2 :
            topic.Book.Contains(word,StringComparison.OrdinalIgnoreCase) ? 1 : 0);
        var visible=chapters.Where(x=>terms.All(word=>x.Index.Contains(word,StringComparison.OrdinalIgnoreCase)))
            .OrderByDescending(Rank).ToArray();
        matches.Text=visible.Length==1 ? "1 topic" : $"{visible.Length} topics";
        filtering=true;
        try
        {
            Topics.ItemsSource=visible;
            Topics.SelectedItem=terms.Length==0 ? visible.FirstOrDefault(x=>x.Title=="Navigate") : visible.FirstOrDefault();
        }
        finally {filtering=false;}
        Show();
    }

    private void Show()
    {
        reader.Offset=default;
        page.Children.Clear();
        if (Topics.SelectedItem is not Topic topic)
        {
            page.Children.Add(Text("No matching topics. Try a tool name or a shortcut."));
            return;
        }
        page.Children.Add(Label(topic.Book,12,Muted,true));
        var heading=Text(topic.Title);
        heading.FontSize=22*LabelScale;
        heading.LineHeight=30*LabelScale;
        heading.FontWeight=FontWeight.SemiBold;
        page.Children.Add(heading);
        string? command=topic.Book=="Packages" ? "show.packages" : topic.Title switch
        {
            "Arrange the workspace"=>"show.preferences",
            "Review work"=>"show.activity",
            "Navigate and preview"=>"show.scene",
            "Select and edit groups"=>"show.inspector",
            "Import, place and repair art"=>"show.project",
            "Build a world"=>"levels",
            "Play and debug"=>"debug",
            "Material graphs"=>"materials",
            "Animation"=>"timeline",
            "Physics"=>"physics",
            "UI Designer"=>"designer",
            "Scripts, project health and recovery"=>"scripts",
            "Profile, build and play outside Studio"=>"profiler",
            "Working with an MCP client"=>"show.agents",
            _=>null
        };
        if (command!=null && host.Commands.TryGetValue(command,out var action) && action.Enabled)
        {
            var launch=ActionButton("Open "+action.Title,()=>host.Invoke(command));
            launch.HorizontalAlignment=HorizontalAlignment.Left;
            page.Children.Add(launch);
        }
        var code=new List<string>();
        bool block=false;
        foreach (var line in topic.Lines)
        {
            if (line.StartsWith("```",StringComparison.Ordinal))
            {
                if (block)
                {
                    page.Children.Add(Surface(Text(string.Join('\n',code),true),Inset,12,5));
                    code.Clear();
                }
                block=!block;
            }
            else if (block) code.Add(line);
            else if (line.StartsWith('|'))
            {
                var cell=line.Trim('|').Split('|',2,StringSplitOptions.TrimEntries);
                if (cell.Length!=2 || cell[0] is "---" or "Action" or "Setting" or "Additional launch flag") continue;
                var key=Text(cell[0]);
                key.FontWeight=FontWeight.SemiBold;
                page.Children.Add(Surface(Column(key,Text(cell[1])),Strip,10,5));
            }
            else if (line.StartsWith("### ",StringComparison.Ordinal))
            {
                var section=Text(line[4..]);
                section.FontWeight=FontWeight.SemiBold;
                section.FontSize=17*LabelScale;
                page.Children.Add(section);
            }
            else page.Children.Add(Text(line.StartsWith("- ",StringComparison.Ordinal) ? "• "+line[2..] : line));
        }
    }

    [GeneratedRegex(@"`([^`]+)`|\*\*([^*]+)\*\*|\[([^\]]+)\]\([^)]+\)")]
    private static partial Regex InlineTokens();

    private static SelectableTextBlock Text(string value,bool code=false)
    {
        var paragraph=new SelectableTextBlock
        {
            FontSize=(code ? 13 : 14)*LabelScale,Foreground=Fore,TextWrapping=TextWrapping.Wrap,
            LineHeight=22*LabelScale,SelectionBrush=Active
        };
        if (code)
        {
            paragraph.FontFamily=Mono;
            paragraph.Text=value;
            return paragraph;
        }
        int offset=0;
        var inlines=paragraph.Inlines!;
        foreach (Match piece in InlineTokens().Matches(value))
        {
            if (piece.Index!=offset) inlines.Add(new Run(value[offset..piece.Index]));
            if (piece.Groups[1].Success) inlines.Add(new Run(piece.Groups[1].Value){FontFamily=Mono,FontSize=13*LabelScale});
            else if (piece.Groups[2].Success) inlines.Add(new Run(piece.Groups[2].Value){FontWeight=FontWeight.SemiBold});
            else inlines.Add(new Run(piece.Groups[3].Value));
            offset=piece.Index+piece.Length;
        }
        if (offset<value.Length) inlines.Add(new Run(value[offset..]));
        return paragraph;
    }
}
