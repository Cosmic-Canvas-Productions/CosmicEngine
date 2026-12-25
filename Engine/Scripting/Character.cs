using System.Reflection;
using System.Buffers;
using System.Runtime.InteropServices;
using System.Text.Json.Serialization;

namespace Cosmic;

public sealed record AnimationClip(int Index,string Name,double DurationSeconds,uint Tracks);

/// <summary>A model-local action. Exact motion disambiguates repeated names.
/// An unambiguous named action can also accept edits to its keyframes.</summary>
public readonly record struct AnimationClipReference(
    [property:JsonNumberHandling(JsonNumberHandling.WriteAsString | JsonNumberHandling.AllowReadingFromString)]
    ulong SourceMesh,string Name,string Digest,int Occurrence,bool UniqueName);

/// <summary>One skinned mesh or rigid attachment. ParentMesh describes the imported character's assembly.</summary>
[StructLayout(LayoutKind.Sequential)]
public readonly record struct CharacterPart(ulong Mesh,ulong ParentMesh,uint SourceNode,uint RigNode,
                                            uint FirstVertex,uint Vertices);

/// <summary>A controller for an animated transform branch with no mesh.</summary>
[StructLayout(LayoutKind.Sequential)]
public readonly record struct CharacterTrack(ulong Id,uint SourceNode,uint RigNode);

/// <summary>Exact CPU array payloads for a complete character library. GPU and allocator overheads are separate.</summary>
public readonly record struct CharacterCapacity(uint MinimumSlots,uint Slots,uint Controllers,ulong UploadBytes,
    ulong SolverBytes,ulong Vertices,ulong Indices,ulong Sections,ulong RemappedJoints);

/// <summary>Ranges of a single animated source within the combined project rig.
/// Indices refer to the public pose, part and clip tables. SkeletonDigest
/// identifies the source skeleton independently of other imported models.</summary>
public sealed record CharacterSource(int FirstNode,int Nodes,int FirstJoint,int Joints,
    int FirstPart,int Parts,int FirstClip,int Clips,string SkeletonDigest)
{
    /// <summary>The first animated mesh, or the first transform track on a source without animated geometry.</summary>
    public ulong ReferenceAsset { get; init; }
    public bool ContainsNode(int node)=>(uint)(node-FirstNode)<(uint)Nodes;
    public bool ContainsClip(int clip)=>(uint)(clip-FirstClip)<(uint)Clips;
}

/// <summary>Immutable descriptions, in source order. Names need not be unique.</summary>
public sealed record CharacterInfo(ulong Mesh,uint Nodes,uint Joints,ulong MotionBytes,ulong SolverBytes,
                                   IReadOnlyList<AnimationClip> Clips)
{
    public uint ReservedSlots { get; init; }
    public IReadOnlyList<CharacterPart> Parts { get; init; }=Array.Empty<CharacterPart>();
    public IReadOnlyList<CharacterTrack> TransformTracks { get; init; }=Array.Empty<CharacterTrack>();
    public IReadOnlyList<CharacterSource> Sources { get; init; }=Array.Empty<CharacterSource>();
    public bool Animates(ulong mesh)=>FindPart(mesh)>=0;
    private int FindPart(ulong mesh)
    {
        int first=0,last=Parts.Count;
        while (first<last)
        {
            int i=first+((last-first)>>1);
            if (Parts[i].Mesh==mesh) return i;
            if (Parts[i].Mesh<mesh) first=i+1;
            else last=i;
        }
        return -1;
    }

    /// <summary>Look up the source of a mesh, attached part or transform track. Static meshes return null.</summary>
    public CharacterSource? SourceFor(ulong mesh)
    {
        int part=FindPart(mesh);
        int node=-1;
        if (part<0)
        {
            int begin=0,end=TransformTracks.Count;
            while (begin<end)
            {
                int i=begin+((end-begin)>>1);
                var target=TransformTracks[i];
                if (target.Id==mesh) { node=(int)target.RigNode; break; }
                if (target.Id<mesh) begin=i+1;
                else end=i;
            }
            if (node<0) return null;
        }
        else node=(int)Parts[part].RigNode;
        int first=0,last=Sources.Count;
        while (first<last)
        {
            int i=first+((last-first)>>1);
            var row=Sources[i];
            if (node<row.FirstNode) last=i;
            else if (node>=row.FirstNode+row.Nodes) first=i+1;
            else return row;
        }
        return null;
    }

    private CharacterSource NeedSource(ulong mesh)=>SourceFor(mesh) ??
        throw new ArgumentException("Choose an animated mesh or transform controller",nameof(mesh));
    internal ClipDirectory? Identities { get; init; }
    public IReadOnlyList<CharacterBone> Bones=>Identities?.Bones ?? Array.Empty<CharacterBone>();

    /// <summary>Number of animated morph target weights on this pose node, in source order.</summary>
    public int MorphTargets(int node)=>Identities?.NodeWeights(node) ?? throw new ArgumentOutOfRangeException(nameof(node));

    /// <summary>Resolve a unique, case-sensitive node name. Repeated names require a hierarchy lookup by index.</summary>
    public int Bone(string name)=>Bone(name,0,Bones.Count);

    /// <summary>Find a unique bone within the source of a particular mesh.</summary>
    public int Bone(ulong mesh,string name)
    {
        var source=NeedSource(mesh);
        return Bone(name,source.FirstNode,source.Nodes);
    }

    private int Bone(string name,int first,int count)
    {
        ArgumentException.ThrowIfNullOrEmpty(name);
        int index=-1;
        for (int i=first;i<first+count;++i)
        {
            if (Bones[i].Name!=name) continue;
            if (index>=0) throw new InvalidOperationException($"Ambiguous bone name '{name}'");
            index=i;
        }
        return index>=0 ? index : throw new ArgumentException($"Unknown bone '{name}'",nameof(name));
    }

    /// <summary>Resolve a unique, case-sensitive animation name. Repeated names require an explicit index.</summary>
    public int Clip(string name)=>Clip(name,0,Clips.Count);

    /// <summary>Find a unique clip within the source of a particular mesh.</summary>
    public int Clip(ulong mesh,string name)
    {
        var source=NeedSource(mesh);
        return Clip(name,source.FirstClip,source.Clips);
    }

    /// <summary>Capture a clip independent of its position in the project or model.</summary>
    public AnimationClipReference ClipReference(int clip)
    {
        if ((uint)clip>=(uint)Clips.Count) throw new ArgumentOutOfRangeException(nameof(clip));
        return (Identities ?? throw new InvalidOperationException("Open a character library.")).Actions[clip];
    }

    /// <summary>Find the corresponding action after reimport. A missing or
    /// ambiguous action fails instead of borrowing another model's clip.</summary>
    public int ResolveClip(AnimationClipReference action)=>
        (Identities ?? throw new InvalidOperationException("Open a character library.")).FindAction(action);

    private int Clip(string name,int first,int count)
    {
        ArgumentException.ThrowIfNullOrEmpty(name);
        int index=-1;
        for (int i=first;i<first+count;++i)
        {
            if (Clips[i].Name!=name) continue;
            if (index>=0) throw new InvalidOperationException($"Ambiguous clip name '{name}'");
            index=i;
        }
        return index>=0 ? index : throw new ArgumentException($"Unknown clip '{name}'",nameof(name));
    }
}

// Content digests distinguish equal-duration and even same-name clips. For
// identical duplicates retain the occurrence within that identity alone.
// Construct once for the immutable rig and share across all controllers.
internal sealed class ClipDirectory
{
    [StructLayout(LayoutKind.Sequential)]
    private readonly record struct Identity(ulong A,ulong B,ulong C,ulong D);
    private readonly record struct Key(Identity Digest,ushort Occurrence);
    private readonly Key[] keys;
    private readonly Dictionary<Key,int> indices;

    // Playback saves use the historical whole-rig digest. Authored references
    // also need a model-local digest because an unrelated skeleton can grow.
    internal AnimationClipReference[] Actions { get; }
    private readonly Dictionary<(ulong Mesh,string Name),int> names=[];
    private readonly Dictionary<(ulong Mesh,Key Clip),int> actions=[];

    internal int FindAction(AnimationClipReference action)
    {
        if (action.Name==null || action.Digest is not {Length:64} ||
            action.Occurrence<1 || action.Occurrence>AnimationTime.Limit ||
            action.UniqueName && (action.Occurrence!=1 || string.IsNullOrEmpty(action.Name)))
            throw new InvalidDataException("Invalid animation clip reference.");
        foreach (char c in action.Digest)
            if (!char.IsAsciiHexDigitUpper(c)) throw new InvalidDataException("Invalid animation clip identity.");
        Span<byte> bytes=stackalloc byte[32];
        if (Convert.FromHexString(action.Digest,bytes,out _,out _)!=OperationStatus.Done)
            throw new InvalidDataException("Invalid animation clip identity.");
        var key=new Key(MemoryMarshal.Read<Identity>(bytes),(ushort)action.Occurrence);
        if (actions.TryGetValue((action.SourceMesh,key),out int exact) &&
            Actions[exact].Name==action.Name) return exact;
        if (action.UniqueName && names.TryGetValue((action.SourceMesh,action.Name),out int named) && named>=0)
            return named;
        throw new InvalidDataException($"Missing or ambiguous action '{action.Name}' on mesh {action.SourceMesh}. Choose the action again.");
    }

    internal RuntimeHandle Owner { get; }
    internal IReadOnlyList<CharacterBone> Bones { get; }
    // A composed pose addresses authored skeletons by their first mesh.
    // The common parent is a read-only identity matrix outside every range.
    internal readonly record struct PoseSource(ulong Mesh,CharacterSource Range,byte[] Signature);
    internal PoseSource[] Sources { get; }
    private readonly Dictionary<ulong,int> byMesh=[];
    private readonly Key[] localKeys;
    private readonly int[] weightOffsets=[];
    private readonly int[] weightSlots=[];
    internal int WeightCount=>weightOffsets.Length==0 ? 0 : weightOffsets[^1];
    private readonly int[] parameterOffsets=[];
    internal int PoseValueCount=>WeightCount+(parameterOffsets.Length==0 ? 0 : parameterOffsets[^1]);
    internal bool Scoped=>Sources.Length>1 || PoseValueCount>0;
    internal int ParameterStart(int node)=>WeightCount+(parameterOffsets.Length==0 ? 0 : parameterOffsets[node]);
    internal int WeightOffset(int node)=>weightOffsets.Length==0 ? 0 : weightOffsets[node];
    internal int WeightSlot(int index)=>weightSlots[index];
    internal int NodeWeights(int node)
    {
        if ((uint)node>=(uint)Bones.Count) throw new ArgumentOutOfRangeException(nameof(node));
        return WeightOffset(node+1)-WeightOffset(node);
    }
    internal byte[] Skeleton { get; }=new byte[32];

    internal int PoseIndex(ulong mesh)=>byMesh.TryGetValue(mesh,out int index) ? index :
        throw new InvalidDataException("A saved pose references a missing animated model.");

    internal int LegacyPoseNodes(ReadOnlySpan<byte> signature,AnimationSample sample)
    {
        if (signature.SequenceEqual(Skeleton)) return Bones.Count;
        // A single-model version 3 pose keeps its original slots when the
        // first other actor is imported. The common parent follows them.
        var first=Sources[0];
        if (signature.SequenceEqual(first.Signature) &&
            sample.From.Clip<first.Range.Clips && sample.To.Clip<first.Range.Clips)
            return first.Range.Nodes;
        throw new InvalidDataException("Saved pose uses a different skeleton");
    }

    // An unchanged set of key values can target different shapes after a
    // reimport. Match a live cursor against the same source identity as a
    // frozen pose, even for an unedited animation with no captured layers.
    private static Identity WithTargets(Identity clip,ReadOnlySpan<byte> skeleton)
    {
        Span<byte> bytes=stackalloc byte[64];
        MemoryMarshal.Write(bytes,clip);
        skeleton.CopyTo(bytes[32..]);
        Span<byte> hash=stackalloc byte[32];
        System.Security.Cryptography.SHA256.HashData(bytes,hash);
        return MemoryMarshal.Read<Identity>(hash);
    }

    internal unsafe ClipDirectory(RuntimeHandle owner,AnimationClip[] clips,uint nodes,
        IReadOnlyList<CharacterSource> sources)
    {
        int count=clips.Length;
        if (sizeof(Native.BoneData)!=16 || sizeof(BoneLocal)!=40 || sizeof(BoneEdit)!=44 ||
            sizeof(Native.FrozenMorphPose)!=24 || sizeof(CharacterFrame)!=72)
            throw new NotSupportedException("Invalid bone query layout");
        Owner=owner;
        var rows=new Native.BoneData[nodes];
        fixed (Native.BoneData* data=rows)
        fixed (byte* digest=Skeleton)
            Native.Check(Native.cosmic_character_bones(owner,data,nodes,digest,(uint)Skeleton.Length));
        Native.Check(Native.cosmic_character_morphs(owner,null,0,out uint totalWeights));
        if (totalWeights>0)
        {
            if (totalWeights>4_194_304) throw new InvalidDataException("Invalid rig morph count");
            weightOffsets=new int[checked(nodes+1)];
            uint confirmed;
            fixed (int* offsets=weightOffsets)
                Native.Check(Native.cosmic_character_morphs(owner,offsets,(uint)weightOffsets.Length,out confirmed));
            if (confirmed!=totalWeights || weightOffsets[0]!=0 || WeightCount!=totalWeights)
                throw new InvalidDataException("Inconsistent rig morph layout");
            for (int i=1;i<weightOffsets.Length;++i)
                if (weightOffsets[i]<weightOffsets[i-1])
                    throw new InvalidDataException("Invalid rig morph range");
            weightSlots=new int[totalWeights];
            fixed (int* indices=weightSlots)
                Native.Check(Native.cosmic_character_morph_order(owner,indices,totalWeights));
            for (int i=1;i<weightOffsets.Length;++i)
                for (int slot=weightOffsets[i-1];slot<weightOffsets[i];++slot)
                    if (weightSlots[slot]<weightOffsets[i-1] || weightSlots[slot]>=weightOffsets[i])
                        throw new InvalidDataException("Invalid rig morph order");
        }
        Native.Check(Native.cosmic_character_parameters(owner,null,0,out uint scalars));
        if (scalars>0)
        {
            if (scalars>262144*5 || scalars%5!=0) throw new InvalidDataException("Invalid rig parameter count");
            parameterOffsets=new int[checked(nodes+1)];
            uint confirmed;
            fixed (int* offsets=parameterOffsets)
                Native.Check(Native.cosmic_character_parameters(owner,offsets,(uint)parameterOffsets.Length,out confirmed));
            if (confirmed!=scalars || parameterOffsets[0]!=0 || parameterOffsets[^1]!=scalars)
                throw new InvalidDataException("Inconsistent rig parameter layout");
            for (int i=1;i<parameterOffsets.Length;++i)
                if (parameterOffsets[i]<parameterOffsets[i-1] || parameterOffsets[i]%5!=0)
                    throw new InvalidDataException("Invalid rig parameter range");
        }
        Sources=new PoseSource[sources.Count];
        for (int i=0;i<sources.Count;++i)
        {
            var source=sources[i];
            ulong mesh=source.ReferenceAsset;
            Sources[i]=new(mesh,source,Convert.FromHexString(source.SkeletonDigest));
            byMesh.Add(mesh,i);
        }
        var bones=new CharacterBone[nodes];
        for (int i=0;i<rows.Length;++i)
        {
            ref readonly var row=ref rows[i];
            bones[i]=new(i,Marshal.PtrToStringUTF8(row.Name) ?? "",row.Parent,(row.Flags&1)!=0,(row.Flags&2)!=0);
        }
        Bones=Array.AsReadOnly(bones);
        keys=new Key[count];
        indices=new(count);
        var occurrences=new Dictionary<Identity,ushort>(count);
        for (int i=0;i<count;++i)
        {
            Identity digest;
            Native.Check(Native.cosmic_character_clip_digest(owner,(uint)i,(byte*)&digest,(uint)sizeof(Identity)));
            ushort occurrence=occurrences.TryGetValue(digest,out ushort prior) ? checked((ushort)(prior+1)) : (ushort)1;
            occurrences[digest]=occurrence;
            keys[i]=new(digest,occurrence);
            indices.Add(keys[i],i);
        }
        Actions=new AnimationClipReference[count];
        localKeys=sources.Count==1 ? keys : new Key[count];
        foreach (var source in sources)
        {
            ulong mesh=source.ReferenceAsset;
            int end=source.FirstClip+source.Clips;
            bool morphs=WeightOffset(source.FirstNode)!=WeightOffset(source.FirstNode+source.Nodes);
            for (int i=source.FirstClip;i<end;++i)
            {
                var key=(mesh,clips[i].Name);
                if (!names.TryAdd(key,i)) names[key]=-1;
            }
            occurrences.Clear();
            for (int i=source.FirstClip;i<end;++i)
            {
                var digest=keys[i].Digest;
                if (source.FirstNode!=0)
                    Native.Check(Native.cosmic_character_source_clip_digest(owner,(uint)i,(byte*)&digest,(uint)sizeof(Identity)));
                if (morphs) digest=WithTargets(digest,Sources[byMesh[mesh]].Signature);
                ushort occurrence=occurrences.TryGetValue(digest,out ushort prior) ? checked((ushort)(prior+1)) : (ushort)1;
                occurrences[digest]=occurrence;
                var text=Convert.ToHexString(new ReadOnlySpan<byte>(&digest,sizeof(Identity)));
                var name=clips[i].Name;
                Actions[i]=new(mesh,name,text,occurrence,name.Length>0 && names[(mesh,name)]==i);
                localKeys[i]=new(digest,occurrence);
                actions.Add((mesh,localKeys[i]),i);
            }
        }
    }

    internal ushort Occurrence(int index)=>localKeys[index].Occurrence;
    internal void Write(int index,StateWriter writer)
    {
        if (index<0) return;
        if (Scoped) writer.Write(Actions[index].SourceMesh);
        var digest=localKeys[index].Digest;
        writer.Write(digest.A);
        writer.Write(digest.B);
        writer.Write(digest.C);
        writer.Write(digest.D);
    }

    internal AnimationTime Resolve(AnimationTime cursor,ref StateReader reader,byte format)
    {
        if (cursor.IsRest) return cursor;
        ulong mesh=format==4 ? reader.ReadUInt64() : 0;
        var digest=new Identity(reader.ReadUInt64(),reader.ReadUInt64(),reader.ReadUInt64(),reader.ReadUInt64());
        var key=new Key(digest,(ushort)(cursor.Clip+1));
        // A checkpoint resumes the exact motion, even for a uniquely named
        // action. Name-based revision matching only applies while authoring.
        if (format==4 ? !actions.TryGetValue((mesh,key),out int index) : !indices.TryGetValue(key,out index))
            throw new InvalidDataException("Saved animation uses an unknown clip. Check its motion, name and shape targets.");
        return new(index,cursor.Loop,cursor.Tick);
    }
}

internal static unsafe partial class Native
{
    [StructLayout(LayoutKind.Sequential)]
    internal struct RigData
    {
        public ulong Mesh,MotionBytes,SolverBytes;
        public uint Nodes,Joints,Clips,Slots;
    }

    [StructLayout(LayoutKind.Sequential)]
    internal struct ClipData
    {
        public nint Name;
        public double Seconds;
        public uint Tracks,Reserved;
    }

    [LibraryImport(Library,StringMarshalling=StringMarshalling.Utf8)]
    internal static partial int cosmic_open_character(string scene,string model,string? motion,ulong bytes,
                                                       uint workers,uint slots,out nint result);
    [LibraryImport(Library)]
    internal static partial int cosmic_character_info(RuntimeHandle owner,out RigData result);
    [StructLayout(LayoutKind.Sequential)]
    internal struct CharacterSourceRow
    {
        public int FirstNode,Nodes,FirstJoint,Joints,FirstPart,Parts,FirstClip,Clips;
        public fixed byte Skeleton[32];
    }
    [LibraryImport(Library)]
    internal static partial int cosmic_character_sources(RuntimeHandle owner,CharacterSourceRow* rows,
                                                         uint capacity,out uint count);
    [LibraryImport(Library)]
    internal static partial int cosmic_character_parts(RuntimeHandle owner,CharacterPart* parts,uint capacity,out uint count);
    [LibraryImport(Library)]
    internal static partial int cosmic_character_tracks(RuntimeHandle owner,CharacterTrack* tracks,uint capacity,out uint count);
    [LibraryImport(Library)]
    internal static partial int cosmic_animation_target(RuntimeHandle owner,ulong id,out ulong target);
    [LibraryImport(Library)]
    internal static partial int cosmic_gameplay_animation_target(ulong generation,ulong id,uint slot,out ulong target);
    [StructLayout(LayoutKind.Sequential)]
    internal struct PoseEstimate
    {
        public ulong Upload,Solver,Vertices,Indices,Sections,RemappedJoints;
        public uint Slots,Controllers;
    }
    [LibraryImport(Library)]
    internal static partial int cosmic_character_estimate(RuntimeHandle owner,Revision expected,ulong* types,
        uint count,PoolRule* pools,uint poolCount,uint slots,out PoseEstimate result,out uint minimum);
    [LibraryImport(Library)]
    internal static partial int cosmic_character_slots(RuntimeHandle owner,Revision expected,ulong* types,
        uint count,PoolRule* pools,uint poolCount,out uint slots);
    [LibraryImport(Library)]
    internal static partial int cosmic_character_clip(RuntimeHandle owner,uint index,out ClipData result);
    [LibraryImport(Library)]
    internal static partial int cosmic_character_clip_digest(RuntimeHandle owner,uint index,byte* output,uint size);
    [LibraryImport(Library)]
    internal static partial int cosmic_character_source_clip_digest(RuntimeHandle owner,uint index,byte* output,uint size);
    [LibraryImport(Library)]
    internal static partial int cosmic_character_bounds(RuntimeHandle owner,uint clip,double seconds,out VisualBounds result);
    [LibraryImport(Library)]
    internal static partial int cosmic_character_check(RuntimeHandle owner,Revision stamp,ulong* types,uint count);
    [LibraryImport(Library)]
    internal static partial int cosmic_level_character(LevelHandle level,ulong* types,uint count);
}

public sealed unsafe partial class Project
{
    public CharacterInfo? Character { get; private set; }

    private void RefreshCharacter()
    {
        // A model drop can introduce a rig to an ordinary source library.
        // Refresh the script-visible metadata on the same publication.
        var next=DescribeCharacter();
        if (next==null && Character!=null)
            throw new InvalidDataException("A character reload lost the actor");
        Character=next;
        dispatcher.UseCharacter(next);
    }

    /// <summary>Open an editable character library or a cooked model with its matching motion file.</summary>
    /// <param name="motion">Pass null for a source library. Packed models require the corresponding .crig file.</param>
    public static Project OpenCharacter(Guid gameId,string sceneFile,string model,string? motion,
        Assembly? trustedScripts=null,bool measureAllocations=false,uint workerLimit=4,ulong motionLimitBytes=256ul<<20,uint poseSlots=0)
        => new(gameId,sceneFile,trustedScripts,measureAllocations,workerLimit,null,model,null,
               open:CharacterOpener(motion,motionLimitBytes,poseSlots));

    internal static PlayerLibraryOpener CharacterOpener(string? path,ulong limit,uint slots=0)
    {
        if (path!=null) ArgumentException.ThrowIfNullOrWhiteSpace(path);
        string? file=path==null ? null : Path.GetFullPath(path);
        return (string scene,string model,uint workers,out nint result)=>
            Native.cosmic_open_character(scene,model,file,limit,workers,slots,out result);
    }

    /// <summary>Compute rig-space bounds over indexed vertices or, without geometry, controller origins.
    /// This is a tooling query. Use -1 for rest.</summary>
    public VisualBounds CharacterBounds(int clip=-1,double seconds=0)
    {
        if (Character==null) throw new InvalidOperationException("Open a character project");
        if (clip < -1 || clip>=Character.Clips.Count) throw new ArgumentOutOfRangeException(nameof(clip));
        if (!double.IsFinite(seconds) || seconds<0 || (clip==-1 && seconds!=0))
            throw new ArgumentOutOfRangeException(nameof(seconds));
        lock (gate)
        {
            Native.Check(Native.cosmic_character_bounds(owner,unchecked((uint)clip),seconds,out var box));
            return box;
        }
    }

    /// <summary>Return the object's transform controller or mesh ID, or zero when neither is present.
    /// Use Character.SourceFor to tell whether this target has an animation source.</summary>
    public ulong AnimationTarget(ulong id)
    {
        lock (gate)
        {
            Native.Check(Native.cosmic_animation_target(owner,id,out ulong target));
            return target;
        }
    }

    private IReadOnlyList<CharacterSource> DescribeSources(Native.RigData model,CharacterPart[] parts,CharacterTrack[] tracks)
    {
        Native.Check(Native.cosmic_character_sources(owner,null,0,out uint count));
        if (count==0 || count>parts.Length+tracks.Length) throw new InvalidDataException("Invalid animated model count");
        var data=new Native.CharacterSourceRow[count];
        var sources=new CharacterSource[count];
        int node=0,joint=0,part=0,clip=0,track=0;
        fixed (Native.CharacterSourceRow* rows=data)
        {
            Native.Check(Native.cosmic_character_sources(owner,rows,count,out uint written));
            if (written!=count) throw new InvalidDataException("Animated models changed during inspection");
            for (int i=0;i<data.Length;++i)
            {
                var row=rows+i;
                if (row->FirstNode!=node || row->FirstJoint!=joint || row->FirstPart!=part || row->FirstClip!=clip ||
                    row->Nodes<=0 || row->Parts<0 || row->Parts>parts.Length-part || row->Joints<0 ||
                    (row->Parts==0)!=(row->Joints==0) || row->Clips<0)
                    throw new InvalidDataException("Invalid animated model range");
                int startTrack=track;
                while (track<tracks.Length && tracks[track].RigNode<checked(node+row->Nodes))
                {
                    if (tracks[track].RigNode<node || tracks[track].Id==0 ||
                        (track!=0 && (tracks[track-1].Id>=tracks[track].Id || tracks[track-1].RigNode>=tracks[track].RigNode)))
                        throw new InvalidDataException("Invalid transform controller order");
                    ++track;
                }
                if (row->Parts==0 && startTrack==track) throw new InvalidDataException("Missing animation target");
                sources[i]=new(node,row->Nodes,joint,row->Joints,part,row->Parts,clip,row->Clips,
                    Convert.ToHexString(new ReadOnlySpan<byte>(row->Skeleton,32)))
                    { ReferenceAsset=row->Parts==0 ? tracks[startTrack].Id : parts[part].Mesh };
                checked
                {
                    node+=row->Nodes;
                    if (i==0 && count>1) ++node;
                    joint+=row->Joints;
                    part+=row->Parts;
                    clip+=row->Clips;
                }
            }
        }
        if (node!=model.Nodes || joint!=model.Joints || part!=parts.Length || track!=tracks.Length || clip!=model.Clips)
            throw new InvalidDataException("Incomplete animated model ranges");
        return Array.AsReadOnly(sources);
    }

    private CharacterInfo? DescribeCharacter()
    {
        if (sizeof(Native.RigData)!=40 || sizeof(Native.ClipData)!=24 || sizeof(CharacterPart)!=32 || sizeof(CharacterTrack)!=16 ||
            sizeof(Native.PoseEstimate)!=56 || sizeof(Native.CharacterSourceRow)!=64)
            throw new NotSupportedException("Incompatible character layout");
        Native.Check(Native.cosmic_character_info(owner,out var model));
        if (model.Nodes==0) return null;
        if (model.Clips>AnimationTime.Limit || model.Joints>model.Nodes || (model.Joints==0)!=(model.Mesh==0))
            throw new InvalidDataException("Invalid skeleton metadata");
        var clips=new AnimationClip[model.Clips];
        for (uint i=0;i<clips.Length;++i)
        {
            Native.Check(Native.cosmic_character_clip(owner,i,out var clip));
            clips[i]=new((int)i,Marshal.PtrToStringUTF8(clip.Name) ?? "",clip.Seconds,clip.Tracks);
        }
        Native.Check(Native.cosmic_character_parts(owner,null,0,out uint count));
        Native.Check(Native.cosmic_character_tracks(owner,null,0,out uint trackCount));
        if (count>65536 || trackCount>model.Nodes || (count==0)!=(model.Mesh==0) || (count==0 && trackCount==0))
            throw new InvalidDataException("Invalid animation target count");
        var parts=new CharacterPart[count];
        fixed (CharacterPart* rows=parts)
            Native.Check(Native.cosmic_character_parts(owner,rows,count,out _));
        var tracks=new CharacterTrack[trackCount];
        fixed (CharacterTrack* rows=tracks)
            Native.Check(Native.cosmic_character_tracks(owner,rows,trackCount,out _));
        var sources=DescribeSources(model,parts,tracks);
        return new(model.Mesh,model.Nodes,model.Joints,model.MotionBytes,model.SolverBytes,Array.AsReadOnly(clips))
            { ReservedSlots=model.Slots, Identities=new ClipDirectory(owner,clips,model.Nodes,sources),
              Parts=Array.AsReadOnly(parts), TransformTracks=Array.AsReadOnly(tracks), Sources=sources };
    }

    /// <summary>
    /// Size a full upload before allocating pose slots. Zero selects the minimum
    /// for the scene. The controller list defaults to the loaded script assembly.
    /// Imported projects without scripts can supply sorted controller IDs.
    /// </summary>
    public CharacterCapacity EstimateCharacter(Revision expected,uint slots=0,ReadOnlySpan<ulong> controllers=default)
    {
        lock (gate)
        {
            if (Character==null) throw new InvalidOperationException("Open a character project");
            if (controllers.IsEmpty) controllers=dispatcher.AnimationTypes;
            fixed (ulong* ids=controllers)
            fixed (Native.PoolRule* pools=dispatcher.PoolRules)
            {
                Native.Check(Native.cosmic_character_estimate(owner,expected,ids,(uint)controllers.Length,
                    pools,(uint)dispatcher.PoolRules.Length,slots,out var estimate,out uint minimum));
                return new(minimum,estimate.Slots,estimate.Controllers,estimate.Upload,estimate.Solver,
                           estimate.Vertices,estimate.Indices,estimate.Sections,estimate.RemappedJoints);
            }
        }
    }

    internal uint CharacterSlots(Revision expected)
    {
        lock (gate)
        {
            fixed (ulong* ids=dispatcher.AnimationTypes)
            fixed (Native.PoolRule* pools=dispatcher.PoolRules)
            {
                Native.Check(Native.cosmic_character_slots(owner,expected,ids,(uint)dispatcher.AnimationTypes.Length,
                    pools,(uint)dispatcher.PoolRules.Length,out uint slots));
                return slots;
            }
        }
    }
}

internal sealed unsafe partial class Dispatcher
{
    internal void UseCharacter(CharacterInfo? character) => scope.Character=character;

    private void CheckRestoredAnimation(ref uint binding)
    {
        if (scope.Character is not { } character) return;
        int maximum=character.Clips.Count;
        foreach (ref readonly var item in saved.AsSpan())
        {
            if (item.Instance is not AnimatedBehaviour actor) continue;
            var state=actor.Track.AtOrigin;
            if (state.From.Clip>=maximum || state.To.Clip>=maximum)
            {
                binding=item.Binding;
                throw new InvalidDataException($"Saved animation on object {item.Key.Owner} uses an unknown clip");
            }
        }
    }
}
