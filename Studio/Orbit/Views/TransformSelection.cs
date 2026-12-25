using System.Numerics;
using Cosmic.Tools;

namespace Cosmic.Studio;

// A gesture uses the last selected object as its pivot, but moves only
// selected roots. A selected descendant follows its ancestor exactly once.
internal sealed class TransformSelection
{
    private sealed record Root(SceneObject Item,Matrix4x4 InverseParent);
    internal readonly SceneObject Active;
    internal readonly Matrix4x4 Parent;
    internal readonly Revision Stamp;
    internal readonly string Revision;
    internal readonly ulong[] Objects;
    private readonly Root[] roots;

    internal TransformSelection(Session s,Tool tool)
    {
        if (s.State.Playing || s.Selection.Count==0 || s.State.Revision!=s.Project.State.Revision)
            throw new InvalidOperationException("Select objects in the current edit scene first.");
        Stamp=s.State.Revision;
        Revision=s.Tools.Status().Revision;
        Objects=s.Selection.ToArray();
        Active=s.Project.Find(Objects[^1]);
        Matrix4x4 ParentWorld(SceneObject item)=>item.Parent==0 ? Matrix4x4.Identity : s.Project.Find(item.Parent).World;
        Parent=ParentWorld(Active);
        var selected=Objects.ToHashSet();
        // Memoize paths through unselected parents for large sibling sets.
        var carried=new Dictionary<ulong,bool>();
        var path=new List<ulong>();
        List<Root> entries=[];
        foreach (ulong id in Objects)
        {
            path.Clear();
            ulong above=s.Tree.Objects[id].Parent;
            bool follows=false;
            while (above!=0)
            {
                if (selected.Contains(above)) {follows=true;break;}
                if (carried.TryGetValue(above,out follows)) break;
                path.Add(above);
                above=s.Tree.Objects[above].Parent;
            }
            foreach (var ancestor in path) carried[ancestor]=follows;
            if (follows) continue;
            var item=Active.Id==id ? Active : s.Project.Find(id);
            if (tool==Tool.Scale && item.Body!=null) throw new InvalidOperationException("A rigid root needs unit scale.");
            if (!Matrix4x4.Invert(ParentWorld(item),out var inverse)) throw new InvalidOperationException("Singular parent.");
            entries.Add(new(item,inverse));
        }
        roots=entries.ToArray();
    }

    internal bool Carries(Session s,ulong id)
    {
        var selected=Objects.ToHashSet();
        for (ulong current=id;current!=0;current=s.Tree.Objects[current].Parent)
            if (selected.Contains(current)) return true;
        return false;
    }

    internal DragPose[] Transform(Matrix4x4 delta,Tool tool)
    {
        var poses=new DragPose[roots.Length];
        for (int i=0;i<poses.Length;i++)
        {
            var root=roots[i];
            var local=root.Item.Local;
            if (delta!=Matrix4x4.Identity)
            {
                if (tool==Tool.Move) local.Translation+=Vector3.TransformNormal(delta.Translation,root.InverseParent);
                else local=root.Item.World*delta*root.InverseParent;
            }
            poses[i]=new(Stamp,root.Item.Id,local);
        }
        return poses;
    }
    internal Placement[] Changes(DragPose[] poses)
    {
        if (poses.Length!=roots.Length) throw new InvalidOperationException("Incomplete transform preview.");
        List<Placement> changes=[];
        for (int i=0;i<poses.Length;i++)
        {
            var item=roots[i].Item;
            if (poses[i].Expected!=Stamp || poses[i].Object!=item.Id) throw new InvalidOperationException("Stale transform preview.");
            if (poses[i].Local!=item.Local)
                changes.Add(new(item.Id.ToString(),item.Parent.ToString(),EditService.Matrix(poses[i].Local)));
        }
        return changes.ToArray();
    }
}
