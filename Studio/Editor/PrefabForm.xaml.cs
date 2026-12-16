using Cosmic.Tools;
using System.Windows;
using System.Windows.Controls;
using System.Windows.Input;
using System.Windows.Media;

namespace Cosmic.Studio;

internal partial class PrefabForm : UserControl,IDisposable
{
    private enum Mode { Welcome, Place, New, Replace, Add, Confirm }
    private static readonly Brush warning=new SolidColorBrush(Color.FromRgb(255,172,151));
    private readonly Shell shell;
    private readonly string? initial;
    private PrefabScene scene=null!;
    private Mode mode;
    private bool disposed,switching,validation,stale=true;
    private string[] names=[];
    private CancellationTokenSource? active;
    internal bool Busy=>active!=null;
    internal PrefabAsset? Asset { get; private set; }
    internal PrefabInstances? Placed { get; private set; }
    private Window? dialog;

    internal PrefabForm(Shell owner,string title,string? recent,bool models,Guid? recentModel)
    {
        shell=owner;
        initial=recent;
        initialModel=recentModel;
        Models=models;
        InitializeComponent();
        if (Models) WireModels();
        GameTitle.Text=title;
        GameTitle.ToolTip=title;
        Message("Reviewing the project library…");
        Filter.TextChanged+=(_,_)=>FilterList();
        Library.SelectionChanged+=async (_,_)=>
        {
            if (switching) return;
            if (Library.SelectedItem is string name) await Inspect(name);
            else if (!Busy && !stale && Library.SelectedItem is ModelRow row) ShowModel(row);
        };
        Copies.TextChanged+=(_,_)=>UpdatePlan();
        foreach (var box in new[]{NewName,RootLabel,PosX,PosY,PosZ,Factor,Copies,StepX,StepY,StepZ})
            box.TextChanged+=(_,_)=>
            {
                if (!Busy && validation && !stale)
                {
                    if (mode==Mode.New) Message("Choose a unique name. No existing files will be overwritten.");
                    else DescribeState();
                }
            };
        NewName.TextChanged+=(_,_)=>
        {
            Location.Text=$"Prefabs / {NewName.Text}.cosmicprefab";
            Buttons();
        };
        Refresh.Click+=async (_,_)=>await Review();
        NewPrefab.Click+=(_,_)=>{ if (Models) AddModel(); else Capture(false); };
        UpdatePrefab.Click+=(_,_)=>Capture(true);
        Submit.Click+=async (_,_)=>await Apply();
        WirePicker();
        Buttons();
    }

    internal void Connect(Window window)
    {
        dialog=window;
        window.ContentRendered+=async (_,_)=>await Review();
        Dismiss.Click+=(_,_)=>Back();
        window.PreviewKeyDown+=(_,key)=>
        {
            if (key.Key!=Key.Escape) return;
            key.Handled=true;
            if (!key.IsRepeat) Back();
        };
        window.Closing+=(_,args)=>
        {
            if (Busy) { args.Cancel=true; Cancel(); }
            else if (pendingModel!=null)
            {
                args.Cancel=true;
                _=CloseAfterRelease(window);
            }
        };
    }

    internal void Back()
    {
        if (Busy) { Cancel(); return; }
        if (Picking) EndPicker();
        else if (mode==Mode.Confirm) { _=DiscardModel(); return; }
        else if (mode==Mode.Add) Show(Model==null ? Mode.Welcome : Mode.Place);
        else if (mode is Mode.New or Mode.Replace) Show(Asset==null ? Mode.Welcome : Mode.Place);
        else { dialog?.Close(); return; }
        DescribeState();
    }

    private void DescribeState()
    {
        if (stale) Message("The scene changed. Refresh the library to review the current selection.",true);
        else if (mode==Mode.Add) Message("Review builds a temporary copy. Your project stays unchanged.");
        else if (mode==Mode.Confirm) Message("The review includes all selected meshes and their dependencies.");
        else if (Models && Model==null) Message("Choose Import model to add a reusable assembly.");
        else if (!Models && Asset==null) Message(scene.Root==0 ? "Select an object in the hierarchy to capture a prefab." :
            "Use New prefab to capture the selection and its children.");
        else Message("Placed copies are independent. Use Ctrl+Z to undo the whole placement.");
    }

    private void Message(string text,bool issue=false)
    {
        validation=false;
        Details.Text=text;
        Details.ToolTip=text;
        Details.Foreground=issue ? warning : (Brush)FindResource("Soft");
        Details.ScrollToHome();
    }

    private void Buttons()
    {
        bool canEdit=!Busy && !stale && scene!=null;
        bool capture=mode is Mode.New or Mode.Replace;
        bool importing=mode is Mode.Add or Mode.Confirm;
        Body.IsEnabled=!Busy;
        Shelf.IsEnabled=!Picking;
        Library.IsEnabled=Filter.IsEnabled=!stale && !capture && !importing;
        Refresh.IsEnabled=stale || !importing;
        NewPrefab.IsEnabled=canEdit && !capture && !importing && (Models || scene!.Root!=0);
        UpdatePrefab.IsEnabled=NewPrefab.IsEnabled && !Models;
        PlacePage.IsEnabled=CapturePage.IsEnabled=ModelPage.IsEnabled=ConfirmPage.IsEnabled=!stale;
        Dismiss.Content=Busy ? "Cancel" : Picking || capture || importing ? "Back" : "Close";
        Dismiss.IsEnabled=active?.IsCancellationRequested!=true;
        Submit.Visibility=mode==Mode.Welcome ? Visibility.Collapsed : Visibility.Visible;
        Submit.Content=Picking ? "Choose" : mode==Mode.New ? "Save prefab" :
            mode==Mode.Replace ? "Replace prefab" : mode==Mode.Add ? "Review model" :
            mode==Mode.Confirm ? "Add to project" :
            ReadCount(out int n) && n>1 ? $"Place {n:N0} copies" : "Place copy";
        Submit.IsEnabled=canEdit && (Picking ? Results.SelectedItem!=null :
            capture ? scene!.Root!=0 && !string.IsNullOrWhiteSpace(NewName.Text) :
            mode==Mode.Add ? !string.IsNullOrWhiteSpace(ImportFile.Text) && !string.IsNullOrWhiteSpace(ImportName.Text) :
            mode==Mode.Confirm ? ReviewingModel :
            mode==Mode.Place && layout!=null && remaining==0 && ReadCount(out _));
    }

    internal void InvalidateScene()
    {
        if (disposed || stale) return;
        stale=true;
        pendingModel?.Decline();
        if (Picking) EndPicker();
        SelectedRoot.Text="Refresh selection";
        SelectedRoot.ToolTip=null;
        Buttons();
        DescribeState();
    }

    private void Show(Mode page)
    {
        mode=page;
        Welcome.Visibility=page==Mode.Welcome ? Visibility.Visible : Visibility.Collapsed;
        PlacePage.Visibility=page==Mode.Place ? Visibility.Visible : Visibility.Collapsed;
        ModelPage.Visibility=page==Mode.Add ? Visibility.Visible : Visibility.Collapsed;
        ConfirmPage.Visibility=page==Mode.Confirm ? Visibility.Visible : Visibility.Collapsed;
        CapturePage.Visibility=page is Mode.New or Mode.Replace ? Visibility.Visible : Visibility.Collapsed;
        Buttons();
    }

    private void FilterList()
    {
        string query=Filter.Text.Trim();
        if (Models) { FilterModels(query); return; }
        string[] visible=query.Length==0 ? names : names.Where(n=>n.Contains(query,StringComparison.OrdinalIgnoreCase)).ToArray();
        switching=true;
        try
        {
            Library.ItemsSource=visible;
            Library.SelectedItem=Asset?.Name;
            if (Library.SelectedItem is string row) Library.ScrollIntoView(row);
        }
        finally { switching=false; }
        NoMatch.Text=names.Length==0 ? "No prefabs yet" : visible.Length==0 ? "No matches" : "";
        FilterHint.Visibility=Filter.Text.Length==0 ? Visibility.Visible : Visibility.Collapsed;
        Total.Text=names.Length.ToString("N0");
    }

    private void ShowAsset(PrefabAsset? next,bool keep=false)
    {
        Sockets.ItemsSource=null;
        layout=null;
        Asset=next;
        FilterList();
        if (next!=null)
        {
            Show(Mode.Place);
            Describe(next,keep);
        }
        else
        {
            Intro.Text=names.Length==0 ?
                "Create a reusable assembly from a scene object. Capture it here, then place independent copies in any scene in this project." :
                "Choose a prefab to review its contents or create one from the scene selection.";
            Show(Mode.Welcome);
        }
        DescribeState();
    }

    private void SetScene(PrefabScene context)
    {
        stale=true;
        scene=context;
        SelectedRoot.Text=scene.Root==0 ? "No object selected" : Label(scene.Root,scene.Label);
        SelectedRoot.ToolTip=SelectedRoot.Text;
    }

    internal Task Review()=>Run(false,async token=>
    {
        if (Picking) EndPicker();
        bool draft=mode is Mode.Add or Mode.Confirm;
        await ReleaseModel();
        if (disposed) return;
        if (draft) Show(Mode.Add);
        SetScene(shell.PrefabSelection(this));
        if (Models)
        {
            await ReadModels(Model?.Id ?? initialModel,draft,token);
            return;
        }
        Message("Reading prefabs…");
        var index=await shell.PrefabWork(this,(game,_,ct)=>game.ListPrefabs(ct),token);
        if (disposed) return;
        names=index.Names;
        // A bad file must never prevent browsing other assets. Only a
        // failed scan invalidates the entire catalog. Recheck the scene
        // after asynchronous I/O before allowing commands.
        stale=false;
        if (shell.PrefabSelection(this).Revision!=scene.Revision) InvalidateScene();
        var name=Asset?.Name ?? initial;
        if (name==null || !names.Contains(name)) name=names.FirstOrDefault();
        if (name==null) ShowAsset(null);
        else await ReadAsset(name,token);
    });

    internal Task Inspect(string name)=>Run(false,async token=>
    {
        if (stale || Picking || !names.Contains(name)) return;
        Message("Reading prefab…");
        await ReadAsset(name,token);
    });

    private async Task ReadAsset(string name,CancellationToken cancel)
    {
        try
        {
            var next=await shell.PrefabWork(this,(game,_,ct)=>game.InspectPrefab(name,cancel:ct),cancel);
            if (disposed) return;
            ShowAsset(next,next.Digest==Asset?.Digest);
        }
        catch
        {
            if (!disposed) ShowAsset(null);
            throw;
        }
    }

    internal void Capture(bool replace)
    {
        if (Models || Busy || stale || Picking || scene.Root==0 || replace && Asset==null) return;
        Show(replace ? Mode.Replace : Mode.New);
        SourceName.Text=Label(scene.Root,scene.Label);
        SourceName.ToolTip=SourceName.Text;
        CaptureTitle.Text=replace ? "Replace prefab" : "New prefab";
        NewName.IsReadOnly=replace;
        NewName.Text=replace ? Asset!.Name : scene.Label.Length<=80 ? scene.Label : "";
        Location.Text=$"Prefabs / {NewName.Text}.cosmicprefab";
        WriteHint.Text=replace ?
            $"Replace “{Asset!.Name}” ({Plural(Asset.Objects,"object")}) with this branch? The previous file will be backed up. Existing copies stay as they are." :
            "The prefab belongs to this project. Changes to the original object will not alter the saved asset.";
        Message(replace ? "Review the selected branch and the asset name before replacing." :
            "Choose a unique name. No existing files will be overwritten.");
        CapturePage.ScrollToTop();
        if (!replace) { NewName.Focus(); NewName.SelectAll(); }
        Buttons();
    }

    internal Task Apply()
    {
        if (disposed || Busy || stale) return Task.CompletedTask;
        if (Picking) { ChooseTarget(); return Task.CompletedTask; }
        return mode switch
        {
            Mode.New or Mode.Replace=>Run(true,Save),
            Mode.Add=>Run(true,PrepareModel),
            Mode.Confirm when ReviewingModel=>Run(true,PublishModel),
            Mode.Place=>Run(true,Models ? PlaceModel : Place),
            _=>Task.CompletedTask
        };
    }

    private async Task Save(CancellationToken cancel)
    {
        var source=scene;
        string label=NewName.Text;
        string expected=mode==Mode.Replace ? Asset!.Digest : "new";
        GameWorkspace.CheckPrefabName(label);
        if (expected!="new" && label!=Asset!.Name) throw new InvalidOperationException("Review the original asset name");
        Message("Saving the selected branch…");
        var result=await shell.PrefabWork(this,(game,tools,ct)=>
            game.SavePrefab(tools,source.Revision,source.Root,label,expected,ct),cancel);
        if (disposed) return;
        string notice=result.Warning ?? (!result.Changed ? $"“{label}” is already up to date." :
            result.Backup==null ? $"Saved “{label}”." : $"Replaced “{label}”. Backup saved as {result.Backup}.");
        shell.PrefabMessage(this,notice,result.Warning!=null);
        if (!names.Contains(label))
            names=names.Append(label).Order(StringComparer.OrdinalIgnoreCase).ToArray();
        Filter.Clear();
        ShowAsset(result.Asset);
        if (result.Warning!=null) InvalidateScene();
        if (stale) notice+=" Refresh before continuing.";
        Message(notice,stale);
    }

    private async Task Place(CancellationToken cancel)
    {
        var asset=Asset!;
        var source=scene;
        var places=Placements(layout!);
        Message("Adding copies to the scene…");
        var edit=await shell.PrefabWork(this,(game,tools,ct)=>
            game.PlacePrefab(tools,source.Revision,asset.Name,asset.Digest,places,ct),cancel);
        if (disposed) return;
        ReportPlacement(edit,asset.Name,places.Length,asset.Objects);
    }

    private void ReportPlacement(PrefabEdit edit,string name,int copies,uint objects)
    {
        Placed=edit.Instances;
        string notice=$"Placed “{name}”   ·   {Plural((long)copies*objects,"object")}   ·   Ctrl+Z to undo";
        if (edit.Instances.Migration.Fields!=0) notice+=$"   ·   Migrated {Plural((long)edit.Instances.Migration.Fields,"field")}";
        shell.PrefabMessage(this,notice,false);
        Message(notice);
    }

    internal void Cancel()
    {
        active?.Cancel();
        Message("Canceling…");
        Buttons();
    }

    private async Task Run(bool applying,Func<CancellationToken,Task> work)
    {
        if (disposed || Busy) return;
        using var request=active=new CancellationTokenSource();
        Placed=null;
        Buttons();
        try { await work(request.Token); }
        catch (OperationCanceledException) when (request.IsCancellationRequested)
        {
            if (!disposed)
            {
                Message("Canceled. Refresh to review the library.");
            }
        }
        catch (Exception error)
        {
            if (disposed) return;
            if (applying) shell.PrefabMessage(this,error.Message,true);
            Message(error.Message+(stale ? " Refresh before continuing." : ""),true);
            validation=applying && (error is ArgumentException || mode==Mode.Add);
        }
        finally
        {
            active=null;
            if (!disposed)
            {
                Buttons();
                if (Placed.HasValue) dialog?.Close();
            }
        }
    }

    public void Dispose()
    {
        if (disposed) return;
        disposed=true;
        pending?.Cancel();
        pending=null;
        active?.Cancel();
        pendingModel?.Decline();
        shell.EndPrefabForm(this);
    }
}
