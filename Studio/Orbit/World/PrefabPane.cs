using System.Globalization;
using System.Numerics;
using Avalonia.Controls.Templates;
using Cosmic.Tools;

namespace Cosmic.Studio;
internal sealed partial class PrefabPane : IDisposable
{
    private readonly StudioWindow host;
    private readonly Session s;
    private readonly TextBox search=Entry(hint:"Find a prefab…");
    internal readonly TextBox LabelOverride=Entry(hint:"Use original name");
    internal readonly TextBox Copies=Entry("1"),Scale=Entry("1");
    internal readonly TextBox[] Position=[Entry(),Entry(),Entry()],Spacing=[Entry("0"),Entry("0"),Entry("0")];
    private readonly Button create,replace,place,parent,refresh,compare;
    private readonly TextBlock info=Label("",13,Muted),parentName=Label("Scene root"),status=Label("",12,Muted);
    private readonly StackPanel sheet=Column(),fields=Column();
    private bool comparing;
    private string? comparisonRevision;
    private readonly TextBlock title=Label("Prefab library",15,Fore,true);
    internal readonly ListBox List=new(){Background=Inset,BorderThickness=new(0)};
    internal readonly ListBox Inputs=new(){Background=Inset,BorderThickness=new(0)};
    private readonly ListBox differences=new(){Background=Inset,BorderThickness=new(0)};
    private string[] names=[];
    private string? loadedRevision;
    private ulong selectedParent;
    private ulong[] connections=[];
    private int request;
    private bool suppress,closed;
    internal bool Busy {get;private set;}
    internal PrefabAsset? Asset {get;private set;}
    internal readonly Control Root;
    private Window Owner=>TopLevel.GetTopLevel(Root) as Window ?? host;
    private bool CanEdit=>!Busy && !closed && s.Game!=null && s.Ready && !s.Writing && !s.State.Playing && s.Extensions?.Safe!=true;
    private string Revision=>s.Tools.Status().Revision;

    internal PrefabPane(StudioWindow host)
    {
        this.host=host;
        s=host.Session;
        create=ActionButton("Capture selection…",()=>_=s.TryAsync(()=>AskCapture(false)));
        refresh=ActionButton("Refresh",()=>_=s.TryAsync(()=>Load()));
        replace=ActionButton("Replace…",()=>_=s.TryAsync(()=>AskCapture(true)));
        place=ActionButton("Place",()=>_=s.TryAsync(PlaceAndReveal));
        parent=IconButton("pick","Choose parent",()=>s.Try(()=>Choose(-1)));
        compare=ActionButton("Overrides",()=>s.Try(Compare));
        List.ItemTemplate=new FuncDataTemplate<string>((label,_)=>Surface(
            Across("24,*",Icon("layers",16),Label(label ?? "")),Brushes.Transparent,5));
        List.SelectionChanged+=(_,_)=>
        {
            if (!suppress && List.SelectedItem is string name) _=s.TryAsync(()=>Inspect(name));
        };
        search.TextChanged+=(_,_)=>Filter();
        search.KeyDown+=(_,e)=>{if (e.Key==Key.Return && List.ItemCount>0) {List.SelectedIndex=0;List.Focus();e.Handled=true;}};
        info.TextWrapping=status.TextWrapping=TextWrapping.Wrap;
        info.TextTrimming=status.TextTrimming=TextTrimming.None;
        Inputs.ItemTemplate=new FuncDataTemplate<Connection>((item,_)=>
        {
            if (item==null) return null;
            var target=Label(TargetLabel(item.Target),13,item.Target==0 ? Warn : Fore);
            var heading=Label(item.Input.Name,13,Fore,true);
            var caption=Label($"#{item.Input.Script}   ·   Field {item.Input.Field}   ·   {item.Input.Uses} use(s)",12,Muted);
            return Across("*,*,34",Column(heading,caption),target,IconButton("pick","Choose target",()=>s.Try(()=>Choose(item.Index))));
        });
        Inputs.DoubleTapped+=(_,_)=>{if (Inputs.SelectedItem is Connection entry) s.Try(()=>Choose(entry.Index));};
        Inputs.MaxHeight=204;
        differences.ItemTemplate=new FuncDataTemplate<PlacementBook.Difference>((change,_)=>
        {
            if (change==null) return null;
            var before=Label("Placed    "+change.Initial,12,Muted).Hint(change.Initial);
            var after=Label("Now        "+change.Current,12).Hint(change.Current);
            var revert=ActionButton(change.ActionLabel,()=>s.Try(()=>
            {
                change.Restore?.Invoke();
                Compare();
            }));
            revert.IsEnabled=change.Restore!=null;
            return Across("*,Auto",Column(Label($"#{change.Object}    {change.Kind}",13,Fore,true),before,after),revert);
        });
        differences.MaxHeight=340;
        var left=Down("37,*,Auto",search,List,Actions(create,refresh));
        left.Margin=new(0,0,13,0);
        var right=Down("Auto,*,Auto",Column(title,info),Scroll(sheet),Column(status,Actions(place,replace,compare)));
        sheet.Margin=new(0,12,10,8);
        sheet.Spacing=9;
        fields.Spacing=9;
        fields.Children.AddRange([Across("88,*",Label("Name"),LabelOverride),Across("88,*,35",Label("Parent"),parentName,parent),
            Axes("Position",Position),Axes("Spacing",Spacing),
            Across("88,*,65,*",Label("Copies"),Copies,Label("   Scale"),Scale)]);
        var body=Across("1*,2.2*",left,right);
        Root=Surface(body,PanelBg,12);
        Root.AttachedToVisualTree+=(_,_)=>_=s.TryAsync(()=>Load());
        Root.SizeChanged+=(_,e)=>
        {
            bool narrow=e.NewSize.Width<550;
            if (narrow==(body.RowDefinitions.Count==2)) return;
            body.ColumnDefinitions=new(narrow ? "*" : "1*,2.2*");
            body.RowDefinitions=new(narrow ? "1*,2.25*" : "*");
            Grid.SetColumn(right,narrow ? 0 : 1);
            Grid.SetRow(right,narrow ? 1 : 0);
        };
        s.Changed+=Changed;
        s.SceneReplaced+=ResetTargets;
    }
    private static WrapPanel Actions(params Control[] actions)
    {
        var line=new WrapPanel();
        foreach (var item in actions) {item.Margin=new(0,7,5,0);line.Children.Add(item);}
        return line;
    }
    private sealed record Connection(int Index,PrefabInput Input,ulong Target,int Row) : IRow;
    private string TargetLabel(ulong id)=>id==0 ? "Choose target" : s.Tree.Objects.TryGetValue(id,out var node) ?
        $"{node.Label}    #{id}" : "Missing   #"+id;

    private void Filter()
    {
        var text=search.Text?.Trim() ?? "";
        suppress=true;
        List.ItemsSource=names.Where(n=>n.Contains(text,StringComparison.OrdinalIgnoreCase)).ToArray();
        List.SelectedItem=List.Items.OfType<string>().FirstOrDefault(n=>n==Asset?.Name);
        suppress=false;
    }
    private void ResetTargets()
    {
        selectedParent=0;
        connections=new ulong[connections.Length];
        loadedRevision=null;
        if (Asset!=null) Form();
        else sheet.Children.Clear();
    }
    private void Changed()
    {
        if (TopLevel.GetTopLevel(Root)==null) return;
        create.IsEnabled=CanEdit && s.Selection.Count==1;
        bool fresh=CanEdit && loadedRevision==Revision && Asset!=null;
        replace.IsEnabled=fresh && !comparing && s.Selection.Count==1;
        parent.IsEnabled=fresh;
        place.IsEnabled=fresh && !comparing && !connections.Contains(0ul);
        refresh.IsEnabled=CanEdit;
        compare.IsEnabled=CanEdit && s.Selection.Count==1 && s.Placements.Origin(s.Selection[0])!=null;
        List.IsEnabled=CanEdit;
        status.Foreground=Muted;
        status.Text=s.Game==null ? "Open a trusted game to use prefabs." :
            s.State.Playing ? "Stop Play to edit prefabs." : Busy ? "Working…" :
            s.Extensions?.Safe==true ? "Prefab edits are disabled in Safe mode." :
            comparing ? comparisonRevision==Revision ? "Revert one change at a time. Undo restores the previous value." :
                "Scene changed. Choose Overrides to review it again." :
            loadedRevision!=null && !fresh ? "Scene changed. Refresh and review the current targets." :
            Asset==null ? "Select one branch and choose Capture selection." :
            connections.Contains(0ul) ? "Choose each required target before placing." :
            "Placed copies are independent. Scene Undo covers placement and override edits.";
        if ((comparing ? comparisonRevision!=Revision : loadedRevision!=null && !fresh) && !Busy) status.Foreground=Warn;
    }
    internal async Task Load(string? prefer=null)
    {
        if (s.Game is not { } game || !CanEdit) {Changed();return;}
        int serial=++request;
        var index=await game.ListPrefabs(s.Token);
        if (closed || serial!=request) return;
        names=index.Names;
        var track=s.Selection.Count==1 ? s.Placements.Origin(s.Selection[0]) : null;
        string? selected=prefer ?? track?.Asset ?? Asset?.Name;
        if (selected==null || !names.Contains(selected)) selected=names.FirstOrDefault();
        if (selected==null)
        {
            Asset=null;
            title.Text="Prefab library";
            info.Text="No saved prefabs yet.";
            sheet.Children.Clear();
            Filter();Changed();
            return;
        }
        await Inspect(selected);
    }
    internal async Task Inspect(string name)
    {
        int serial=++request;
        var revision=Revision;
        loadedRevision=null;
        Changed();
        var asset=await s.Game!.InspectPrefab(name,cancel:s.Token);
        if (serial!=request || closed) return;
        var changed=asset.Digest!=Asset?.Digest;
        Asset=asset;
        loadedRevision=revision;
        if (changed)
        {
            connections=new ulong[asset.Inputs.Count];
            selectedParent=0;
            LabelOverride.Text="";
            Copies.Text=Scale.Text="1";
            for (int i=0;i<3;i++)
            {
                Position[i].Text=EditService.Number(asset.Local.Translation[i]);
                Spacing[i].Text="0";
            }
        }
        Filter();
        Form();
        Changed();
    }

    private Control Axes(string title,TextBox[] fields)
    {
        var cells=fields.Select((field,i)=>Across("16,*",Label("XYZ"[i].ToString(),12,AxisColors[i]),field)).ToArray();
        var grid=Across("*,*,*",cells);
        foreach (var cell in cells) cell.Margin=new(0,0,5,0);
        return Across("88,*",Label(title),grid);
    }
    private void Form()
    {
        if (Asset is not { } asset) return;
        title.Text=asset.Name;
        title.Hint(asset.Id+"    "+asset.Digest);
        info.Text=$"{asset.Objects} objects    ·    {asset.Meshes} meshes    ·    {asset.Scripts} scripts    ·    "+
            $"{asset.Lights} lights    ·    {asset.Cameras} cameras";
        sheet.Children.Clear();
        parentName.Text=selectedParent==0 ? "Scene root" : TargetLabel(selectedParent);
        comparing=false;
        sheet.Children.Add(fields);
        if (asset.Inputs.Count!=0)
        {
            sheet.Children.Add(Label("External targets",13,Fore,true));
            sheet.Children.Add(Inputs);
            UpdateInputs();
        }
        if (asset.HasBody) sheet.Children.Add(Label("Body root requires unit scale and no parent.",12,Warn));
    }
    private void UpdateInputs()
    {
        var inputs=Asset!.Inputs;
        Inputs.ItemsSource=new IndexedItems<Connection>(inputs.Count,i=>new(i,inputs[i],connections[i],i));
    }
    internal Picker<Reference> Choose(int index)
    {
        var active=Asset;
        if (active==null || !CanEdit || loadedRevision!=Revision) throw new InvalidOperationException("Refresh the prefab first.");
        return host.ChooseObject(index<0 ? "Choose parent · None for scene root" : "Choose "+active.Inputs[index].Name,id=>
        {
            if (active!=Asset) throw new InvalidOperationException("Prefab changed.");
            if (index<0)
            {
                selectedParent=id;
                parentName.Text=id==0 ? "Scene root" : TargetLabel(id);
            }
            else
            {
                connections[index]=id;
                UpdateInputs();
            }
            Changed();
        });
    }
    internal async Task<PrefabWrite> Capture(string name,bool update,string? expected=null)
    {
        if (s.Selection.Count!=1 || !CanEdit) throw new InvalidOperationException("Select a single source branch first.");
        var game=s.Game!;
        string revision=expected ?? Revision;
        ulong target=s.Selection[0];
        var prior=update ? Asset!=null && Asset.Name==name && loadedRevision==revision ? Asset.Digest :
            throw new InvalidOperationException("Review the current prefab first.") : "new";
        ++request;
        PrefabWrite result;
        Busy=true;
        try
        {
            Changed();
            result=await s.Activity.Run(update ? "Replace prefab" : "Capture prefab",job=>
            {
                job.Update("Validating and encoding "+name);
                return game.SavePrefab(s.Tools,revision,target,name,prior,job.Token);
            },s.Token,target:game.Prefabs,estimate:1L<<20,exclusive:true,revision:revision,
                summary:r=>r.Asset.Name+"    ·    "+r.Asset.Objects+" objects");
            if (result.Warning!=null) s.Report(result.Warning,true);
        }
        finally {Busy=false;Changed();}
        await Load(name);
        return result;
    }
    private async Task AskCapture(bool update)
    {
        if (s.Selection.Count!=1 || !CanEdit) return;
        string revision=Revision;
        var selection=s.Selection[0];
        string source=s.Tree.Objects[selection].Label;
        string? name;
        if (!update) name=await Prompt(Owner,"Capture prefab","Library name",source,"Capture");
        else
        {
            name=Asset!.Name;
            if (await Ask(Owner,"Replace prefab",$"Replace {name} with {source} (#{selection}) and its descendants?\n"+
                "Future placements will use the new version. Existing copies stay independent. The previous file is backed up.",
                "Cancel","Replace")!=2) return;
        }
        if (name==null) return;
        if (s.Selection.Count!=1 || s.Selection[0]!=selection || Revision!=revision) throw new InvalidOperationException("Selection changed.");
        await Capture(name,update,revision);
    }

    private static float Scalar(TextBox field)=>float.TryParse(field.Text,NumberStyles.Float,CultureInfo.InvariantCulture,
        out var n) && float.IsFinite(n) ? n : throw new InvalidDataException("Enter a finite number.");
    internal async Task<PrefabEdit> Place()
    {
        if (!CanEdit || Asset is not { } asset || loadedRevision!=Revision)
            throw new InvalidOperationException("Refresh the prefab and review the scene.");
        if (!int.TryParse(Copies.Text,out var count) || count is <1 or >1024)
            throw new InvalidDataException("Place 1 to 1024 copies.");
        if (connections.Contains(0ul)) throw new InvalidDataException("Choose each required target before placing.");
        if ((long)connections.Length*count>1048576) throw new InvalidDataException("Reduce the number of placements or connections.");
        var multiplier=Scalar(Scale);
        if (multiplier<=0) throw new InvalidDataException("Use a positive scale multiplier.");
        Vector3 Read(TextBox[] items)=>new(Scalar(items[0]),Scalar(items[1]),Scalar(items[2]));
        var start=Read(Position);
        var spacing=Read(Spacing);
        var name=LabelOverride.Text?.Trim();
        var placements=new PrefabPlacement[count];
        for (int i=0;i<count;i++)
        {
            var pose=Matrix4x4.CreateScale(multiplier)*asset.Local;
            pose.Translation=start+i*spacing;
            string? label=string.IsNullOrEmpty(name) ? null : count==1 ? name : name+" "+(i+1);
            placements[i]=new(selectedParent,pose,label,connections.ToArray());
        }
        var revision=loadedRevision;
        Busy=true;
        try
        {
            Changed();
            var result=await s.Activity.Run("Place "+asset.Name,job=>
                s.Game!.PlacePrefab(s.Tools,revision,asset.Name,asset.Digest,placements,job.Token),s.Token,
                revision:revision,summary:r=>$"{r.Instances.Count} copies    ·    {r.Instances.Stride} objects each");
            s.Refresh();
            loadedRevision=result.State.Revision;
            return result;
        }
        finally {Busy=false;Changed();}
    }
    private async Task PlaceAndReveal()
    {
        var placed=await Place();
        host.Dock.Show("scene");
        if (s.Selection.Contains(placed.Instances.FirstId)) host.Scene.FrameSelected();
    }
    internal void Compare()
    {
        if (s.Selection.Count!=1 || s.Placements.Origin(s.Selection[0]) is not { } record)
            throw new InvalidOperationException("Select an independent prefab instance.");
        var changes=s.Placements.Compare(record);
        comparing=true;
        comparisonRevision=Revision;
        title.Text=record.Asset+"    ·    Overrides";
        info.Text=$"Instance #{record.Root}    ·    {changes.Length} changes since placement    ·    {record.Digest[..12]}";
        sheet.Children.Clear();
        sheet.Children.Add(ActionButton("Back to placement",()=>_=s.TryAsync(()=>Load(record.Asset))));
        differences.ItemsSource=changes;
        if (changes.Length!=0) sheet.Children.Add(differences);
        else sheet.Children.Add(Label("Matches initial placement.",13,Muted));
        Changed();
    }
    public void Dispose()
    {
        closed=true;
        ++request;
        s.Changed-=Changed;
        s.SceneReplaced-=ResetTargets;
    }
}
