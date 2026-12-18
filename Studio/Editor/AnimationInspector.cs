using ModelContextProtocol.Server;
using System.ComponentModel;
using System.Windows;
using System.Windows.Controls;
using System.Windows.Media;

namespace Cosmic.Studio;

public partial class Shell
{
    internal sealed partial class StudioCommands
    {
        [McpServerTool(Name="studio_animations", ReadOnly=true, OpenWorld=false, UseStructuredContent=true)]
        [Description(AnimationQuery.Description)]
        public Task<AnimationPage> Animations(string revision,CancellationToken cancellationToken,
                                               string? id=null,int offset=0,int limit=16)
            => OnUI(status=>AnimationQuery.Read(shell.project,shell.objects.ContainsKey,status.State.Revision,
                revision,id,offset,limit),cancellationToken);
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
