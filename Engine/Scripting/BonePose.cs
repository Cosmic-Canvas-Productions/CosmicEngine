using System.Numerics;
using System.Runtime.InteropServices;

namespace Cosmic;

/// <summary>One rig node. A root has parent -1. Matrix-only nodes are read-only.</summary>
public sealed record CharacterBone(int Index,string Name,int Parent,bool IsJoint,bool MatrixOnly);

/// <summary>Translation, unit quaternion and finite scale in the parent coordinate system.
/// A scale component can be zero, for example when a joint collapses or changes sign.</summary>
[StructLayout(LayoutKind.Sequential)]
public readonly record struct BoneLocal(Vector3 Translation,Quaternion Rotation,Vector3 Scale)
{
    internal bool Valid()
    {
        static bool Finite(Vector3 v)=>float.IsFinite(v.X) && float.IsFinite(v.Y) && float.IsFinite(v.Z);
        return Finite(Translation) && Finite(Scale) &&
               MathF.Abs(Rotation.LengthSquared()-1)<0.000099f;
    }

    internal void Write(StateWriter writer)
    {
        writer.Write(Translation);
        writer.Write(Rotation);
        writer.Write(Scale);
    }

    internal static BoneLocal Read(ref StateReader reader)
    {
        var item=new BoneLocal(reader.ReadVector3(),reader.ReadQuaternion(),reader.ReadVector3());
        if (!item.Valid()) throw new InvalidDataException("Invalid saved bone transform");
        return item;
    }
}

/// <summary>Local and character-space transforms, without inverse bind or actor placement.</summary>
public readonly record struct BonePose(Matrix4x4 Local,Matrix4x4 Model,BoneLocal? Components)
{
    /// <summary>Transform of a socket offset for an object parented to the actor.</summary>
    public Matrix4x4 Socket(Matrix4x4 offset)=>offset*Model;
}

[StructLayout(LayoutKind.Sequential)]
internal readonly record struct BoneEdit(int Index,BoneLocal Value);

internal static unsafe partial class Native
{
    [StructLayout(LayoutKind.Sequential)]
    internal struct BoneData
    {
        public nint Name;
        public int Parent;
        public uint Flags;
    }

    [StructLayout(LayoutKind.Sequential)]
    internal readonly record struct FrozenMorphPose(nint Locals,nint Weights,uint Nodes,uint Count);

    [LibraryImport(Library)]
    internal static partial int cosmic_character_parameters(RuntimeHandle owner,int* offsets,uint count,out uint total);
    [LibraryImport(Library)]
    internal static partial int cosmic_character_morphs(RuntimeHandle owner,int* offsets,uint count,out uint total);
    [LibraryImport(Library)]
    internal static partial int cosmic_character_morph_order(RuntimeHandle owner,int* indices,uint count);
    [LibraryImport(Library)]
    internal static partial int cosmic_character_sample_v2(RuntimeHandle owner,in CharacterFrame frame,int index,
        BoneLocal* value,Matrix4x4* local,Matrix4x4* model,BoneLocal* capture,uint count,float* weights,uint weightCount);
    [LibraryImport(Library)]
    internal static partial int cosmic_character_bones(RuntimeHandle owner,BoneData* nodes,uint count,byte* digest,uint size);
    [LibraryImport(Library)]
    internal static partial int cosmic_character_sample(RuntimeHandle owner,in CharacterFrame frame,int index,
        BoneLocal* value,Matrix4x4* local,Matrix4x4* model,BoneLocal* capture,uint count);
}

// Pinned arrays are owned by one controller and reused until disposal.
// Once reserved, editing a bone or retargeting a running fade allocates
// nothing. Ordinary playback needs no pinned arrays.
internal unsafe struct AnimationLayers
{
    private BoneLocal[]? frozen;
    private float[]? frozenWeights;
    private Native.FrozenMorphPose[]? morphPose;
    // A chain of interrupted transitions may retain contributions from
    // several sources. A rest-only model never owns checkpoint state.
    private bool[]? captured;
    private BoneEdit[]? edits;
    internal int Count { get; private set; }
    internal readonly int Nodes=>frozen?.Length ?? 0;
    internal readonly bool HasMorphs=>morphPose!=null;
    internal readonly nint Frozen
    {
        get
        {
            if (morphPose!=null)
                fixed (Native.FrozenMorphPose* pose=morphPose) return (nint)pose;
            fixed (BoneLocal* p=frozen) return (nint)p;
        }
    }

    private readonly void KeepAlive()
    {
        // Raw pointers stored in CharacterFrame do not keep pinned arrays rooted.
        GC.KeepAlive(edits);
        GC.KeepAlive(frozen);
        GC.KeepAlive(frozenWeights);
        GC.KeepAlive(morphPose);
    }
    internal readonly nint Edits { get { fixed (BoneEdit* p=edits) return Count==0 ? 0 : (nint)p; } }

    internal void Reserve(ClipDirectory rig,int capacity,bool interrupt)
    {
        if ((uint)capacity>(uint)rig.Bones.Count) throw new ArgumentOutOfRangeException(nameof(capacity));
        if ((edits?.Length ?? 0)<capacity)
        {
            var next=GC.AllocateArray<BoneEdit>(capacity,pinned:true);
            edits.AsSpan(0,Count).CopyTo(next);
            edits=next;
        }
        if (interrupt)
        {
            frozen??=GC.AllocateArray<BoneLocal>(rig.Bones.Count,pinned:true);
            captured??=new bool[rig.Sources.Length];
            if (rig.PoseValueCount>0 && morphPose==null)
            {
                frozenWeights=GC.AllocateArray<float>(rig.PoseValueCount,pinned:true);
                morphPose=GC.AllocateArray<Native.FrozenMorphPose>(1,pinned:true);
                fixed (BoneLocal* locals=frozen)
                fixed (float* weights=frozenWeights)
                    morphPose[0]=new((nint)locals,(nint)weights,(uint)Nodes,(uint)rig.PoseValueCount);
            }
        }
    }

    internal void Edit(ClipDirectory rig,int node,BoneLocal? value)
    {
        if ((uint)node>=(uint)rig.Bones.Count) throw new ArgumentOutOfRangeException(nameof(node));
        if (rig.Bones[node].MatrixOnly) throw new InvalidOperationException("A static matrix node has no editable TRS");
        int slot=0;
        while (slot<Count && edits![slot].Index<node) ++slot;
        bool found=slot<Count && edits![slot].Index==node;
        if (!value.HasValue)
        {
            if (found)
            {
                --Count;
                edits.AsSpan(slot+1,Count-slot).CopyTo(edits.AsSpan(slot));
            }
            return;
        }
        if (!value.Value.Valid()) throw new ArgumentException("Expected finite translation and scale and a unit quaternion",nameof(value));
        if (!found)
        {
            if (Count==(edits?.Length ?? 0)) Reserve(rig,Math.Min(rig.Bones.Count,Math.Max(4,Count*2)),false);
            edits.AsSpan(slot,Count-slot).CopyTo(edits.AsSpan(slot+1));
            ++Count;
        }
        edits![slot]=new(node,value.Value);
    }

    internal void Reset()=>Count=0;

    internal void Freeze(ClipDirectory rig,AnimationSample sample)
    {
        Reserve(rig,0,true);
        // Final edits stay active over the new transition, so the captured
        // source must contain only the underlying animated components.
        CharacterFrame frame=new(new(0,0,sample),this,includeEdits:false);
        fixed (BoneLocal* dest=frozen)
        fixed (float* weights=frozenWeights)
            Native.Check(Native.cosmic_character_sample_v2(rig.Owner,in frame,0,null,null,null,dest,(uint)Nodes,
                weights,(uint)rig.PoseValueCount));
        KeepAlive();
        if (!sample.FrozenFrom) Array.Clear(captured!);
        if (!sample.From.IsRest) captured![rig.PoseIndex(rig.Actions[sample.From.Clip].SourceMesh)]=true;
        if (!sample.To.IsRest) captured![rig.PoseIndex(rig.Actions[sample.To.Clip].SourceMesh)]=true;
    }

    internal readonly BonePose ReadBone(ClipDirectory rig,AnimationSample sample,int node)
    {
        if ((uint)node>=(uint)rig.Bones.Count) throw new ArgumentOutOfRangeException(nameof(node));
        CharacterFrame frame=new(new(0,0,sample),this);
        BoneLocal value;
        Matrix4x4 local, model;
        Native.Check(Native.cosmic_character_sample(rig.Owner,in frame,node,&value,&local,&model,null,0));
        KeepAlive();
        return new(local,model,rig.Bones[node].MatrixOnly ? null : value);
    }

    internal readonly int ReadMorphWeights(ClipDirectory rig,AnimationSample sample,int node,Span<float> destination)
    {
        int count=rig.NodeWeights(node);
        if (count==0) return 0;
        if (destination.Length<count) throw new ArgumentException("Insufficient space for node weights",nameof(destination));
        CharacterFrame frame=new(new(0,0,sample),this);
        fixed (float* values=destination)
            Native.Check(Native.cosmic_character_sample_v2(rig.Owner,in frame,node,null,null,null,null,0,
                values,(uint)count));
        KeepAlive();
        return count;
    }

    internal readonly void WriteSources(StateWriter writer,ClipDirectory rig,bool outgoing)
    {
        int captures=outgoing ? captured.AsSpan().Count(true) : 0;
        if (outgoing && captures==0) throw new InvalidDataException("Missing outgoing animation sources.");
        writer.Write(Count);
        writer.Write(captures);
        int next=0;
        for (int i=0;next<Count || captures>0;++i)
        {
            var source=rig.Sources[i];
            int begin=next;
            while (next<Count && source.Range.ContainsNode(edits![next].Index)) ++next;
            bool snapshot=outgoing && captured![i];
            if (next==begin && !snapshot) continue;
            writer.Write(source.Mesh);
            writer.WriteBytes(source.Signature);
            writer.Write(next-begin);
            writer.Write(snapshot);
            for (int slot=begin;slot<next;++slot)
            {
                writer.Write(edits![slot].Index-source.Range.FirstNode);
                edits[slot].Value.Write(writer);
            }
            if (!snapshot) continue;
            --captures;
            foreach (var value in frozen.AsSpan(source.Range.FirstNode,source.Range.Nodes)) value.Write(writer);
            int offset=rig.WeightOffset(source.Range.FirstNode);
            int length=rig.WeightOffset(source.Range.FirstNode+source.Range.Nodes)-offset;
            int beginValues=rig.ParameterStart(source.Range.FirstNode);
            int endValues=rig.ParameterStart(source.Range.FirstNode+source.Range.Nodes);
            writer.Write(length+endValues-beginValues);
            for (int j=0;j<length;++j) writer.Write(frozenWeights![rig.WeightSlot(offset+j)]);
            for (int j=beginValues;j<endValues;++j) writer.Write(frozenWeights![j]);
        }
    }

    private static BoneLocal Captured(ref StateReader reader,ClipDirectory rig,int node)
    {
        var value=BoneLocal.Read(ref reader);
        // A static matrix can carry animated shape weights, but the
        // solver has no independent local TRS channels for that node.
        if (rig.Bones[node].MatrixOnly && value!=new BoneLocal(Vector3.Zero,Quaternion.Identity,Vector3.One))
            throw new InvalidDataException("Invalid captured transform on a matrix-only node");
        return value;
    }

    internal static AnimationLayers ReadSources(ref StateReader reader,ClipDirectory rig,AnimationSample sample)
    {
        int count=reader.ReadInt32(),captures=reader.ReadInt32();
        if ((uint)count>(uint)rig.Bones.Count || (uint)captures>(uint)rig.Sources.Length ||
            sample.FrozenFrom!=(captures>0) || 44L*count+(45L+40+4)*captures>reader.Remaining)
            throw new InvalidDataException("Invalid saved pose length");
        if (count==0 && captures==0) return default;
        AnimationLayers result=new();
        result.Reserve(rig,count,sample.FrozenFrom);
        if (sample.FrozenFrom) result.Freeze(rig,default);
        int last=-1;
        while (result.Count<count || captures>0)
        {
            int index=rig.PoseIndex(reader.ReadUInt64());
            var source=rig.Sources[index];
            if (index<=last || !reader.ReadBytes(source.Signature.Length).SequenceEqual(source.Signature))
                throw new InvalidDataException("Saved pose uses a different skeleton");
            last=index;
            int edits=reader.ReadInt32();
            bool snapshot=reader.ReadBoolean();
            if ((uint)edits>(uint)source.Range.Nodes || edits>count-result.Count ||
                (snapshot ? captures==0 : edits==0))
                throw new InvalidDataException("Invalid saved pose source");
            int first=source.Range.FirstNode,previous=-1;
            for (int i=0;i<edits;++i)
            {
                int node=reader.ReadInt32();
                if (node<=previous || node>=source.Range.Nodes || rig.Bones[first+node].MatrixOnly)
                    throw new InvalidDataException("Invalid saved bone index");
                result.edits![result.Count++]=new(first+node,BoneLocal.Read(ref reader));
                previous=node;
            }
            if (!snapshot) continue;
            --captures;
            result.captured![index]=true;
            for (int i=0;i<source.Range.Nodes;++i) result.frozen![first+i]=Captured(ref reader,rig,first+i);
            int offset=rig.WeightOffset(first),length=rig.WeightOffset(first+source.Range.Nodes)-offset;
            int beginValues=rig.ParameterStart(first),endValues=rig.ParameterStart(first+source.Range.Nodes);
            int expected=length+endValues-beginValues;
            if (reader.ReadInt32()!=expected || expected>reader.Remaining/sizeof(float))
                throw new InvalidDataException(beginValues==endValues ? "Invalid captured weight count" :
                    "Invalid captured animation value count");
            for (int i=0;i<length;++i)
            {
                float value=reader.ReadSingle();
                if (!float.IsFinite(value)) throw new InvalidDataException("Invalid captured weight");
                result.frozenWeights![rig.WeightSlot(offset+i)]=value;
            }
            for (int i=beginValues;i<endValues;++i)
            {
                float value=reader.ReadSingle();
                if (!float.IsFinite(value)) throw new InvalidDataException("Invalid captured animation parameter");
                result.frozenWeights![i]=value;
            }
        }
        result.ReadBone(rig,sample,0);
        return result;
    }

    internal readonly void Write(StateWriter writer,ClipDirectory rig,bool outgoing)
    {
        writer.WriteBytes(rig.Skeleton);
        writer.Write(Count);
        for (int i=0;i<Count;++i)
        {
            writer.Write(edits![i].Index);
            edits[i].Value.Write(writer);
        }
        if (outgoing)
            foreach (var value in frozen!) value.Write(writer);
    }

    internal static AnimationLayers Read(ref StateReader reader,ClipDirectory rig,AnimationSample sample)
    {
        int nodes=rig.LegacyPoseNodes(reader.ReadBytes(rig.Skeleton.Length),sample);
        int count=reader.ReadInt32();
        if ((uint)count>(uint)nodes || (!sample.FrozenFrom && count==0) ||
            44L*count+(sample.FrozenFrom ? 40L*nodes : 0)>reader.Remaining)
            throw new InvalidDataException("Invalid saved pose length");
        AnimationLayers result=new();
        result.Reserve(rig,count,sample.FrozenFrom);
        int previous=-1;
        for (int i=0;i<count;++i)
        {
            int node=reader.ReadInt32();
            if (node<=previous || node>=nodes || rig.Bones[node].MatrixOnly)
                throw new InvalidDataException("Invalid saved bone index");
            result.edits![i]=new(node,BoneLocal.Read(ref reader));
            previous=node;
        }
        result.Count=count;
        if (sample.FrozenFrom)
        {
            // Populate the common parent and all newly appended models
            // from the rest pose. Only the saved prefix has stored values.
            if (nodes<result.Nodes || rig.PoseValueCount!=0) result.Freeze(rig,default);
            for (int i=0;i<rig.Sources.Length && rig.Sources[i].Range.FirstNode<nodes;++i)
                result.captured![i]=true;
            for (int i=0;i<nodes;++i) result.frozen![i]=Captured(ref reader,rig,i);
        }
        result.ReadBone(rig,sample,0);
        return result;
    }

    internal readonly ulong Digest(ulong hash,bool outgoing,ClipDirectory? rig)
    {
        if (!outgoing && Count==0) return hash;
        static ulong Mix(ulong value,ReadOnlySpan<byte> bytes)
        {
            foreach (byte item in bytes) value=unchecked((value^item)*1099511628211ul);
            return value;
        }
        hash=unchecked((hash^(outgoing ? 0x504f534501ul : 0x504f534500ul)^(uint)Count)*1099511628211ul);
        if (outgoing)
        {
            hash=Mix(hash,MemoryMarshal.AsBytes(frozen.AsSpan()));
            // A compatible artist reorder must produce the same replay
            // digest as the corresponding checkpoint. Actor queries and
            // the renderer still consume the original authored layout.
            if (frozenWeights is {} weights)
            {
                var bytes=MemoryMarshal.AsBytes(weights.AsSpan());
                int count=rig!.WeightCount;
                for (int i=0;i<count;++i)
                    hash=Mix(hash,bytes.Slice(rig.WeightSlot(i)*sizeof(float),sizeof(float)));
                // Parameter samples occupy a separate, canonical suffix.
                hash=Mix(hash,bytes[(count*sizeof(float))..]);
            }
        }
        return Mix(hash,MemoryMarshal.AsBytes(edits.AsSpan(0,Count)));
    }
}

public readonly ref partial struct AnimationControl
{
    private ClipDirectory Rig=>Character?.Identities ??
        throw new InvalidOperationException("Open a character project to control its pose");

    /// <summary>Reserve reusable storage during startup for simultaneous edits and interrupted fades.</summary>
    public void ReservePose(int edits,bool interrupts=true)=>controller.Layers.Reserve(Rig,edits,interrupts);

    /// <summary>The pose at this callback's game tick, including local edits.</summary>
    public BonePose Bone(int node)=>controller.Layers.ReadBone(Rig,Current,node);

    /// <summary>Copy this tick's morph weights in authored target order and return the number written.
    /// Use CharacterInfo.MorphTargets to size the destination. Weights can be negative or greater than one.</summary>
    public int ReadMorphWeights(int node,Span<float> destination)=>controller.Layers.ReadMorphWeights(Rig,Current,node,destination);

    /// <summary>Override a parent-relative transform until the edit is cleared. Edits survive saves and affect descendants.</summary>
    public void SetBone(int node,BoneLocal value)=>controller.Layers.Edit(Rig,node,value);

    public void ClearBone(int node)=>controller.Layers.Edit(Rig,node,null);
    public void ClearBones()=>controller.Layers.Reset();

    /// <summary>Retarget even a running transition. On interruption the exact current local pose becomes the new outgoing pose.</summary>
    public void CrossFade(int clip,uint ticks,bool loop=true,ulong startTick=0)=>Interrupt(Cursor(clip,loop,startTick),ticks);

    /// <summary>Retarget playback to the bind/rest pose. The pause state is preserved.</summary>
    public void FadeOut(uint ticks)=>Interrupt(default,ticks);

    private void Interrupt(AnimationTime target,uint ticks)
    {
        if (Fade(target,ticks)) return;
        var state=Current;
        controller.Layers.Freeze(Rig,state);
        track=new(now,new AnimationSample(default,target,0,ticks,state.Paused) { FrozenFrom=true });
    }
}
