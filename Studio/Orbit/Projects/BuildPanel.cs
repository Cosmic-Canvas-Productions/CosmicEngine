using Cosmic.Tools;

namespace Cosmic.Studio;
internal sealed class BuildPanel : IDisposable
{
    private readonly StudioWindow host;
    private readonly Session s;
    private readonly StackPanel options=Column(),actions=Column();
    private readonly Border limits;
    private readonly TextBlock notice=Label("",13,Muted),brief=Label("",12,Muted),identity=Label("",13,Fore,true);
    private readonly Button apply,inspect,export,choose;
    internal readonly TextBox Name=Entry(hint:"Name"),Maximum=Entry(),Minimum=Entry(),Cpu=Entry(),Upload=Entry(),Gpu=Entry(),Preload=Entry();
    internal readonly CheckBox Saved=new(){Content="Require a saved scene"},Audio=new(){Content="Require a sound bank"},
        Stream=new(){Content="Stream indexed levels"},Active=new(){Content="Default profile"};
    internal readonly Control Root;
    internal WindowsSettingsFile? File {get;private set;}
    internal ExportPlan? Plan {get;private set;}
    internal bool Dirty {get;private set;}
    internal bool Busy {get;private set;}
    private bool loading,closed;
    private string? editing;
    private GameActions? last;
    private Window Owner=>TopLevel.GetTopLevel(Root) as Window ?? host;
    internal BuildPanel(StudioWindow host)
    {
        this.host=host;
        s=host.Session;
        Button Run(string name,Func<Task> job)=>ActionButton(name,()=>_=s.TryAsync(job));
        static Control Field(string title,Control input)=>Across("162,*",Label(title),input);
        var head=new WrapPanel();
        choose=Run("Select profile…",PickProfile);
        apply=Run("Save profile",Apply);
        inspect=Run("Review build",Review);
        export=Run("Export",Export);
        foreach (var b in new[]{choose,ActionButton("Duplicate",()=>s.Try(Clone)),Run("Remove",Remove),Run("Reload",()=>Load(true))})
        {
            b.Margin=new(0,0,6,6);
            head.Children.Add(b);
        }
        limits=Surface(Column(Field("CPU assets, MiB",Cpu),Field("Upload, MiB",Upload),Field("GPU, MiB",Gpu),
            Field("Preload, MiB",Preload),ProjectStart.Paragraph("The start scene and at least one additional level must use a model library. Set preload to zero for per-level loading.")),Inset,10,4);
        options.Children.AddRange([Label("Windows x64",18,Fore,true),brief,head,Field("Profile name",Name),Active,
            Field("Max output, MiB",Maximum),ProjectStart.Paragraph("Zero leaves the output size unrestricted. Studio verifies the staged game before publication."),
            Field("Additional levels",Minimum),Saved,Audio,Stream,limits,Row(apply,inspect,export)]);
        options.Spacing=8;
        var panel=Column(identity,Surface(options,PanelBg,14,5),Surface(actions,PanelBg,14,5));
        panel.Spacing=15;
        panel.MaxWidth=760;
        panel.HorizontalAlignment=HorizontalAlignment.Stretch;
        Root=Surface(Down("*,Auto",Scroll(panel),notice),Inset,12);
        foreach (var box in new[]{Name,Maximum,Minimum,Cpu,Upload,Gpu,Preload})
            box.PropertyChanged+=(_,e)=>{if (e.Property==TextBox.TextProperty) Changed();};
        foreach (var box in new[]{Saved,Audio,Stream,Active}) box.IsCheckedChanged+=(_,_)=>Changed();
        s.Changed+=Refresh;
        Root.AttachedToVisualTree+=(_,_)=>{if (!closed && !Busy && !Dirty && s.Game!=null) _=s.TryAsync(()=>Load(false));};
        Refresh();
    }

    private void Changed()
    {
        if (closed || loading || File==null) return;
        Dirty=true;
        Plan=null;
        Status("Unsaved shared profile. Save it before review.");
        Refresh();
    }
    private void Refresh()
    {
        if (closed) return;
        var game=s.Game;
        bool edit=game!=null && s.Ready && !s.State.Playing && !s.Compiling && !host.Extensions.Safe;
        options.IsEnabled=game!=null && !Busy;
        apply.IsEnabled=Dirty && edit;
        inspect.IsEnabled=!Dirty && File!=null && edit;
        if (Plan is {} plan && (!edit || plan.Revision!=s.Tools.Status().Revision || s.Dirty!=plan.Modified))
        {
            Plan=null;
            Status("The scene changed. Review again.");
        }
        export.IsEnabled=Plan is {Problem:null} && edit && !Dirty;
        limits.IsVisible=Stream.IsChecked==true;
        if (game==null) {identity.Text="Open a game to configure project settings.";return;}
        if (!ReferenceEquals(last,s.Project.Actions))
        {
            last=s.Project.Actions;
            identity.Text=game.Name+"     ·     Shared project settings";
            identity.Hint(game.Id.ToString());
            actions.Children.Clear();
            actions.Spacing=8;
            actions.Children.Add(Across("*,Auto",Label("Game input",16,Fore,true),
                ActionButton("Add action…",()=>_=s.TryAsync(NewAction))));
            actions.Children.Add(ProjectStart.Paragraph("Button bindings live in gameplay C#. Movement has built-in defaults. A launch override affects only that session."));
            foreach (var binding in last.Movement.Concat(last.Buttons))
                actions.Children.Add(Across("36,150,*",Label(binding.Id.ToString(),12,Muted),Label(binding.Name),
                    Label(string.Join("    ",binding.Controls),13,Muted).Hint(string.Join("\n",binding.Controls))));
        }
        actions.IsEnabled=edit && !Busy;
    }

    private void Status(string text,bool issue=false)
    {
        notice.Text=text;
        notice.TextWrapping=TextWrapping.Wrap;
        notice.Foreground=issue ? Warn : Muted;
        notice.Hint(text);
    }
    private async Task Run(Func<Task> work)
    {
        if (Busy || closed) throw new InvalidOperationException("Wait for the current settings operation.");
        Busy=true;
        Refresh();
        try {await work();}
        catch(Exception e) {Plan=null;Status(e.Message,true);throw;}
        finally {Busy=false;Refresh();}
    }
    private async Task<bool> Replace()=>!Dirty || await Ask(Owner,"Unsaved settings","Discard this profile draft?","Keep editing","Discard")==2;
    internal async Task Load(bool prompt)
    {
        if (s.Game is not {} game || Dirty && (!prompt || !await Replace())) return;
        await Run(async ()=>
        {
            var data=await Task.Run(()=>GameWorkspace.ReadProfiles(game.Root),s.Token);
            Show(data,data.Settings.Default);
        });
    }
    private void Show(WindowsSettingsFile data,string name)
    {
        var visible=data.Settings.Select(name);
        loading=true;
        File=data;
        editing=name;
        choose.Content=name+"   ▾";
        brief.Text=GameWorkspace.WindowsFile+"    ·    "+(data.Digest=="absent" ? "Defaults, not yet saved" : data.Digest[..12]);
        Name.Text=name;
        Active.IsChecked=name==data.Settings.Default;
        Active.IsEnabled=Active.IsChecked!=true;
        Saved.IsChecked=visible.RequireSaved;
        Audio.IsChecked=visible.RequireAudio;
        Minimum.Text=visible.MinimumLevels.ToString();
        Maximum.Text=visible.MaximumMiB.ToString();
        var stream=visible.Streaming ?? GameStreaming.Default;
        Stream.IsChecked=visible.Streaming!=null;
        Cpu.Text=stream.AssetMiB.ToString();Gpu.Text=stream.GpuMiB.ToString();
        Upload.Text=stream.UploadMiB.ToString();Preload.Text=stream.PreloadMiB.ToString();
        Plan=null;
        loading=false;
        Dirty=false;
        Status("The default profile applies to Build → Export Windows player.");
        Refresh();
    }
    private async Task PickProfile()
    {
        if (File==null) await Load(false);
        var data=File!;
        new Picker<string>("Choose a Windows build profile",()=>data.Settings.Profiles.Select(p=>new Choice<string>(p.Name,
            p.Name==data.Settings.Default ? "Default" : p.Streaming==null ? "Standard" : "Indexed",p.Name,"layers")),
            name=>_=s.TryAsync(async ()=>{if (await Replace() && File==data) Show(data,name);})).Show(Owner);
    }
    internal void Clone()
    {
        if (Busy || Dirty || File==null) throw new InvalidOperationException("Save or reload the current profile first.");
        editing=null;
        Name.Text+=" copy";
        Active.IsEnabled=true;
        Active.IsChecked=false;
        Name.Focus();
        Name.SelectAll();
        Changed();
    }
    internal Task Apply()=>Run(async ()=>
    {
        var snapshot=File ?? throw new InvalidOperationException("Load the profiles first.");
        uint Number(TextBox field)=>uint.TryParse(field.Text,out uint value) ? value : throw new InvalidDataException("Use nonnegative whole numbers for budgets and level counts.");
        var profile=new WindowsProfile(Name.Text?.Trim() ?? "",Saved.IsChecked==true,Audio.IsChecked==true,
            Number(Minimum),Number(Maximum),Stream.IsChecked==true ? new(Number(Cpu),Number(Upload),Number(Gpu),Number(Preload)) : null);
        var data=snapshot.Settings;
        string active=Active.IsChecked==true || data.Default==editing ? profile.Name : data.Default;
        var next=new WindowsSettings(1,active,[..data.Profiles.Where(p=>p.Name!=editing),profile]);
        var updated=await Write(next,snapshot.Digest,s.Tools.Status().Revision,s.Token);
        Show(updated,profile.Name);
    });

    private async Task Remove()
    {
        if (Dirty || File==null || File.Settings.Default==editing)
            throw new InvalidOperationException("Choose a saved profile other than the default.");
        var data=File.Settings;
        string digest=File.Digest,name=editing!;
        if (await Ask(Owner,"Remove build profile","Remove "+name+" from this checkout? Existing exports are kept.","Cancel","Remove")!=2) return;
        await Run(async ()=>
        {
            var next=data with {Profiles=data.Profiles.Where(p=>p.Name!=name).ToArray()};
            var updated=await Write(next,digest,s.Tools.Status().Revision,s.Token);
            Show(updated,updated.Settings.Default);
        });
    }

    private Task<WindowsSettingsFile> Write(WindowsSettings next,string digest,string revision,CancellationToken cancel,AgentLink? agent=null)
    {
        if (s.Game is not {} game || host.Extensions.Safe || s.Writing || s.Compiling)
            throw new InvalidOperationException("Choose a stopped trusted project and finish active file operations.");
        s.Tools.RequireEditing(revision);
        return s.Activity.Run("Save Windows profiles",job=>Task.Run(()=>game.WriteProfiles(next,digest,job.Token,()=>
        {
            s.Tools.RequireEditing(revision);
            if (host.Extensions.Safe || agent!=null && !agent.Has(AgentAccess.Settings)) throw new InvalidOperationException("Permission changed.");
            agent?.Publishing();
            job.Committing("Publishing settings");
        }),job.Token),cancel,target:GameWorkspace.WindowsFile,actor:agent?.Actor ?? "Studio",parent:agent?.Parent,
            exclusive:true,revision:revision,estimate:131072);
    }
    internal async Task<WindowsSettingsFile> AgentWrite(WindowsSettings next,string digest,string revision,CancellationToken cancel,AgentLink agent)
    {
        if (Dirty || Busy) throw new InvalidOperationException("Review project settings in Studio first.");
        WindowsSettingsFile? result=null;
        await Run(async ()=>
        {
            result=await Write(next,digest,revision,cancel,agent);
            agent.Published(GameWorkspace.WindowsFile);
            if (!closed) Show(result,result.Settings.Default);
        });
        return result!;
    }
    internal Task Review()=>Run(async ()=>
    {
        if (Dirty || File==null || editing==null) throw new InvalidOperationException("Save or reload this profile first.");
        Plan=null;
        var result=await host.ReviewExport(editing,false,s.Token);
        if (File.Digest!=result.SettingsDigest) throw new IOException("Profiles changed. Reload this panel.");
        Plan=result;
        if (result.Problem!=null) Status(result.Problem,true);
        else Status($"{result.Name}    ·    {result.Profile!.Name}    ·    Start + {result.Levels} levels    ·    "+
            (result.AudioHash==null ? "Silent" : "Sound bank")+(result.Profile.Streaming!=null && result.StreamingCosts is {} estimate
            ? $"    ·    CPU {estimate.MinimumAssetMiB} MiB   Upload {estimate.MinimumUploadMiB} MiB" : "")+
            (result.Modified ? "    ·    Includes unsaved scene" : "    ·    Saved scene"));
    });

    internal Task Export()=>Run(async ()=>
    {
        var plan=Plan;
        if (plan==null || plan.Problem!=null || Dirty) throw new InvalidOperationException("Review and resolve build issues first.");
        var game=s.Game!;
        string path=game.NextExport();
        var built=await host.ExportTo(path,s.Token,plan.Revision,plan.Sources,profile:plan.Profile!.Name);
        Plan=null;
        Status($"Verified {built.Bytes/(1024.0*1024):N1} MiB    ·    "+built.Directory);
        s.Report("Exported "+built.Directory);
    });

    private async Task NewAction()
    {
        if (s.Game==null || s.Compiling || s.State.Playing || host.Extensions.Safe) return;
        var used=s.Project.Actions.Buttons.Select(b=>b.Id).ToHashSet();
        int id=Enumerable.Range(1,64).FirstOrDefault(n=>!used.Contains(n));
        if (id==0) throw new InvalidOperationException("All 64 action IDs are assigned.");
        var revision=s.Tools.Status().Revision;
        var value=await Prompt(Owner,"Add a game action","Action ID, name and control names separated by spaces",
            $"{id} Interact Key.E Pad.South","Review");
        if (value==null) return;
        var fields=value.Split(' ',StringSplitOptions.RemoveEmptyEntries|StringSplitOptions.TrimEntries);
        if (fields.Length<2 || !int.TryParse(fields[0],out id)) throw new InvalidDataException("Expected numeric ID and action name.");
        if (await Ask(Owner,"Add input action",value+"\n\nCreate Scripts/Input_"+fields[1]+".cs and compile this game?","Cancel","Create")!=2) return;
        await host.Designer.Action(id,fields[1],fields[2..],revision);
        if (s.CompileIssue!=null) throw new InvalidOperationException("Open the generated gameplay file and correct the binding.");
        Refresh();
    }
    public void Dispose() {closed=true;s.Changed-=Refresh;}
}

internal sealed partial class StudioWindow
{
    internal async Task<ExportPlan> ReviewExport(string? profile,bool measure,CancellationToken cancel)
    {
        var s=Session;
        if (s.Game is not {} game || s.State.Playing || !s.Ready || s.Writing || Extensions.Safe)
            throw new InvalidOperationException("Review a trusted game while stopped.");
        var revision=s.Tools.Status().Revision;
        var levels=s.Tools.ExportLevels(revision);
        bool dirty=s.Dirty || s.Document==null;
        bool camera=false;
        for (int i=0;i<s.Tree.Objects.Count;i++) if (s.Tree.At(i).Camera) {camera=true;break;}
        var selected=await Task.Run(()=>
        {
            var file=GameWorkspace.ReadProfiles(game.Root);
            var active=file.Settings.Select(profile);
            var inputs=game.PlanBuild(s.Tools,revision,levels,measure || active.Streaming!=null,cancel);
            if (GameWorkspace.ReadProfiles(game.Root).Digest!=file.Digest) throw new IOException("Windows settings changed.");
            return new ExportPlan(game.Name,revision,inputs.Digest,dirty,game.Imported,inputs.Levels.Length,
                inputs.Document.ToString(),inputs.Estimate,game.Animation,inputs.Audio,active,file.Digest,
                !camera ? "Add a camera to the active scene before exporting." :
                active.RequireSaved && dirty ? "Save the active scene first." : active.Problem(inputs));
        },cancel);
        s.Tools.RequireEditing(revision);
        return selected;
    }
}
