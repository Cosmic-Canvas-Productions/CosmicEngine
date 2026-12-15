using System.Numerics;
using System.Windows;
using System.Windows.Media;

namespace Cosmic.Studio;

// A selection aid in Scene view. Uses the last displayed camera and
// the same letterboxed region as transform handles. Nothing is written
// into the rendered bitmap, scene or physics world.
internal sealed class ColliderLines : FrameworkElement
{
    internal readonly record struct Edge(Point A,Point B);
    private readonly List<Edge> edges=new(224);
    private readonly record struct View(Rect Region,Pose Pose,Matrix4x4 World,Collider Shape,bool Sensor,bool Pending);
    private View? current;
    internal IReadOnlyList<Edge> Edges=>edges;
    internal bool Pending=>current?.Pending==true;

    private static Pen Line(Color color,double size)
    {
        var pen=new Pen(new SolidColorBrush(color),size);
        pen.Freeze();
        return pen;
    }
    private static readonly Pen Back=Line(Color.FromArgb(150,13,16,19),3.25);
    private static readonly Pen Solid=Line(Color.FromRgb(117,228,195),1.35);
    private static readonly Pen Sensor=Line(Color.FromRgb(198,162,255),1.35);
    private static readonly Pen Draft=Line(Color.FromRgb(255,186,129),1.55);

    internal void Clear()
    {
        if (current==null) return;
        current=null;
        edges.Clear();
        InvalidateVisual();
    }

    internal void Update(Rect region,Pose pose,Matrix4x4 world,Collider shape,bool sensor,bool pending)
    {
        var view=new View(region,pose,world,shape,sensor,pending);
        if (current==view) return;
        current=view;
        edges.Clear();
        InvalidateVisual();
        if (region.IsEmpty || region.Width<1 || region.Height<1) return;
        var centre=new Vector2((float)(region.X+region.Width*.5),(float)(region.Y+region.Height*.5));
        var camera=new CameraPlane(pose,centre,(float)region.Height);

        void Add(Vector3 a,Vector3 b)
        {
            if (Project(region,camera,Vector3.Transform(a,world),Vector3.Transform(b,world),out var edge))
                edges.Add(edge);
        }

        static bool Valid(float f)=>f is >=.01f and <=10000;
        var size=shape.Size;
        if (!Valid(size.X)) return;
        if (shape.Type==ColliderKind.Box)
        {
            if (!Valid(size.Y) || !Valid(size.Z)) return;
            for (int i=0;i<8;i++)
            {
                var a=new Vector3((i&1)==0 ? -size.X : size.X,
                                  (i&2)==0 ? -size.Y : size.Y,
                                  (i&4)==0 ? -size.Z : size.Z);
                if ((i&1)==0) Add(a,a with { X=size.X });
                if ((i&2)==0) Add(a,a with { Y=size.Y });
                if ((i&4)==0) Add(a,a with { Z=size.Z });
            }
            return;
        }

        const int steps=40;
        void Arc(Vector3 centre,Vector3 right,Vector3 up,int count)
        {
            Vector3 last=centre+right;
            for (int i=1;i<=count;++i)
            {
                var (sin,cos)=MathF.SinCos(i*(MathF.Tau/steps));
                var v=centre+right*cos+up*sin;
                Add(last,v);
                last=v;
            }
        }
        var x=Vector3.UnitX*size.X;
        var y=Vector3.UnitY*size.X;
        var z=Vector3.UnitZ*size.X;
        if (shape.Type==ColliderKind.Sphere)
        {
            Arc(default,x,z,steps);
            Arc(default,x,y,steps);
            Arc(default,z,y,steps);
            return;
        }
        if (shape.Type!=ColliderKind.Capsule || !Valid(size.Y)) return;
        var top=Vector3.UnitY*size.Y;
        Arc(top,x,z,steps);
        Arc(-top,x,z,steps);
        Arc(top,x,y,steps/2);
        Arc(top,z,y,steps/2);
        Arc(-top,x,-y,steps/2);
        Arc(-top,z,-y,steps/2);
        Add(x+top,x-top);
        Add(-x+top,-x-top);
        Add(z+top,z-top);
        Add(-z+top,-z-top);
    }

    // Clip in world space before projection, then clip to the image.
    // Never feed WPF an unbounded line near the camera or behind it.
    internal static bool Project(Rect region,in CameraPlane camera,Vector3 a,Vector3 b,out Edge edge)
    {
        float za=camera.Depth(a),zb=camera.Depth(b);
        const float near=.05f;
        edge=default;
        if (za<near && zb<near) return false;
        if (za<near) a=Vector3.Lerp(a,b,(near-za)/(zb-za));
        if (zb<near) b=Vector3.Lerp(b,a,(near-zb)/(za-zb));
        return ClipSegment(region,camera.Project(a),camera.Project(b),out edge);
    }

    internal static bool ClipSegment(Rect r,Vector2 a,Vector2 b,out Edge result)
    {
        result=default;
        if (!float.IsFinite(a.X) || !float.IsFinite(a.Y) || !float.IsFinite(b.X) || !float.IsFinite(b.Y)) return false;
        double dx=(double)b.X-a.X,dy=(double)b.Y-a.Y;
        double low=0,high=1;
        bool Accept(double denominator,double numerator)
        {
            if (denominator==0) return numerator>=0;
            double f=numerator/denominator;
            if (denominator<0) low=Math.Max(low,f);
            else high=Math.Min(high,f);
            return low<=high;
        }
        if (!Accept(-dx,a.X-r.Left) || !Accept(dx,r.Right-a.X) ||
            !Accept(-dy,a.Y-r.Top) || !Accept(dy,r.Bottom-a.Y)) return false;
        Point At(double t)=>new(Math.Clamp(a.X+t*dx,r.Left,r.Right),Math.Clamp(a.Y+t*dy,r.Top,r.Bottom));
        result=new(At(low),At(high));
        return true;
    }

    protected override void OnRender(DrawingContext dc)
    {
        if (edges.Count==0 || current is not { } view) return;
        var geometry=new StreamGeometry();
        using (var path=geometry.Open())
        {
            foreach (var edge in edges)
            {
                path.BeginFigure(edge.A,false,false);
                path.LineTo(edge.B,true,false);
            }
        }
        geometry.Freeze();
        dc.PushClip(new RectangleGeometry(view.Region));
        dc.DrawGeometry(null,Back,geometry);
        dc.DrawGeometry(null,view.Pending ? Draft : view.Sensor ? Sensor : Solid,geometry);
        dc.Pop();
    }
}
