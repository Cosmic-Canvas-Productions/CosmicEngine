using System.Globalization;
using System.Numerics;
using Cosmic.Tools;

namespace Cosmic.Studio;

internal sealed partial class LightingPane
{
    // Equirectangular direction picker. The horizon is the center line,
    // +X faces the viewer at the center and positive azimuth turns to +Z.
    private sealed class SunPath : Control
    {
        private readonly LightingPane pane;
        private SceneLighting lighting;
        private IPointer? pointer;
        private static readonly Pen GridLine=new(Brush("#427a8695"));
        private static readonly Pen Horizon=new(Brush("#99d5dbe5"));
        private static readonly Pen Outline=new(Brush("#99000000"),2);
        private static readonly Typeface Face=new("Segoe UI");
        private const double Pad=13,Footer=16;
        internal SunPath(LightingPane pane)
        {
            this.pane=pane;
            Height=112;
            Focusable=true;
            ClipToBounds=true;
            Cursor=new Cursor(StandardCursorType.Cross);
            this.Hint("Drag to aim the sun. Horizontal controls azimuth, vertical controls elevation.");
            PointerPressed+=(_,e)=>
            {
                if (pointer!=null || !e.GetCurrentPoint(this).Properties.IsLeftButtonPressed) return;
                Focus();
                pane.Begin(this);
                pointer=e.Pointer;
                pointer.Capture(this);
                Move(e.GetPosition(this));
                e.Handled=true;
            };
            PointerMoved+=(_,e)=>{if (pointer==e.Pointer) Move(e.GetPosition(this));};
            PointerReleased+=(_,e)=>
            {
                if (pointer!=e.Pointer) return;
                Move(e.GetPosition(this));
                End(false);
                e.Handled=true;
            };
            PointerCaptureLost+=(_,_)=>End(true);
            LostFocus+=(_,_)=>End(true);
            KeyDown+=(_,e)=>{if (e.Key==Key.Escape && pointer!=null) {End(true);e.Handled=true;}};
        }

        internal static float Azimuth(SceneLighting x)=>float.RadiansToDegrees(MathF.Atan2(x.SunDirection.Z,x.SunDirection.X));
        internal static float Elevation(SceneLighting x)
        {
            Vector3 n=x.SunDirection;
            return float.RadiansToDegrees(MathF.Atan2(n.Y,MathF.Sqrt(n.X*n.X+n.Z*n.Z)));
        }
        internal static SceneLighting Angles(SceneLighting x,float azimuth,float elevation)
        {
            var (sin,cos)=Math.SinCos(double.DegreesToRadians(azimuth));
            var (y,r)=Math.SinCos(double.DegreesToRadians(elevation));
            return x with {SunDirection=new((float)(cos*r),(float)y,(float)(sin*r))};
        }
        internal void Update(SceneLighting next)
        {
            if (next==lighting) return;
            lighting=next;
            InvalidateVisual();
        }
        private void Move(Point point)
        {
            double u=(point.X-Pad)/Math.Max(1,Bounds.Width-2*Pad);
            double v=(point.Y-Pad)/Math.Max(1,Bounds.Height-2*Pad-Footer);
            pane.Preview(this,Angles(pane.saved,(float)(360*Math.Clamp(u,0,1)-180),(float)(90-180*Math.Clamp(v,0,1))));
        }
        private void End(bool cancel)
        {
            if (pointer==null) return;
            var previous=pointer;
            pointer=null;
            previous.Capture(null);
            pane.Finish(this,cancel);
        }
        public override void Render(DrawingContext dc)
        {
            double w=Bounds.Width,h=Bounds.Height-Footer;
            if (w<=2*Pad || h<=2*Pad || lighting.SunDirection==default) return;
            var sky=Swatch(lighting.SkyTint);
            var sun=Swatch(lighting.SunColor);
            var fill=new LinearGradientBrush
            {
                StartPoint=new(0,0,RelativeUnit.Relative),EndPoint=new(0,1,RelativeUnit.Relative),
                GradientStops=new()
                {
                    new(Color.FromArgb(110,sky.R,sky.G,sky.B),0),
                    new(Color.FromArgb(80,sun.R,sun.G,sun.B),.5),
                    new(Color.FromArgb(10,sun.R,sun.G,sun.B),.51),
                    new(Color.FromArgb(20,sky.R,sky.G,sky.B),1)
                }
            };
            dc.DrawRectangle(Black,null,new(0,0,w,h),5,5);
            dc.DrawRectangle(fill,null,new(0,0,w,h),5,5);
            for (int i=0;i<5;++i)
            {
                double axis=Pad+i*(w-2*Pad)/4;
                dc.DrawLine(GridLine,new(axis,4),new(axis,h-4));
                double height=Pad+i*(h-2*Pad)/4;
                dc.DrawLine(i==2 ? Horizon : GridLine,new(4,height),new(w-4,height));
                var name=i switch {1=>"−Z",2=>"+X",3=>"+Z",_=>"−X"};
                var text=new FormattedText(name,CultureInfo.InvariantCulture,FlowDirection.LeftToRight,Face,10,Muted);
                dc.DrawText(text,new(axis-text.Width/2,h+2));
            }
            var point=new Point(Pad+(Azimuth(lighting)+180)*(w-2*Pad)/360,Pad+(90-Elevation(lighting))*(h-2*Pad)/180);
            dc.DrawEllipse(new SolidColorBrush(Color.FromArgb(60,sun.R,sun.G,sun.B)),null,point,12,12);
            dc.DrawEllipse(new SolidColorBrush(sun),Outline,point,7,7);
        }
    }
}
