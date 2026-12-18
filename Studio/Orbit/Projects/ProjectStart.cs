using Avalonia.Platform.Storage;
using Cosmic.Tools;

namespace Cosmic.Studio;
internal sealed partial class ProjectStart : Window
{
    private sealed record Recent(string Name,string Path);
    private readonly StartRequest request;
    private readonly Action<Options> launch;
    private readonly TextBlock status=Label("Choose a project to inspect.",13,Muted);
    private readonly StackPanel recent=Column();
    private readonly Border page=Surface(new Panel(),PanelBg,26);
    private readonly Grid content;
    private readonly Button cancel;
    private CancellationTokenSource? active;
    private Recent[] history=[];
    private string HistoryFile=>Path.Combine(request.Profile,"RecentProjects.json");
    private bool launched;
    internal Grid Shell {get;}
    internal HealthReport? Report {get;private set;}
    internal string? Error {get;private set;}
    internal bool Busy=>active!=null;
    internal ProjectStart(StartRequest request,Action<Options> launch)
    {
        this.request=request;
        this.launch=launch;
        Title="Cosmic Studio  ·  Projects";
        Width=1140;Height=740;MinWidth=860;MinHeight=570;
        WindowStartupLocation=WindowStartupLocation.CenterScreen;
        Background=Black;Foreground=Fore;FontFamily=new("Segoe UI");FontSize=13;
        var create=Nav("add","New project",NewProject);
        var browse=Nav("folder","Inspect project…",()=>_=TaskFor(PickProject));
        var home=Label("Recent projects",13,Muted,true);
        home.Margin=new(9,24,0,9);
        var sidebar=Down("Auto,*",Column(create,browse,home),Scroll(recent));
        content=Across("244,1,*",Surface(sidebar,Inset,14),Surface(new Panel(),Rule),page);
        cancel=ActionButton("Cancel",Cancel);
        cancel.IsVisible=false;
        var title=Row(Icon("orbit",30),Label("Cosmic Studio",18,Fore,true));
        title.Spacing=10;
        var release=Label("Windows    /    "+ReleaseProfile.Current.Version,13,Muted);
        var bar=Across("*,Auto",title,release);
        bar.Margin=new(22,0);
        var footer=Across("*,Auto",status,cancel);
        footer.Margin=new(18,0);
        Shell=Down("62,1,*,1,38",Surface(bar,Inset),Surface(new Panel(),Rule),content,
            Surface(new Panel(),Rule),Surface(footer,Inset));
        Content=Shell;
        if (request.Evidence!=null) ShowActivated=false;
        Closing+=(_,e)=>
        {
            if (launched || !Busy) return;
            e.Cancel=true;
            Cancel();
        };
        KeyDown+=(_,e)=>
        {
            if (e.Key==Key.Escape && Busy) {Cancel();e.Handled=true;}
            if (e.KeyModifiers!=KeyModifiers.Control || Busy) return;
            if (e.Key==Key.O) _=TaskFor(PickProject);
            else if (e.Key==Key.N) NewProject();
            else return;
            e.Handled=true;
        };
    }
    private static Button Nav(string icon,string title,Action action)
    {
        var row=Row(Icon(icon,18),Label(title,14,Fore,true));
        row.Spacing=10;
        var button=ActionButton(row,action,title,true);
        button.HorizontalAlignment=HorizontalAlignment.Stretch;
        button.HorizontalContentAlignment=HorizontalAlignment.Left;
        button.MinHeight=40;
        return button;
    }
    internal static Button Primary(string text,Action action)
    {
        var button=ActionButton(text,action);
        button.Background=Fore;
        button.Foreground=Black;
        button.MinHeight=33;
        button.Padding=new(17,5);
        button.FontWeight=FontWeight.SemiBold;
        return button;
    }
    internal static TextBlock Paragraph(string text,IBrush? ink=null,int size=13)
    {
        var line=Label(text,size,ink ?? Muted);
        line.TextWrapping=TextWrapping.Wrap;
        line.TextTrimming=TextTrimming.None;
        line.LineHeight=20;
        return line;
    }
    private void Message(string text,bool issue=false)
    {
        Error=issue ? text : null;
        status.Text=text.ReplaceLineEndings(" ");
        ToolTip.SetTip(status,text);
        status.Foreground=issue ? ErrorBrush : Muted;
    }
    private void Cancel()
    {
        if (active==null) return;
        active.Cancel();
        cancel.IsEnabled=false;
        Message("Cancelling preparation…");
    }
    internal void Remember(HealthReport state)
    {
        try
        {
            history=[new(state.Name,state.Root),..history.Where(r=>!Metadata.Paths.Equals(r.Path,state.Root)).Take(11)];
            StudioProfile.Store(HistoryFile,history);
        }
        catch(Exception e) when (e is IOException or UnauthorizedAccessException or InvalidDataException)
        {Console.Error.WriteLine("Unable to update recent projects. "+e.Message);}
    }
    internal async Task Initialize()
    {
        string? failure=null;
        try
        {
            history=(StudioProfile.Read<Recent[]>(HistoryFile) ?? []).Where(x=>x!=null &&
                x.Name is {Length:>0 and <=80} && !x.Name.Any(char.IsControl) &&
                x.Path is {Length:>0 and <=2048} && Path.IsPathFullyQualified(x.Path)).Take(12).ToArray();
        }
        catch(Exception e) {failure="Recent project list unavailable. "+e.Message;}
        if (history.Length==0) recent.Children.Add(Surface(Paragraph("Opened projects will appear here.",Dim),Inset,9));
        foreach (var item in history)
        {
            var name=Label(item.Name,14);
            var path=Label(item.Path,12,Dim);
            var button=ActionButton(Column(name,path),()=>_=TaskFor(t=>Inspect(item.Path,t)),item.Path,true);
            button.HorizontalAlignment=HorizontalAlignment.Stretch;
            button.HorizontalContentAlignment=HorizontalAlignment.Stretch;
            button.Margin=new(0,2);
            recent.Children.Add(button);
        }
        if (request.Inspect!=null)
        {
            NewProject();
            await TaskFor(t=>Inspect(request.Inspect,t));
        }
        else NewProject();
        if (failure!=null && Error==null) Message(failure,true);
    }
    internal async Task TaskFor(Func<CancellationToken,Task> action)
    {
        if (Busy || launched) return;
        active=new();
        content.IsEnabled=false;
        cancel.IsEnabled=cancel.IsVisible=true;
        try {await action(active.Token);}
        catch(OperationCanceledException e)
        {
            Message(e.Message.Contains(".cosmic-upgrade-") ? e.Message : "Cancelled. No further work scheduled.");
        }
        catch(Exception e) {Message(e.Message,true);Console.Error.WriteLine(e);}
        finally
        {
            active.Dispose();
            active=null;
            cancel.IsVisible=false;
            content.IsEnabled=true;
            if (launched) Close();
        }
    }

    private async Task PickProject(CancellationToken token)
    {
        var path=await Pick(this,"Inspect a Cosmic project","*.cosmicproject");
        if (path!=null) await Inspect(path,token);
    }

    internal TextBox ProjectName {get;}=Entry("Untitled","Game name");
    internal TextBox Destination {get;}=Entry(hint:"Existing parent folder");
    internal CheckBox Approximation {get;}=new(){Content="Allow documented material approximations for imported art"};
    internal ComboBox Textures {get;}=new(){ItemsSource=new[]{256,512,1024,2048},SelectedIndex=1,MinWidth=140};
    internal Button Create {get;private set;}=null!;
    private ScrollViewer? creation;
    private void NewProject()
    {
        Title="Cosmic Studio  ·  Projects";
        Report=null;
        Message("New projects use the current installation. Existing folders are protected.");
        if (creation!=null) {page.Child=creation;return;}
        string documents=Environment.GetFolderPath(Environment.SpecialFolder.MyDocuments);
        if (string.IsNullOrWhiteSpace(Destination.Text) && Directory.Exists(documents)) Destination.Text=documents;
        var picker=ActionButton("Browse…",()=>_=TaskFor(async token=>
        {
            var selected=await StorageProvider.OpenFolderPickerAsync(new(){Title="Choose a parent folder"});
            if (selected.FirstOrDefault()?.TryGetLocalPath() is {} dir && !token.IsCancellationRequested) Destination.Text=dir;
        }));
        var live=Label("",13,Dim);
        void Location()=>live.Text=Path.Join(Destination.Text,ProjectName.Text);
        Location();
        var nameBox=ProjectName;
        EventHandler<TextChangedEventArgs> update=(_,_)=>Location();
        nameBox.TextChanged+=update;
        Destination.TextChanged+=update;
        var location=Across("*,Auto",Destination,picker);
        picker.Margin=new(8,0,0,0);
        var form=Column(Label("Project name",13,Fore,true),ProjectName,Label("Location",13,Fore,true),
            location,live);
        form.Spacing=10;
        var texture=Row(Label("Material resolution",13,Fore,true),Textures,Label("pixels",13,Muted));
        texture.Spacing=12;
        var options=Column(texture,Approximation);
        options.Spacing=6;
        Create=Primary("Create project",()=>_=TaskFor(CreateProject));
        var intro=Column(Label("New project",24,Fore,true),
            Paragraph("Start with an empty scene and an editable library of shapes and materials. Add art, scripts, sound and UI as the game takes shape."));
        intro.Spacing=10;
        var body=Column(intro,Surface(form,Strip,19,6),Surface(options,Strip,19,6),Create);
        body.Spacing=22;
        body.MaxWidth=780;
        body.HorizontalAlignment=HorizontalAlignment.Stretch;
        page.Child=creation=Scroll(body);
    }

    private async Task CreateProject(CancellationToken token)
    {
        string name=ProjectName.Text?.Trim() ?? "";
        if (!Metadata.LocalName(name) || name.Length>80 || name.StartsWith('.')) throw new InvalidDataException("Choose a valid game and folder name up to 80 characters.");
        var parent=Metadata.DirectoryPath(Destination.Text?.Trim() ?? "");
        string path=Path.Combine(parent,name);
        int resolution=(int)Textures.SelectedItem!;
        bool approximate=Approximation.IsChecked==true;
        Message("Creating "+name+"…");
        var game=await Task.Run(()=>GameWorkspace.NewStudioProject(path,name,approximate,resolution,cancel:token),token);
        await Inspect(game.Root,CancellationToken.None);
        Message("Project created. Review the files before opening.");
    }
}
