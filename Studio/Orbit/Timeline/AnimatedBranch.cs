namespace Cosmic.Studio;

internal readonly record struct AnimationTarget(ulong Actor,ulong Mesh,CharacterSource Source);

internal sealed partial class Session
{
    // Use the unfiltered scene order, including collapsed groups. The first
    // animated target in each branch drives its descendants by default. A
    // collision fit can also sample a nested model's independent clips.
    internal AnimationTarget[] AnimatedBranch(ulong root,bool topLevelOnly=false)
    {
        if (Project.Character==null) return [];
        return Project.WithSceneHandle(owner=>
        {
            if (Project.State.Revision!=State.Revision || !Tree.Objects.TryGetValue(root,out var item))
                throw new InvalidOperationException("The selected branch changed. Select it again.");
            if (Project.Character is not {} rig) return Array.Empty<AnimationTarget>();
            var targets=new List<AnimationTarget>();
            int first=Tree.Rank(item.Slot);
            int depth=Tree.Order(first).Depth;
            int skipBelow=int.MaxValue;
            for (int i=first;i<Tree.Objects.Count;++i)
            {
                var visit=Tree.Order(i);
                if (i>first && visit.Depth<=depth) break;
                if (visit.Depth>skipBelow) continue;
                skipBelow=int.MaxValue;
                var row=Tree.At(visit.Slot);
                if (!row.Mesh && (!topLevelOnly || !row.TransformController)) continue;
                Native.Check(Native.cosmic_animation_target(owner,row.Id,out ulong mesh));
                if (!topLevelOnly && !rig.Animates(mesh)) continue;
                if (rig.SourceFor(mesh) is not {} source) continue;
                targets.Add(new(row.Id,mesh,source));
                if (!topLevelOnly) continue;
                if (i==first) break;
                skipBelow=visit.Depth;
            }
            return targets.ToArray();
        });
    }
}
