using Avalonia.Controls.Templates;
using Avalonia.Platform.Storage;
using Avalonia.Platform;
using Avalonia.Media.Imaging;
using Cosmic.Tools.Packages;
using Permission=Cosmic.Tools.Packages.Permission;
using Source=Cosmic.Tools.Packages.Source;

namespace Cosmic.Studio;

internal sealed class PackagePane
{
    private readonly StudioWindow host;
    private readonly Session s;
    private readonly PackageManager manager;
    internal readonly Control Root;
    internal readonly ComboBox Scope=new(){ItemsSource=Enum.GetValues<PackageScope>(),SelectedItem=PackageScope.Project};
    internal readonly ComboBox SourceKindBox=new(){ItemsSource=Enum.GetValues<SourceKind>(),SelectedItem=SourceKind.Folder};
    internal readonly TextBox Location=Entry(hint:"Folder, archive, registry or Git URL");
    internal readonly TextBox Id=Entry(hint:"org.studio.tool");
    internal readonly TextBox Range=Entry("*","Version range");
    internal readonly TextBox Branch=Entry("main","Git revision");
    internal readonly TextBox Subfolder=Entry(hint:"Repository subfolder");
    internal readonly TextBox ForkId=Entry(hint:"New package ID");
    internal readonly TextBox Title=Entry(hint:"Package title");
    internal readonly ListBox Installed=new(){Background=Inset};
    private readonly TextBox search=Entry(hint:"Find a package…");
    private readonly TextBlock details=Label("Choose an installed package or inspect a source.",13,Muted);
    private readonly TextBlock status=Label("",13,Muted);
    private readonly StackPanel review=Column();
    private readonly StackPanel advanced=Column();
    private readonly StackPanel editor=Column();
    private readonly Button apply,cancel;
    private readonly CheckBox runtime=new(){Content="Runtime C# package",MinHeight=25};
    private readonly CheckBox online=new(){Content="Allow HTTPS for this action",MinHeight=25};
    private readonly ListBox releases=new(){MaxHeight=180,Background=Inset};
    private readonly Image preview=new(){IsVisible=false,Stretch=Stretch.Uniform,MaxHeight=256};
    private readonly Button convert;
    private PackageInfo[] current=[];
    private CancellationTokenSource? active;
    private PackageScope SelectedScope=>(PackageScope)Scope.SelectedItem!;
    private SourceKind SourceType=>(SourceKind)SourceKindBox.SelectedItem!;
    private string? token;
    internal bool Working=>active!=null;
    internal string Status=>status.Text ?? "";
    private Window Owner=>TopLevel.GetTopLevel(Root) as Window ?? host;

    internal PackagePane(StudioWindow host)
    {
        this.host=host;
        s=host.Session;
        manager=host.Packages;
        details.TextWrapping=status.TextWrapping=TextWrapping.Wrap;
        details.TextTrimming=status.TextTrimming=TextTrimming.None;
        var header=Across("*,150",Row(Icon("cube",20),Label("Package Manager",16,Fore,true)),Scope);
        header.Margin=new(12,5);
        var left=Down("Auto,*",Surface(search,Inset,8),Installed);
        Installed.ItemTemplate=new FuncDataTemplate<PackageInfo>((p,_)=>p==null ? null :
            Surface(Column(Label(p.Title,13.5,Fore,true),Label(p.Id,12,Muted),Label(p.Version+
            (p.Customized ? "   ·   Local" : !p.Direct ? "   ·   Required" : "")+
            (p.Warning==null ? "" : "   ·   Review"),12,p.Warning==null ? Muted : Warn)),Brushes.Transparent,5));
        Installed.SelectionChanged+=(_,_)=>{if (Installed.SelectedItem is PackageInfo p) Select(p);};
        search.TextChanged+=(_,_)=>Filter();
        releases.ItemTemplate=new FuncDataTemplate<Descriptor>((p,_)=>p==null ? null :
            Across("*,Auto",Label(p.Title+"   ·   "+p.Id),Label(p.Version,12,Muted)));
        releases.SelectionChanged+=(_,_)=>
        {
            if (releases.SelectedItem is not Descriptor p) return;
            Id.Text=p.Id;Range.Text=p.Version;Title.Text=p.Title;
            details.Text=p.Description+"\n"+p.License+"   ·   Engine "+p.Engine+
                "\n"+string.Join("   ",p.Dependencies.Select(d=>d.Key+" "+d.Value));
        };
        releases.IsVisible=false;
        var source=Across("118,*,35",SourceKindBox,Location,IconButton("folder","Browse source",()=>Run(Browse)));
        var git=Across("*,*",Branch,Subfolder);
        git.IsVisible=false;
        SourceKindBox.SelectionChanged+=(_,_)=>
        {
            git.IsVisible=SourceType==SourceKind.Git;
            Location.IsEnabled=SourceType is not (SourceKind.Embedded or SourceKind.Kit);
            releases.IsVisible=false;
            CancelPreview();
        };
        Button Job(string name,Func<CancellationToken,Task> run)=>ActionButton(name,()=>Run(run,name));
        Button Plan(string operation,string title)=>Job(title,c=>PlanAction(operation,c));
        WrapPanel Wrap(params Control[] controls)
        {
            var wrap=new WrapPanel();
            foreach (var c in controls) {c.Margin=new(0,0,6,6);wrap.Children.Add(c);}
            return wrap;
        }
        apply=Job("Apply reviewed changes",Apply);
        cancel=ActionButton("Cancel",CancelPreview);
        advanced.IsVisible=false;
        convert=Job("Preview bitmap…",ConvertImage);
        convert.IsVisible=false;
        advanced.Children.AddRange([Row(Label("Create and distribute",13,Fore,true)),Title,runtime,
            Wrap(Job("New package…",Create),Job("Package local tools…",Promote),Job("Pack folder…",Pack),
                Job("Create registry…",Generate),Job("Validate registry",Validate)),
            Label("Customize",13,Fore,true),ForkId,Wrap(Plan("embed","Embed"),Plan("fork","Fork"),Job("Compare upstream",Compare)),
            Label("Recovery",13,Fore,true),Wrap(Job("Restore exact lock",Restore),Job("Roll back",c=>Recover(true,c)),
                Job("Repair interrupted write",c=>Recover(false,c)))]);
        editor.Children.AddRange([Label("Source",13,Fore,true),source,git,
            Wrap(Job("Inspect source",Inspect),Job("Browse kit",c=>{SourceKindBox.SelectedItem=SourceKind.Kit;return Inspect(c);}),online),
            releases,Across("*,130",Id,Range),Wrap(Plan("add","Add"),Plan("update","Update"),Plan("remove","Remove"),
                Job("Review execution…",Trust),Job("Revoke",Revoke),convert),preview,details,
            ActionButton("Create, customize and repair…",()=>advanced.IsVisible=!advanced.IsVisible,flat:true),advanced]);
        editor.Spacing=9;
        var actions=Row(apply,cancel);
        review.IsVisible=apply.IsVisible=cancel.IsVisible=false;
        var right=Scroll(Column(editor,review,actions));
        var stop=Job("Refresh",Refresh);
        var abort=ActionButton("Cancel task",()=>active?.Cancel(),flat:true);
        var bottom=Across("*,Auto,Auto",status,stop,abort);
        bottom.Margin=new(10,4);
        Root=Down("46,*,Auto",Surface(header,Strip),Across("0.32*,0.68*",left,Surface(right,PanelBg,12)),bottom);
        Scope.SelectionChanged+=(_,_)=>{CancelPreview();Run(Refresh);};
        Root.AttachedToVisualTree+=(_,_)=>{if (token==null && !Working) Run(Refresh);};
    }
    private void Run(Func<CancellationToken,Task> action,string? title=null)=>_=s.TryAsync(async ()=>
    {
        if (Working) return;
        using var job=CancellationTokenSource.CreateLinkedTokenSource(s.Token);
        active=job;
        status.Foreground=Muted;
        status.Text="Working…";
        Scope.IsEnabled=editor.IsEnabled=Installed.IsEnabled=false;
        try
        {
            if (title==null || title=="Refresh") await action(job.Token);
            else await s.Activity.Run("Packages · "+title,async task=>
            {
                task.Update(SelectedScope+" · "+Id.Text);
                await action(task.Token);
                return status.Text=="Working…" ? "Completed" : status.Text ?? "Completed";
            },job.Token,summary:x=>x);
            if (status.Text=="Working…") status.Text="Ready";
        }
        catch (Exception e)
        {
            status.Foreground=Warn;
            status.Text=e is OperationCanceledException ? "Operation cancelled" : e.Message;
            throw;
        }
        finally
        {
            online.IsChecked=false;
            Scope.IsEnabled=editor.IsEnabled=Installed.IsEnabled=true;
            active=null;
        }
    });
    private void Select(PackageInfo p)
    {
        CancelPreview();
        convert.IsVisible=p.Worker?.Protocol=="cosmic.thumbnail.v1" && p.Access.HasFlag(Permission.Worker) && !host.Extensions.Safe;
        preview.IsVisible=false;
        (preview.Source as IDisposable)?.Dispose();
        preview.Source=null;
        Id.Text=p.Id; Title.Text=p.Title;Range.Text=p.Direct ? p.Range : p.Version;
        SourceKindBox.SelectedItem=p.Origin.Kind;
        Location.Text=p.Origin.Location;
        Branch.Text=p.Origin.Ref ?? "main";Subfolder.Text=p.Origin.Subfolder;
        details.Text=$"{p.Title}   {p.Version}   ·   {p.License}\n{p.Description}\n"+
            $"Access   {p.Access}\nSHA-256   {p.Hash}\n"+(p.Commit!=null ? $"Commit   {p.Commit}\n" : "")+
            "Dependencies   "+(p.Dependencies.Length==0 ? "None" : string.Join(", ",p.Dependencies))+"\n"+
            (p.Worker?.Decoder is { } decoder ?
                $"Project → Import model · {string.Join(", ",decoder.Extensions)} → GLB\n"+
                $"Limits · {decoder.InputBytes:N0} B input, {decoder.OutputBytes:N0} B output, {decoder.TimeoutMilliseconds:N0} ms\n" : "")+
            string.Join("\n",p.Contents.Take(24))+"\n"+p.Warning;
    }
    private void Filter()
    {
        var query=search.Text ?? "";
        Installed.ItemsSource=current.Where(x=>(x.Title+" "+x.Id).Contains(query,StringComparison.OrdinalIgnoreCase)).ToArray();
    }
    internal async Task Refresh(CancellationToken token)
    {
        if (s.Game==null) {status.Text="Open a game to manage packages.";return;}
        current=await manager.Inspect(SelectedScope,token);
        Filter();
        status.Text=$"{current.Length} installed   ·   {SelectedScope}";
    }
    private async Task<string?> Folder(string heading)
    {
        var selected=await Owner.StorageProvider.OpenFolderPickerAsync(new(){Title=heading,AllowMultiple=false});
        return selected.FirstOrDefault()?.TryGetLocalPath();
    }
    private async Task Browse(CancellationToken cancel)
    {
        string? value=SourceType==SourceKind.Archive ? await Pick(Owner,"Package archive","*.cosmicpkg") :
            await Folder("Select a package source");
        if (value==null) return;
        Location.Text=value;
        await Inspect(cancel);
    }
    private Source Origin()
    {
        string value=Location.Text?.Trim() ?? "";
        if (SourceType==SourceKind.Kit) return new(SourceKind.Kit);
        if (SourceType==SourceKind.Embedded) return new(SourceKind.Embedded,Id.Text ?? "");
        if (value.Length==0) throw new InvalidOperationException("Choose a package source.");
        if (!value.StartsWith("https://",StringComparison.OrdinalIgnoreCase)) value=Path.GetFullPath(value);
        return new(SourceType,value,SourceType==SourceKind.Git ? Branch.Text : null,
            SourceType==SourceKind.Git && !string.IsNullOrWhiteSpace(Subfolder.Text) ? Subfolder.Text : null);
    }
    private async Task Inspect(CancellationToken cancel)
    {
        var source=Origin();
        var store=manager.Store(SelectedScope);
        bool network=online.IsChecked==true;
        var list=await Task.Run(async ()=>
        {
            switch (source.Kind)
            {
                case SourceKind.Kit:return Directory.EnumerateDirectories(store.Kit)
                    .Select(x=>PackageTree.Folder(x,cancel).Spec).ToArray();
                case SourceKind.Registry:return PackageCatalog.Read(source.Location).Releases.Select(r=>r.Package).ToArray();
                case SourceKind.Git:return new[]{(await GitPackage.Fetch(source,null,network,cancel)).Content.Spec};
                case SourceKind.Archive:return [PackageTree.Unpack(source.Location,cancel).Spec];
                case SourceKind.Embedded:return [PackageTree.Folder(store.Embedded(source.Location),cancel).Spec];
                default:return [PackageTree.Folder(source.Location,cancel).Spec];
            }
        },cancel);
        releases.ItemsSource=list;
        releases.IsVisible=true;
        if (list.Length>0) releases.SelectedIndex=0;
        status.Text=$"{list.Length} releases   ·   No code executed";
    }
    internal async Task PlanAction(string op,CancellationToken cancel)
    {
        var request=new PackageRequest(op,Id.Text ?? "",string.IsNullOrWhiteSpace(Range.Text) ? null : Range.Text,
            op=="add" ? Origin() : null,ForkId.Text);
        var plan=await manager.Preview(SelectedScope,request,online.IsChecked==true,cancel);
        token=plan.Token;
        review.Children.Clear();
        review.Children.Add(Label("Review changes",16,Fore,true));
        review.Children.Add(Label(SelectedScope+"   ·   "+request.Id,13,Muted));
        foreach (var change in plan.Changes)
        {
            review.Children.Add(Label($"{change.Id}    {change.Previous ?? "New"}   →   {change.Next ?? "Remove"}",13,Fore,true));
            review.Children.Add(Label(change.Cause,12,Muted));
        }
        foreach (var warning in plan.Warnings)
        {
            var text=Label(warning,13,Warn);
            text.TextWrapping=TextWrapping.Wrap;
            review.Children.Add(text);
        }
        foreach (var item in plan.Review)
        {
            var text=Label($"{item.Id}   {item.Version}\n{item.Origin}\n{item.Hash}\n"+string.Join(", ",item.Actions),12,Muted);
            text.TextWrapping=TextWrapping.Wrap;
            review.Children.Add(text);
        }
        review.Children.Add(Label("Installation grants no execution privileges.",12,Muted));
        review.IsVisible=apply.IsVisible=this.cancel.IsVisible=true;
        editor.IsVisible=false;
        status.Text="Awaiting review";
    }
    internal void CancelPreview()
    {
        manager.Discard(token);
        token=null;
        review.IsVisible=apply.IsVisible=cancel.IsVisible=false;
        editor.IsVisible=true;
    }
    internal async Task Apply(CancellationToken cancel)
    {
        await manager.Apply(token ?? throw new InvalidOperationException("Preview a change first."),cancel);
        CancelPreview();
        await Refresh(cancel);
    }
    private async Task Trust(CancellationToken cancel)
    {
        string id=Id.Text ?? "";
        var scope=SelectedScope;
        var review=await Task.Run(()=>manager.Store(scope).ReviewExecution(id,cancel),cancel);
        if (review.Capabilities==Permission.None) throw new InvalidOperationException("No eligible code. "+string.Join(" ",review.Warnings));
        var permissions=review.Capabilities;
        var prompt=$"{review.Id} {review.Version}\n{review.Origin}\n{review.Hash}\nRequested   {permissions}\n"+
            string.Join("\n",review.Actions.Concat(review.Dependencies).Concat(review.Warnings))+
            (permissions==Permission.Worker ? "\nRequires Windows isolation. The worker receives only one selected input and its options." :
                "\nIn-process code has full access to your computer. New content or dependencies need new approval.");
        if (await Ask(Owner,"Trust this exact release?",prompt,"Cancel","Trust release")!=2) return;
        await manager.Decide(scope,review,permissions,cancel);
        await Refresh(cancel);
        Installed.SelectedItem=current.FirstOrDefault(x=>x.Id==id);
    }
    private async Task Revoke(CancellationToken cancel)
    {
        var id=Id.Text ?? "";
        var scope=SelectedScope;
        convert.IsVisible=preview.IsVisible=false;
        var review=await Task.Run(()=>manager.Store(scope).ReviewExecution(id,cancel),cancel);
        await manager.Decide(scope,review,Permission.None,cancel);
        await Refresh(cancel);
        status.Text="Grant revoked. Restart Studio to end in-process access.";
    }
    private async Task ConvertImage(CancellationToken cancel)
    {
        if (host.Extensions.Safe) throw new InvalidOperationException("Workers are disabled in safe mode.");
        if (await Pick(Owner,"Preview a bitmap","*.bmp") is not { } path) return;
        string id=Id.Text ?? "";
        var bytes=await Task.Run(()=>Cosmic.Tools.Packages.Data.Read(path,64*1024*1024),cancel);
        var result=await RestrictedWorker.Thumbnail(manager.Store(SelectedScope),id,bytes,cancel);
        (preview.Source as IDisposable)?.Dispose();
        unsafe
        {
            fixed (byte* rgba=result.Rgba)
                preview.Source=new Bitmap(PixelFormat.Rgba8888,AlphaFormat.Opaque,(nint)rgba,
                    new(result.Width,result.Height),new(96,96),result.Width*4);
        }
        preview.IsVisible=true;
        status.Text=$"Isolated conversion · {result.Width} × {result.Height} · {result.Milliseconds:F1} ms";
    }

    private async Task Restore(CancellationToken cancel)
    {
        await manager.Restore(SelectedScope,online.IsChecked==true,cancel);
        await Refresh(cancel);
    }
    private async Task Recover(bool previous,CancellationToken token)
    {
        if (await Ask(Owner,"Recover packages","Restore the previous manifest and lock? Editable package and scene files stay in place.",
            "Cancel","Recover")!=2) return;
        await manager.Recover(SelectedScope,previous,token);
        await Refresh(token);
    }
    private async Task Compare(CancellationToken cancel)
    {
        string id=Id.Text ?? "",version=Range.Text ?? "";
        bool network=online.IsChecked==true;
        var store=manager.Store(SelectedScope);
        var compare=await Task.Run(()=>store.Compare(id,version,network,cancel),cancel);
        details.Text="Base   ·   Edited copy   ·   Upstream "+version+"\n"+string.Join("\n",compare.Select(f=>f.File+
            (f.Overlap ? "   Conflict" : f.Original==f.Incoming ? "   Local" : "   Upstream")));
        status.Text="Read-only comparison · "+compare.Count(x=>x.Overlap)+" conflicts";
    }
    private async Task Promote(CancellationToken token)
    {
        string game=s.Game?.Root ?? throw new InvalidOperationException("Choose a project first.");
        string id=Cosmic.Tools.Packages.Data.Id(Id.Text ?? "");
        var title=string.IsNullOrWhiteSpace(Title.Text) ? id : Title.Text;
        var choice=await Ask(Owner,"Package local editor tools",
            "Copy all Editor C# sources into a new private package. Originals stay in place. Disable the local copy before enabling the same tools here. Review licensing before sharing.",
            "Cancel","Standard API","Include Avalonia");
        if (choice is not (2 or 3) || await Folder("Create package in…") is not { } parent) return;
        await Task.Run(()=>EditorCompiler.Promote(game,id,title,choice==3,parent,token),token);
        SourceKindBox.SelectedItem=SourceKind.Folder;Location.Text=Path.Combine(parent,id);
        await Inspect(token);
    }
    private async Task Create(CancellationToken token)
    {
        if (await Folder("Create package in…") is not { } parent) return;
        string id=Cosmic.Tools.Packages.Data.Id(Id.Text ?? "");
        var path=Path.Combine(parent,id);
        string title=Title.Text ?? id;
        bool game=runtime.IsChecked==true;
        await Task.Run(()=>PackageCatalog.Create(path,id,title,game),token);
        SourceKindBox.SelectedItem=SourceKind.Folder;Location.Text=path;
        await Inspect(token);
    }
    private async Task Pack(CancellationToken cancel)
    {
        if (await Pick(Owner,"Write a new package archive","*.cosmicpkg",true,Id.Text+".cosmicpkg") is not { } file) return;
        var source=Location.Text ?? "";
        await Task.Run(()=>PackageTree.Folder(source,cancel).Archive(file,cancel),cancel);
        status.Text="Wrote "+file;
    }
    private async Task Generate(CancellationToken cancel)
    {
        if (await Folder("Folder containing package sources") is not { } inputs ||
            await Folder("Create a new registry in…") is not { } parent) return;
        var path=Path.Combine(parent,"Registry-"+Guid.NewGuid().ToString("N")[..8]);
        await Task.Run(()=>PackageCatalog.Generate(path,Directory.EnumerateDirectories(inputs)
            .Where(d=>File.Exists(Path.Combine(d,PackageTree.Metadata))).ToArray(),cancel),cancel);
        Location.Text=path;SourceKindBox.SelectedItem=SourceKind.Registry;
        await Inspect(cancel);
    }
    private async Task Validate(CancellationToken cancel)
    {
        var source=Location.Text ?? "";
        var result=await Task.Run(()=>PackageCatalog.Validate(source,cancel),cancel);
        status.Text=$"{result.Releases.Length} verified releases";
    }
}
