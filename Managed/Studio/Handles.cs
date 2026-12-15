using System.Numerics;
using System.Windows;
using System.Windows.Media;

namespace Cosmic.Studio;

// Handles use the same unjittered view and letterbox as GPU picking.
// Reuse the projected segments for drawing and hit testing.
internal sealed class Handles : FrameworkElement
{
    private static readonly Brush[] Ink = [Brushes.Salmon, Brushes.LightGreen, Brushes.DeepSkyBlue, Brushes.Aquamarine];
    private static Pen Line(Brush ink,double width)
    {
        var line=new Pen(ink,width){StartLineCap=PenLineCap.Round,EndLineCap=PenLineCap.Round};
        line.Freeze();
        return line;
    }
    private static readonly Pen Back=Line(new SolidColorBrush(Color.FromArgb(120,0,0,0)),4);
    private static readonly Pen[] Strokes=Ink.Select(c=>Line(c,2)).ToArray();
    private static readonly Pen Active=Line(Brushes.White,3);
    private readonly List<AxisPart> parts=new(192);
    private Vector2 center;
    private Tool mode;
    private bool visible;
    private int highlight=-2;
    private Rect region;
    internal CameraPlane Camera { get; private set; }

    internal static Vector2 CursorPoint(Point p) => new((float)p.X,(float)p.Y);
    internal static Point ScreenPoint(Vector2 v) => new(v.X,v.Y);
    internal void Update(Rect bounds,Pose pose,Tool tool,Matrix4x4? world,int axis=-2)
    {
        if (world==null && !visible) return;
        InvalidateVisual();
        region=bounds;
        highlight=axis;
        parts.Clear();
        mode=tool;
        visible=false;
        if (world is not Matrix4x4 basis || bounds.IsEmpty || bounds.Height<1) return;
        var camera=new CameraPlane(pose,new((float)(bounds.X+bounds.Width/2),(float)(bounds.Y+bounds.Height/2)),
            (float)bounds.Height);
        var pivot=basis.Translation;
        if (camera.Depth(pivot) is <.05f or >150) return;
        center=camera.Project(pivot);
        if (!bounds.Contains(ScreenPoint(center))) return;
        Camera=camera;
        visible=true;
        if (tool==Tool.Select) return;
        for (int i=0;i<3;i++)
        {
            var axis3=Manipulator.Direction(basis,tool,i);
            if (tool==Tool.Rotate)
            {
                if (MathF.Abs(Vector3.Dot(axis3,Vector3.Normalize(pivot-pose.Eye)))<.025f) continue;
                var first=Vector3.Normalize(Vector3.Cross(axis3,Math.Abs(axis3.Y)<.85f?Vector3.UnitY:Vector3.UnitX));
                var second=Vector3.Cross(axis3,first);
                float radius=MathF.Min(camera.WorldUnits(pivot,67),camera.Depth(pivot)*.6f);
                Vector2 Arc(float a) => camera.Project(pivot+radius*(first*MathF.Cos(a)+second*MathF.Sin(a)));
                var start=Arc(0);
                for (int k=1;k<=64;k++)
                {
                    var end=Arc(k*(MathF.Tau/64));
                    parts.Add(new(i,start,end));
                    start=end;
                }
            }
            else
            {
                Vector3 end=pivot+axis3*MathF.Min(camera.WorldUnits(pivot,80),camera.Depth(pivot)*.55f);
                var projected=camera.Project(end)-center;
                float length=projected.Length();
                if (length<16) continue;
                var direction=projected/length;
                parts.Add(new(i,center+direction*8,center+direction*Math.Clamp(length,42,90)));
            }
        }
    }

    internal int Hit(Vector2 pointer)
    {
        if (!visible || mode==Tool.Select || !region.Contains(ScreenPoint(pointer))) return -2;
        if (mode!=Tool.Rotate && Vector2.Distance(center,pointer)<9) return -1;
        float best=8;
        int result=-2;
        foreach (var part in parts)
        {
            float distance=part.Distance(pointer);
            if (distance<best) { result=part.Axis; best=distance; }
        }
        return result;
    }

    internal void Hover(int axis)
    {
        if (axis==highlight) return;
        highlight=axis;
        InvalidateVisual();
    }

    protected override void OnRender(DrawingContext dc)
    {
        if (!visible) return;
        dc.PushClip(new RectangleGeometry(region));
        if (mode==Tool.Select) dc.DrawEllipse(null,Strokes[3],ScreenPoint(center),9,9);
        else
        {
            foreach (var part in parts) dc.DrawLine(Back,ScreenPoint(part.Start),ScreenPoint(part.End));
            foreach (var part in parts)
            {
                var stroke=highlight==part.Axis ? Active : Strokes[part.Axis];
                var ink=stroke.Brush;
                var p=ScreenPoint(part.End);
                dc.DrawLine(stroke,ScreenPoint(part.Start),p);
                if (mode==Tool.Scale)
                    dc.DrawRoundedRectangle(ink,null,new Rect(p.X-4,p.Y-4,9,9),1,1);
                else if (mode==Tool.Move)
                {
                    var edge=Vector2.Normalize(part.End-part.Start);
                    var side=new Vector2(-edge.Y,edge.X)*4;
                    var basePoint=part.End-edge*9;
                    dc.DrawLine(stroke,p,ScreenPoint(basePoint+side));
                    dc.DrawLine(stroke,p,ScreenPoint(basePoint-side));
                }
            }
            if (mode!=Tool.Rotate)
                dc.DrawEllipse(Brushes.Black,highlight==-1 ? Active : Strokes[3],ScreenPoint(center),5,5);
        }
        dc.Pop();
    }
}
