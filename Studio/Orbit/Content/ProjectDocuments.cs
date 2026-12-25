using Cosmic.Tools;

namespace Cosmic.Studio;
internal sealed partial class ProjectPane
{
    private BrowserItem[] documents=[];
    private string? group;
    private readonly Dictionary<string,HashSet<string>> groups=new(StringComparer.OrdinalIgnoreCase);
    private string CollectionFile=>Path.Combine(s.Profile.Workspace,"Collections.json");
    private Task? scanning;
    private bool closed;
    internal Task Scan()
    {
        if (s.Game==null || closed) return Task.CompletedTask;
        if (scanning?.IsCompleted==false) return scanning;
        return scanning=ReadDocuments(s.Game);
    }
    private async Task ReadDocuments(GameWorkspace game)
    {
        var list=await Task.Run(()=>ProjectHealth.Inputs(game.Root,s.Token),s.Token);
        if (closed || game!=s.Game) return;
        documents=list.Select(f=>new BrowserItem("Document/"+f.Path,Shelf.Files,
            Path.GetFileName(f.Path),f.Path,Path.GetExtension(f.Path).ToLowerInvariant() switch
            {
                ".cs"=>"script",".cui"=>"grid",".cosmicprefab"=>"layers",".glb" or ".gltf" or ".fbx" or ".obj"=>"cube",_=>"file"
            })).ToArray();
        ReloadIndex();
    }
    private void ReadCollections()
    {
        var saved=StudioProfile.Read<Dictionary<string,string[]>>(CollectionFile);
        if (saved==null || saved.Count>128) return;
        foreach (var (name,items) in saved)
        {
            if (string.IsNullOrWhiteSpace(name) || name.Length>80 || name.Any(char.IsControl) ||
                items is not {Length:<=4096} || items.Any(x=>x==null || x.Length>2048)) continue;
            groups.TryAdd(name,new(items,StringComparer.Ordinal));
        }
    }

    internal void Collect(string label,BrowserItem item,bool remove=false)
    {
        CurrentItem(item);
        label=label.Trim();
        if (label.Length is <1 or >80 || label.Any(char.IsControl)) throw new ArgumentException("Choose a collection name of 1–80 characters.");
        var copy=groups.ToDictionary(p=>p.Key,p=>new HashSet<string>(p.Value),StringComparer.OrdinalIgnoreCase);
        if (!copy.TryGetValue(label,out var members)) copy[label]=members=[];
        if (remove) members.Remove(item.Key);
        else members.Add(item.Key);
        if (members.Count==0) copy.Remove(label);
        if (copy.Count>128 || members.Count>4096) throw new InvalidOperationException("Keep up to 128 collections and 4,096 references in each.");
        StudioProfile.Store(CollectionFile,copy.ToDictionary(p=>p.Key,p=>p.Value.Order().ToArray()));
        groups.Clear();
        foreach (var pair in copy) groups[pair.Key]=pair.Value;
        if (group!=null && !groups.ContainsKey(group)) group=null;
        Header();Navigation();Filter();
    }

    private async Task AddCollection(BrowserItem item)
    {
        var name=await Prompt(Owner,"Add to local collection","Collection name",group ?? "Working set","Add");
        if (name!=null) Collect(name,item);
    }

    internal void Collection(string name)
    {
        if (!groups.TryGetValue(name,out var members)) throw new InvalidOperationException("Collection no longer exists.");
        Browse(Shelf.All);
        group=name;
        if (members.Any(x=>x.StartsWith("Document/",StringComparison.Ordinal))) _=s.TryAsync(Scan);
        Header();Navigation();Filter();
    }
    private async Task OpenDocument(BrowserItem item)
    {
        if (s.Game==null) return;
        var path=item.File;
        if (path.EndsWith(".cui",StringComparison.OrdinalIgnoreCase))
        {
            string name=Path.GetFileNameWithoutExtension(path);
            if (s.Game.ReadScreen(name).Layout.Relative!=path) throw new InvalidOperationException("Select an active layout in Assets/UI or a resolved feature.");
            host.Dock.Show("designer");
            await host.Designer.OpenReviewed(name);
        }
        else if (path.EndsWith(".cosmicprefab",StringComparison.Ordinal))
        {
            string name=Path.GetFileNameWithoutExtension(path);
            if (s.Game.PrefabSource(name,s.Token)!=path) throw new InvalidOperationException("Select an active prefab in Prefabs or a resolved feature.");
            host.Dock.Show("prefabs");
            await host.Prefabs.Load(name);
        }
        else if (path.EndsWith(".cs",StringComparison.OrdinalIgnoreCase) && !path.StartsWith("Packages/",StringComparison.Ordinal))
        {
            host.Dock.Show("scripts");
            await host.Scripts.Open(path);
        }
        else if (path.StartsWith("Packages/",StringComparison.Ordinal))
            host.Dock.Show("packages");
        else Details(item);
    }
}
