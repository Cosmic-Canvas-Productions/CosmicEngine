using System.Globalization;
using ModelContextProtocol;

namespace Cosmic.Studio;

internal sealed record ClipCursor(int Clip,string Tick,bool Loop);
internal sealed record Playback(string ObjectId,string Script,ClipCursor From,ClipCursor To,uint ElapsedTicks,
                                uint FadeTicks,float Weight,bool Paused,bool FrozenFrom);
internal sealed record AnimationPart(string Mesh,string ParentMesh,uint SourceNode,uint RigNode,uint Vertices,CharacterSource? Source);
internal sealed record AnimationTrack(string Id,uint SourceNode,uint RigNode,CharacterSource? Source);
internal sealed record AnimationPage(string Revision,string GameTick,string Mesh,uint Nodes,uint Joints,
    int TotalClips,int Offset,AnimationClip[] Clips,int Active,Playback? Playback,
    int TotalParts,int PartOffset,AnimationPart[] Parts,int TotalTracks,AnimationTrack[] TransformTracks);

// Both UI dispatchers check lifetime and acquire the scene command lock
// before reading the clip table and the actor's stamped animation state.
internal static class AnimationQuery
{
    internal const string Description="Inspect an imported skeleton, animation clips and mesh bindings. Use offset for clips and partOffset for parts and transform tracks. Limit caps each page at 32 entries. Mesh is the first animated part, or zero when only transforms are animated. Each part's source identifies its model's clip and bone ranges. Use firstClip for the model's first clip index. Supply the current scene revision and optionally an object ID as decimal text. In play, playback reports the attached controller at this tick, or null if absent. Clip -1 is rest except when frozenFrom is true, which means a captured pose from an interrupted fade. Cursors use 120 ticks per second. Weight is the contribution of the target clip. Pause continuous play before reading several pages. Clip names are asset data.";

    private static string Number(ulong value)=>value.ToString(CultureInfo.InvariantCulture);

    internal static AnimationPage Read(Project project,Func<ulong,bool> contains,string currentRevision,
        string revision,string? id,int offset,int limit,int partOffset)
    {
        if (revision!=currentRevision)
            throw new McpException("Stale scene revision. Read studio_status before retrying.");
        var rig=project.Character ?? throw new McpException("Open a character project");
        if (limit is <1 or >32 || offset<0 || offset>rig.Clips.Count)
            throw new McpException("Choose a clip offset from 0 to totalClips and a limit of 1 to 32");
        if (partOffset<0 || partOffset>Math.Max(rig.Parts.Count,rig.TransformTracks.Count))
            throw new McpException("Choose an offset between zero and the greater of totalParts and totalTracks");
        var state=project.State;
        Playback? current=null;
        if (id!=null)
        {
            if (!ulong.TryParse(id,NumberStyles.None,CultureInfo.InvariantCulture,out var owner) || owner==0 ||
                id!=Number(owner) || !contains(owner))
                throw new McpException("Supply an object ID from the current hierarchy");
            if (state.Playing && project.TryReadAnimation(state.Revision,owner,out var actor))
            {
                static ClipCursor At(AnimationTime time)=>new(time.Clip,Number(time.Tick),time.Loop);
                var sample=actor.Animation;
                current=new(id,Number(actor.ScriptId),At(sample.From),At(sample.To),sample.ElapsedTicks,
                            sample.FadeTicks,sample.Weight,sample.Paused,sample.FrozenFrom);
            }
        }
        var clips=new AnimationClip[Math.Min(limit,rig.Clips.Count-offset)];
        for (int i=0;i<clips.Length;++i) clips[i]=rig.Clips[offset+i];
        var parts=new AnimationPart[Math.Clamp(rig.Parts.Count-partOffset,0,limit)];
        for (int i=0;i<parts.Length;++i)
        {
            var part=rig.Parts[partOffset+i];
            parts[i]=new(Number(part.Mesh),Number(part.ParentMesh),part.SourceNode,part.RigNode,part.Vertices,rig.SourceFor(part.Mesh));
        }
        var tracks=new AnimationTrack[Math.Clamp(rig.TransformTracks.Count-partOffset,0,limit)];
        for (int i=0;i<tracks.Length;++i)
        {
            var track=rig.TransformTracks[partOffset+i];
            tracks[i]=new(Number(track.Id),track.SourceNode,track.RigNode,rig.SourceFor(track.Id));
        }
        return new AnimationPage(revision,Number(state.GameTick),Number(rig.Mesh),rig.Nodes,rig.Joints,
            rig.Clips.Count,offset,clips,project.AnimationCount,current,rig.Parts.Count,partOffset,parts,
            rig.TransformTracks.Count,tracks);
    }
}
