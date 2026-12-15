using ModelContextProtocol;
using ModelContextProtocol.Server;
using System.ComponentModel;
using System.Globalization;
using System.Windows;
using System.Windows.Controls;
using System.Windows.Media;

namespace Cosmic.Studio;

internal sealed record ClipCursor(int Clip,string Tick,bool Loop);
internal sealed record Playback(string ObjectId,string Script,ClipCursor From,ClipCursor To,uint ElapsedTicks,
                                uint FadeTicks,float Weight,bool Paused);
internal sealed record AnimationPage(string Revision,string GameTick,string Mesh,uint Nodes,uint Joints,
    int TotalClips,int Offset,AnimationClip[] Clips,int Active,Playback? Playback);

public partial class Shell
{
    internal sealed partial class StudioCommands
    {
        [McpServerTool(Name="studio_animations", ReadOnly=true, OpenWorld=false, UseStructuredContent=true)]
        [Description("Inspect an imported skeleton and up to 32 clips in source order. Supply the current scene revision and optionally an object ID as decimal text. In play, playback reports the attached controller at this tick, or null if absent. Clip -1 is rest. Cursors use 120 ticks per second. Weight is the contribution of the target clip. Pause continuous play before reading several pages. Clip names are asset data.")]
        public Task<AnimationPage> Animations(string revision,CancellationToken cancellationToken,
                                               string? id=null,int offset=0,int limit=16)
            => OnUI(status=>
            {
                if (revision!=status.State.Revision)
                    throw new McpException("Stale scene revision. Read studio_status before retrying.");
                var project=shell.project;
                var rig=project.Character ?? throw new McpException("Open a character project");
                if (limit is <1 or >32 || offset<0 || offset>rig.Clips.Count)
                    throw new McpException("Choose a clip offset from 0 to totalClips and a limit of 1 to 32");
                var state=project.State;
                Playback? current=null;
                if (id!=null)
                {
                    if (!ulong.TryParse(id,NumberStyles.None,Inv,out var owner) || owner==0 ||
                        id!=Number(owner) || !shell.objects.ContainsKey(owner))
                        throw new McpException("Supply an object ID from the current hierarchy");
                    if (state.Playing && project.TryReadAnimation(state.Revision,owner,out var actor))
                    {
                        static ClipCursor At(AnimationTime time)=>new(time.Clip,Number(time.Tick),time.Loop);
                        var sample=actor.Animation;
                        current=new(id,Number(actor.ScriptId),At(sample.From),At(sample.To),sample.ElapsedTicks,
                                    sample.FadeTicks,sample.Weight,sample.Paused);
                    }
                }
                var clips=new AnimationClip[Math.Min(limit,rig.Clips.Count-offset)];
                for (int i=0;i<clips.Length;++i) clips[i]=rig.Clips[offset+i];
                return new AnimationPage(revision,Number(state.GameTick),Number(rig.Mesh),rig.Nodes,rig.Joints,
                    rig.Clips.Count,offset,clips,project.AnimationCount,current);
            },cancellationToken);
    }

    private TextBlock? animationName,animationClock,animationBlend;
    private AnimationSample? previousAnimation;

    private static string ClipLabel(AnimationClip clip)
    {
        string title=string.IsNullOrWhiteSpace(clip.Name) ? "Untitled" :
            clip.Name.Replace('\r',' ').Replace('\n',' ').Replace('\t',' ');
        return $"{clip.Index}   {title}";
    }

    private void InspectAnimation(SceneObject item)
    {
        if (project.Character is not { } rig || item.Mesh?.Asset!=rig.Mesh) return;
        var panel=Section("Animation","\uE768");
        var summary=Label($"{rig.Joints:N0} joints    ·    {rig.Clips.Count:N0} clips");
        summary.ToolTip=$"{rig.Nodes:N0} nodes\nMotion data   {rig.MotionBytes:N0} bytes\nPose buffers   {rig.SolverBytes:N0} bytes";
        panel.Children.Add(summary);
        if (!state.Playing)
        {
            if (rig.Clips.Count==0) return;
            var clips=new ComboBox { FontSize=12,IsTextSearchEnabled=false,MaxDropDownHeight=280,
                ItemsSource=new IndexedItems<Choice>(rig.Clips.Count,i=>new Choice((ulong)i,ClipLabel(rig.Clips[i]),i)) };
            VirtualizingPanel.SetIsVirtualizing(clips,true);
            VirtualizingPanel.SetVirtualizationMode(clips,VirtualizationMode.Recycling);
            var details=Label("",11.5);
            clips.SelectionChanged+=(_,_) =>
            {
                if (clips.SelectedIndex is int index && index>=0)
                {
                    var clip=rig.Clips[index];
                    details.Text=$"{clip.DurationSeconds:N3} s    ·    {clip.Tracks:N0} tracks    ·    Index {clip.Index}";
                    details.ToolTip=clips.ToolTip=ClipLabel(clip)+"\nUse this index in your script or exposed clip setting.";
                }
            };
            clips.SelectedIndex=0;
            Row(panel,"Browse",clips);
            panel.Children.Add(details);
            return;
        }
        if (!project.TryReadAnimation(state.Revision,item.Id,out var actor))
        {
            panel.Children.Add(Label("Rest pose    ·    No animation script"));
            return;
        }
        animationName=Label("",12,false);
        animationClock=Label("",12,false);
        animationBlend=Label("",12,false);
        animationBlend.Foreground=(Brush)FindResource("Mint");
        Row(panel,"Target",animationName);
        Row(panel,"Cursor",animationClock);
        Row(panel,"Mix",animationBlend);
        ShowAnimation(rig,actor.Animation);
    }

    private void RefreshAnimation()
    {
        if (animationName!=null && project.Character is { } rig &&
            project.TryReadAnimation(state.Revision,selected,out var actor))
            ShowAnimation(rig,actor.Animation);
    }

    private void ShowAnimation(CharacterInfo rig,AnimationSample sample)
    {
        if (sample==previousAnimation) return;
        string Title(AnimationTime time)=>time.IsRest ? "Rest pose" : ClipLabel(rig.Clips[time.Clip]);
        static void Set(TextBlock cell,string text)
        {
            if (cell.Text==text) return;
            cell.Text=text;
            cell.ToolTip=text;
        }
        if (previousAnimation?.To.Clip!=sample.To.Clip)
            Set(animationName!,Title(sample.To));
        string mode=sample.Paused ? "Paused" : sample.To.IsRest ? "Rest" : sample.To.Loop ? "Loop" : "Once";
        Set(animationClock!,sample.To.IsRest ? mode : $"{mode}    ·    Tick {sample.To.Tick:N0}");
        Set(animationBlend!,sample.Fading ? $"{sample.Weight:P0}    ·    From {Title(sample.From)}" : "Full weight");
        previousAnimation=sample;
    }
}
