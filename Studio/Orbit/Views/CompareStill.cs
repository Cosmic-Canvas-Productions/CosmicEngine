namespace Cosmic.Studio;

internal sealed partial class WorldView
{
    // Keep ownership of the exact last real-time bitmap until the camera
    // or scene changes. The worker's pixel array cannot outlive Present.
    private readonly FrameImage realTime=new(){Stretch=Stretch.Uniform};
    private readonly Grid before=new(){IsVisible=false,IsHitTestVisible=false};
    private readonly Canvas divider=new(){IsVisible=false};
    private readonly RectangleGeometry reveal=new();
    private readonly Border grip=new()
    {
        Width=26,Background=Brushes.Transparent,Focusable=true,
        Cursor=new Cursor(StandardCursorType.SizeWestEast)
    };
    private IPointer? draggingSplit;
    private double grabOffset;
    private ulong? compareVersion;
    private bool restoreSplit;
    internal Button CompareStill {get;private set;}=null!;
    internal bool HasComparison=>realTime.HasFrame;
    internal bool Comparing=>before.IsVisible;
    internal double Split {get;private set;}=.5;

    private void ComparisonControls()
    {
        before.Clip=reveal;
        before.Children.Add(realTime);
        Area.Children.Insert(1,before);
        var edge=new Border{Width=3,Background=Brush("#9914161a"),
            Child=new Border{Width=1,Background=Warn}};
        var arrows=new Avalonia.Controls.Shapes.Path
        {
            Data=Geometry.Parse("M6 4 L2 8 L6 12 M12 4 L16 8 L12 12"),
            Width=18,Height=16,Stroke=Warn,StrokeThickness=1.6,
            StrokeLineCap=PenLineCap.Round,StrokeJoin=PenLineJoin.Round
        };
        var handle=Surface(arrows,Brush("#f0161619"),4,6);
        handle.VerticalAlignment=VerticalAlignment.Center;
        handle.HorizontalAlignment=HorizontalAlignment.Center;
        grip.Child=new Grid{Children={edge,handle}};
        Avalonia.Automation.AutomationProperties.SetName(grip,"Still comparison divider");
        ToolTip.SetTip(grip,"Drag or use the arrow keys to compare. Double-click to center.");
        grip.PointerPressed+=(_,e)=>
        {
            if (draggingSplit!=null || !e.GetCurrentPoint(grip).Properties.IsLeftButtonPressed) return;
            e.Handled=true;
            grip.Focus();
            if (e.ClickCount==2) {MoveSplit(.5);return;}
            var rect=Region();
            grabOffset=e.GetPosition(Area).X-(rect.X+rect.Width*Split);
            draggingSplit=e.Pointer;
            draggingSplit.Capture(grip);
        };
        grip.PointerMoved+=(_,e)=>
        {
            if (e.Pointer!=draggingSplit) return;
            var rect=Region();
            if (rect.Width>0) MoveSplit((e.GetPosition(Area).X-rect.X-grabOffset)/rect.Width);
            e.Handled=true;
        };
        grip.PointerReleased+=(_,e)=>
        {
            if (e.Pointer!=draggingSplit) return;
            e.Pointer.Capture(null);
            e.Handled=true;
        };
        grip.PointerCaptureLost+=(_,_)=>draggingSplit=null;
        grip.KeyDown+=(_,e)=>
        {
            if (e.Key==Key.Escape) ShowComparison(false);
            else if (e.Key is Key.Left or Key.Right) MoveSplit(Split+(e.Key==Key.Left ? -.025 : .025));
            else return;
            e.Handled=true;
        };
        divider.Children.Add(grip);
        foreach (var caption in new[]{"Real time","Path traced"})
        {
            var badge=Surface(Label(caption,11,Fore,true),Brush("#e0161619"),5,4);
            badge.IsHitTestVisible=false;
            divider.Children.Add(badge);
        }
        Area.Children.Add(divider);
        Area.SizeChanged+=(_,_)=>PlaceSplit();
        CompareStill=ActionButton("Compare",()=>ShowComparison(!Comparing),
            "Reveal the last real-time frame on the left. The saved PNG and meter use the full path-traced image.");
        CompareStill.IsVisible=false;
    }

    private void PlaceSplit()
    {
        var r=Region();
        if (!Comparing || r.Width<=0 || r.Height<=0) return;
        double x=r.X+r.Width*Split;
        reveal.Rect=new Rect(r.X,r.Y,r.Width*Split,r.Height);
        grip.Height=r.Height;
        Canvas.SetTop(grip,r.Y);
        Canvas.SetLeft(grip,x-grip.Width/2);
        // Keep the labels away from the central region of interest and
        // hide either one as it approaches the corresponding image edge.
        for (int i=1;i<=2;++i)
        {
            var label=divider.Children[i];
            label.IsVisible=r.Height>180 && (i==1 ? x-r.X : r.Right-x)>100;
            Canvas.SetLeft(label,i==1 ? x-78 : x+12);
            Canvas.SetTop(label,r.Y+.72*r.Height-12);
        }
    }

    private void MoveSplit(double fraction)
    {
        Split=Math.Clamp(fraction,.015,.985);
        PlaceSplit();
    }

    private void ShowComparison(bool show)
    {
        show&=HasComparison;
        if (!show) draggingSplit?.Capture(null);
        before.IsVisible=divider.IsVisible=show;
        CompareStill.Content=show ? "Hide split" : "Compare";
        PlaceSplit();
    }

    // Rebuild only a split the user was already looking at. The old
    // image must never slide over a moving camera or a different light.
    private bool PrepareComparison(bool editing)
    {
        if (editing && (Comparing || restoreSplit))
        {
            ForgetComparison();
            restoreSplit=true;
        }
        return !editing && restoreSplit && compareVersion==null;
    }

    private void ForgetComparison()
    {
        restoreSplit=false;
        if (compareVersion==null) return;
        compareVersion=null;
        ShowComparison(false);
        CompareStill.IsVisible=false;
        realTime.Release();
    }

    private void MatchComparison(RenderQueue.Presentation result)
    {
        if (compareVersion==null) return;
        if (result.Request.Camera!=compareVersion || result.Frame.Stamp!=Shown.Stamp ||
            result.Frame.Camera!=Shown.Camera || result.Readings.PathSamples==0)
        {
            ForgetComparison();
            return;
        }
        if (HasComparison) return;
        image.MoveFrameTo(realTime);
        CompareStill.IsVisible=HasComparison;
        if (restoreSplit) ShowComparison(true);
        restoreSplit=false;
    }
}
