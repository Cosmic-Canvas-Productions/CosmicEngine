namespace Cosmic.Studio;

// Transient editor visibility. No visibility script, physics or save data
// is changed. Game always shows the authored scene and runtime state.
internal sealed partial class Session
{
    private readonly HashSet<ulong> hiddenRoots=[];
    private readonly HashSet<ulong> hiddenObjects=[];
    private Outline? visibilityTree;
    private ulong visibilityStructure;
    private ulong[] masked=[];
    internal event Action? VisibilityChanged;
    internal bool Hidden(ulong id)=>!State.Playing && hiddenObjects.Contains(id);
    internal bool HiddenRoot(ulong id)=>hiddenRoots.Contains(id);
    internal bool HasHidden=>hiddenRoots.Count>0;
    internal ReadOnlySpan<ulong> Mask=>State.Playing ? [] : masked;

    internal void ToggleVisibility(params ulong[] ids)
    {
        if (State.Playing || ids.Length==0 || ids.Any(id=>!Tree.Objects.TryGetValue(id,out _)))
            throw new InvalidOperationException("Choose objects in Edit mode.");
        bool hide=ids.Any(id=>!hiddenRoots.Contains(id));
        foreach (var id in ids)
            if (hide) hiddenRoots.Add(id);
            else hiddenRoots.Remove(id);
        RebuildVisibility();
        VisibilityChanged?.Invoke();
    }
    internal void RevealAll()
    {
        hiddenRoots.Clear();
        RebuildVisibility();
        VisibilityChanged?.Invoke();
    }
    private void RebuildVisibility()
    {
        visibilityTree=Tree;
        visibilityStructure=Tree.Structure;
        hiddenObjects.Clear();
        if (hiddenRoots.Count==0) {masked=[];return;}
        var reject=new List<ulong>();
        int depth=int.MaxValue;
        for (int i=0;i<Tree.Objects.Count;++i)
        {
            var step=Tree.Order(i);
            var node=Tree.At(step.Slot);
            if (step.Depth<=depth) depth=hiddenRoots.Contains(node.Id) ? step.Depth : int.MaxValue;
            if (depth==int.MaxValue) continue;
            hiddenObjects.Add(node.Id);
            if (node.Mesh || node.Light) reject.Add(node.Id);
        }
        reject.Sort();
        masked=reject.ToArray();
    }
    private void CheckVisibility(bool replaced)
    {
        if (replaced) hiddenRoots.Clear();
        if (State.Playing || hiddenRoots.Count==0 && hiddenObjects.Count==0 && !replaced) return;
        if (!replaced && Tree==visibilityTree && Tree.Structure==visibilityStructure && Tree.Modified.IsEmpty) return;
        RebuildVisibility();
        VisibilityChanged?.Invoke();
    }
}
