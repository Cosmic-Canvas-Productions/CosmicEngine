using System.Globalization;
using Avalonia.Media.Imaging;
using Avalonia.Platform.Storage;

namespace Cosmic.Studio;
internal sealed partial class MaterialPane : IDisposable
{
    private readonly StudioWindow host;
    private readonly Session s;
    private readonly GraphLibrary library;
    private readonly Stack<SurfaceGraph> undo=[],redo=[];
    private readonly SemaphoreSlim work=new(1,1);
    private CancellationTokenSource? active;
    private readonly Image preview=new(){Height=183,Stretch=Stretch.Uniform};
    private readonly StackPanel options=Column();
    private readonly TextBlock status=Label("",12,Muted),cost=Label("",12,Muted),identity=Label("",13,Fore,true);
    private readonly Button update,back,forward,gpu,model,surface,add,variant,retire;
    internal readonly TextBox Name=Entry(hint:"Material name");
    internal readonly ComboBox Names=new(){MinWidth=130,MaxWidth=240,FontSize=12,MinHeight=27};
    private readonly ComboBox type=new(){MinWidth=102,FontSize=12,MinHeight=26,
        ItemsSource=Enum.GetValues<SurfaceOp>().Where(x=>x!=SurfaceOp.Output).ToArray(),SelectedIndex=0};
    internal readonly Control Root;
    internal readonly SurfaceCanvas Canvas;
    internal GraphDocument Document {get;private set;}=new(SurfaceGraph.New("New material"),[],null);
    internal int Instance {get;private set;}
    internal int Selected {get;private set;}=1;
    internal bool Busy {get;private set;}
    internal ShaderProof? Proof {get;private set;}
    internal bool PreviewReady=>active==null && preview.Source!=null && PreviewError==null;
    internal string? PreviewError {get;private set;}
    internal TextBox? Value {get;private set;}
    private SurfaceGraph? committed,cached;
    private BakedSurface? pixels;
    private int cachedIndex;
    private bool switching,closed;
    private float yaw=.6f,pitch=.38f;
    private ulong mesh;
    private Bitmap? picture;
    private SurfaceGraph Graph=>Document.Graph;
    private SurfaceInstance Current=>Graph.Instances[Instance];
    internal bool Dirty=>Graph!=committed || Name.Text!=Current.Name || drafts.Count!=0;
    private Window Owner=>(Window?)TopLevel.GetTopLevel(Root) ?? host;
    private static WrapPanel Bar(params Control[] controls)
    {
        var wrap=new WrapPanel();
        foreach(var c in controls) {c.Margin=new(0,0,5,4);wrap.Children.Add(c);}
        return wrap;
    }
    private void Error(Exception ex)
    {
        status.Text=ex.GetBaseException().Message;
        status.Foreground=Warn;
        status.Hint(status.Text);
        s.Error(ex);
    }
    private void Try(Action action)
    {
        try {if (!Busy) action();} catch (Exception ex) {Error(ex);}
    }
    private async Task Run(Func<Task> action)
    {
        if (Busy || closed) return;
        try {await action();}
        catch (OperationCanceledException) {if (!closed) status.Text="Cancelled";}
        catch (Exception ex) {if (!closed) Error(ex);}
        finally {Busy=false;if (!closed) Buttons();}
    }
    internal MaterialPane(StudioWindow host)
    {
        this.host=host;
        s=host.Session;
        library=new(s);
        committed=Graph;
        Canvas=new(this);
        back=IconButton("undo","Undo graph change",()=>Undo(false));
        forward=ActionButton("Redo",()=>Undo(true),"Redo graph change",true);
        update=ActionButton("Publish",()=>_=Run(Publish),"Bake and verify all instances, then update the project recipe");
        gpu=ActionButton("Check GPU",()=>_=Run(Check),"Compile Slang and compare CPU with Vulkan");
        add=ActionButton("Add node",()=>Try(()=>Add((SurfaceOp)type.SelectedItem!)));
        variant=ActionButton("Instance…",()=>_=Run(async ()=>
        {
            if (await Prompt(Owner,"Material instance","New instance name",Current.Name+" variant","Create") is {} name) AddInstance(name);
        }));
        retire=ActionButton("Retire in a copy…",Retire,"Remap uses of a published variant in a separate project");
        model=ActionButton("Sphere",PreviewMesh,"Preview on a sphere or choose a project mesh");
        surface=ActionButton("Solid",()=>Select(Graph.Nodes.Single(n=>n.Op==SurfaceOp.Output).Id),
            "Edit the surface model and optical parameters on the output node");
        surface.HorizontalAlignment=model.HorizontalAlignment=HorizontalAlignment.Stretch;
        var toolbar=Bar(ActionButton("New",()=>_=Run(New)),ActionButton("Open…",()=>Pick(false)),
            ActionButton("Fork…",()=>Pick(true),"Make a graph from a library material"),
            Names,variant,retire,back,forward,ActionButton("Frame",Canvas.Fit),ActionButton("Slang",()=>Try(ShowCode)),gpu,update);
        Names.SelectionChanged+=(_,_)=>
        {
            if (switching || Names.SelectedIndex<0) return;
            Try(()=>Choose(Names.SelectedIndex));
        };
        Name.KeyDown+=(_,e)=>
        {
            if (e.Key==Key.Return) {e.Handled=true;Try(CommitName);}
            if (e.Key==Key.Escape) {e.Handled=true;Name.Text=Current.Name;}
        };
        Name.TextChanged+=(_,_)=>{if (!switching) Buttons();};
        Name.LostFocus+=(_,_)=>{if (!switching && Name.Text!=Current.Name) Try(CommitName);};
        var table=Column(Surface(preview,Inset,2,6),Across("*,*",model,surface),cost,identity,Name,options);
        table.Margin=new(9,0,3,4);
        table.Spacing=7;
        cost.TextWrapping=TextWrapping.Wrap;
        cost.TextTrimming=TextTrimming.None;
        var details=Scroll(table);
        var board=Down("Auto,*",Bar(type,add,Label("Connect ports   ·   Right-click input to unlink",12,Muted)),Canvas);
        var panes=Across("*,264",board,details);
        bool? compact=null;
        panes.SizeChanged+=(_,e)=>
        {
            bool small=e.NewSize.Width<505;
            if (compact==small) return;
            compact=small;
            panes.ColumnDefinitions=new(small ? "*" : "*,264");
            panes.RowDefinitions=new(small ? "1.1*,*" : "*");
            Grid.SetRow(details,small ? 1 : 0);Grid.SetColumn(details,small ? 0 : 1);
        };
        toolbar.Margin=new(0,0,0,5);
        status.Margin=new(4,6,0,0);
        Root=Surface(Down("Auto,*,Auto",toolbar,panes,status),PanelBg,8);
        Point? turning=null;
        preview.PointerPressed+=(_,e)=>{turning=e.GetPosition(preview);e.Pointer.Capture(preview);};
        preview.PointerMoved+=(_,e)=>
        {
            if (turning==null) return;
            var point=e.GetPosition(preview);
            yaw+=(float)(point.X-turning.Value.X)*.018f;
            pitch=Math.Clamp(pitch+(float)(point.Y-turning.Value.Y)*.018f,-1.55f,1.55f);
            turning=point;
            Preview(false);
        };
        preview.PointerReleased+=(_,e)=>{turning=null;e.Pointer.Capture(null);};
        preview.PointerCaptureLost+=(_,_)=>turning=null;
        Root.AttachedToVisualTree+=(_,_)=>Refresh();
        Root.DetachedFromVisualTree+=(_,_)=>active?.Cancel();
        s.Changed+=Buttons;
        switching=true;
        Name.Text=Current.Name;
        switching=false;
    }
    private void Buttons()
    {
        if (TopLevel.GetTopLevel(Root)==null) return;
        update.IsEnabled=!Busy && host.ProjectPane.Operations.Editable;
        update.Content=Dirty ? "Publish •" : "Publish";
        identity.Text=Current.Material=="0" ? "New material" : $"Material  #{Current.Material}";
        surface.IsEnabled=!Busy;
        back.IsEnabled=!Busy && undo.Count>0;
        forward.IsEnabled=!Busy && redo.Count>0;
        gpu.IsEnabled=!Busy;
        Name.IsEnabled=options.IsEnabled=Names.IsEnabled=variant.IsEnabled=!Busy;
        retire.IsVisible=Instance>0 && Current.Material!="0";
        retire.IsEnabled=!Busy && !Dirty && host.ProjectPane.Operations.Editable;
        type.IsEnabled=add.IsEnabled=!Busy && Instance==0;
    }
    private void Refresh(bool draw=true)
    {
        switching=true;
        Names.ItemsSource=Graph.Instances.Select((v,i)=>i==0 ? v.Name : "↳  "+v.Name).ToArray();
        Names.SelectedIndex=Instance;
        Name.Text=Current.Name;
        switching=false;
        surface.Content=Graph.Profile(Instance).Model.ToString()+"  ›";
        Buttons();
        Canvas.InvalidateVisual();
        Properties();
        if (draw) Preview();
    }
    internal void Choose(int instance)
    {
        if ((uint)instance>=Graph.Instances.Length) throw new ArgumentOutOfRangeException(nameof(instance));
        CommitName();
        Instance=instance;
        Proof=null;
        Refresh();
    }
    internal void Select(int id)
    {
        if (Selected==id) return;
        Selected=id;
        Properties();
        Canvas.InvalidateVisual();
    }
    private void Change(SurfaceGraph next,int? selected=null,int? instance=null,bool draw=true)
    {
        if (Busy) throw new InvalidOperationException("Wait for the current graph operation.");
        next.Order(true);
        if (next==Graph) return;
        bool prune=redo.Count!=0 || undo.Count>=128;
        if (undo.Count>=128)
        {
            var kept=undo.Take(96).Reverse().ToArray();
            undo.Clear();foreach (var graph in kept) undo.Push(graph);
        }
        undo.Push(Graph);redo.Clear();
        if (selected!=null) Selected=selected.Value;
        if (instance!=null) Instance=instance.Value;
        Document=Document with {Graph=next};
        if (prune) Document.Prune(undo);
        Proof=null;
        Refresh(draw);
    }
    internal void Undo(bool forward)
    {
        var (from,to)=forward ? (redo,undo) : (undo,redo);
        if (Busy || !from.TryPop(out var graph)) return;
        to.Push(Graph);
        Instance=Math.Min(Instance,graph.Instances.Length-1);
        if (!graph.Nodes.Any(x=>x.Id==Selected)) Selected=graph.Nodes[0].Id;
        Document=Document with {Graph=graph};
        Proof=null;
        Refresh();
    }
    internal void Move(SurfaceNode item)=>Try(()=>Change(Graph.Change(item),draw:false));
    internal void Wire(int target,int port,int source)=>Try(()=>
    {
        if (Instance!=0) throw new InvalidOperationException("Return to the base material to edit connections.");
        Change(Graph.Connect(target,port,source),target);
    });
    internal void Remove()=>Try(()=>
    {
        if (Instance!=0) throw new InvalidOperationException("Return to the base material to edit nodes.");
        var graph=Graph.Remove(Selected);
        foreach (var key in drafts.Keys.Where(x=>x.Node==Selected).ToArray()) drafts.Remove(key);
        Change(graph,graph.Nodes[0].Id);
    });
    internal void Add(SurfaceOp operation)
    {
        if (Instance!=0 || operation==SurfaceOp.Output) throw new InvalidOperationException("Choose a base material.");
        int id=Graph.Nodes.Max(n=>n.Id)+1;
        int x=28,y=260;
        while (Graph.Nodes.Any(n=>Math.Abs(n.X-x)<162 && Math.Abs(n.Y-y)<125))
        {
            y+=132;
            if (y>1600) {x+=196;y=28;}
        }
        var node=SurfaceNode.New(id,operation,x,y);
        Change(Graph with {Nodes=[..Graph.Nodes,node]},id);
        Canvas.Fit();
    }
    internal void AddInstance(string name)
    {
        CommitName();
        Change(Graph.AddInstance(name),instance:Graph.Instances.Length);
    }
    private void CommitName()
    {
        if (Name.Text!=Current.Name) Change(Graph.Rename(Name.Text?.Trim() ?? "",Instance));
    }
    private void Replace(GraphDocument document,int instance=0,bool saved=true)
    {
        active?.Cancel();
        Document.ReleaseExcept(document);
        Document=document;
        Instance=instance;
        Selected=Graph.Nodes[0].Id;
        committed=saved ? Graph : null;
        drafts.Clear();
        undo.Clear();redo.Clear();
        Proof=null;
        Canvas.Cancel();
        Refresh();
        Canvas.Fit();
    }
    private async Task<bool> Drop()=>!Dirty || await Ask(Owner,"Unpublished graph","Discard changes to "+Current.Name+"?",
        "Keep editing","Discard")==2;
    private async Task New()
    {
        if (await Drop() && await Prompt(Owner,"New material","Base material name","Glaze","Create") is {} name)
            Replace(new(SurfaceGraph.New(SurfaceGraph.Name(name)),[],null),saved:false);
    }
    private void Retire()
    {
        if (Busy || Dirty || Instance==0) return;
        ulong old=ulong.Parse(Current.Material,CultureInfo.InvariantCulture);
        new Picker<ulong>("Choose a replacement for "+Current.Name,
            ()=>s.Assets.Where(x=>x.Kind==AssetKind.Material && x.Id!=old)
                .Select(x=>new Choice<ulong>(x.Name,"#"+x.Id,x.Id,"material")),
            id=>_=Run(async ()=>
            {
                if (Dirty || Current.Material!=old.ToString(CultureInfo.InvariantCulture))
                    throw new InvalidOperationException("The selected graph changed. Choose a variant again.");
                Busy=true;
                Buttons();
                await AssetCopyDialog.Run(s,Owner,new(1,Retire:new(old,id)));
            })).Show(Owner);
    }

    private void Pick(bool fork)
    {
        if (Busy) return;
        new Picker<ulong>(fork ? "Fork into new graph" : "Open published graph",
            ()=>s.Assets.Where(x=>x.Kind==AssetKind.Material).Select(x=>new Choice<ulong>(x.Name,"#"+x.Id,x.Id,"material")),
            id=>_=Run(async ()=>{if (await Drop()) await Open(id,fork);})).Show(Owner);
    }
    private void Finish()
    {
        Busy=false;
        if (closed) Document.Dispose();
        else Buttons();
    }
    internal async Task Open(ulong id,bool fork)
    {
        var name=s.Assets.Single(a=>a.Kind==AssetKind.Material && a.Id==id).Name;
        Busy=true;
        Buttons();
        try
        {
            var cancel=s.Token;
            var document=await Task.Run(()=>fork ? library.Fork(id,name+" copy",cancel) : library.Open(id,cancel),cancel);
            if (closed) document.Dispose();
            else Replace(document,fork ? 0 : Array.FindIndex(document.Graph.Instances,v=>v.Material==id.ToString()),!fork);
        }
        finally {Finish();}
    }
    internal async Task Publish()
    {
        CommitName();
        if (drafts.Count!=0) throw new InvalidOperationException("Finish or discard pending input on node #"+drafts.First().Key.Node+".");
        Busy=true;Buttons();
        try
        {
            var result=await library.Publish(Document,s.Tools.Status().Revision,s.Token);
            if (closed) return;
            Replace(result.Document,Instance);
            s.Report($"Material graph saved · {result.Resolution} · {result.Bytes:N0} bytes");
        }
        finally {Finish();}
    }
    internal async Task Check()
    {
        Busy=true;Buttons();
        try
        {
            var program=new SurfaceProgram(Graph,Instance,Document.Maps);
            status.Text="Compiling Slang and checking Vulkan…";
            Proof=await s.Activity.Run("Verify material shader",job=>Task.Run(()=>program.CheckShader(s.Options.Validation,job.Token),
                job.Token),s.Token,summary:x=>$"{x.Instructions} instructions · maximum error {x.MaximumError:G3}");
            if (!closed) {Costs(program);status.Text="Vulkan matched the CPU surface.";status.Foreground=Fore;}
        }
        finally {Finish();}
    }
    private void ShowCode()
    {
        var program=new SurfaceProgram(Graph,Instance,Document.Maps);
        var text=Entry();
        text.AcceptsReturn=true;text.IsReadOnly=true;text.Height=double.NaN;text.FontFamily=new("Consolas");
        text.Text=program.Slang(s.Project.HasLibrary ? checked((int)s.Project.Library.TextureSize) : 512);
        new Window{Title=Current.Name+"   /   Generated Slang",Content=text,Width=730,Height=510,
            Background=PanelBg,WindowStartupLocation=WindowStartupLocation.CenterOwner}.Show(Owner);
    }
    private void PreviewMesh()
    {
        new Picker<ulong>("Preview shape",()=>s.Assets.Where(x=>x.Kind==AssetKind.Mesh)
            .Select(x=>new Choice<ulong>(x.Name,"Project mesh",x.Id)).Prepend(new("Sphere","Reference shape",0,"material")),id=>
            {
                mesh=id;
                model.Content=id==0 ? "Sphere" : s.Assets.FirstOrDefault(x=>x.Kind==AssetKind.Mesh && x.Id==id)?.Name;
                Preview(false);
            }).Show(Owner);
    }
    private void Costs(SurfaceProgram program)
    {
        int side=s.Project.HasLibrary ? checked((int)s.Project.Library.TextureSize) : 512;
        string format=$"Bake {side} × {side}";
        if (Graph.Native!=null)
        {
            var (color,finish,normal)=SourceMaterial.Direct(Graph,Instance);
            format=color!=0 && finish!=0 && normal!=0 ? "Original images" : $"Edited outputs {side} × {side}";
        }
        cost.Text=$"{program.Operations} nodes   ·   {program.Textures} texture reads"+
            $"\n{format}   ·   {Document.Maps.Values.Sum(m=>m.Bytes)/(1<<20):N0} MiB in maps"+
            (Graph.Native?.Scalars.Opacity!=null && (Graph.Cutoff>0 || Graph.Channels!.Source.Blend!=0) ?
                "\nSwatch includes the opacity map. Check lighting and extra maps in Game." :
                Graph.Native!=null ? "\nSwatch shows base channels. Check lighting, opacity and extra maps in Game." :
                Graph.SpecularGlossiness ? "\nSpecular-glossiness. Check imported lighting and opacity in Game." :
                Graph.Channels!=null ? "\nSwatch shows base channels. Check imported lighting, opacity and sampling in Game." : "")+
            (Proof is {} proof ? $"\nSPIR-V   {proof.Instructions} instructions\nGPU error   {proof.MaximumError:G3}" : "");
    }
    private async void Preview(bool debounce=true)
    {
        if (closed || TopLevel.GetTopLevel(Root)==null) return;
        active?.Cancel();
        using var request=CancellationTokenSource.CreateLinkedTokenSource(s.Token);
        active=request;
        var token=request.Token;
        try
        {
            if (debounce) await Task.Delay(60,token);
            await work.WaitAsync(token);
            try
            {
                var document=Document;
                int index=Instance;
                var program=new SurfaceProgram(document.Graph,index,document.Maps);
                var (a,b,id)=(yaw,pitch,mesh);
                var reuse=Graph==cached && cachedIndex==index ? pixels : null;
                var result=await Task.Run(()=>
                {
                    var raster=reuse ?? program.Bake(256,token);
                    token.ThrowIfCancellationRequested();
                    return (raster,data:Host.DrawGraph(s,id,raster,352,a,b));
                },token);
                token.ThrowIfCancellationRequested();
                cached=document.Graph;cachedIndex=index;pixels=result.raster;
                var previous=picture;
                preview.Source=picture=Host.PreviewBitmap(result.data,352);
                previous?.Dispose();
                Costs(program);
                PreviewError=null;
                status.Foreground=Muted;
                status.Text=Instance==0 ? "Studio lighting   ·   Drag the preview to rotate   ·   Scroll to zoom   ·   F to frame" :
                    "Instance   ·   Override the surface, colors and numbers while sharing the base connections.";
            }
            finally {work.Release();}
        }
        catch (OperationCanceledException) {}
        catch (Exception ex)
        {
            if (token.IsCancellationRequested) return;
            PreviewError=status.Text=ex.GetBaseException().Message;
            status.Foreground=Warn;
            cost.Text="Last valid preview";
        }
        finally {if (active==request) active=null;}
    }
    public void Dispose()
    {
        closed=true;
        s.Changed-=Buttons;
        active?.Cancel();
        if (!Busy) Document.Dispose();
        preview.Source=null;
        picture?.Dispose();
    }
}
