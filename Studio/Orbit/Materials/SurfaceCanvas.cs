using System.Globalization;
using Avalonia.Automation;

namespace Cosmic.Studio;
internal sealed class SurfaceCanvas : Control
{
    private const double W=146,PortY=48,Pitch=24;
    private static readonly IBrush Link=Brush("#82cbd0"),Gold=Brush("#e6bc76"),Edge=Brush("#55565d");
    private static readonly Pen Minor=new(Brush("#252529"),.65),Wire=new(Link,1.8);
    private static readonly Typeface Face=new("Segoe UI");
    private readonly MaterialPane pane;
    private SurfaceGraph Graph=>pane.Document.Graph;
    private double scale=1;
    private Vector offset;
    private Point start,cursor;
    private Vector prior;
    private SurfaceNode? drag;
    private IPointer? capture;
    private int source;
    private bool pan,fit=true;
    internal SurfaceCanvas(MaterialPane owner)
    {
        pane=owner;
        Focusable=ClipToBounds=true;
        AutomationProperties.SetName(this,"Material nodes. Use arrow keys to select, F to frame, Delete to remove and Escape to cancel.");
        SizeChanged+=(_,_)=>{if(fit) Fit();};
        PointerPressed+=Begin;
        PointerMoved+=Move;
        PointerReleased+=End;
        PointerCaptureLost+=(_,_)=>Cancel();
        PointerWheelChanged+=(_,e)=>
        {
            var position=e.GetPosition(this);
            var fixedPoint=Inverse(position);
            scale=Math.Clamp(scale*Math.Pow(1.13,e.Delta.Y),.25,2.4);
            offset=new(position.X-fixedPoint.X*scale,position.Y-fixedPoint.Y*scale);
            fit=false;
            InvalidateVisual();
            e.Handled=true;
        };
        KeyDown+=(_,e)=>
        {
            if (e.Key==Key.Escape) Cancel();
            else if (e.Key==Key.F) Fit();
            else if (e.Key==Key.Delete) pane.Remove();
            else if (e.Key is Key.Right or Key.Left or Key.Up or Key.Down)
            {
                int i=Array.FindIndex(Graph.Nodes,n=>n.Id==pane.Selected);
                pane.Select(Graph.Nodes[(i+(e.Key is Key.Down or Key.Right ? 1 : -1)+Graph.Nodes.Length)%Graph.Nodes.Length].Id);
            }
            else return;
            e.Handled=true;
        };
    }
    private static double H(SurfaceNode n)=>n.Inputs.Length==0 ? 77 : 40+n.Inputs.Length*Pitch;
    private static Point Out(SurfaceNode n)=>new(n.X+W,n.Y+17);
    private static Point In(SurfaceNode n,int port)=>new(n.X,n.Y+PortY+port*Pitch);
    private static double Length(Point a,Point b)=>double.Hypot(a.X-b.X,a.Y-b.Y);
    private Point Inverse(Point p)=>new((p.X-offset.X)/scale,(p.Y-offset.Y)/scale);
    internal Point Position(int id,int port=-1)
    {
        var node=Graph.Nodes.Single(i=>i.Id==id);
        var position=port<0 ? Out(node) : In(node,port);
        return new(position.X*scale+offset.X,position.Y*scale+offset.Y);
    }
    internal void Fit()
    {
        fit=true;
        if (Bounds.Width<20 || Bounds.Height<20) return;
        var nodes=Graph.Nodes;
        double x=nodes.Min(n=>n.X),y=nodes.Min(n=>n.Y);
        var width=nodes.Max(n=>n.X+W)-x;
        var height=nodes.Max(n=>n.Y+H(n))-y;
        scale=Math.Clamp(Math.Min((Bounds.Width-46)/width,(Bounds.Height-50)/height),.18,1.2);
        offset=new((Bounds.Width-width*scale)/2-x*scale,(Bounds.Height-height*scale)/2-y*scale);
        InvalidateVisual();
    }
    private SurfaceNode? At(Point p)=>Graph.Nodes.LastOrDefault(n=>new Rect(n.X-10,n.Y-1,W+20,H(n)+2).Contains(p));
    private static int Port(SurfaceNode node,Point position)
    {
        for (int i=0;i<node.Inputs.Length;i++) if (Length(In(node,i),position)<=13) return i;
        return -1;
    }
    private void Begin(object? sender,PointerPressedEventArgs e)
    {
        if (capture!=null || pane.Busy) return;
        Focus();
        var buttons=e.GetCurrentPoint(this).Properties;
        var screen=e.GetPosition(this);
        start=cursor=Inverse(screen);
        var node=At(start);
        if (node==null || buttons.IsMiddleButtonPressed)
        {
            pan=true;start=screen;prior=offset;source=0;
        }
        else
        {
            int port=Port(node,start);
            if (port>=0 && (buttons.IsRightButtonPressed || source!=0))
            {
                pane.Wire(node.Id,port,buttons.IsRightButtonPressed ? 0 : source);
                source=0;
                InvalidateVisual();
                e.Handled=true;
                return;
            }
            pane.Select(node.Id);
            if (node.Op!=SurfaceOp.Output && Length(Out(node),start)<15 && pane.Instance==0) source=node.Id;
            else {drag=node;source=0;}
        }
        capture=e.Pointer;
        capture.Capture(this);
        e.Handled=true;
        InvalidateVisual();
    }
    private void Move(object? sender,PointerEventArgs e)
    {
        if (capture!=e.Pointer && source==0) return;
        var point=e.GetPosition(this);
        if (pan)
        {
            offset=prior+(point-start);
            fit=false;
        }
        else cursor=Inverse(point);
        InvalidateVisual();
        e.Handled=true;
    }
    private SurfaceNode Moving(SurfaceNode node)=>node.Id!=drag?.Id || pane.Instance!=0 ? node :
        node with {X=Math.Clamp((int)Math.Round(node.X+cursor.X-start.X),0,8000),Y=Math.Clamp((int)Math.Round(node.Y+cursor.Y-start.Y),0,8000)};
    private void End(object? sender,PointerReleasedEventArgs e)
    {
        if (capture!=e.Pointer) return;
        cursor=Inverse(e.GetPosition(this));
        var target=At(cursor);
        if (source!=0 && target!=null && Port(target,cursor) is var port && port>=0)
        {
            pane.Wire(target.Id,port,source);
            source=0;
        }
        else if (source!=0 && Length(cursor,start)>10) source=0;
        if (drag!=null && Moving(drag) is {} moved && moved!=drag)
        {
            fit=false;
            pane.Move(moved);
        }
        var keep=source;
        Cancel();
        source=keep;
        e.Handled=true;
    }
    internal void Cancel()
    {
        var pointer=capture;
        pan=false;source=0;drag=null;capture=null;
        pointer?.Capture(null);
        InvalidateVisual();
    }
    private static void DrawWire(DrawingContext dc,Point a,Point b,Pen color)
    {
        var bend=new Vector(Math.Clamp(Math.Abs(b.X-a.X)*.55,28,196),0);
        var path=new StreamGeometry();
        using (var ctx=path.Open())
        {
            ctx.BeginFigure(a,false);
            ctx.CubicBezierTo(a+bend,b-bend,b);
            ctx.EndFigure(false);
        }
        dc.DrawGeometry(null,color,path);
    }
    private static void Text(DrawingContext dc,string label,double x,double y,IBrush color,double size=12)
    {
        var content=new FormattedText(label,CultureInfo.CurrentUICulture,FlowDirection.LeftToRight,Face,size,color)
            {MaxTextWidth=W-28,MaxLineCount=1,Trimming=TextTrimming.CharacterEllipsis};
        dc.DrawText(content,new(x,y));
    }
    public override void Render(DrawingContext dc)
    {
        dc.FillRectangle(Inset,new Rect(Bounds.Size));
        double gap=36*scale;
        for (double x=offset.X%gap;x<Bounds.Width;x+=gap) dc.DrawLine(Minor,new(x,0),new(x,Bounds.Height));
        for (double y=offset.Y%gap;y<Bounds.Height;y+=gap) dc.DrawLine(Minor,new(0,y),new(Bounds.Width,y));
        using var transform=dc.PushTransform(Matrix.CreateScale(scale,scale)*Matrix.CreateTranslation(offset));
        var nodes=Graph.Nodes.Select(n=>Moving(Graph.Current(n.Id,pane.Instance))).ToDictionary(n=>n.Id);
        foreach (var node in nodes.Values)
        for (int i=0;i<node.Inputs.Length;i++)
            if (nodes.TryGetValue(node.Inputs[i],out var first)) DrawWire(dc,Out(first),In(node,i),Wire);
        foreach (var n in nodes.Values)
        {
            bool selected=n.Id==pane.Selected;
            bool output=n.Op==SurfaceOp.Output;
            var rect=new Rect(n.X,n.Y,W,H(n));
            dc.DrawRectangle(Strip,null,rect,7,7);
            dc.DrawRectangle(output ? Brush("#3f464c") : Group,null,new Rect(n.X,n.Y,W,33),7,7);
            dc.DrawRectangle(null,new Pen(selected ? Fore : Edge,selected ? 1.65 : 1),rect,7,7);
            var title=output && n.Label=="Surface" ? Graph.Profile(pane.Instance).Model+" surface" : n.Label;
            Text(dc,title,n.X+11,n.Y+7,Fore,13.4);
            if (!output) dc.DrawEllipse(n.Id==source ? Gold : Link,new Pen(Inset,1.6),Out(n),6,6);
            if (n.Op==SurfaceOp.Color)
            {
                dc.DrawRectangle(Brush(n.Tint[..7]),null,new Rect(n.X+10,n.Y+43,29,23),4,4);
                Text(dc,n.Tint.ToUpperInvariant(),n.X+46,n.Y+45,Fore);
            }
            else if (n.Inputs.Length==0)
            {
                string text=n.Op==SurfaceOp.Texture ? (n.Map==null ? "Choose image" : (n.Linear ? "Linear" : "sRGB")+$" × {n.Value:G4}") :
                    n.Op==SurfaceOp.Gradient ? $"{n.Value:G4}°" : n.Value.ToString("G5",CultureInfo.InvariantCulture);
                Text(dc,text,n.X+13,n.Y+44,Muted);
            }
            var model=Graph.Profile(pane.Instance).Model;
            var ports=Graph.Ports(n.Op,pane.Instance);
            for (int i=0;i<ports.Length;i++)
            {
                var p=In(n,i);
                dc.DrawEllipse(n.Inputs[i]!=0 ? Link : Inset,new Pen(n.Inputs[i]!=0 ? Inset : Edge,1.8),p,5.4,5.4);
                bool unused=output && (model==SurfaceModel.Glass ||
                    (model is SurfaceModel.Emitter or SurfaceModel.Unlit or SurfaceModel.UnlitFront) && i>0);
                Text(dc,ports[i],p.X+14,p.Y-9,unused ? Edge : Muted);
            }
            if (n.Op==SurfaceOp.Channel) Text(dc,"RGBA"[(int)n.Value].ToString(),n.X+115,n.Y+39,Gold);
            if (n.Op==SurfaceOp.Checker) Text(dc,$"× {n.Value:G3}",n.X+85,n.Y+39,Gold);
        }
        if (source!=0 && nodes.TryGetValue(source,out var pending))
            DrawWire(dc,Out(pending),cursor,new Pen(Gold,2));
    }
}
