using Cosmic.Tools;
using ICSharpCode.AvalonEdit.Highlighting;
using ICSharpCode.AvalonEdit.Highlighting.Xshd;
using ICSharpCode.AvalonEdit.Indentation.CSharp;
using ICSharpCode.AvalonEdit.Search;
using System.IO;
using System.Text.RegularExpressions;
using System.Windows;
using System.Windows.Controls;
using System.Windows.Input;
using System.Windows.Media;
using System.Xml;

namespace Cosmic.Studio;

internal partial class SourceEditor : UserControl,IDisposable
{
    private readonly Shell shell;
    private readonly GameWorkspace game;
    private readonly SceneTools tools;
    private readonly CodeIndex files;
    private readonly SearchPanel search;
    private readonly CancellationTokenSource lifetime;
    private CancellationTokenSource? building;
    private ScriptText? current;
    private bool switching,busy,reviewing,reviewed;
    private static readonly Lazy<IHighlightingDefinition> csharp=new(Scheme);
    private static readonly Brush failed=new SolidColorBrush(Color.FromRgb(255,157,138));
    internal string? FilePath=>current?.Path;
    internal bool Modified=>Source.IsModified;
    internal bool Busy=>busy;

    // Keep AvalonEdit's full C# lexer. Apply Studio's palette to a private
    // copy so no shared highlighting definitions are modified by a window.
    private static IHighlightingDefinition Scheme()
    {
        var manager=HighlightingManager.Instance;
        using var resource=typeof(HighlightingManager).Assembly.GetManifestResourceStream(
            "ICSharpCode.AvalonEdit.Highlighting.Resources.CSharp-Mode.xshd");
        if (resource==null) return manager.GetDefinition("C#");
        using var reader=XmlReader.Create(resource,new XmlReaderSettings { DtdProcessing=DtdProcessing.Prohibit,
            IgnoreWhitespace=true, IgnoreComments=true });
        var definition=HighlightingLoader.LoadXshd(reader);
        foreach (var color in definition.Elements.OfType<XshdColor>())
        {
            string rgb=color.Name switch
            {
                "Comment"=>"#84B49B",
                "String" or "Char"=>"#F2C394",
                "Punctuation" or "StringInterpolation"=>"#D4DEEC",
                "Preprocessor" or "ContextKeywords" or "Keywords" or "GotoKeywords"=>"#DAABED",
                "MethodCall"=>"#FFDC9D",
                "NumberLiteral" or "TrueFalse" or "NullOrValueKeywords"=>"#8DE7CD",
                "ValueTypeKeywords" or "TypeKeywords" or "ReferenceTypeKeywords"=>"#60D4CB",
                _=>"#8AC2FF"
            };
            color.Foreground=new SimpleHighlightingBrush((Color)ColorConverter.ConvertFromString(rgb));
        }
        return HighlightingLoader.Load(definition,manager);
    }

    internal SourceEditor(Shell shell,GameWorkspace project,SceneTools tools,CodeIndex index,CancellationToken cancel)
    {
        this.shell=shell;
        game=project;
        this.tools=tools;
        files=index;
        lifetime=CancellationTokenSource.CreateLinkedTokenSource(cancel);
        InitializeComponent();
        Source.SyntaxHighlighting=csharp.Value;
        Source.Options.HighlightCurrentLine=true;
        Source.Options.ConvertTabsToSpaces=true;
        Source.Options.IndentationSize=4;
        Source.TextArea.IndentationStrategy=new CSharpIndentationStrategy(Source.Options);
        Source.TextArea.SelectionBrush=new SolidColorBrush(Color.FromRgb(45,83,104));
        Source.TextArea.SelectionForeground=Brushes.White;
        Source.TextArea.TextView.CurrentLineBackground=new SolidColorBrush(Color.FromRgb(29,37,48));
        Source.TextArea.TextView.CurrentLineBorder=null;
        search=SearchPanel.Install(Source);
        search.MarkerBrush=new SolidColorBrush(Color.FromArgb(118,203,139,70));
        FileList.ItemsSource=files.Files.Select(item=>item.Path).ToArray();
        FileList.SelectionChanged+=async (_,_) =>
        {
            if (switching || FileList.SelectedItem is not string path || current?.Path==path) return;
            ChangeSelection(current?.Path);
            if (!busy) await ShowSource(path);
        };
        Source.TextChanged+=(_,_)=>State();
        Source.TextArea.Caret.PositionChanged+=(_,_)=>UpdatePosition();
        ReadButton.Click+=async (_,_)=>{ if (current!=null) await ShowSource(current.Path,true); };
        SaveButton.Click+=async (_,_)=>await SaveFile();
        BuildButton.Click+=async (_,_)=>{ if (building!=null) building.Cancel(); else await Compile(); };
        Log.MouseDoubleClick+=async (_,_)=>await Follow(Log.TextArea.Caret.Line);
        PreviewKeyDown+=Shortcut;
        if (game.Last is { } recent) Report(recent);
        UpdatePosition();
        State();
    }

    private void ChangeSelection(string? value)
    {
        switching=true;
        try { FileList.SelectedItem=value; }
        finally { switching=false; }
    }

    private void UpdatePosition()
    {
        var caret=Source.TextArea.Caret;
        Position.Text=$"Ln {caret.Line:N0}    Col {caret.Column:N0}     UTF-8";
    }

    private void State()
    {
        FileList.IsEnabled=!busy;
        Source.IsReadOnly=busy || current==null;
        Dirty.Text=Source.IsModified ? "●" : "";
        ReadButton.IsEnabled=!busy && current!=null;
        SaveButton.IsEnabled=!busy && current!=null && Source.IsModified;
        BuildButton.IsEnabled=building!=null || (!busy && current!=null);
        BuildButton.Content=building==null ? "Save and build" : "Cancel build";
    }

    private void Message(string value,bool warning=false)
    {
        Result.Foreground=warning ? failed : (Brush)FindResource("Mint");
        Result.Text=value.ReplaceLineEndings(" ");
        Result.ToolTip=value;
        Status.Text=warning ? Result.Text : "Ctrl+F   Find     ·     Ctrl+S   Save     ·     Ctrl+Shift+B   Build";
        Status.ToolTip=warning ? value : null;
    }

    private void Report(ProjectBuild result)
    {
        Log.Text=result.Output;
        Log.ScrollToHome();
        Message(result.Issue ?? (result.Cached ? "Up to date" : $"Succeeded in {result.Milliseconds:N0} ms"),
            result.Issue!=null);
        if (!result.Succeeded && !string.IsNullOrEmpty(result.Output))
        {
            Status.Text="Double-click a compiler error to locate it in the source.";
            foreach (var line in Log.Document.Lines)
            {
                if (!Log.Document.GetText(line).Contains("error ",StringComparison.OrdinalIgnoreCase)) continue;
                Log.ScrollToLine(line.LineNumber);
                break;
            }
        }
    }

    private async Task<bool> Confirm(Func<MessageBoxResult>? ask=null)
    {
        if (current==null || !Source.IsModified) return true;
        var answer=ask?.Invoke() ?? MessageBox.Show(Window.GetWindow(this),
            $"Save your edits to {current.Path}?","Unsaved C# source",MessageBoxButton.YesNoCancel,
            MessageBoxImage.Question,MessageBoxResult.Cancel);
        return answer==MessageBoxResult.No || (answer==MessageBoxResult.Yes && await SaveFile());
    }

    internal async Task<bool> ShowSource(string path,bool refresh=false,Func<MessageBoxResult>? ask=null)
    {
        if (busy) return false;
        if (current?.Path==path && !refresh) return true;
        if (!await Confirm(ask)) return false;
        busy=true;
        State();
        try
        {
            var cancel=lifetime.Token;
            var text=await Task.Run(()=>game.ReadScript(path,cancel),cancel);
            current=text;
            Source.Text=text.Text;
            Source.Document.UndoStack.ClearAll();
            Source.IsModified=false;
            Source.CaretOffset=0;
            Source.ScrollToHome();
            ChangeSelection(text.Path);
            if (refresh) Message("Loaded the latest file from disk");
            Source.Focus();
            return true;
        }
        catch (Exception error) { Message(error.Message,true); return false; }
        finally { busy=false; State(); }
    }

    internal async Task<bool> SaveFile()
    {
        if (busy || current==null) return false;
        if (!Source.IsModified) return true;
        busy=true;
        State();
        try
        {
            string revision=tools.Status().Revision;
            var before=current;
            string content=Source.Text;
            var cancel=lifetime.Token;
            var result=await Task.Run(()=>game.WriteScript(before.Path,before.Digest,content,cancel,
                ()=>tools.RequireEditing(revision)),cancel);
            current=new(result.Path,result.Digest,content);
            Source.IsModified=false;
            Message(result.Warning ?? "Saved "+result.Path,result.Warning!=null);
            return result.Warning==null;
        }
        catch (Exception error) { Message(error.Message,true); return false; }
        finally { busy=false; State(); }
    }

    internal async Task<ProjectBuild?> Compile()
    {
        if (busy || current==null || !await SaveFile()) return null;
        busy=true;
        building=CancellationTokenSource.CreateLinkedTokenSource(lifetime.Token);
        State();
        Message("Compiling project…");
        try
        {
            var result=await shell.BuildCode(building.Token,source:current);
            Report(result);
            return result;
        }
        catch (OperationCanceledException) { Message("Build canceled",true); return null; }
        catch (Exception error) { Message(error.Message,true); return null; }
        finally
        {
            building.Dispose();
            building=null;
            busy=false;
            State();
        }
    }

    [GeneratedRegex(@"^(?<file>.+\.cs)\((?<line>\d+),(?<column>\d+)(?:,\d+,\d+)?\)\s*:",
        RegexOptions.IgnoreCase|RegexOptions.CultureInvariant|RegexOptions.NonBacktracking)]
    private static partial Regex Diagnostic();

    internal async Task<bool> Follow(int number,Func<MessageBoxResult>? ask=null)
    {
        if (busy || number<1 || number>Log.LineCount) return false;
        try
        {
            string row=Log.Document.GetText(Log.Document.GetLineByNumber(number)).Trim();
            var match=Diagnostic().Match(row);
            if (!match.Success || !int.TryParse(match.Groups["line"].Value,out int line) ||
                !int.TryParse(match.Groups["column"].Value,out int column)) return false;
            string path=Path.GetFullPath(match.Groups["file"].Value,game.Root);
            // Compiler output cannot be used to select an arbitrary file.
            var file=files.Files.FirstOrDefault(item=>Path.GetFullPath(item.Path,game.Root).Equals(
                path,StringComparison.OrdinalIgnoreCase));
            if (file==null || !await ShowSource(file.Path,false,ask)) return false;
            var at=Source.Document.GetLineByNumber(Math.Clamp(line,1,Source.LineCount));
            Source.CaretOffset=at.Offset+Math.Clamp(column-1,0,at.Length);
            Source.ScrollToLine(at.LineNumber);
            Source.Focus();
            return true;
        }
        catch (Exception error) { Message(error.Message,true); return false; }
    }

    internal void Connect(Window window)
    {
        window.Loaded+=(_,_)=>Source.Focus();
        window.Closing+=async (_,e)=>
        {
            if (reviewed) return;
            e.Cancel=true;
            if (busy)
            {
                building?.Cancel();
                Message("Wait for the current operation to finish before closing",true);
                return;
            }
            if (reviewing) return;
            reviewing=true;
            try
            {
                if (!await Confirm()) return;
                reviewed=true;
                window.IsEnabled=false;
                _=window.Dispatcher.InvokeAsync(window.Close);
            }
            catch (Exception error) { Message(error.Message,true); }
            finally { reviewing=false; }
        };
    }

    private async void Shortcut(object sender,KeyEventArgs e)
    {
        if (e.Key==Key.Escape)
        {
            e.Handled=true;
            if (!search.IsClosed) search.Close();
            else if (building!=null) building.Cancel();
            else Window.GetWindow(this)?.Close();
        }
        else if (Keyboard.Modifiers==ModifierKeys.Control && e.Key==Key.S)
        {
            e.Handled=true;
            if (!e.IsRepeat && !busy) await SaveFile();
        }
        else if (Keyboard.Modifiers==(ModifierKeys.Control|ModifierKeys.Shift) && e.Key==Key.B)
        {
            e.Handled=true;
            if (!e.IsRepeat && !busy) await Compile();
        }
    }

    public void Dispose()
    {
        lifetime.Cancel();
        lifetime.Dispose();
        search.Uninstall();
    }
}
