using System.Reflection;
using System.Runtime.InteropServices;

namespace Cosmic;

public sealed record AnimationClip(int Index,string Name,double DurationSeconds,uint Tracks);

/// <summary>Immutable descriptions, in source order. Names need not be unique.</summary>
public sealed record CharacterInfo(ulong Mesh,uint Nodes,uint Joints,ulong MotionBytes,ulong SolverBytes,
                                   IReadOnlyList<AnimationClip> Clips)
{
    public uint ReservedSlots { get; init; }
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
    internal static partial int cosmic_open_character(string scene,string model,string motion,ulong bytes,
                                                       uint workers,uint slots,out nint result);
    [LibraryImport(Library)]
    internal static partial int cosmic_character_info(RuntimeHandle owner,out RigData result);
    [LibraryImport(Library)]
    internal static partial int cosmic_character_clip(RuntimeHandle owner,uint index,out ClipData result);
    [LibraryImport(Library)]
    internal static partial int cosmic_character_bounds(RuntimeHandle owner,uint clip,double seconds,out VisualBounds result);
    [LibraryImport(Library)]
    internal static partial int cosmic_character_check(RuntimeHandle owner,Revision stamp,ulong* types,uint count);
    [LibraryImport(Library)]
    internal static partial int cosmic_level_character(LevelHandle level,ulong* types,uint count);
}

public sealed unsafe partial class Project
{
    public CharacterInfo? Character { get; }

    /// <summary>Open a matching packed character and its animation library once for this project.</summary>
    public static Project OpenCharacter(Guid gameId,string sceneFile,string model,string motion,
        Assembly? trustedScripts=null,bool measureAllocations=false,uint workerLimit=4,ulong motionLimitBytes=256ul<<20,uint poseSlots=0)
        => new(gameId,sceneFile,trustedScripts,measureAllocations,workerLimit,null,model,null,
               open:CharacterOpener(motion,motionLimitBytes,poseSlots));

    internal static PlayerLibraryOpener CharacterOpener(string path,ulong limit,uint slots=0)
    {
        ArgumentException.ThrowIfNullOrWhiteSpace(path);
        string file=Path.GetFullPath(path);
        return (string scene,string model,uint workers,out nint result)=>
            Native.cosmic_open_character(scene,model,file,limit,workers,slots,out result);
    }

    /// <summary>Compute rig-space bounds over the indexed vertices. This is a tooling query. Use -1 for rest.</summary>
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

    private CharacterInfo? DescribeCharacter()
    {
        if (sizeof(Native.RigData)!=40 || sizeof(Native.ClipData)!=24)
            throw new NotSupportedException("Incompatible character layout");
        Native.Check(Native.cosmic_character_info(owner,out var model));
        if (model.Mesh==0) return null;
        if (model.Clips>AnimationTime.Limit || model.Joints==0 || model.Joints>model.Nodes)
            throw new InvalidDataException("Invalid skeleton metadata");
        var clips=new AnimationClip[model.Clips];
        for (uint i=0;i<clips.Length;++i)
        {
            Native.Check(Native.cosmic_character_clip(owner,i,out var clip));
            clips[i]=new((int)i,Marshal.PtrToStringUTF8(clip.Name) ?? "",clip.Seconds,clip.Tracks);
        }
        return new(model.Mesh,model.Nodes,model.Joints,model.MotionBytes,model.SolverBytes,Array.AsReadOnly(clips))
            { ReservedSlots=model.Slots };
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
