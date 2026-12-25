using Cosmic.Studio.Motion;
using System.Text.Json.Serialization;

namespace Cosmic.Studio;

// Asset and gameplay indices are only positions in the current combined rig.
// Keep each referenced action once, in first-use order. The editor continues
// to use current project indices while controller code uses these local slots.
internal readonly record struct TimelineClip(int Index,AnimationClipReference Action);
internal sealed record TimelineBindings(int FirstNode,TimelineClip[] Clips);

internal sealed partial record Take
{
    [JsonIgnore(Condition=JsonIgnoreCondition.WhenWritingNull)]
    public TimelineBindings? Bindings { get; init; }

    private IEnumerable<int> UsedClips()
    {
        HashSet<int> seen=[];
        foreach (var key in States)
            if (key.Clip>=0 && seen.Add(key.Clip)) yield return key.Clip;
    }

    // Capture on explicit edits, never by guessing after the library changed.
    internal Take WithBindings(CharacterInfo? rig)
    {
        if (!Skinned || SourceMesh==0) return Bindings==null ? this : this with {Bindings=null};
        var source=Source(rig)!;
        var clips=UsedClips().Select(i=>new TimelineClip(i,rig!.ClipReference(i))).ToArray();
        if (clips.Any(clip=>clip.Action.SourceMesh!=SourceMesh))
            throw new InvalidDataException("A clip belongs to a different animated model.");
        var bound=this;
        if (Pose is {} pose && pose.Skeleton!=source.SkeletonDigest)
        {
            if (rig?.Identities is not {} directory || pose.Skeleton!=Convert.ToHexString(directory.Skeleton))
                throw new InvalidDataException("This take has joint keys for a different skeleton.");
            bound=this with {Pose=pose with {Skeleton=source.SkeletonDigest}};
        }
        if (Bindings is {Clips:not null} prior && prior.FirstNode==source.FirstNode && clips.SequenceEqual(prior.Clips))
            return bound;
        return bound with {Bindings=new(source.FirstNode,clips)};
    }

    // Resolve only within the chosen mesh. The binding is immutable evidence
    // of what was published. Only indices change, even if a named action's
    // keyframes were edited in its original file.
    internal Take ResolveBindings(CharacterInfo? rig)
    {
        if (Bindings is not {} saved) return this;
        if (SourceMesh==0 || States is not {Length:>0 and <=1024} ||
            saved.FirstNode<0 || saved.Clips is not {Length:<=1024} ||
            !saved.Clips.Select(row=>row.Index).SequenceEqual(UsedClips()))
            throw new InvalidDataException("Invalid timeline source bindings.");
        var source=Source(rig)!;
        if (rig==null || source.ReferenceAsset!=SourceMesh)
            throw new InvalidDataException("This take no longer targets its original model.");
        var indices=new Dictionary<int,int>(saved.Clips.Length);
        HashSet<int> seen=[];
        bool changed=source.FirstNode!=saved.FirstNode;
        foreach (var clip in saved.Clips)
        {
            if (clip.Index>=AnimationTime.Limit || clip.Action.SourceMesh!=SourceMesh)
                throw new InvalidDataException("An action belongs to a different animated model.");
            int current=rig.ResolveClip(clip.Action);
            if (!source.ContainsClip(current) || !seen.Add(current))
                throw new InvalidDataException("Two distinct timeline actions resolved to the same clip.");
            changed|=current!=clip.Index;
            indices.Add(clip.Index,current);
        }
        if (!changed) return this;
        BoneChannel Move(BoneChannel channel)
        {
            if (channel==null || channel.Node<saved.FirstNode || channel.Node-saved.FirstNode>=source.Nodes)
                throw new InvalidDataException("A bound joint is outside its original model.");
            return channel with {Node=source.FirstNode+(channel.Node-saved.FirstNode)};
        }
        return this with
        {
            States=States.Select(key=>key.Clip<0 ? key : key with {Clip=indices[key.Clip]}).ToArray(),
            Pose=Pose is {} pose ? pose with {Channels=pose.Channels.Select(Move).ToArray()} : null,
            Bindings=new(source.FirstNode,saved.Clips.Select(row=>row with {Index=indices[row.Index]}).ToArray())
        };
    }

    internal ClipKey[] ControllerStates()
    {
        if (Bindings is not {} saved) return States;
        var slots=saved.Clips.Select((row,slot)=>(row.Index,slot)).ToDictionary(x=>x.Index,x=>x.slot);
        return States.Select(key=>key.Clip<0 ? key : key with {Clip=slots[key.Clip]}).ToArray();
    }
}
