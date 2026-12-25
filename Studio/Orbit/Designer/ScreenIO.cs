using Cosmic.Tools;
using Cosmic.UI;
using Component=Cosmic.UI.Component;

namespace Cosmic.Studio;

internal sealed partial class DesignerPane
{
    private void Loaded(ScreenFiles files)
    {
        if (Busy) throw new InvalidOperationException("Wait for the current operation.");
        timer.Stop();
        editorDelay.Stop();
        pendingText=showCode=shared=native=testingActive=false;
        Preview.Handles.Test(false);
        custom=null;customName=null;alert=null;
        drafts.Clear();
        tick=0;
        Document=new(files);
        showCode=Document.Error!=null;
        Fit();
        Refresh();
    }
    private async Task<bool> Replace()
    {
        if (Busy) return false;
        ApplyText();
        return !Dirty || await Ask(Owner,"Unsaved UI","Discard the layout and property drafts?",
            "Keep editing","Discard")==2;
    }
    private async Task New()
    {
        if (!await Replace()) return;
        _=library.Game;
        int choice=await Ask(Owner,"Create a screen","Inventory contains two card instances. Bind action 1 before publishing it.",
            "Cancel","Blank","Inventory");
        if (choice<2) return;
        var name=await Prompt(Owner,"New UI document","File name in Assets/UI","Inventory","Create");
        if (name!=null) Create(name,ScreenLibrary.Starter(choice==3));
    }
    internal void Create(string name,string xml)=>Loaded(library.New(name,xml));
    internal void Open(string name)=>Loaded(library.Game.ReadScreen(name));
    internal async Task OpenReviewed(string name)
    {
        if (await Replace()) Open(name);
    }
    private void PickScreen()
    {
        var list=library.Game.ScreenNames();
        if (list.Length==0) throw new InvalidOperationException("Create a screen in Assets/UI first.");
        new Picker<string>("UI documents",()=>list.Select(n=>new Choice<string>(n,".cui",n,"layers")),
            name=>_=s.TryAsync(async ()=>{if (await Replace()) Open(name);})).Show(Owner);
    }
    internal void Save()
    {
        if (Busy || custom!=null) throw new InvalidOperationException("Open a layout for editing first.");
        ApplyText();
        if (drafts.Count!=0) throw new InvalidOperationException("Finish or cancel the pending UI property edits.");
        Current.Save(library.Game,s.Token);
        alert=null;
        Caption();
        s.Report("Saved "+Current.Files[Current.Part].Relative);
    }
    internal void Undo(bool redo)
    {
        if (Busy || custom!=null || Document==null) return;
        ApplyText();
        Preview.Handles.Cancel();
        timer.Stop();
        alert=null;
        Current.Undo(redo);
        Refresh();
    }
    internal async Task InspectDisk()
    {
        if (Busy || closed || checking || !Visible || Document is not {} doc || custom!=null || s.Game==null) return;
        checking=true;
        try
        {
            var game=library.Game;
            long version=Version;
            var files=await Task.Run(()=>game.ReadScreen(doc.Files.Name),s.Token);
            if (closed || Busy || doc!=Document || Version!=version || pendingText) return;
            if (doc.Changed(files,drafts.Count!=0))
            {
                alert=null;
                Refresh();
            }
        }
        catch (Exception e) when (e is IOException or InvalidDataException or UnauthorizedAccessException or ArgumentException)
        {alert=e.Message;Caption();}
        finally {checking=false;}
    }
    private async Task Resolve()
    {
        ApplyText();
        if (Current.Conflict is not {} external) return;
        var version=Version;
        var dialog=new Window {Title="Compare UI sources",Width=960,Height=635,Background=PanelBg,
            WindowStartupLocation=WindowStartupLocation.CenterOwner,ShowInTaskbar=false};
        static Control Side(string name,string text)
        {
            var source=new TextBox{Text=text,AcceptsReturn=true,IsReadOnly=true,FontFamily=new("Consolas"),
                FontSize=13,Background=Inset,Foreground=Fore,TextWrapping=TextWrapping.Wrap};
            return Surface(Down("32,*",Label(name,14,Fore,true),source),Strip,6);
        }
        var tabs=new TabControl();
        foreach (var type in Enum.GetValues<ScreenPart>())
        {
            string mine=(type==Current.Part ? Current.Text : Current.Files[type].Text) ?? "(absent)";
            string theirs=external[type].Text ?? "(absent)";
            if (mine!=theirs || type==Current.Part)
                tabs.Items.Add(new TabItem{Header=type.ToString(),Content=Across("*,*",Side("Your version",mine),Side("Disk",theirs))});
        }
        var actions=Row(ActionButton("Cancel",dialog.Close),ActionButton("Use disk",()=>dialog.Close(2)),
            ActionButton("Keep draft",()=>dialog.Close(3)));
        actions.HorizontalAlignment=HorizontalAlignment.Right;
        dialog.Content=Surface(Down("*,34,36",tabs,
            Label("Keep draft retains the current source for editing. Other files use disk. Saving afterwards replaces the reviewed version.",13,Muted),actions),PanelBg,12);
        int result=await dialog.ShowDialog<int>(Owner);
        if (result>1) Resolve(external,version,result==3);
    }
    internal void Resolve(ScreenFiles reviewed,long version,bool keep)
    {
        if (Busy || Current.Conflict!=reviewed || Version!=version || library.Game.ReadScreen(reviewed.Name)!=reviewed)
            throw new IOException("The draft or disk version changed. Compare again.");
        if (!keep) drafts.Clear();
        Current.Reload(reviewed,keep);
        Refresh();
    }
    internal async Task Publish(bool reviewed)
    {
        if (Busy || s.State.Playing || s.Compiling || !s.Ready || custom!=null) throw new InvalidOperationException("Select a saved UI document in Edit.");
        ApplyText();
        _=Current.Live;
        if (Dirty || Current.Conflict!=null) throw new InvalidOperationException("Save and resolve pending edits before publication.");
        var files=Current.Files;
        var revision=s.Tools.Status().Revision;
        Busy=true;
        Refresh();
        try
        {
            var output=await Task.Run(()=>library.Review(files,s.Token),s.Token);
            if (!reviewed && await Ask(Owner,"Publish gameplay UI",files.Layout.Relative+" → "+files.Script+
                "\n\n"+output.Bytes+" cooked bytes. Installs the matched Cosmic.UI API as needed and builds game scripts. "+
                "Keep custom behavior in a separate partial class. Attach is a separate undoable operation.\n\n"+output.Input,
                "Cancel","Publish and build")!=2) return;
            var saved=await s.Activity.Run("Publish "+files.Name,job=>Task.Run(()=>
                library.Publish(files,output,revision,job.Token,()=>job.Committing("Publishing UI data"))),
                s.Token,target:files.Script,revision:revision,estimate:2L<<20,exclusive:true);
            if (saved.Warning!=null) throw new IOException(saved.Warning);
            await s.Compile();
            if (s.Game?.Last?.Succeeded!=true) throw new InvalidOperationException("Published UI. Fix build diagnostics before attaching.");
        }
        finally {Busy=false;Refresh();}
    }
    internal async Task Attach(bool reviewed)
    {
        if (Busy || custom!=null || Dirty || Current.Conflict!=null || s.State.Playing || s.Selection.Count!=1)
            throw new InvalidOperationException("Choose one scene object and a published screen in Edit.");
        var target=s.Selection.Single();
        var files=Current.Files;
        var revision=s.Tools.Status().Revision;
        if (!reviewed && await Ask(Owner,"Attach gameplay UI",files.Type+" → "+s.Project.Find(target).Name,
            "Cancel","Attach")!=2) return;
        if (s.Selection.Count!=1 || s.Selection[0]!=target || Current.Files!=files || Dirty)
            throw new InvalidOperationException("Selection or screen changed. Review again.");
        library.Attach(files,target,revision);
        s.Refresh();
    }
    internal void PickControl()
    {
        var controls=s.ScreenControls();
        if (controls.Length==0) throw new InvalidOperationException("Build a project with an AssemblyMetadata entry Cosmic.UI.Control.Name first.");
        new Picker<string>("Trusted C# control",()=>controls.Select(n=>new Choice<string>(n,"Compose()",n,"script")),
            name=>_=s.TryAsync(async ()=>
            {
                if (await Ask(Owner,"Run a C# factory","Execute "+name+".Compose from the active trusted assembly? "+
                    "Its live output is read only. The original XML stays separate.","Cancel","Inspect")!=2) return;
                InspectControl(name);
            })).Show(Owner);
    }
    internal void InspectControl(string name)
    {
        ApplyText();
        var component=Component.Load(s.InstantiateScreen(name));
        custom=component;
        customName=name;
        customSelection=custom.Id(0);
        showCode=false;
        Fit();
        Refresh();
    }
    private async Task NewAction()
    {
        if (Busy || s.Compiling || s.State.Playing) throw new InvalidOperationException("Wait for Edit.");
        var revision=s.Tools.Status().Revision;
        string? value=await Prompt(Owner,"Create a game action","ID, name and optional controls","1 Equip Key.Space Pad.South","Review");
        if (value==null) return;
        string[] fields=value.Split(' ',StringSplitOptions.RemoveEmptyEntries);
        if (fields.Length<2 || !int.TryParse(fields[0],out int id)) throw new ArgumentException("Expected a numeric ID and name.");
        if (await Ask(Owner,"Create and compile action",value+"\n\nCreate Scripts/Input_"+fields[1]+".cs and build the project?",
            "Cancel","Create")!=2) return;
        await Action(id,fields[1],fields[2..],revision);
    }
    internal async Task Action(int id,string name,string[] inputs,string revision)
    {
        library.AddAction(id,name,inputs,revision);
        await s.Compile();
        Refresh();
    }
}
