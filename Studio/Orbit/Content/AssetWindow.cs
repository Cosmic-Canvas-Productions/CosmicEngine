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
    private readonly Image preview=new(){Stretch=Stretch.Uniform};
    private readonly Grid display=new(){Background=Inset,ClipToBounds=true};
    private readonly ListBox links=new(){Background=PanelBg};
    private readonly string revision;
    private readonly List<Link> entries=[];
    private readonly StackPanel options=Row();
    private BrowserItem current;
    private bool closed;
    private ulong mesh,material;
    private int sequence;
    private float yaw=.57f,pitch=.34f;
    private Thumbnail? tile;
    private CancellationTokenSource? active;
    internal bool PreviewReady=>tile!=null;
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
            preview.Source=null;
            tile?.Dispose();
        };
    }

    private void Changed()
    {
        if (revision==s.Tools.Status().Revision) return;
        active?.Cancel();
        status.Text="Scene changed · reopen to update";
        status.Foreground=Warn;
        links.IsEnabled=options.IsEnabled=false;
    }
    private void Follow()
    {
        if (s.Tools.Status().Revision!=revision) throw new InvalidOperationException("Reopen the asset preview.");
        if (links.SelectedItem is not Link link) return;
        if (link.Object!=0) {s.Select(link.Object);Close();}
        else if (items.FirstOrDefault(x=>x.Key==link.Key) is { } next) Present(next);
    }
    private void Add(BrowserItem item,string role)=>entries.Add(new(item.Name,role+"   ·   "+item.File,item.Icon,item.Key));
    private void Present(BrowserItem item)
    {
        if (s.Tools.Status().Revision!=revision) {Changed();return;}
        current=item;
        Title=item.Name+"  ·  "+item.Shelf;
        entries.Clear();
        options.Children.Clear();
        options.Children.Add(Label(item.Name,15,Fore,true));
        var lines=new List<string>{item.File};
        if (item.Issue!=null) lines.Add(item.Issue);
        mesh=material=0;
        if (item.Asset is { } asset)
        {
            string kind=asset.Kind.ToString().ToLowerInvariant();
            if (asset.Kind==AssetKind.Mesh) mesh=asset.Id;
            if (asset.Kind==AssetKind.Material) material=asset.Id;
            if (s.Project.HasLibrary && asset.Kind!=AssetKind.Script)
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
                            lines.Add("Parallel-sided pane   ·   One sheet per window");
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
        }
        else if (item.Source is { } source)
        {
            if (item.Model is { } model) lines.Add($"{model.Objects} objects    ·    {model.Meshes} mesh instances    ·    {model.Materials} materials");
            lines.Add($"{source.Size:N0} B     ·     BLAKE3 {source.Digest}");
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
            if (mesh!=0) {material=0;lines.Add("Preview of the first mesh");}
        }
        links.ItemsSource=entries.ToArray();
        facts.Text=string.Join('\n',lines);
        RenderPreview();
    }

    private async void RenderPreview()
    {
        int request=++sequence;
        active?.Cancel();
        using var next=new CancellationTokenSource();
        active=next;
        try
        {
            if (mesh==0 && material==0)
            {
                display.IsVisible=false;
                status.Text=current.Shelf.ToString();
                return;
            }
            display.IsVisible=true;
            await Task.Delay(20,next.Token);
            var frame=await browser.Pictures.Render(mesh,material,432,yaw,pitch,next.Token);
            if (request!=sequence || closed) {frame.Dispose();return;}
            preview.Source=frame.Image;
            tile?.Dispose();
            tile=frame;
            status.Text="Drag to rotate   ·   Neutral studio lighting";
        }
        catch (OperationCanceledException) {}
        catch (Exception e) {status.Text=e.Message;status.Foreground=ErrorBrush;}
        finally {if (active==next) active=null;}
    }
}
