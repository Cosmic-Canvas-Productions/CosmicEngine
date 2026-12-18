using Cosmic.Tools;

namespace Cosmic.Studio;

// A document has a single writer in a pane. Switching between layout, styles
// and theme never silently commits or discards another file's in-progress edit.
internal sealed class ScreenDraft
{
    internal ScreenFiles Files {get;private set;}
    internal ScreenPart Part {get;private set;}
    internal string Text {get;private set;}
    internal string Selected {get;private set;}="";
    internal UiDocument? LastGood {get;private set;}
    internal string? Error {get;private set;}
    internal ScreenFiles? Conflict {get;private set;}
    internal bool Dirty=>Text!=Source(Part);
    internal bool CanUndo=>past.Count>0;
    internal bool CanRedo=>future.Count>0;
    internal long Version {get;private set;}
    internal UiDocument Live=>LastGood!=null && Error==null ? LastGood :
        throw new InvalidOperationException(Error ?? "No valid layout.");
    private sealed record Step(string Data,string Id);
    private readonly List<Step> past=[],future=[];
    private string Source(ScreenPart part)=>Files[part].Text ?? part switch
    {ScreenPart.Styles=>"<Styles>\n</Styles>\n",ScreenPart.Theme=>"<Theme>\n</Theme>\n",_=>""};
    internal ScreenDraft(ScreenFiles files)
    {
        Files=files;
        Text=Source(Part);
        Read();
    }
    internal void Select(string id)
    {
        if (LastGood?.Origins.ContainsKey(id)==true) Selected=id;
    }
    private UiDocument Parse(string text)
    {
        string? Value(ScreenPart part)=>part==Part ? text : Files[part].Text;
        return new(Value(ScreenPart.Layout) ?? throw new InvalidDataException(Files.Layout.Relative+" is missing."),
            Files.Layout.Relative,Value(ScreenPart.Styles),Value(ScreenPart.Theme));
    }
    private void Accept(UiDocument next)
    {
        LastGood=next;
        Error=null;
        if (!next.Origins.ContainsKey(Selected)) Selected=next.Component.Id(0);
    }
    private void Read()
    {
        Version++;
        try { Accept(Parse(Text)); }
        catch (Exception e) when (e is InvalidDataException or ArgumentException or FormatException or IOException)
        {Error=e.Message;}
    }
    internal void PartOf(ScreenPart part)
    {
        if (part==Part) return;
        if (Dirty || Conflict!=null) throw new InvalidOperationException("Save or reload the current source first.");
        Part=part;
        Text=Source(Part);
        Clear();
        Read();
    }
    private void Clear() {past.Clear();future.Clear();}
    private void Push(List<Step> stack)
    {
        stack.Add(new(Text,Selected));
        while (stack.Count>128 || stack.Sum(x=>x.Data.Length)>8*1024*1024) stack.RemoveAt(0);
    }
    internal void SetText(string text)
    {
        if (Text==text) return;
        Push(past);
        future.Clear();
        Text=text;
        Read();
    }
    internal void Apply(Func<UiDocument,string> change,string? select=null)
    {
        if (Part!=ScreenPart.Layout) throw new InvalidOperationException("Choose Layout to make visual edits.");
        string next=change(Live);
        if (next==Text) return;
        var valid=Parse(next);
        Push(past);
        future.Clear();
        Text=next;
        Version++;
        if (select!=null) Selected=select;
        Accept(valid);
    }
    internal void Undo(bool redo=false)
    {
        var stack=redo ? future : past;
        if (stack.Count==0) return;
        Push(redo ? past : future);
        (Text,Selected)=stack[^1];
        stack.RemoveAt(stack.Count-1);
        Read();
    }
    internal bool Changed(ScreenFiles external,bool pending=false)
    {
        if (Files.Name!=external.Name) throw new ArgumentException("Expected the same screen.");
        if (Files==external)
        {
            if (Conflict==null) return false;
            Conflict=null;
            return true;
        }
        if (Conflict==external) return false;
        if (Dirty || pending || Conflict!=null) {Conflict=external;return true;}
        Reload(external,false);
        return true;
    }
    // A caller may retain the draft after inspecting the exact competing
    // contents. This rebases only the selected source. Save still checks disk.
    internal void Reload(ScreenFiles external,bool preserve)
    {
        if (Files.Name!=external.Name) throw new ArgumentException("Expected the same screen.");
        Files=external;
        Conflict=null;
        if (!preserve) {Text=Source(Part);Clear();}
        Read();
    }
    internal void Save(GameWorkspace game,CancellationToken cancel,Action? recheck=null)
    {
        _=Live;
        if (Conflict!=null) throw new IOException("Resolve the disk conflict before saving.");
        if (game.ReadScreen(Files.Name)!=Files) throw new IOException("The screen changed on disk. Compare before saving.");
        var version=Version;
        Files=game.SaveScreen(Files,Part,Text,cancel,()=>
        {
            if (Version!=version) throw new IOException("The UI draft changed.");
            recheck?.Invoke();
        });
        Read();
    }
}
