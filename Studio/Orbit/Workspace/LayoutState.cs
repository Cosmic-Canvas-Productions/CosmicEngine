using System.Numerics;
using System.Text.Json;

namespace Cosmic.Studio;

internal sealed record ViewState(float[]? Camera=null,Tool Mode=Tool.Move,bool Snap=false,ViewOptions? Settings=null,
                                 float[]? Bookmark=null,bool BookmarkFlat=false)
{
    internal static float[]? Pack(Pose? pose)=>pose is { } p ?
        [p.Eye.X,p.Eye.Y,p.Eye.Z,p.Target.X,p.Target.Y,p.Target.Z,p.Up.X,p.Up.Y,p.Up.Z,p.Fov] : null;
    internal Pose? Unpack()
    {
        if (!Enum.IsDefined(Mode)) throw new InvalidDataException("Unknown Scene tool.");
        Settings?.Check();
        if (Bookmark!=null) _=new ViewState(Bookmark).Unpack();
        if (Settings is {Parallel:true} && Camera==null) throw new InvalidDataException("Missing orthographic pose.");
        if (Camera==null) return null;
        if (Camera.Length!=10 || Camera.Any(x=>!float.IsFinite(x) || Math.Abs(x)>1e8f))
            throw new InvalidDataException("Invalid stored viewpoint.");
        var pose=new Pose(new Vector3(Camera.AsSpan(0,3)),new Vector3(Camera.AsSpan(3,3)),
            new Vector3(Camera.AsSpan(6,3)),Camera[9]);
        if (Vector3.Cross(pose.Target-pose.Eye,pose.Up).LengthSquared()<1e-10f || pose.Fov<.01f || pose.Fov>=MathF.PI)
            throw new InvalidDataException("Degenerate stored viewpoint.");
        return pose;
    }
}

internal sealed record PanelState(string? Provider=null,ulong[]? Lock=null,ViewState? View=null);
internal sealed record SavedLayout(Layout Dock,Dictionary<string,PanelState> Panels,bool Locked=false)
{
    internal static SavedLayout Default=>new(new(),new());
    internal IEnumerable<string> Ids()=>Dock.Root.Leaves().Concat(Dock.Floating.SelectMany(g=>g.Root.Leaves())).SelectMany(n=>n.Tabs);
    internal SavedLayout Copy()=>StudioProfile.Copy(this);

    // Presets carry arrangement and provider identity. Local selections,
    // viewpoints, active tabs and display pixels belong to the working copy.
    internal SavedLayout Portable()
    {
        var result=Copy() with {Locked=false};
        foreach (var group in result.Dock.Floating)
        {
            group.X=group.Y=null;
            group.HomeX=group.HomeY=null;
            group.HomeDisplay=null;
            group.Width=860;group.Height=580;
            group.Display=null;
        }
        foreach (var leaf in result.Dock.Root.Leaves().Concat(result.Dock.Floating.SelectMany(g=>g.Root.Leaves())))
            leaf.Selected=leaf.Tabs.FirstOrDefault();
        foreach (var pair in result.Panels.ToArray())
        {
            if (pair.Value.Provider==null) result.Panels.Remove(pair.Key);
            else result.Panels[pair.Key]=new(pair.Value.Provider);
        }
        return result;
    }
    internal string Shape()=>JsonSerializer.Serialize(Portable(),StudioProfile.Json);

    internal static bool ValidId(string? id)=>id is {Length:>0 and <=280} &&
        id.All(c=>char.IsAsciiLetterOrDigit(c) || c is '.' or '_' or '-');
    internal static string RequireName(string? name)
    {
        if (string.IsNullOrWhiteSpace(name) || name.Length>48 || name.Trim()!=name ||
            name.Any(c=>char.IsControl(c) || c is '/' or '\\' or ':' or '*' or '?' or '<' or '>' or '"' or '|'))
            throw new InvalidDataException("Choose a short name without paths or special characters.");
        return name;
    }
    internal void Validate()
    {
        if (Dock?.Root==null || Dock.Floating is not {Count:<=12} || Panels is not {Count:<=64})
            throw new InvalidDataException("Missing or oversized workspace.");
        HashSet<string> ids=new(StringComparer.OrdinalIgnoreCase);
        int nodes=0;
        void Visit(DockNode node,int depth,bool empty)
        {
            if (++nodes>127 || depth>14 || node.Tabs is not {Count:<=64} ||
                !double.IsFinite(node.Ratio) || node.Ratio is <.05 or >.95)
                throw new InvalidDataException("Invalid workspace split.");
            if (node.First!=null || node.Second!=null)
            {
                if (node.First==null || node.Second==null || node.Selected!=null || node.Tabs.Count!=0)
                    throw new InvalidDataException("A split needs exactly two children.");
                Visit(node.First,depth+1,false);
                Visit(node.Second,depth+1,false);
                return;
            }
            if (node.Tabs.Count==0 ? !empty || node.Selected!=null : node.Selected==null || !node.Tabs.Contains(node.Selected))
                throw new InvalidDataException("The selected tab is missing.");
            foreach (var id in node.Tabs)
                if (!ValidId(id) || !ids.Add(id) || ids.Count>64)
                    throw new InvalidDataException("Invalid or repeated panel ID.");
        }
        Visit(Dock.Root,0,true);
        foreach (var group in Dock.Floating)
        {
            if (group?.Root==null || !double.IsFinite(group.Width) || !double.IsFinite(group.Height) ||
                group.Width is <200 or >32768 || group.Height is <100 or >32768 || group.Display?.Length>256)
                throw new InvalidDataException("Invalid window bounds.");
            Visit(group.Root,0,false);
        }
        if (ids.Count(id=>id.StartsWith("scene.") || id.StartsWith("game."))>6 ||
            ids.Count(id=>id.StartsWith("inspector."))>12) throw new InvalidDataException("Too many additional views.");
        foreach (var (id,state) in Panels)
        {
            if (!ids.Contains(id) || state==null || state.Lock is {Length:0 or >4096} || state.Lock?.Contains(0ul)==true ||
                state.Provider is { } name && (name.Length>320 || name.Length==0 ||
                    !name.All(c=>char.IsAsciiLetterOrDigit(c) || c is '.' or '_' or '-' or '/')))
                throw new InvalidDataException("Unknown panel setting.");
            _=state.View?.Unpack();
        }
    }
}

internal sealed record WorkingSet(int Version,string Active,Dictionary<string,SavedLayout> Copies);
internal sealed record LayoutFile(int Version,string Name,SavedLayout Preset);
internal sealed partial class StudioProfile
{
    internal static T Copy<T>(T value)=>JsonSerializer.Deserialize<T>(JsonSerializer.SerializeToUtf8Bytes(value,Json),Json)!;
    internal static T Recover<T>(string file,Func<T> fallback,Action<T> validate,Action<string> warn,out bool damaged) where T:class
    {
        damaged=false;
        foreach (string path in new[]{file,file+".previous"})
        {
            try
            {
                if (!File.Exists(path)) continue;
                var state=Read<T>(path) ?? throw new InvalidDataException("Empty preferences.");
                validate(state);
                if (path!=file) warn("Recovered last known preferences · "+Path.GetFileName(file));
                return state;
            }
            catch (Exception e) when (e is IOException or UnauthorizedAccessException or JsonException or InvalidDataException or ArgumentException)
            {
                damaged=true;
                warn("Preferences need repair · "+Path.GetFileName(path)+" · "+e.Message);
            }
        }
        return fallback();
    }
}

internal sealed partial class WorldView
{
    internal event Action? SettingsChanged;
    internal ViewState Snapshot()=>new(ViewState.Pack(Orbit),Mode,Snap,Settings,ViewState.Pack(bookmark),bookmarkFlat);
    internal void Restore(ViewState state)
    {
        var restored=state.Unpack();
        Mode=state.Mode;
        Snap=state.Snap;
        Settings=state.Settings ?? new();
        Settings.Check(Game);
        UpdateCadence();
        statBox.IsVisible=Settings.Statistics;
        bookmark=new ViewState(state.Bookmark).Unpack();
        bookmarkFlat=state.BookmarkFlat;
        SetCamera(Game ? null : restored);
        Toolbar();
    }
    internal void ChooseTool(Tool tool)
    {
        Mode=tool;
        Toolbar();
        overlay.InvalidateVisual();
        SettingsChanged?.Invoke();
    }
    internal void ToggleSnap()
    {
        Snap=!Snap;
        Toolbar();
        SettingsChanged?.Invoke();
    }
}
