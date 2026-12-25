using Avalonia.Controls.Templates;
using Avalonia.Interactivity;
using Avalonia.VisualTree;
using Cosmic.Tools;

namespace Cosmic.Studio;

internal enum Shelf { All,Materials,Meshes,Models,Scripts,Sources,Favorites,Missing,Files,Sounds }
internal sealed record BrowserItem(string Key,Shelf Shelf,string Name,string File,string Icon,
    AssetInfo? Asset=null,ModelAsset? Model=null,SourceFile? Source=null,uint? Index=null,string? Issue=null);
internal sealed record AssetBand(int Row,int First,int Count,BrowserItem[] Items) : IRow;
internal sealed record BrowserPreferences(string[] Stars,bool Folders=false,bool Compact=false);

internal sealed partial class ProjectPane : IDisposable
{
    private readonly StudioWindow host;
    private readonly Session s;
    internal readonly Thumbnails Pictures;
    internal readonly AssetOperations Operations;
    internal readonly TextBox Search=Entry(hint:"Search assets…");
    internal readonly ListBox List=new(){Background=PanelBg,BorderThickness=new(0)};
    private readonly StackPanel trail=Row(),shortcuts=Row(),navigation=Column();
    private readonly ScrollViewer folders;
    private readonly Button directory,compact,import,inspect,favorite;
    private readonly TextBlock empty=Label("",13,Muted);
    private readonly HashSet<string> stars=[];
    private string Preferences=>Path.Combine(s.Profile.Workspace,"ProjectBrowser.json");
    private Shelf shelf=Shelf.Materials;
    private string? folder;
    private IReadOnlyList<AssetInfo>? assets;
    private SoundCatalog? sounds;
    private IReadOnlyList<ScriptType>? types;
    private SourceFile[] sources=[];
    private readonly Dictionary<uint,string> issues=[];
    private BrowserItem[] all=[],matches=[];
    private int columns;
    private bool details,showTree,narrow;
    private string? chosen;
    private int slotSize=>details ? 0 : 145;
    private event Action? Selection;
    private Window Owner=>TopLevel.GetTopLevel(Root) as Window ?? host;
    internal readonly Control Root;
    internal IReadOnlyList<BrowserItem> Matches=>matches;
    internal Shelf Category=>shelf;
    internal BrowserItem? Current=>chosen!=null ? all.FirstOrDefault(x=>x.Key==chosen) : null;

    internal ProjectPane(StudioWindow host)
    {
        this.host=host;
        s=host.Session;
        Pictures=new(s);
        Operations=new(s);
        try
        {
            ReadCollections();
            if (StudioProfile.Read<BrowserPreferences>(Preferences) is {Stars.Length:<=8192} settings)
            {
                stars.UnionWith(settings.Stars.Where(x=>!string.IsNullOrEmpty(x) && x.Length<=2048));
                showTree=settings.Folders;
                details=settings.Compact;
            }
        }
        catch (Exception e) {s.Report("Reverting local browser settings · "+e.Message,true);}
        List.ItemTemplate=new FuncDataTemplate<AssetBand>((band,_)=>band==null ? null : Band(band));
        List.SizeChanged+=(_,_)=>LayoutItems();
        List.AddHandler(InputElement.KeyDownEvent,KeyDown,RoutingStrategies.Tunnel);
        Search.TextChanged+=(_,_)=>Filter();
        Search.KeyDown+=(_,e)=>
        {
            if (e.Key==Key.Escape) {Search.Text="";e.Handled=true;}
            if (e.Key is Key.Return or Key.Down && matches.Length>0) {Focus(0);e.Handled=true;}
        };
        directory=IconButton("folder","Show or hide folders",()=>{showTree=!showTree;Remember();Header();});
        compact=IconButton("list","Switch between tiles and list",()=>{details=!details;Remember();Header();LayoutItems(true);});
        import=IconButton("import","Import models · glTF, GLB, FBX, OBJ or approved decoder…",()=>host.Invoke("importModel"));
        inspect=IconButton("inspect","Preview and dependencies",()=>s.Try(Details));
        favorite=IconButton("star","Favorite assets",()=>Browse(Shelf.Favorites));
        folders=Scroll(navigation);
        folders.Width=162;
        navigation.Margin=new(6,5);
        navigation.Spacing=1;
        Search.Width=177;
        var tools=Row(favorite,Search,compact,inspect,import);
        tools.Spacing=2;
        var path=Row(directory,trail,shortcuts);
        path.ClipToBounds=true;
        var top=Across("*,Auto",path,tools);
        top.Margin=new(5,2,7,3);
        empty.Margin=new(17,12);
        empty.VerticalAlignment=VerticalAlignment.Top;
        var body=Across("Auto,*",folders,new Grid{Children={List,empty}});
        var border=Surface(top,PanelBg);
        border.BorderBrush=Group;
        border.BorderThickness=new(0,0,0,1);
        Root=Down("37,*",border,body);
        ModelDropTarget();
        Root.SizeChanged+=(_,e)=>
        {
            double width=e.NewSize.Width;
            narrow=width<595;
            Search.Width=width<350 ? 85 : width<600 ? 130 : 177;
            shortcuts.IsVisible=width>850;
            favorite.IsVisible=width>=500;
            compact.IsVisible=width>=395;
            inspect.IsVisible=width>=340;
            folders.IsVisible=showTree && !narrow;
            trail.IsVisible=width>320;
        };
        s.Changed+=Refresh;
        Refresh();
    }

    private void Remember()=>s.Try(()=>StudioProfile.Store(Preferences,new BrowserPreferences(stars.Order().ToArray(),showTree,details)));
    internal void Favorite(BrowserItem item)
    {
        if (!stars.Remove(item.Key))
        {
            if (stars.Count==8192) throw new InvalidOperationException("The favorites list is full.");
            stars.Add(item.Key);
        }
        Remember();
        Filter();
    }

    private void Header()
    {
        folders.IsVisible=showTree && !narrow;
        directory.Background=showTree ? Active : Brushes.Transparent;
        compact.Background=details ? Active : Brushes.Transparent;
        favorite.Background=shelf==Shelf.Favorites ? Active : Brushes.Transparent;
        import.IsVisible=s.Game?.EditableLibrary==true;
        inspect.IsEnabled=Current!=null;
        trail.Children.Clear();
        shortcuts.Children.Clear();
        string title=group ?? (folder==null ? shelf.ToString() : folder.Split('/')[^1]);
        var label=Label(title,13,Fore,true);
        label.MaxWidth=124;
        var button=ActionButton(Row(label,Icon("down",12)),()=>{},folder ?? "Browse assets",true);
        button.Click+=(_,_)=>Menu(button);
        trail.Children.AddRange([ActionButton("Assets",()=>Browse(Shelf.All),flat:true),Label("/",13,Dim),button]);
        foreach (var group in new[]{Shelf.Materials,Shelf.Meshes,Shelf.Models,Shelf.Scripts,Shelf.Sounds})
        {
            if (group==shelf && folder==null || group==Shelf.Models && !s.Project.HasLibrary ||
                group==Shelf.Sounds && sounds==null) continue;
            shortcuts.Children.Add(ActionButton(group.ToString(),()=>Browse(group),flat:true));
        }
    }

    private void Menu(Button anchor)
    {
        var menu=new ContextMenu();
        foreach (var group in Enum.GetValues<Shelf>())
        {
            if (group==Shelf.Files && s.Game==null) continue;
            var item=new MenuItem{Header=group.ToString()};
            item.Click+=(_,_)=>Browse(group);
            menu.Items.Add(item);
        }
        if (groups.Count>0) menu.Items.Add(new Separator());
        foreach (var name in groups.Keys.Order())
        {
            var item=new MenuItem{Header=name};
            item.Click+=(_,_)=>Collection(name);
            menu.Items.Add(item);
        }
        menu.Open(anchor);
    }

    private void Navigation()
    {
        navigation.Children.Clear();
        void Item(string title,string icon,Action select,bool active=false)
        {
            var text=Label(title,12,active ? Fore : Muted,active);
            text.MaxWidth=111;
            var button=ActionButton(Row(Icon(icon,14,Muted),text),select,title,true);
            button.HorizontalAlignment=HorizontalAlignment.Stretch;
            button.HorizontalContentAlignment=HorizontalAlignment.Left;
            if (active) button.Background=Active;
            navigation.Children.Add(button);
        }
        Item("All assets","layers",()=>Browse(Shelf.All),shelf==Shelf.All && folder==null && group==null);
        if (s.Game!=null) Item("Project files","folder",()=>Browse(Shelf.Files),shelf==Shelf.Files && folder==null);
        Item("Favorites","star",()=>Browse(Shelf.Favorites),shelf==Shelf.Favorites);
        foreach (string key in groups.Keys.Order()) Item(key,"layers",()=>Collection(key),group==key);
        if (issues.Count>0) Item($"Missing ({issues.Count})","alert",()=>Browse(Shelf.Missing),shelf==Shelf.Missing);
        var section=shelf==Shelf.Files ? Shelf.Files : Shelf.All;
        var paths=section==Shelf.Files ? documents.Select(x=>x.File) : sources.Select(x=>x.Path);
        if (sources.Length>0) Item("Sources","folder",()=>Browse(Shelf.Sources),shelf==Shelf.Sources);
        var names=new SortedSet<string>(StringComparer.OrdinalIgnoreCase);
        foreach (var path in paths)
            for (int i=path.IndexOf('/');i>0;i=path.IndexOf('/',i+1)) names.Add(path[..i]);
        foreach (var name in names.Take(70))
        {
            string k=name;
            int depth=name.Count(c=>c=='/');
            Item(new string(' ',Math.Min(6,depth*2))+name.Split('/')[^1],"folder",()=>Browse(section,k),folder==k);
        }
        if (names.Count>70) Item("Find folder…","search",()=>new Picker<string>("Choose a folder",()=>
            names.Select(n=>new Choice<string>(n,"",n,"folder")),n=>Browse(section,n)).Show(Owner));
    }

    internal void Browse(Shelf category,string? directory=null)
    {
        shelf=category;
        group=null;
        if (directory==null && (category==Shelf.Files || category==Shelf.Favorites && stars.Any(x=>x.StartsWith("Document/"))))
            _=s.TryAsync(Scan);
        folder=directory;
        chosen=null;
        Search.Text="";
        Header();
        Navigation();
        Filter();
    }

    private void Refresh()
    {
        import.IsEnabled=Operations.Editable;
        if (assets==s.Assets && ReferenceEquals(types,s.Project.ScriptTypes) && ReferenceEquals(sounds,s.Project.Sounds)) return;
        lock (s.Tools.Commands)
        {
            assets=s.Assets;
            types=s.Project.ScriptTypes;
            sounds=s.Project.Sounds;
            Pictures.Refresh();
            issues.Clear();
            ReloadIndex();
        }
    }
    private void ReloadIndex()
    {
        var index=new List<BrowserItem>();
        var library=s.Project.HasLibrary ? s.Project.Library : null;
        sources=library==null ? [] : Enumerable.Range(0,(int)library.Files).Select(i=>s.Project.SourceAt((uint)i)).ToArray();
        foreach (var asset in s.Assets)
        {
            if (asset.Kind is not (AssetKind.Material or AssetKind.Mesh)) continue;
            bool material=asset.Kind==AssetKind.Material;
            var source=library==null ? null : sources[s.Project.Origin(asset.Kind,asset.Id,limit:1).Files[0]];
            index.Add(new(asset.Kind+"/"+asset.Id,material ? Shelf.Materials : Shelf.Meshes,asset.Name,
                source?.Path ?? asset.Source,material ? "material" : "cube",asset,Source:source,
                Issue:source!=null ? issues.GetValueOrDefault(source.Index) : null));
        }
        if (library!=null)
        {
            for (uint i=0;i<library.Models;i++)
            {
                var model=s.Project.ModelAt(i);
                var source=sources[model.File];
                index.Add(new("Model/"+model.Id.ToString("N"),Shelf.Models,model.Name,source.Path,"layers",
                    Model:model,Source:source,Index:i,Issue:issues.GetValueOrDefault(model.File)));
            }
        }
        if (sounds!=null)
        {
            const string file="Assets/Audio/Game.caudio";
            foreach (var clip in sounds.Clips)
                index.Add(new("Sound/"+clip.Id,Shelf.Sounds,clip.Name,file,"audio",
                    new AssetInfo(AssetKind.Sound,clip.Id,clip.Name,file,0)));
        }
        foreach (var type in s.Project.ScriptTypes)
            index.Add(new("Script/"+type.Id,Shelf.Scripts,type.Name.Split('.').Last(),type.Name,"script",
                new AssetInfo(AssetKind.Script,type.Id,type.Name.Split('.').Last(),type.Name,0)));
        foreach (var source in sources)
            index.Add(new("File/"+source.Path,Shelf.Sources,Path.GetFileName(source.Path),source.Path,"file",
                Source:source,Issue:issues.GetValueOrDefault(source.Index)));
        index.AddRange(documents);
        all=index.ToArray();
        if (Current==null) chosen=null;
        Header();
        Navigation();
        Filter();
    }
    private void Filter()
    {
        var query=Search.Text?.Trim() ?? "";
        bool direct=query.StartsWith('#');
        var category=shelf;
        if (query.StartsWith("t:",StringComparison.OrdinalIgnoreCase))
        {
            var words=query.Split(' ',2,StringSplitOptions.RemoveEmptyEntries);
            category=words[0].ToLowerInvariant() switch
            {
                "t:material"=>Shelf.Materials,"t:mesh"=>Shelf.Meshes,"t:model"=>Shelf.Models,"t:script"=>Shelf.Scripts,
                "t:sound"=>Shelf.Sounds,"t:file"=>Shelf.Sources,"t:input"=>Shelf.Files,_=>Shelf.All
            };
            query=words.Length==1 ? "" : words[1];
            direct=query.StartsWith('#');
        }
        bool Include(BrowserItem x)
        {
            if (folder!=null && !x.File.StartsWith(folder+"/",StringComparison.OrdinalIgnoreCase)) return false;
            if (group!=null && !groups[group].Contains(x.Key)) return false;
            if (!(category switch {Shelf.All=>group!=null || x.Shelf!=Shelf.Files,Shelf.Missing=>x.Issue!=null && x.Shelf==Shelf.Sources,
                Shelf.Favorites=>stars.Contains(x.Key),_=>category==x.Shelf})) return false;
            return direct ? x.Asset!=null && x.Asset.Id.ToString()==query[1..] :
                x.Name.Contains(query,StringComparison.OrdinalIgnoreCase) || x.File.Contains(query,StringComparison.OrdinalIgnoreCase);
        }
        matches=all.Where(Include).ToArray();
        if (chosen!=null && !matches.Any(x=>x.Key==chosen)) chosen=null;
        inspect.IsEnabled=chosen!=null;
        empty.Text=category==Shelf.Missing ? "No missing dependencies in the last scan." :
            category==Shelf.Favorites ? "Right-click an asset to add a favorite." : "No matching assets.";
        empty.IsVisible=matches.Length==0;
        LayoutItems(true);
    }
    private void LayoutItems(bool force=false)
    {
        int count=details ? 1 : Math.Clamp((int)(List.Bounds.Width-22)/slotSize,1,80);
        if (!force && columns==count) return;
        columns=count;
        int total=(matches.Length+columns-1)/columns;
        var snapshot=matches;
        List.ItemsSource=new IndexedItems<AssetBand>(total,i=>new(i,i*count,Math.Min(count,snapshot.Length-i*count),snapshot));
        if (List.Scroll!=null) List.Scroll.Offset=default;
    }
    private Control Band(AssetBand band)
    {
        if (details) return Tile(band.Items[band.First]);
        var row=Row();
        row.Spacing=0;
        for (int i=band.First;i<band.First+band.Count;i++) row.Children.Add(Tile(band.Items[i]));
        return row;
    }
    internal void FrameUser(ulong id)
    {
        s.Select(id);
        host.Dock.Show("scene");
        host.Scene.FrameSelected();
    }

    private Control Tile(BrowserItem item)
    {
        double size=details ? 29 : 91;
        var title=Label(item.Name,13.5,item.Issue==null ? Fore : Warn);
        title.TextAlignment=details ? TextAlignment.Left : TextAlignment.Center;
        var art=new Grid();
        var body=details ? Across("40,*,1.4*",art,title,Label(item.File,12,Dim)) : Down("92,24",art,title);
        var tile=Surface(body,Brushes.Transparent,2,5);
        string info=item.Name+"   ·   "+item.Shelf+(item.Asset!=null ? " #"+item.Asset.Id : "")+"\n"+item.File+
            (item.Issue!=null ? "\nSource · "+item.Issue : "");
        tile.Hint(info);
        if (item.Asset is {Kind:AssetKind.Mesh or AssetKind.Material} asset)
        {
            bool compact=details;
            var note=Label("",11,Muted);
            note.Background=Inset;
            note.HorizontalAlignment=HorizontalAlignment.Center;
            note.VerticalAlignment=VerticalAlignment.Bottom;
            note.IsHitTestVisible=false;
            art.Children.Add(Pictures.Tile(asset,size,(frame,error)=>
            {
                note.Foreground=error==null ? Muted : Warn;
                note.Text=error!=null ? compact ? "—" : "No preview" :
                    frame?.Reduced==true ? compact ? "↓" : $"CPU {frame.RasterSide} px" : "";
                note.IsVisible=note.Text.Length!=0;
                tile.Hint(info+"\n"+(error!=null ? "CPU preview unavailable · "+error+"\nAsset import is unchanged." :
                    frame?.Description ?? "Loading CPU preview…"));
            }));
            art.Children.Add(note);
        }
        else art.Children.Add(Icon(item.Icon,details ? 19 : 38,Muted));
        if (stars.Contains(item.Key) || item.Issue!=null)
        {
            var badge=Icon(item.Issue!=null ? "alert" : "star",13,item.Issue!=null ? Warn : Fore);
            badge.HorizontalAlignment=HorizontalAlignment.Right;
            badge.VerticalAlignment=VerticalAlignment.Top;
            art.Children.Add(badge);
        }
        tile.BorderThickness=new(1);
        tile.Margin=new(2);
        tile.Focusable=true;
        tile.Tag=item;
        if (!details) tile.Width=slotSize-4;
        void Sync()
        {
            bool active=item.Key==chosen;
            tile.Background=active ? Active : tile.IsPointerOver ? Group : Brushes.Transparent;
            tile.BorderBrush=active && tile.IsKeyboardFocusWithin ? Fore : Brushes.Transparent;
        }
        tile.AttachedToVisualTree+=(_,_)=>{Selection+=Sync;Sync();};
        tile.DetachedFromVisualTree+=(_,_)=>Selection-=Sync;
        tile.GotFocus+=(_,_)=>{chosen=item.Key;inspect.IsEnabled=true;Selection?.Invoke();};
        tile.LostFocus+=(_,_)=>Sync();
        tile.PointerEntered+=(_,_)=>Sync();
        tile.PointerExited+=(_,_)=>Sync();
        void Select()=>tile.Focus();
        void Open()=>_=s.TryAsync(()=>Activate(item));
        void Bind(Reference reference)=>References.Source(tile,s,reference,Select,Open);
        if (item.Asset is { } a)
            Bind(new(a.Kind switch {AssetKind.Mesh=>RefKind.Mesh,AssetKind.Script=>RefKind.Script,
                AssetKind.Sound=>RefKind.Sound,_=>RefKind.Material},a.Id,item.Name));
        else if (item.Model is { } model) Bind(new(RefKind.Model,item.Index!.Value,item.Name,model.Id));
        else
        {
            tile.PointerPressed+=(_,e)=>{if (e.GetCurrentPoint(tile).Properties.IsLeftButtonPressed) Select();};
            tile.AddHandler(InputElement.DoubleTappedEvent,(_,e)=>{e.Handled=true;Open();},RoutingStrategies.Bubble,true);
        }
        tile.ContextRequested+=(_,e)=>{tile.Focus();s.Try(()=>Context(item,tile));e.Handled=true;};
        return tile;
    }

    private void Focus(int index)
    {
        if (index<0 || index>=matches.Length) return;
        List.ScrollIntoView(index/columns);
        List.UpdateLayout();
        var container=List.ContainerFromIndex(index/columns);
        container?.GetVisualDescendants().OfType<Border>().FirstOrDefault(b=>ReferenceEquals(b.Tag,matches[index]))?.Focus();
    }
    private void KeyDown(object? sender,KeyEventArgs e)
    {
        if (matches.Length==0) return;
        int index=Array.FindIndex(matches,x=>x.Key==chosen);
        int delta=e.Key switch {Key.Left=>-1,Key.Right=>1,Key.Up=>-columns,Key.Down=>columns,_=>0};
        if (delta!=0)
        {
            Focus(index<0 ? 0 : Math.Clamp(index+delta,0,matches.Length-1));
            e.Handled=true;
        }
        if (index>=0 && e.Key==Key.Return) {e.Handled=true;_=s.TryAsync(()=>Activate(matches[index]));}
        if (index>=0 && e.Key==Key.Space) {e.Handled=true;s.Try(Details);}
    }
    internal void Use(AssetInfo asset)
    {
        if (asset.Kind==AssetKind.Sound)
        {
            Details(all.Single(x=>x.Asset is { Kind:AssetKind.Sound } sound && sound.Id==asset.Id));
            return;
        }
        if (asset.Kind==AssetKind.Mesh) s.AddMesh(asset,System.Numerics.Matrix4x4.Identity,s.Tools.Status().Revision);
        else
        {
            var id=s.Selection.LastOrDefault();
            if (id==0) throw new InvalidOperationException("Select an object first.");
            string revision=s.Tools.Status().Revision;
            if (asset.Kind==AssetKind.Script) s.Edits.Component(revision,id,asset.Id.ToString());
            else s.Edits.Assign(new(id,revision,RefKind.Material),new(RefKind.Material,asset.Id,asset.Name));
        }
    }
    public void Dispose(){closed=true;s.Changed-=Refresh;Pictures.Dispose();}
}
