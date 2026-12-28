using Avalonia.Controls.Templates;
using Cosmic.Tools;

namespace Cosmic.Studio;
internal sealed class AssetWindow : Window
{
    internal sealed record Link(string Title,string Subtitle,string Glyph,string? Key=null,ulong Object=0);
    private readonly ProjectPane browser;
    private readonly Session s;
    private readonly BrowserItem origin;
    private readonly BrowserItem[] items;
    private readonly TextBlock status=Label("",13,Muted);
    private readonly TextBlock facts=Label("",13);
    private readonly TextBlock unavailable=new(){IsVisible=false,IsHitTestVisible=false,
        TextWrapping=TextWrapping.Wrap,TextAlignment=TextAlignment.Center,VerticalAlignment=VerticalAlignment.Center,
        HorizontalAlignment=HorizontalAlignment.Center,MaxWidth=440,Margin=new(12),Foreground=Muted,FontSize=14};
    private readonly Image preview=new(){Stretch=Stretch.Uniform};
    private readonly Grid display=new(){Background=Inset,ClipToBounds=true};
    private readonly ListBox links=new(){Background=PanelBg};
    private readonly string revision;
    private readonly List<Link> entries=[];
    private readonly WrapPanel options=new();
    private BrowserItem current;
    private bool closed;
    private ulong mesh,material;
    private int sequence;
    private float yaw=.57f,pitch=.34f;
    private Thumbnail? tile;
    private CancellationTokenSource? active;
    private CancellationTokenSource? loading;
    private Prefab? assembly;
    internal uint Instances=>assembly?.Meshes ?? 0;
    internal bool PreviewReady=>tile!=null;
    internal string? PreviewStatus=>unavailable.IsVisible ? status.Text+" · "+unavailable.Text : status.Text;
    internal string? Description=>facts.Text;
    internal IReadOnlyList<Link> Entries=>entries;
    internal AssetWindow(Session session,ProjectPane shelf,BrowserItem item,BrowserItem[] index)
    {
        (s,browser,origin,current,items)=(session,shelf,item,item,index);
        revision=s.Tools.Status().Revision;
        Title="Asset preview";
        Width=640;
        Height=728;
        MinWidth=390;
        MinHeight=405;
        WindowStartupLocation=WindowStartupLocation.CenterOwner;
        Background=PanelBg;
        ShowInTaskbar=false;
        facts.TextTrimming=TextTrimming.None;
        facts.TextWrapping=TextWrapping.Wrap;
        var back=ActionButton("First asset",()=>s.Try(()=>Present(origin)));
        var footer=Across("Auto,*,Auto",back,status,ActionButton("Close",Close));
        status.Margin=new(10,0);
        display.Children.Add(preview);
        display.Children.Add(unavailable);
        links.ItemTemplate=new FuncDataTemplate<Link>((link,_)=>link==null ? null : Surface(
            Across("28,*",Ui.Icon(link.Glyph,17,Muted),Column(Label(link.Title),Label(link.Subtitle,12,Muted))),Brushes.Transparent,5));
        links.DoubleTapped+=(_,_)=>s.Try(Follow);
        KeyDown+=(_,e)=>{if (e.Key==Key.Escape) Close();if (e.Key==Key.Enter) s.Try(Follow);};
        var detail=Scroll(facts);
        detail.MaxHeight=128;
        var info=Column(options,detail,Label("Dependencies and uses    ·    Enter to follow",12,Muted,true));
        info.Margin=new(3,8);
        Content=Surface(Down("1.3*,Auto,*,38",display,info,links,footer),PanelBg,12);
        Point? drag=null;
        display.PointerPressed+=(_,e)=>{e.Pointer.Capture(display);drag=e.GetPosition(display);};
        display.PointerMoved+=(_,e)=>
        {
            if (drag==null) return;
            var point=e.GetPosition(display);
            var delta=point-drag.Value;
            drag=point;
            yaw+=(float)delta.X*.012f;
            pitch=Math.Clamp(pitch+(float)delta.Y*.012f,-1.5f,1.5f);
            RenderPreview();
        };
        display.PointerReleased+=(_,e)=>{drag=null;e.Pointer.Capture(null);};
        display.PointerCaptureLost+=(_,_)=>drag=null;
        Opened+=(_,_)=>s.Try(()=>Present(item));
        s.Changed+=Changed;
        Closed+=(_,_)=>
        {
            s.Changed-=Changed;
            closed=true;
            ++sequence;
            active?.Cancel();
            loading?.Cancel();
            assembly?.Dispose();
            preview.Source=null;
            tile?.Dispose();
        };
    }

    private void Changed()
    {
        if (revision==s.Tools.Status().Revision) return;
        ++sequence;
        loading?.Cancel();
        active?.Cancel();
        status.Text="Scene changed · reopen to update";
        status.Foreground=Warn;
        links.IsEnabled=options.IsEnabled=false;
    }
    private void Follow()
    {
        if (s.Tools.Status().Revision!=revision) throw new InvalidOperationException("Reopen the asset preview.");
        if (links.SelectedItem is not Link link) return;
        if (link.Object!=0) Frame(link.Object);
        else if (items.FirstOrDefault(x=>x.Key==link.Key) is { } next) Present(next);
    }
    private void Frame(ulong first)
    {
        if (s.Tools.Status().Revision!=revision) throw new InvalidOperationException("Reopen the asset preview.");
        var target=links.SelectedItem is Link {Object:>0} pick ? pick.Object : first;
        browser.FrameUser(target);
        Close();
    }

    private void Unavailable(Exception error)
    {
        preview.Source=null;
        tile?.Dispose();
        tile=null;
        status.Text="CPU preview unavailable";
        status.Foreground=Warn;
        unavailable.Text=error.Message+"\n\nAsset import is unchanged. "+
            (current.Model is {Meshes:>0} ? "Open a mesh below to preview it." :
                "Check a placed object in Scene or Game.");
        unavailable.IsVisible=true;
        status.Hint(unavailable.Text);
    }
    private void Add(BrowserItem item,string role)=>entries.Add(new(item.Name,role+"   ·   "+item.File,item.Icon,item.Key));
    private void Present(BrowserItem item)
    {
        if (s.Tools.Status().Revision!=revision) {Changed();return;}
        ++sequence;
        active?.Cancel();
        loading?.Cancel();
        assembly?.Dispose();
        assembly=null;
        preview.Source=null;
        tile?.Dispose();
        tile=null;
        unavailable.IsVisible=false;
        status.Foreground=Muted;
        status.Text="Loading CPU preview…";
        status.Hint(status.Text);
        current=item;
        Title=item.Name+"  ·  "+item.Shelf;
        entries.Clear();
        options.Children.Clear();
        var heading=Label(item.Name,15,Fore,true);
        heading.Margin=new(0,0,10,0);
        options.Children.Add(heading);
        var lines=new List<string>{item.File};
        if (item.Issue!=null) lines.Add("Source · "+item.Issue);
        mesh=material=0;
        if (item.Asset is { } asset)
        {
            string kind=asset.Kind.ToString().ToLowerInvariant();
            if (asset.Kind==AssetKind.Mesh) mesh=asset.Id;
            if (asset.Kind==AssetKind.Material) material=asset.Id;
            if (asset.Kind==AssetKind.Sound)
            {
                if (s.Project.Sounds?.TryFind(asset.Id,out var clip)!=true) throw new InvalidOperationException("Missing sound clip.");
                lines.Add($"Sound #{clip.Id}   ·   {clip.Seconds:N3} s   ·   {clip.Channels} ch   ·   {SoundCatalog.Rate:N0} Hz");
                lines.Add($"{clip.Storage}   ·   {clip.DecodedBytes:N0} bytes");
            }
            else if (s.Project.HasLibrary && asset.Kind!=AssetKind.Script)
            {
                var origin=s.Project.Origin(asset.Kind,asset.Id);
                lines[0]=$"{asset.Kind} #{asset.Id}     ·     {origin.CookedBytes:N0} B cooked     ·     {item.File}";
                if (origin.Mesh is { } m)
                    lines.Add($"{m.Vertices:N0} vertices    ·    {m.Triangles:N0} triangles    ·    {asset.Slots} slots    ·    {m.ChartTexels:N0} chart texels");
                if (origin.Material is { } layer)
                {
                    if (layer.Mode!="decal")
                    {
                        var profile=Host.MaterialPixels(s,asset.Id).Profile;
                        lines.Add(profile.Summary);
                        if (profile.Model==SurfaceModel.Glass)
                            lines.Add("Parallel-sided pane · The CPU preview uses a test card and fixed reflections.");
                        if (profile.Model==SurfaceModel.Emitter)
                            lines.Add("The CPU preview uses a fixed brightness scale and omits light cast on other surfaces.");
                    }
                    lines.Add($"{s.Project.Library.TextureSize} px     ·     "+(layer.Cutoff>0 ?
                        $"Alpha cutoff {layer.Cutoff:G3}" : layer.Mode=="decal" ? "Decal" : "No alpha mask"));
                }
                foreach (uint index in origin.Files)
                    Add(items.Single(i=>i.Shelf==Shelf.Sources && i.Source!.Index==index),"Source");
                for (int i=0;i<origin.Materials.Length;i++)
                    Add(items.Single(x=>x.Asset is {Kind:AssetKind.Material} a && a.Id==origin.Materials[i]),$"Slot {i+1}");
            }
            if (material!=0)
            {
                options.Children.Add(ActionButton("Sphere",()=>{mesh=0;RenderPreview();}));
                options.Children.Add(ActionButton("Mesh…",()=>
                    new Picker<ulong>("Preview on a mesh",()=>items.Where(x=>x.Shelf==Shelf.Meshes).Select(x=>
                        new Choice<ulong>(x.Name,"#"+x.Asset!.Id,x.Asset.Id)),id=>
                        {if (!closed) {mesh=id;RenderPreview();}}).Show(this)));
            }
            uint offset=0;
            do
            {
                var users=s.Tools.AssetUsers(kind,asset.Id.ToString(),(int)offset,128);
                foreach (string value in users.Objects)
                {
                    ulong id=ulong.Parse(value);
                    if (s.Tree.Objects.TryGetValue(id,out var node)) entries.Add(new(node.Label,"Used in scene   ·   #"+value,"tree",Object:id));
                }
                offset=users.Next;
            } while (offset!=0);
            if ((material!=0 || mesh!=0) && entries.FirstOrDefault(e=>e.Object!=0) is { } first)
                options.Children.Add(ActionButton("Frame in Scene",()=>s.Try(()=>Frame(first.Object)),
                    "Frame the selected scene use, or the first use if none is selected."));
        }
        else if (item.Source is { } source)
        {
            if (item.Model is { } model) lines.Add($"{model.Objects} objects    ·    {model.Meshes} meshes    ·    {model.Materials} materials");
            lines.Add($"{source.Size:N0} B     ·     BLAKE3 {source.Digest}");
            if (s.Game!=null && ModelSourceLink.Available(s,source))
            {
                try
                {
                    var identity=ModelSourceLink.Identity(s,source.Index);
                    var archive=ModelSourceLink.Archive(s,identity,source.Path);
                    var local=ModelSourceLink.Read(s,identity,source.Path,archive);
                    if (archive!=null)
                    {
                        lines.Add($"Original · {Path.GetFileName(archive.Original)} · {archive.Count-1} dependencies");
                        string path=AssetOperations.Child(Path.GetDirectoryName(s.Game.Assets)!,source.Path);
                        lines.Add(archive.ConversionAdvice(path) ?? $"Cosmic Interchange v{OriginalModel.InterchangeVersion}");
                    }
                    lines.Add(local ?? "Saved copy · "+(archive?.Relative ?? source.Path));
                }
                catch (Exception e) when (e is IOException or UnauthorizedAccessException or InvalidDataException or System.Text.Json.JsonException)
                {lines.Add("Original model unavailable · "+e.Message);}
            }
            if (s.Game!=null && ModelSourceLink.Decoded(s,source))
            {
                try
                {
                    var (record,_)=DecoderRecipe.Read(s.Game,source);
                    lines.Add($"Importer · {record.Package} {record.Version} · {record.Name}");
                    lines.Add(string.Join(" · ",record.Options.Select(x=>x.Key+"="+x.Value)));
                    lines.Add((record.Warning ? "Decoder warning · " : "Decoder · ")+record.Diagnostic);
                }
                catch (Exception e) when (e is IOException or UnauthorizedAccessException or InvalidDataException or System.Text.Json.JsonException)
                {lines.Add("Decoder history unavailable · "+e.Message);}
            }
            var names=items.Where(x=>x.Asset!=null).ToDictionary(x=>x.Key);
            uint offset=0;
            do
            {
                var users=s.Tools.SourceUsers(source.Index,(int)offset,128);
                foreach (var u in users.Assets)
                {
                    var key=(u.Kind=="mesh" ? "Mesh/" : "Material/")+u.Id;
                    if (!names.TryGetValue(key,out var data)) continue;
                    Add(data,"Provides "+u.Kind);
                    if (mesh==0 && u.Kind=="mesh") mesh=data.Asset!.Id;
                    if (material==0 && u.Kind=="material") material=data.Asset!.Id;
                }
                offset=users.Next;
            } while (offset!=0);
            if (item.Model!=null) mesh=material=0;
            else if (mesh!=0) {material=0;lines.Add("Open a mesh below for an individual preview.");}
        }
        if (mesh!=0 || material!=0 || item.Model!=null)
            lines.Add("CPU approximation · Check Scene or Game for project lighting and exposure.");
        foreach (var button in options.Children.OfType<Button>()) button.Margin=new(0,0,4,0);
        links.ItemsSource=entries.ToArray();
        facts.Text=string.Join('\n',lines);
        if (item.Model!=null) LoadModel(item);
        else RenderPreview();
    }

    private async void LoadModel(BrowserItem item)
    {
        using var request=CancellationTokenSource.CreateLinkedTokenSource(s.Token);
        loading=request;
        display.IsVisible=true;
        status.Text="Loading model…";
        try
        {
            var result=await s.Project.ReadModelAsync(s.Project.State.Revision,item.Index!.Value,request.Token);
            if (closed || request.IsCancellationRequested || result.Id!=item.Model!.Id ||
                revision!=s.Tools.Status().Revision)
            {
                result.Dispose();
                return;
            }
            assembly=result;
            static string Number(uint count,string label)=>$"{count} {label}{(count==1 ? "" : "s")}";
            var counts=string.Join("    ·    ",Number(result.Meshes,"mesh instance"),
                Number(result.Lights,"light"),Number(result.Cameras,"camera"));
            if (item.Model!.ImageLight!=0) counts+="\nEnvironment light available under Lighting → Sun & sky.";
            if (result.Meshes==0 && (result.Cameras!=0 || result.Lights!=0))
                counts+="\nPreview markers show component positions and directions.";
            facts.Text=counts+"\n"+facts.Text;
            RenderPreview();
        }
        catch (OperationCanceledException) when (request.IsCancellationRequested) {}
        catch (Exception e) when (!request.IsCancellationRequested)
        {
            Unavailable(e);
        }
        catch (Exception) when (request.IsCancellationRequested) {}
        finally {if (loading==request) loading=null;}
    }

    private async void RenderPreview()
    {
        if (closed || current.Model!=null && assembly==null || revision!=s.Tools.Status().Revision) return;
        int request=++sequence;
        active?.Cancel();
        using var next=new CancellationTokenSource();
        active=next;
        try
        {
            if (mesh==0 && material==0 && assembly==null)
            {
                display.IsVisible=false;
                status.Text=current.Shelf.ToString();
                status.Hint(status.Text);
                return;
            }
            display.IsVisible=true;
            await Task.Delay(20,next.Token);
            var frame=await browser.Pictures.Render(mesh,material,432,yaw,pitch,next.Token,assembly:assembly);
            if (request!=sequence || closed) {frame.Dispose();return;}
            preview.Source=frame.Image;
            tile?.Dispose();
            tile=frame;
            unavailable.IsVisible=false;
            status.Foreground=Muted;
            status.Text=frame.Description+" · Drag to rotate";
            status.Hint(status.Text);
        }
        catch (OperationCanceledException) {}
        catch (Exception e) {if (request==sequence && !closed) Unavailable(e);}
        finally {if (active==next) active=null;}
    }
}
