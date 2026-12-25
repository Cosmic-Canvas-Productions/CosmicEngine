using System.Globalization;
using Avalonia.Automation;
using Cosmic.Studio.Motion;

namespace Cosmic.Studio;

internal enum Track { Clips, Root, Events, Joint }

// Keep pointer movement provisional. A release performs one validated edit
// and lost capture restores the original key without touching the document.
internal sealed class TakeCanvas : Control
{
    private const int Left=93,Pitch=28,Top=22;
    private static readonly Typeface Face=new("Segoe UI");
    private static readonly IBrush[] Accent=[Brush("#80bdef"),Brush("#f1bf79"),Brush("#79d3b5"),Brush("#dab2ff")];
    private static readonly IBrush[] Faint=[Brush("#294259"),Brush("#524437"),Brush("#244137")];
    private static readonly Pen Minor=new(Brush("#36363a"));
    private readonly TimelinePane pane;
    private IPointer? pointer;
    private int? anchor;
    private int candidate;
    private double start,span=1;
    private double WidthSeconds=>Math.Max(1,Bounds.Width-Left-12);
    private double Unit=>WidthSeconds/(pane.Value.Duration*span);
    internal double X(int tick)=>Left+(tick-pane.Value.Duration*start)*Unit;
    internal Point Position(Track track,int tick)=>new(X(tick),Top+((int)track-FirstTrack)*Pitch+Pitch*.5);
    private int Tick(double x)=>Math.Clamp((int)Math.Round((x-Left)/Unit+start*pane.Value.Duration),0,pane.Value.Duration);
    private int FirstTrack=>pane.Value.Skinned ? (int)Track.Clips : (int)Track.Root;
    private int TrackCount=>pane.Value.Skinned ? 4 : 2;
    private int RowOf(double y)=>FirstTrack+Math.Clamp((int)((y-Top)/Pitch),0,TrackCount-1);

    internal TakeCanvas(TimelinePane pane)
    {
        this.pane=pane;
        Focusable=ClipToBounds=true;
        MinWidth=300;
        Height=Top+Pitch*TrackCount+2;
        AutomationProperties.SetName(this,"Animation tracks. Left and right change tick, up and down choose track. Enter edits a key.");
        PointerPressed+=Begin;
        PointerMoved+=Move;
        PointerReleased+=End;
        PointerCaptureLost+=(_,_)=>Cancel();
        PointerWheelChanged+=(_,e)=>
        {
            double at=Math.Clamp((e.GetPosition(this).X-Left)/WidthSeconds,0,1);
            double center=start+at*span;
            span=Math.Clamp(span*Math.Pow(1.25,-e.Delta.Y),Math.Min(1,12d/pane.Value.Duration),1);
            start=Math.Clamp(center-at*span,0,1-span);
            InvalidateVisual();
            e.Handled=true;
        };
        KeyDown+=(_,e)=>
        {
            if (e.Key==Key.Escape) Cancel();
            else if (e.Key==Key.F) Fit();
            else if (e.Key==Key.Delete) pane.Remove();
            else if (e.Key is Key.Return or Key.Insert) pane.Edit();
            else if (e.Key==Key.Space) pane.Toggle();
            else if (e.Key is Key.Left or Key.Right)
            {
                int amount=e.Key==Key.Left ? -1 : 1;
                if (e.KeyModifiers.HasFlag(KeyModifiers.Shift)) amount*=12;
                pane.Seek(pane.Cursor+amount);
            }
            else if (e.Key is Key.Up or Key.Down)
            {
                int row=(int)pane.Track-FirstTrack;
                pane.Select((Track)(FirstTrack+(row+(e.Key==Key.Up ? TrackCount-1 : 1))%TrackCount));
            }
            else return;
            e.Handled=true;
        };
    }

    internal void Fit() {Height=Top+Pitch*TrackCount+2;start=0;span=1;InvalidateVisual();}
    internal void Reveal(int time)
    {
        double f=time/(double)pane.Value.Duration;
        if (f<start || f>start+span) start=Math.Clamp(f-span*.5,0,1-span);
        InvalidateVisual();
    }

    private void Begin(object? sender,PointerPressedEventArgs e)
    {
        if (pointer!=null || pane.Busy) return;
        Focus();
        var pt=e.GetPosition(this);
        if (pt.Y>=Top) pane.Select((Track)RowOf(pt.Y));
        if (pt.X<Left-6) {if (e.ClickCount==2) pane.Edit();return;}
        int time=Tick(pt.X);
        var hit=pt.Y<Top ? null : pane.Keys().Where(t=>Math.Abs(X(t)-pt.X)<8)
            .OrderBy(t=>Math.Abs(X(t)-pt.X)).Cast<int?>().FirstOrDefault();
        candidate=hit ?? time;
        pane.Seek(candidate);
        if (e.ClickCount==2 || e.GetCurrentPoint(this).Properties.IsRightButtonPressed)
        {pane.Edit();e.Handled=true;return;}
        anchor=hit;
        pointer=e.Pointer;
        pointer.Capture(this);
        e.Handled=true;
    }
    private void Move(object? sender,PointerEventArgs e)
    {
        if (pointer!=e.Pointer) return;
        candidate=Tick(e.GetPosition(this).X);
        if ((e.KeyModifiers&KeyModifiers.Shift)!=0) candidate=Math.Min(pane.Value.Duration,(candidate+6)/12*12);
        pane.Seek(candidate);
        e.Handled=true;
    }
    private void Cancel()
    {
        var captured=pointer;
        pointer=null;
        if (anchor is {} previous) pane.Seek(previous);
        anchor=null;
        captured?.Capture(null);
        InvalidateVisual();
    }
    private void End(object? sender,PointerReleasedEventArgs e)
    {
        if (pointer!=e.Pointer) return;
        var from=anchor;
        anchor=null;
        Cancel();
        if (from is {} original && original!=candidate) pane.Move(original,candidate);
        e.Handled=true;
    }

    private static void Caption(DrawingContext dc,string label,double x,double y,IBrush color,double width=80)
    {
        if (width<6) return;
        dc.DrawText(new FormattedText(label,CultureInfo.CurrentUICulture,FlowDirection.LeftToRight,Face,12,color)
            {MaxTextWidth=width,MaxLineCount=1,Trimming=TextTrimming.CharacterEllipsis},new(x,y));
    }

    public override void Render(DrawingContext dc)
    {
        var take=pane.Value;
        dc.FillRectangle(Inset,new Rect(Bounds.Size));
        for (int i=FirstTrack;i<FirstTrack+TrackCount;i++)
        {
            double y=Top+(i-FirstTrack)*Pitch;
            dc.FillRectangle((int)pane.Track==i ? Active : Group,new Rect(0,y,Left-8,Pitch-1));
            Caption(dc,i==(int)Track.Joint ? pane.JointLabel : ((Track)i).ToString(),10,y+7,Accent[i],Left-19);
            dc.DrawLine(Minor,new(Left-8,y),new(Bounds.Width,y));
        }
        using var limit=dc.PushClip(new Rect(Left-8,0,WidthSeconds+20,Bounds.Height));
        int step=new[]{1,2,5,10,15,30,60,120,240,600,1200,2400,6000,12000,36000,72000,144000,432000}
            .FirstOrDefault(n=>n*Unit>=57,432000);
        for (int time=Tick(Left)/step*step;time<=Math.Min(take.Duration,Tick(Bounds.Width)+step);time+=step)
        {
            double x=Math.Round(X(time))+.5;
            dc.DrawLine(Minor,new(x,Top-6),new(x,Bounds.Height));
            if (x<Bounds.Width-30) Caption(dc,time.ToString(),x+4,2,Muted);
        }
        void Mark(Track track,int tick,string label,int end,int fade=0)
        {
            int row=(int)track;
            double x=X(tick),mid=Top+(row-FirstTrack)*Pitch+Pitch/2;
            if (x>Bounds.Width+12 || X(end)<Left-12) return;
            double w=X(end)-x;
            if (track==Track.Clips && w>1)
            {
                dc.DrawRectangle(Faint[row],null,new Rect(x,mid-12,w-1,24),4,4);
                if (fade>0)
                {
                    var path=new StreamGeometry();
                    using (var ctx=path.Open())
                    {
                        ctx.BeginFigure(new(x,mid+11),true);
                        ctx.LineTo(new(x+Unit*fade,mid-11));
                        ctx.LineTo(new(x+Unit*fade,mid+11));
                        ctx.EndFigure(true);
                    }
                    dc.DrawGeometry(Brush("#505c97cc"),null,path);
                }
            }
            Caption(dc,label,x+10,mid-8,track==Track.Clips ? Fore : Muted,w-14);
            bool selected=track==pane.Track && tick==(anchor ?? pane.Cursor);
            using var turn=dc.PushTransform(Matrix.CreateRotation(Math.PI/4,new Point(x,mid)));
            dc.DrawRectangle(selected ? Fore : Accent[row],new Pen(Black),new Rect(x-4.5,mid-4.5,9,9));
        }
        int Next<T>(T[] keys,int i) where T:struct,IKey=>i+1<keys.Length ? keys[i+1].Tick : take.Duration;
        for (int i=0;i<take.States.Length;i++)
        {
            var key=take.States[i];
            Mark(Track.Clips,key.Tick,pane.Clip(key.Clip),Next(take.States,i),key.Fade);
        }
        for (int i=0;i<take.Roots.Length;i++)
        {
            var key=take.Roots[i];
            Mark(Track.Root,key.Tick,key.Ease.ToString(),Next(take.Roots,i));
        }
        for (int i=0;i<take.Events.Length;i++)
        {
            var first=take.Events[i];
            int start=i;
            while (i+1<take.Events.Length && take.Events[i+1].Tick==first.Tick) ++i;
            string label=i==start ? first.Name : $"{first.Name} +{i-start}";
            Mark(Track.Events,first.Tick,label,Next(take.Events,i));
        }
        var joints=pane.JointKeys;
        for (int i=0;i<joints.Length;++i)
            Mark(Track.Joint,joints[i].Tick,joints[i].Ease.ToString(),Next(joints,i));
        double current=X(pane.Cursor);
        dc.DrawLine(new Pen(Warn,1.3),new(current,0),new(current,Bounds.Height));
        dc.DrawRectangle(Warn,null,new Rect(current-4,0,8,7),2,2);
        if (anchor!=null) dc.DrawEllipse(Fore,null,Position(pane.Track,candidate),4,4);
        if (IsFocused) dc.DrawRectangle(null,new Pen(Muted),new Rect(Bounds.Size).Deflate(.5));
    }
}
