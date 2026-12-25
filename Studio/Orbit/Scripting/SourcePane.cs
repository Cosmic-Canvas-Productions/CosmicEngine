using System.Text;
using System.Text.RegularExpressions;
using System.Xml;
using Avalonia.Interactivity;
using Avalonia.VisualTree;
using AvaloniaEdit;
using AvaloniaEdit.Highlighting;
using AvaloniaEdit.Highlighting.Xshd;
using AvaloniaEdit.Indentation.CSharp;
using Cosmic.Tools;

namespace Cosmic.Studio;
internal sealed partial class SourcePane : IDisposable
{
    private readonly StudioWindow host;
    private readonly Session s;
    internal readonly CodeFiles Files;
    internal readonly Control Root;
    private readonly ContentControl center=new();
    private readonly TextBlock notice=Label("",12,Muted),title=Label("C# source",13,Fore,true);
    private readonly TextBlock location=Label("",12,Muted);
    private readonly Button save,compile,resolve,tool,restore;
    internal readonly ListBox Messages=new(){Background=Inset,BorderThickness=new(0),MaxHeight=156,IsVisible=false};
    private readonly DispatcherTimer timer=new(){Interval=TimeSpan.FromSeconds(1.5)};
    private Window Owner=>TopLevel.GetTopLevel(Root) as Window ?? host;
    private ScriptText? opened,changed;
    private TextEditor? input;
    private bool closed,loading,checking;
    private string? draft;
    private long version;
    private bool Editor=>opened?.Path.StartsWith("Editor/",StringComparison.Ordinal)==true;
    private GeneratedSource Generator=>opened==null || Editor || Detached ? GeneratedSource.None : GameWorkspace.Generator(opened.Text);
    internal bool Generated=>Generator!=GeneratedSource.None;
    internal bool Detached {get;private set;}
    internal bool Busy {get;private set;}
    internal bool Dirty=>Volatile.Read(ref draft)!=null;
    internal long Version=>version;
    internal string? Current=>opened?.Path;
    internal ScriptText? Conflict=>changed;
    internal TextEditor Input=>input ??=CreateEditor();
    internal void RequireNoDraft(string path)
    {
        if (string.Equals(Volatile.Read(ref draft),path,StringComparison.OrdinalIgnoreCase))
            throw new InvalidOperationException("There is an unsaved C# draft in Studio. Review it before changing this file.");
    }

    internal SourcePane(StudioWindow host)
    {
        this.host=host;
        s=host.Session;
        Files=new(host);
        Button Run(string label,Func<Task> action,string? hint=null)=>ActionButton(label,()=>_=s.TryAsync(action),hint);
        var buttons=new WrapPanel();
        tool=Run("New tool",()=>New(true),"Create an editor-only C# window. Local editor trust is required.");
        save=Run("Save",()=>Save(false),"Save this version  Ctrl+S");
        compile=Run("Save and build",()=>Save(true),"Save and compile  Ctrl+Shift+B");
        resolve=Run("Compare",Resolve);
        restore=Run("Recover…",Recover,"Open a private draft from a previous session.");
        foreach (var b in new[]{Run("Open…",PickFile),Run("New behavior",()=>New(false)),tool,save,compile,resolve,restore})
        {
            b.Margin=new(0,0,5,4);
            buttons.Children.Add(b);
        }
        var start=Column(Label("C# scripts",18,Fore,true),
            ProjectStart.Paragraph("Open gameplay code or create a behavior, then build it and attach it in the Inspector."),
            ProjectStart.Paragraph("Editor tools run with your permissions. Enable local editor code only in a project you trust."));
        start.Spacing=12;
        start.MaxWidth=520;
        start.HorizontalAlignment=HorizontalAlignment.Center;
        start.VerticalAlignment=VerticalAlignment.Center;
        center.Content=start;
        center.HorizontalContentAlignment=HorizontalAlignment.Stretch;
        center.VerticalContentAlignment=VerticalAlignment.Stretch;
        Messages.DoubleTapped+=(_,_)=>_=s.TryAsync(Jump);
        Messages.KeyDown+=(_,e)=>{if (e.Key==Key.Return) {e.Handled=true;_=s.TryAsync(Jump);}};
        Root=Surface(Down("Auto,Auto,*,Auto,Auto",buttons,Across("*,Auto",title,location),center,Messages,notice),PanelBg,8);
        Root.AttachedToVisualTree+=(_,_)=>{if (!closed) {timer.Start();Refresh();}};
        Root.DetachedFromVisualTree+=(_,_)=>{if (!Dirty) timer.Stop();};
        timer.Tick+=(_,_)=>_=s.TryAsync(InspectDisk);
        s.Changed+=Refresh;
        Refresh();
    }

    private TextEditor CreateEditor()
    {
        var box=new TextEditor
        {
            ShowLineNumbers=true,Background=Inset,Foreground=Fore,LineNumbersForeground=Muted,
            FontFamily=new("Cascadia Mono, Consolas"),FontSize=14,
            HorizontalScrollBarVisibility=Avalonia.Controls.Primitives.ScrollBarVisibility.Auto,
            VerticalScrollBarVisibility=Avalonia.Controls.Primitives.ScrollBarVisibility.Auto
        };
        box.Options.ConvertTabsToSpaces=true;
        box.Options.IndentationSize=4;
        box.Options.EnableHyperlinks=false;
        box.Options.EnableEmailHyperlinks=false;
        box.Options.HighlightCurrentLine=true;
        foreach (var margin in box.TextArea.LeftMargins.OfType<AvaloniaEdit.Editing.LineNumberMargin>())
            margin.Margin=new(6,0,9,0);
        box.TextArea.IndentationStrategy=new CSharpIndentationStrategy(box.Options);
        box.TextArea.Caret.PositionChanged+=(_,_)=>Cursor();
        using var source=typeof(TextEditor).Assembly.GetManifestResourceStream("AvaloniaEdit.Highlighting.Resources.CSharp-Mode.xshd");
        if (source!=null)
        {
            using var reader=XmlReader.Create(source,new XmlReaderSettings{DtdProcessing=DtdProcessing.Prohibit,XmlResolver=null});
            var definition=HighlightingLoader.Load(reader,HighlightingManager.Instance);
            foreach (var color in definition.NamedHighlightingColors)
            {
                color.Foreground=new SimpleHighlightingBrush(Color.Parse(color.Name switch
                {
                    "Comment"=>"#88AB92","Char" or "String"=>"#E8B188","NumberLiteral" or "TrueFalse"=>"#C1DC9A",
                    "MethodCall"=>"#E1D69D","Punctuation" or "StringInterpolation"=>"#E4E4E6","TypeKeywords" or
                    "ValueTypeKeywords" or "ReferenceTypeKeywords"=>"#75CEC3","Keywords" or "ExceptionKeywords" or
                    "ContextKeywords" or "GotoKeywords"=>"#D6A9E9",_=>"#90C6F9"
                }));
            }
            box.SyntaxHighlighting=definition;
        }
        box.TextChanged+=(_,_)=>Modified();
        box.AddHandler(InputElement.KeyDownEvent,(_,e)=>
        {
            if (e.KeyModifiers==KeyModifiers.Control && e.Key==Key.S ||
                e.KeyModifiers==(KeyModifiers.Control|KeyModifiers.Shift) && e.Key==Key.B)
            {
                e.Handled=true;
                _=s.TryAsync(()=>Save(e.Key==Key.B));
            }
        },RoutingStrategies.Tunnel);
        return box;
    }

    private void Cursor()
    {
        if (input==null) return;
        var caret=input.TextArea.Caret;
        location.Text=$"Ln {caret.Line}   Col {caret.Column}     UTF-8";
    }
    private void Modified()
    {
        if (loading || input==null || opened==null || closed) return;
        version++;
        bool dirty=input.Document.TextLength!=opened.Text.Length || input.Text!=opened.Text;
        bool notify=Dirty!=dirty;
        Volatile.Write(ref draft,dirty ? opened.Path : null);
        if (notify) host.Refresh();
        if (!dirty) ClearCheckpoint();
        Refresh();
    }

    private void Refresh()
    {
        if (closed) return;
        bool usable=s.Game!=null && s.Ready && !host.Extensions.Safe;
        bool trusted=usable && (!Editor || host.Extensions.Trusted);
        bool edit=(Detached || trusted) && !Busy && !Generated && opened!=null;
        if (input!=null) input.IsReadOnly=!edit;
        title.Text=(opened?.Path ?? "C# source")+(Dirty ? "  ●" : "")+
            (Detached ? "    ·    Recovered copy" : Generated ? "    ·    Generated" : "");
        title.Hint(title.Text);
        tool.IsEnabled=usable && !s.State.Playing && host.Extensions.Trusted && !Busy;
        save.Content=Detached ? "Save text copy…" : "Save";
        save.IsEnabled=edit && Dirty && changed==null && (Detached || !Editor || !s.State.Playing);
        compile.IsEnabled=!Detached && edit && changed==null && !s.Compiling && !host.Packages.Busy && (!Editor || !s.State.Playing);
        resolve.IsVisible=changed!=null || Generator==GeneratedSource.Timeline;
        resolve.IsEnabled=!Busy;
        restore.IsEnabled=s.Game!=null && !Busy;
        if (Detached) Status("Recovered independently. Save a text copy or copy the contents. The original source and recovery file stay untouched.");
        else if (changed!=null) Status("Changed on disk. Compare both copies before saving.",true);
        else if (!usable) Status("Open a trusted game to edit scripts.");
        else if (!trusted) Status("Local editor permission is disabled. Your draft is retained.",true);
        else if (Generated) Status(GameWorkspace.GeneratedHint(Generator));
        else if (opened==null) Status("Ctrl+S saves this source. Ctrl+Shift+B saves and builds it.");
    }
    private void Status(string text,bool issue=false)
    {
        notice.Foreground=issue ? Warn : Muted;
        notice.Text=text;
        notice.Hint(text);
    }
    internal async Task<bool> Review()
    {
        if (Busy) throw new InvalidOperationException("Finish the current code operation.");
        if (!Dirty) return true;
        long before=version;
        int choice=await Ask(Owner,"Unsaved source","Keep working on "+opened!.Path+" or discard this draft?","Keep editing","Discard",
            Detached ? "Save text copy…" : "Save");
        if (before!=version || choice<2) return false;
        if (choice==3) {await Save(false);return !Dirty;}
        return true;
    }
    internal async Task Open(string path)
    {
        if (path==Current && Dirty) {Input.Focus();return;}
        if (!await Review()) return;
        await Work(async ()=>
        {
            var data=await Task.Run(()=>Files.Read(path,s.Token),s.Token);
            Show(data);
        });
    }
    private void Show(ScriptText current,bool focus=true)
    {
        if (closed) return;
        loading=true;
        try
        {
            var box=Input;
            box.Text=current.Text;
            box.Document.UndoStack.ClearAll();
            box.CaretOffset=0;
            box.ScrollToHome();
            Detached=false;
            opened=current;
            version++;
            changed=null;
            Volatile.Write(ref draft,null);
            center.Content=box;
            if (focus) box.Focus();
            host.Refresh();
            Cursor();
            Status(Editor ? "Editor code    ·    Trusted code can run on save" : "Gameplay    ·    Changes during Play activate after Stop");
            ClearCheckpoint();
        }
        finally {loading=false;Refresh();}
    }
    private async Task Work(Func<Task> body)
    {
        if (Busy || closed) throw new InvalidOperationException("Another source operation is active.");
        Busy=true;
        Refresh();
        try {await body();}
        catch(Exception e) {Status(e.Message,true);throw;}
        finally {Busy=false;Refresh();}
    }
    private async Task PickFile()
    {
        var list=await Task.Run(()=>Files.List(s.Token),s.Token);
        if (list.Length==0) throw new InvalidOperationException("Create a C# behavior first.");
        new Picker<string>("Open C# file",()=>list.Select(n=>new Choice<string>(Path.GetFileName(n),n,n,"script")),
            path=>_=s.TryAsync(()=>Open(path))).Show(Owner);
    }
    private async Task New(bool editor)
    {
        string? value=await Prompt(Owner,editor ? "New editor window" : "New gameplay behavior",
            editor ? "Trusted editor class in Editor/" : "C# class in Scripts/",editor ? "SceneSummary" : "Turntable","Create");
        if (value!=null) await Create(value.Trim(),editor);
    }
    internal async Task Create(string name,bool editor=false)
    {
        GameWorkspace.CheckName(name);
        if (!await Review()) return;
        var game=Files.Game;
        string revision=s.Tools.Status().Revision;
        void Check()=>s.Tools.RequireEditing(revision);
        await Work(async ()=>
        {
            Check();
            var data=await s.Activity.Run("Create C# source",job=>Task.Run(()=>
            {
                string path=editor ? "Editor/"+name+".cs" : "Scripts/"+name+".cs";
                if (editor)
                {
                    var template="""
                        using Cosmic.Editor.UI;

                        [Tool("local.__Id__", "__Name__")]
                        public sealed class __Name__ : ISelectionWindow
                        {
                            private const int PageSize = 64;
                            private int page;

                            public void Draw(IEditorContext context, IView view)
                            {
                                var items = context.Capture().Objects;
                                var lastPage = System.Math.Max(0, (items.Count - 1) / PageSize);
                                page = System.Math.Clamp(page, 0, lastPage);
                                view.Label("__Name__", true);
                                view.Label($"Selected objects   {items.Count}");
                                if (lastPage > 0) view.Label($"Page {page + 1} of {lastPage + 1}");
                                if (page > 0) view.Button("Previous page", () => { --page; view.Refresh(); });
                                if (page < lastPage) view.Button("Next page", () => { ++page; view.Refresh(); });
                                int end = System.Math.Min(items.Count, (page + 1) * PageSize);
                                for (int i = page * PageSize; i < end; i++)
                                    view.Label($"{items[i].Id}   {items[i].Name}");
                            }
                        }
                        """.Replace("__Id__",name.ToLowerInvariant().Replace('_','-')).Replace("__Name__",name);
                    Files.WriteTool(path,"absent",template,job.Token,Check);
                }
                else game.NewScript(name,game.Capture(job.Token).Digest,job.Token,Check);
                return Files.Read(path,job.Token);
            },job.Token),s.Token,revision:revision,target:name,exclusive:true,estimate:1<<20);
            Show(data);
            _=s.TryAsync(host.ProjectPane.Scan);
        });
    }
    internal async Task Save(bool build)
    {
        if (Detached)
        {
            if (build) throw new InvalidOperationException("Recovered copies cannot be compiled directly.");
            var path=await Pick(Owner,"Save recovered text","*.txt",true,"Recovered.cs.txt");
            if (path!=null) await SaveRecovered(path);
            return;
        }
        var game=Files.Game;
        var source=opened ?? throw new InvalidOperationException("Open a C# source file first.");
        if (Generated) throw new InvalidOperationException(GameWorkspace.GeneratedHint(Generator));
        if (changed!=null) throw new IOException("Resolve the disk conflict first.");
        if (s.Compiling || host.Packages.Busy || host.Extensions.Busy && Editor)
            throw new InvalidOperationException("Wait for the current build or package operation.");
        var text=Input.Text;
        bool editor=Editor;
        string revision=s.Tools.Status().Revision;
        ulong run=s.Tools.RunIdentity;
        bool playing=s.Project.State.Playing;
        void Check()
        {
            if (host.Extensions.Safe || s.Closed) throw new InvalidOperationException("Session unavailable.");
            lock(s.Tools.Commands)
            {
                if (editor || !playing) s.Tools.RequireEditing(revision);
                else if (run!=s.Tools.RunIdentity || !s.Project.State.Playing)
                    throw new InvalidOperationException("Play ended. Review the current code before saving.");
            }
        }
        await Work(async ()=>
        {
            Check();
            if (Dirty)
            {
                var result=await s.Activity.Run("Save C# file",job=>Task.Run(()=>
                {
                    void Publish() {Check();job.Committing("Publishing source");}
                    return editor ? Files.WriteTool(source.Path,source.Digest,text,job.Token,Publish)
                        : game.WriteScript(source.Path,source.Digest,text,job.Token,Publish);
                },job.Token),s.Token,revision:revision,target:source.Path,exclusive:true,estimate:2<<20);
                opened=new(result.Path,result.Digest,text);
                Volatile.Write(ref draft,null);
                host.Refresh();
                version++;
                ClearCheckpoint();
                Status(result.Warning ?? "Saved "+result.Path,result.Warning!=null);
            }
            if (!build || closed) return;
            Status(editor ? "Reloading editor tools…" : "Compiling gameplay…");
            if (editor) await host.Extensions.Reload(true,s.Token);
            else await s.Compile();
            var issue=editor ? host.Extensions.Diagnostics : s.CompileIssue;
            var log=editor ? issue : s.CompilerOutput;
            Diagnostics(log);
            Status(issue ?? (editor ? "Editor tools loaded" : playing ? "Build queued for Stop" : "Game scripts active"),issue!=null);
        });
    }

    internal async Task InspectDisk()
    {
        if (closed || checking || Busy || opened==null || s.Closed) return;
        checking=true;
        var source=opened;
        try
        {
            await Checkpoint();
            if (closed || Busy || Detached || source!=opened || !Root.IsEffectivelyVisible || !Root.IsAttachedToVisualTree()) return;
            var current=await Task.Run(()=>
            {
                var file=AssetOperations.Child(Files.Game.Root,source.Path);
                using var input=new FileStream(file,FileMode.Open,FileAccess.Read,FileShare.Read|FileShare.Delete);
                if (input.Length>GameWorkspace.MaximumCodeBytes) throw new InvalidDataException("Script exceeds 1 MiB.");
                if (Convert.ToHexString(System.Security.Cryptography.SHA256.HashData(input))==source.Digest) return source;
                return Files.Read(source.Path,s.Token);
            },s.Token);
            if (closed || opened!=source || Busy) return;
            if (current.Digest==source.Digest)
            {
                if (changed!=null) {changed=null;Status("Matches disk.");Refresh();}
                return;
            }
            if (Dirty) {changed=current;Refresh();}
            else
            {
                int offset=Input.CaretOffset;
                Show(current,false);
                Input.CaretOffset=Math.Min(offset,current.Text.Length);
                Status("Reloaded the external change.");
            }
        }
        catch(Exception e) when (e is IOException or InvalidOperationException or UnauthorizedAccessException or InvalidDataException)
        {Status(e.Message,true);}
        finally {checking=false;}
    }
    private async Task Resolve()
    {
        var disk=changed;
        if (Busy) return;
        bool timeline=disk==null && Generator==GeneratedSource.Timeline;
        if (disk==null && !timeline) return;
        if (timeline) disk=opened;
        if (disk==null) return;
        long before=version;
        var dialog=new Window{Title="Compare "+disk.Path,Width=1030,Height=690,MinWidth=620,MinHeight=400,
            Background=PanelBg,ShowInTaskbar=false,WindowStartupLocation=WindowStartupLocation.CenterOwner};
        Control Compare(string name,string text)=>Down("Auto,*",Label(name,14,Fore,true),
            new TextEditor{IsReadOnly=true,Text=text,ShowLineNumbers=true,Background=Inset,Foreground=Fore,LineNumbersForeground=Muted,
                SyntaxHighlighting=Input.SyntaxHighlighting,FontSize=13,FontFamily=Input.FontFamily,Margin=new(0,8,4,8)});
        if (timeline)
        {
            var generated=await Task.Run(()=>Files.Game.CompareTimeline(disk.Path,disk.Text,s.Project.Character),s.Token);
            if (before!=version || disk!=opened || Busy) throw new IOException("The source changed. Compare again.");
            string message=generated.Matches ? "This controller matches its take." :
                "The controller differs from the take. Copy any changes you want to keep. Both versions remain untouched.";
            dialog.Content=Surface(Down("Auto,*,Auto",ProjectStart.Paragraph(message),
                Across("*,*",Compare("Controller on disk",disk.Text),Compare("From the saved take",generated.Text)),
                Row(ActionButton("Close",dialog.Close))),PanelBg,12);
            await dialog.ShowDialog(Owner);
            return;
        }
        var options=Row(ActionButton("Cancel",()=>dialog.Close(0)),ActionButton("Use disk",()=>dialog.Close(1)),
            ActionButton("Keep draft for editing",()=>dialog.Close(2)));
        dialog.Content=Surface(Down("Auto,*,Auto",ProjectStart.Paragraph("Compare before deciding. Keeping the draft accepts the new disk version as its base. Save separately to replace the file."),
            Across("*,*",Compare("Local draft",Input.Text),Compare("Disk",disk.Text)),options),PanelBg,12);
        int choice=await dialog.ShowDialog<int>(Owner);
        if (choice>0) await Choose(disk,before,choice==2);
    }
    internal async Task Choose(ScriptText disk,long before,bool keep)
    {
        if (Busy || disk!=changed || before!=version || opened?.Path!=disk.Path) throw new IOException("Review the current versions first.");
        await Work(async ()=>
        {
            var latest=await Task.Run(()=>Files.Read(disk.Path,s.Token),s.Token);
            if (latest!=disk || disk!=changed || before!=version) throw new IOException("Source changed during review. Compare again.");
            if (!keep) Show(disk);
            else
            {
                opened=disk;
                changed=null;
                Modified();
                Status("Draft retained. Review it before saving.");
            }
        });
    }

    private sealed record Diagnostic(string? File,int Line,int Column,string Message)
    {
        public override string ToString()=>File==null ? Message : $"{Path.GetFileName(File)}  {Line}:{Column}    {Message}";
    }
    [GeneratedRegex(@"^(?<file>.+?\.cs)\((?<line>\d+),(?<column>\d+)\):\s*(?<text>(?:error|warning)\s.+)$",RegexOptions.CultureInvariant)]
    private static partial Regex IssueLine();
    private void Diagnostics(string? output)
    {
        var rows=new List<Diagnostic>();
        if (output!=null) foreach (string line in output.Split('\n',StringSplitOptions.RemoveEmptyEntries|StringSplitOptions.TrimEntries).Distinct())
        {
            if (rows.Count==128) break;
            var match=IssueLine().Match(line);
            if (match.Success && int.TryParse(match.Groups["line"].Value,out int row) && int.TryParse(match.Groups["column"].Value,out int column))
                rows.Add(new(match.Groups["file"].Value.Replace('\\','/'),row,column,match.Groups["text"].Value.Split(" [",2)[0]));
            else if (line.Contains("error",StringComparison.OrdinalIgnoreCase) && !line.EndsWith("Error(s)"))
                rows.Add(new(null,0,0,line));
        }
        Messages.ItemsSource=rows;
        Messages.IsVisible=rows.Count>0;
    }
    internal async Task Jump()
    {
        if (Messages.SelectedItem is not Diagnostic {File:{} file} message) return;
        var list=await Task.Run(()=>Files.List(s.Token),s.Token);
        var matches=list.Where(f=>file.Equals(f,StringComparison.OrdinalIgnoreCase) ||
            file.EndsWith("/"+f,StringComparison.OrdinalIgnoreCase)).ToArray();
        if (matches.Length!=1)
            matches=list.Where(f=>Path.GetFileName(f).Equals(Path.GetFileName(file),StringComparison.OrdinalIgnoreCase)).ToArray();
        if (matches.Length!=1) throw new InvalidOperationException("Choose the matching project file explicitly.");
        if (Current!=matches[0]) await Open(matches[0]);
        if (Current!=matches[0]) return;
        int line=Math.Clamp(message.Line,1,Input.Document.LineCount);
        var block=Input.Document.GetLineByNumber(line);
        Input.CaretOffset=block.Offset+Math.Clamp(message.Column-1,0,block.Length);
        Input.ScrollToLine(line);
        Input.Focus();
    }

    public void Dispose()
    {
        closed=true;
        s.Changed-=Refresh;
        timer.Stop();
    }
}
