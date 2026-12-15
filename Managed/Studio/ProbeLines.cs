using System.Numerics;
using System.Windows;
using System.Windows.Controls;
using System.Windows.Media;

namespace Cosmic.Studio;

// Transient, non-interactive geometry for the frame being displayed. Scene,
// Game and offscreen captures continue to share the same Vulkan frame.
internal sealed class ProbeLines : Grid
{
    private readonly ColliderLines start=new();
    private readonly ColliderLines end=new();
    private readonly record struct View(Rect Region,Pose Camera,ProbeMark Mark);
    private View? current;
    internal bool VisibleMark=>current.HasValue;

    internal ProbeLines()
    {
        IsHitTestVisible=false;
        Children.Add(start);
        Children.Add(end);
    }

    private static Pen Line(byte r,byte g,byte b,double size,bool dash=false)
    {
        var pen=new Pen(new SolidColorBrush(Color.FromRgb(r,g,b)),size);
        if (dash) pen.DashStyle=DashStyles.Dash;
        pen.Freeze();
        return pen;
    }

    private static readonly Pen Back=Line(18,23,29,4.5);
    private static readonly Pen Begin=Line(119,228,200,2.1);
    private static readonly Pen Future=Line(157,171,199,1.7);
    private static readonly Pen Through=Line(208,215,226,1.7,true);
    private static readonly Pen Touch=Line(255,196,140,2.1);
    private static readonly Pen Axis=Line(150,190,255,2.5);

    internal void Clear()
    {
        if (current==null) return;
        current=null;
        start.Clear();
        end.Clear();
        InvalidateVisual();
    }

    internal void Update(Rect region,Pose pose,ProbeMark mark)
    {
        if (region.IsEmpty || region.Width<1 || region.Height<1) { Clear(); return; }
        var view=new View(region,pose,mark);
        if (current==view) return;
        current=view;
        var request=mark.Request;
        if (request.Shape is { } shape)
        {
            var transform=Matrix4x4.CreateFromQuaternion(request.Rotation);
            transform.Translation=request.Origin;
            start.Update(region,pose,transform,shape,false,false);
            if (mark.Path is { } prediction && mark.Step>0)
            {
                transform.Translation=prediction.Samples[mark.Step-1].Position;
                end.Update(region,pose,transform,shape,false,true);
            }
            else if (mark.Hit is { Fraction:>0 } hit)
            {
                transform.Translation+=request.Travel*hit.Fraction;
                end.Update(region,pose,transform,shape,false,true);
            }
            else end.Clear();
        }
        else { start.Clear(); end.Clear(); }
        InvalidateVisual();
    }

    protected override void OnRender(DrawingContext dc)
    {
        if (current is not { } view) return;
        var r=view.Region;
        var centre=new Vector2((float)(r.X+r.Width*.5),(float)(r.Y+r.Height*.5));
        var camera=new CameraPlane(view.Camera,centre,(float)r.Height);
        void Segment(Vector3 a,Vector3 b,Pen pen)
        {
            if (a==b || !ColliderLines.Project(r,camera,a,b,out var edge)) return;
            if (pen!=Through) dc.DrawLine(Back,edge.A,edge.B);
            dc.DrawLine(pen,edge.A,edge.B);
        }
        void Mark(Vector3 point,Pen pen,double radius)
        {
            if (camera.Depth(point)<.05f) return;
            var xy=camera.Project(point);
            if (!r.Contains(xy.X,xy.Y)) return;
            var p=new Point(xy.X,xy.Y);
            dc.DrawEllipse(pen.Brush,null,p,radius,radius);
            dc.DrawEllipse(null,Back,p,radius+2,radius+2);
            dc.DrawEllipse(null,pen,p,radius+2,radius+2);
        }

        dc.PushClip(new RectangleGeometry(r));
        var q=view.Mark.Request;
        if (view.Mark.Path is { } prediction)
        {
            var previous=q.Origin;
            Mark(previous,Begin,3);
            int step=view.Mark.Step;
            for (int i=0;i<prediction.Samples.Length;++i)
            {
                var point=prediction.Samples[i].Position;
                Segment(previous,point,i<step ? Begin : Future);
                if (i+1==prediction.Trace.PeakStep || i+1==prediction.Trace.LandingStep)
                    Mark(point,Axis,3);
                else if ((i+1)%12==0) Mark(point,Begin,1.3);
                previous=point;
            }
            if (step>0)
            {
                var at=prediction.Samples[step-1];
                Mark(at.Position,Touch,3.8);
                if (at.SurfaceId!=0)
                {
                    Segment(at.Position,at.Point,Through);
                    var tip=at.Point+at.Normal*.42f;
                    Segment(at.Point,tip,Axis);
                    Mark(tip,Axis,1.8);
                    Mark(at.Point,Touch,2.5);
                }
            }
            dc.Pop();
            return;
        }
        var reached=q.Origin+q.Travel*(view.Mark.Hit?.Fraction ?? 1);
        Segment(q.Origin,reached,Begin);
        Mark(q.Origin,Begin,2.5);
        if (view.Mark.Hit is { } hit)
        {
            Segment(reached,q.Origin+q.Travel,Through);
            Segment(reached,hit.Point,Touch);
            var outward=hit.Point+hit.Normal*.42f;
            Segment(hit.Point,outward,Axis);
            Mark(outward,Axis,1.8);
            Mark(hit.Point,Touch,3.8);
        }
        dc.Pop();
    }
}
