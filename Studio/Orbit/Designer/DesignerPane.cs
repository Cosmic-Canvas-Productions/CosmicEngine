using Avalonia.Controls.Primitives;
using Avalonia.VisualTree;
using Cosmic.Tools;
using Cosmic.UI;
using System.Diagnostics;
using Component=Cosmic.UI.Component;

namespace Cosmic.Studio;

internal sealed partial class DesignerPane : IDisposable
{
    private readonly StudioWindow host;
    private readonly Session s;
    private readonly ScreenLibrary library;
    private readonly StackPanel properties=Column(),palette=Row();
    private readonly ListBox outline=new(){Background=Brushes.Transparent,BorderThickness=new(0)};
    private readonly TextBlock notice=Label("",12,Muted),title=Label("",13,Fore,true);
    private readonly Button save,undo,mode,language,size,run,testing,part,resolve,share,source,publish,attach;
    private readonly Border left,right,stage,editorSide;
    private readonly Grid body,middle;
    private readonly TextBox code=new()
    {
        AcceptsReturn=true,AcceptsTab=true,FontFamily=new("Consolas"),FontSize=13,
        Background=Inset,Foreground=Fore,BorderBrush=Rule,SelectionBrush=Active,CaretBrush=Fore,
        TextWrapping=TextWrapping.NoWrap,VerticalContentAlignment=VerticalAlignment.Top,Padding=new(9),
        MaxLength=1048576
    };
    private readonly DispatcherTimer editorDelay=new(){Interval=TimeSpan.FromMilliseconds(225)};
    private readonly DispatcherTimer timer=new(){Interval=TimeSpan.FromMilliseconds(34)};
    private readonly DispatcherTimer poll=new(){Interval=TimeSpan.FromMilliseconds(680)};
    private readonly Dictionary<(string Id,string Key,bool Shared),string> drafts=[];
    internal readonly ScreenPreview Preview;
    internal readonly Control Root;
    internal ScreenDraft? Document {get;private set;}
    internal TextBox Editor=>code;
    internal bool Busy {get;private set;}
    internal string Path=>Document?.Files.Layout.Relative ?? customName ?? "Screen";
    internal bool Dirty=>Document?.Dirty==true || pendingText || drafts.Count!=0;
    internal long Version=>Document?.Version ?? -1;
    internal string Selected=>custom!=null ? customSelection : Document?.Selected ?? "";
    internal bool Editable=>!Busy && custom==null && Document is {Part:ScreenPart.Layout,Error:null,Files.Packaged:false} && !pendingText && !testingActive;
    internal bool Running=>timer.IsEnabled;
    private bool shared,showCode,native,testingActive,updating,pendingText,closed,checking;
    private string locale="",customSelection="";
    private string? customName,alert;
    private Component? custom;
    private (int Width,int Height) pixels=(1280,720);
    private ulong tick,first;
    private long started;
    private Window Owner=>(Window?)TopLevel.GetTopLevel(Root) ?? host;
    private bool Visible=>!closed && Root.IsAttachedToVisualTree() && Root.IsEffectivelyVisible;
    private ScreenDraft Current=>Document ?? throw new InvalidOperationException("Create or open a screen first.");
    private Component? Component=>custom ?? Document?.LastGood?.Component;
    private Button Tool(string name,Action action,string? tip=null)=>ActionButton(name,()=>s.Try(action),tip,true);
    private Button Job(string name,Func<Task> action,string? tip=null)=>Tool(name,()=>_=s.TryAsync(action),tip);
    private static ScrollViewer StripOf(Control child)=>new()
    {
        Content=child,HorizontalScrollBarVisibility=ScrollBarVisibility.Auto,
        VerticalScrollBarVisibility=ScrollBarVisibility.Disabled
    };
    internal DesignerPane(StudioWindow host)
    {
        this.host=host;
        s=host.Session;
        library=new(s);
        Preview=new(host,this);
        save=Tool("Save",Save,"Save the current source  Ctrl+S");
        publish=Job("Publish…",()=>Publish(false),"Cook a game interface and compile the project");
        attach=Job("Attach…",()=>Attach(false),"Attach to the selected scene object");
        source=Tool("XML",()=>ShowCode(!showCode),"Compare or edit XML and preview");
        undo=IconButton("undo","Undo UI edit  Ctrl+Z",()=>s.Try(()=>Undo(false)));
        mode=Tool("Desktop",()=>Display(!native,pixels,locale),"Switch between Avalonia and the game renderer");
        size=Tool("HD",ChooseSize,"Preview size in device pixels");
        language=Tool("Default",ChooseLanguage,"Preview localized text");
        run=IconButton("play","Preview UI animation on the fixed clock",ToggleRun);
        testing=Tool("Test",ToggleTest,"Navigate with Tab or arrows, activate with Enter. Escape ends testing.");
        part=Tool("Layout",ChoosePart,"Layout, stylesheet or theme");
        resolve=Job("Review conflict",Resolve);
        share=Tool("Instance",()=>{shared=!shared;Inspect();},"Edit a template or this instance only");
        title.Margin=new(7,0,9,0);
        title.MaxWidth=160;
        var tools=Row(title,Job("New…",New),Tool("Open…",PickScreen),save,undo,Tool("Redo",()=>Undo(true)),
            publish,attach,Tool("C# controls…",PickControl),Job("Action…",NewAction));
        var controls=Row(part,source,mode,size,language,testing,run,Tool("↤",()=>Seek(0),"First tick"),
            Tool("›",()=>Seek(tick+1),"Next tick"));
        Palette();
        left=Surface(Down("Auto,*,Auto",StripOf(palette),outline,StripOf(Row(
            Tool("↑",()=>Order(-1),"Move earlier"),Tool("↓",()=>Order(1),"Move later"),
            IconButton("tree","Change parent",()=>s.Try(PickParent)),IconButton("close","Remove element",Remove)))),Strip,6);
        right=Surface(Scroll(properties),Strip,8);
        stage=Surface(Preview.View,Black);
        editorSide=Surface(code,Inset,2);
        middle=Across("*,0",stage,editorSide);
        body=Across("160,*,220",left,middle,right);
        var status=Across("Auto,*",resolve,notice);
        notice.Margin=new(7,0);
        Root=Down("34,32,*,29",Surface(StripOf(tools),Strip),Surface(StripOf(controls)),body,status);
        Root.SizeChanged+=(_,_)=>Fit();
        Root.AttachedToVisualTree+=(_,_)=>Dispatch.UIThread.Post(()=>
        {
            if (!Visible) return;
            Fit();Refresh();poll.Start();
        },DispatcherPriority.Loaded);
        Root.DetachedFromVisualTree+=(_,_)=>{timer.Stop();poll.Stop();};
        code.TextChanged+=(_,_)=>CodeChanged();
        editorDelay.Tick+=(_,_)=>s.Try(ApplyText);
        timer.Tick+=(_,_)=>Animate();
        poll.Tick+=(_,_)=>_=s.TryAsync(InspectDisk);
        s.SceneReplaced+=Redraw;
        BindDrop();
        Refresh();
    }

    private void Fit()
    {
        double w=Root.Bounds.Width;
        bool split=showCode && w>=660;
        double a=showCode ? 0 : w>=680 ? 166 : w>=460 ? 125 : 0;
        double b=showCode || w<460 ? 0 : w>=800 ? 218 : 180;
        left.IsVisible=a>0;
        right.IsVisible=b>0;
        body.ColumnDefinitions[0].Width=new(a);
        body.ColumnDefinitions[2].Width=new(b);
        middle.ColumnDefinitions[0].Width=showCode && !split ? new(0) : new(1,GridUnitType.Star);
        middle.ColumnDefinitions[1].Width=showCode ? new(1,GridUnitType.Star) : new(0);
        stage.IsVisible=!showCode || split;
        editorSide.IsVisible=showCode;
    }

    private void CodeChanged()
    {
        if (updating || Document==null || !showCode || code.Text==Document.Text) return;
        pendingText=true;
        editorDelay.Stop();
        editorDelay.Start();
        Caption();
    }
    private void ApplyText()
    {
        editorDelay.Stop();
        if (!pendingText || Document==null) return;
        pendingText=false;
        Document.SetText(code.Text ?? "");
        Refresh(false);
    }
    internal void ShowCode(bool show)
    {
        ApplyText();
        if (Document==null) return;
        custom=null;
        if (!show && Current.Part!=ScreenPart.Layout) Current.PartOf(ScreenPart.Layout);
        showCode=show;
        Fit();
        Refresh();
    }
    private void Caption()
    {
        var doc=Document;
        bool active=doc!=null && custom==null;
        title.Text=(customName!=null && custom!=null ? "C# · "+customName : doc?.Files.Name ?? "UI Designer")+(Dirty ? " *" : "");
        title.Hint(Path);
        mode.Content=native ? "Game" : "Desktop";
        source.IsEnabled=doc!=null;
        part.IsEnabled=active;
        source.Content=showCode ? "Visual" : custom!=null ? "Document" : "XML";
        part.Content=doc?.Part.ToString() ?? "Layout";
        save.IsEnabled=active && !Busy && !doc!.Files.Packaged;
        undo.IsEnabled=active && !Busy && doc!.CanUndo;
        size.Content=$"{pixels.Width} × {pixels.Height}";
        language.Content=locale=="" ? "Default" : locale;
        publish.IsEnabled=active && !Busy && !s.State.Playing;
        attach.IsEnabled=publish.IsEnabled && !Dirty;
        testing.Content=testingActive ? "End test" : "Test";
        run.Content=Icon(Running ? "pause" : "play");
        resolve.IsVisible=doc?.Conflict!=null;
        string? error=doc?.Error ?? alert ?? Preview.Error;
        notice.Foreground=error!=null || doc?.Conflict!=null ? Warn : Muted;
        notice.Text=error ?? (doc?.Conflict!=null ? "Files changed on disk. Your draft is retained." :
            doc?.Files.Packaged==true ? "Read only    ·    "+doc.Files.Layout.Relative+"    ·    Update through Package Manager" :
            Component==null ? "Open a trusted project, then create a screen or inspect a C# control." :
            $"{Component.Count} elements    ·    {Selected}    ·    Tick {tick}    ·    "+(native ? "Vulkan" : "Avalonia"));
        notice.Hint(notice.Text ?? "");
    }
    private void Refresh(bool sync=true)
    {
        if (closed) return;
        if (sync && !pendingText && Document!=null && code.Text!=Document.Text && showCode)
        {
            updating=true;
            code.Text=Document.Text;
            code.CaretIndex=0;
            updating=false;
        }
        code.IsReadOnly=Busy || custom!=null || Document?.Files.Packaged==true;
        if (custom!=null) showCode=false;
        if (Component!=null && !Component.Locales.Contains(locale)) locale="";
        Redraw();
        Outline();
        Inspect();
        Caption();
    }
    private void Redraw()
    {
        if (closed || !Visible) return;
        Preview.Update(Component,native,pixels,locale,tick);
    }
    internal void Select(string id)
    {
        if (Selected==id) return;
        if (custom!=null) customSelection=id;
        else Document?.Select(id);
        alert=null;
        Outline();
        Inspect();
        Caption();
        Preview.Handles.InvalidateVisual();
    }
    internal void Display(bool game,(int Width,int Height) dimensions,string language)
    {
        if (dimensions.Width is <320 or >3840 || dimensions.Height is <180 or >2160)
            throw new InvalidOperationException("Use a supported preview resolution.");
        (native,pixels,locale)=(game,dimensions,language);
        Redraw();
        Caption();
    }
    private void ChooseSize()
    {
        var choices=new (int Width,int Height)[]{(640,360),(1280,720),(1680,720),(1920,1080),(2560,1080),(1024,768),(720,1280),(3840,2160)};
        new Picker<(int,int)>("Device size",()=>choices.Select(p=>new Choice<(int,int)>($"{p.Width} × {p.Height}",
            $"{Math.Min(p.Width/1280d,p.Height/720d):0.##}×",p,"game")),v=>s.Try(()=>Display(native,v,locale))).Show(Owner);
    }
    private void ChooseLanguage()
    {
        string[] names=["",..Component?.Locales ?? []];
        new Picker<string>("Translation",()=>names.Select(n=>new Choice<string>(n=="" ? "Default" : n,"",n,"file")),
            v=>s.Try(()=>Display(native,pixels,v))).Show(Owner);
    }
    private void ChoosePart()
    {
        new Picker<ScreenPart>("Source",()=>Enum.GetValues<ScreenPart>().Select(p=>new Choice<ScreenPart>(
            p.ToString(),Current.Files[p].Relative,p,"file")),p=>s.Try(()=>SetPart(p))).Show(Owner);
    }
    internal void SetPart(ScreenPart p)
    {
        ApplyText();
        Current.PartOf(p);
        ShowCode(true);
    }
    internal void ToggleTest()
    {
        testingActive=!testingActive;
        Preview.Handles.Test(testingActive);
        if (!testingActive) alert=null;
        Caption();
    }
    internal void Activate(string id,int action)
    {
        string? name=s.Project.Actions.Buttons.FirstOrDefault(b=>b.Id==action)?.Name;
        alert=$"{id}    ·    "+(action!=0 ? name ?? "Unresolved action "+action : "Desktop control")+"    ·    Preview only";
        Caption();
    }
    private void ToggleRun()
    {
        if (Running) timer.Stop();
        else {first=tick;started=Stopwatch.GetTimestamp();timer.Start();}
        Caption();
    }
    private void Animate()
    {
        if (!Visible) {timer.Stop();return;}
        tick=first+(ulong)(Stopwatch.GetElapsedTime(started).TotalSeconds*120);
        Redraw();
        notice.Text=$"Tick {tick}    ·    "+(native ? $"Vulkan    ·    {Preview.LastDrawMs:0.0} ms" : "Avalonia");
    }
    internal void Seek(ulong value) {timer.Stop();tick=value;Redraw();Caption();}
    public void Dispose()
    {
        closed=true;
        timer.Stop();poll.Stop();editorDelay.Stop();
        s.SceneReplaced-=Redraw;
        Preview.Dispose();
    }
}
