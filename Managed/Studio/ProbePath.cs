using System.Globalization;
using System.Numerics;
using System.Windows;
using System.Windows.Controls;
using System.Windows.Media;

namespace Cosmic.Studio;

internal readonly record struct PathPlan(Vector3 Velocity,float Slope,float Step,float Snap,float Gravity,int Steps);
internal sealed record FrozenPath(CapsuleTrace Trace,CapsuleResult[] Samples)
{
    internal static FrozenPath Predict(Project game,Revision stamp,ProbeRequest request)
    {
        if (request.Path is not { } settings || request.Shape is not { Type:ColliderKind.Capsule } shape)
            throw new InvalidOperationException("Set up a capsule prediction first.");
        var first=new CapsuleMove(request.Origin,settings.Velocity,shape.Size.X,shape.Size.Y,
            request.Ignore,request.Mask,settings.Slope,settings.Step,settings.Snap);
        var results=new CapsuleResult[settings.Steps];
        return new(game.TraceCapsule(stamp,in first,settings.Gravity,results),results);
    }
}

internal partial class ProbeForm
{
    private FrozenPath? path;
    internal bool FollowingPath=>selected==PathMode;

    private sealed class PathRow(int step,CapsuleResult sample,string label,string flag)
    {
        internal readonly CapsuleResult Sample=sample;
        internal readonly int Step=step;
        public string Label=>label;
        public string Type=>flag;
        public string Fraction=>Step.ToString(Inv);
        public string Distance=>Sample.Position.Y.ToString("0.####",Inv)+" m";
        public string Hint=>Label+"   ·   "+Step.ToString(Inv)+" steps   ·   Y = "+Sample.Position.Y.ToString("R",Inv);
    }

    private void PathModeChanged()
    {
        bool on=FollowingPath;
        var active=on ? Visibility.Visible : Visibility.Collapsed;
        var other=on ? Visibility.Collapsed : Visibility.Visible;
        TravelLabel.Visibility=MoveX.Visibility=MoveY.Visibility=MoveZ.Visibility=other;
        Center.Visibility=Sensors.Visibility=other;
        SpeedRow.Visibility=PathSettings.Visibility=Frozen.Visibility=UseSpeed.Visibility=active;
        ObjectLabel.Text=on ? "SUPPORT" : "OBJECT";
        FractionLabel.Text=on ? "STEP" : "FRACTION";
        PointLabel.Text=on ? "Centre  /  m" : "Point  /  m";
        TouchLabel.Text=on ? "●   Step" : "●   Contact";
        Overlap.Content=on ? "Zero speed" : "Zero travel";
        Overlap.ToolTip=on ? "Start at rest" : "Test the shape in place for overlaps";
        Above.Content=on ? "Use selection" : "Above selection";
        Above.ToolTip=on ? "Use the selected centre and ignore its ID. Copy dimensions from a capsule." :
            "Cast down the Y axis through the selected object";
        Submit.Content=on ? "Trace path" : "Run probe";
        Submit.ToolTip=on ? "Follow an upright capsule on a frozen world (Enter)" : "Run the query at the displayed tick (Enter)";
    }

    internal void UseOrigin(ulong selectedId,Vector3 centre,BodyDefinition? body)
    {
        updating=true;
        try
        {
            Put(StartX,StartY,StartZ,centre);
            Ignore.Text=selectedId.ToString(Inv);
            if (body is { Shape.Type:ColliderKind.Capsule } definition)
            {
                SizeX.Text=definition.Shape.Size.X.ToString("R",Inv);
                SizeY.Text=definition.Shape.Size.Y.ToString("R",Inv);
            }
        }
        finally { updating=false; }
        Edited();
    }

    internal void UseVelocity(Vector3 value)=>Set(SpeedX,SpeedY,SpeedZ,value);

    private PathPlan Plan()
    {
        if (!int.TryParse(PathLength.Text,NumberStyles.None,Inv,out int steps) || steps is <1 or >CapsuleTrace.Limit)
            throw new FormatException("Choose 1 to 240 fixed steps.");
        var velocity=new Vector3(Read(SpeedX,"Speed X",-1000,1000),Read(SpeedY,"Speed Y",-1000,1000),
            Read(SpeedZ,"Speed Z",-1000,1000));
        return new(velocity,Read(Slope,"Slope",1,89),Read(Climb,"Step up",0,10),Read(DropLimit,"Snap",0,10),
            Read(Gravity,"Gravity Y",-1000,1000),steps);
    }

    internal void ShowPath(ProbeRequest request,FrozenPath preview,NodeMap names)
    {
        last=null;
        path=null;
        Hits.Items.Clear();
        ValueLabel.Text="HEIGHT";
        var trace=preview.Trace;
        for (int i=0;i<preview.Samples.Length;++i)
        {
            int step=i+1;
            var sample=preview.Samples[i];
            string text=sample.Support==SurfaceSupport.None ? "In air" :
                sample.Support+"   ·   #"+sample.SurfaceId.ToString(Inv)+"   "+
                    (names.TryGetValue(sample.SurfaceId,out var n) ? n.Name : "Surface");
            string flag=sample.Ceiling ? "Ceiling" :
                step==trace.LandingStep ? "Landed" : step==trace.PeakStep ? "Peak" : "";
            Hits.Items.Add(new PathRow(step,sample,text,flag));
        }
        last=request;
        path=preview;
        Notice.Text="";
        Notice.ToolTip=null;
        int selection=trace.LandingStep>0 ? trace.LandingStep : trace.PeakStep>0 ? trace.PeakStep : trace.Steps;
        Summary.Text=trace.LandingStep>0 ? "Landed at "+trace.LandingStep.ToString(Inv) :
            trace.PeakStep>0 ? "Peak at "+trace.PeakStep.ToString(Inv) : trace.Steps.ToString(Inv)+" steps";
        GoPeak.IsEnabled=trace.PeakStep>0;
        GoLanding.IsEnabled=trace.LandingStep>0;
        GoPeak.Content=GoPeak.IsEnabled ? "Peak "+trace.PeakStep.ToString(Inv) : "No rise";
        GoLanding.Content=GoLanding.IsEnabled ? "Land "+trace.LandingStep.ToString(Inv) : "No landing";
        Summary.Visibility=Visibility.Collapsed;
        Moments.Visibility=Visibility.Visible;
        SelectPathStep(selection);
        Next.IsEnabled=true;
    }

    private void SelectPathStep(int step)
    {
        if (path==null || step<1 || step>Hits.Items.Count) return;
        Hits.SelectedIndex=step-1;
        // A new trace replaces every row. Let the virtualized list
        // realize its viewport before requesting an offscreen item.
        Hits.UpdateLayout();
        // ScrollIntoView can wait for a later presentation, leaving a
        // new selection outside the first frame. Centre the row in the
        // items host, using its measured viewport in item units.
        static VirtualizingStackPanel? Rows(DependencyObject parent)
        {
            if (parent is VirtualizingStackPanel { IsItemsHost:true } panel) return panel;
            for (int i=0;i<VisualTreeHelper.GetChildrenCount(parent);++i)
                if (Rows(VisualTreeHelper.GetChild(parent,i)) is { } rows) return rows;
            return null;
        }
        if (Rows(Hits) is { ViewportHeight:>0 } list)
            list.SetVerticalOffset(Math.Max(0,step-1-Math.Floor(list.ViewportHeight/2)));
        else Hits.ScrollIntoView(Hits.SelectedItem);
    }
}
