using Avalonia.Automation;
using Cosmic.UI;

namespace Cosmic.Studio;

internal sealed class ScreenCanvas : Control
{
    private readonly ScreenPreview preview;
    private readonly DesignerPane pane;
    private static readonly IBrush blue=Brush("#71CAFF"),gold=Brush("#FFD27A");
    private readonly record struct Gesture(IPointer Pointer,string Id,Point Point,Box Bounds,long Version,bool Resize);
    private Gesture? gesture;
    private Vector delta;
    private int focus=-1;
    internal bool Testing {get;private set;}
    internal ScreenCanvas(ScreenPreview preview,DesignerPane pane)
    {
        this.preview=preview;
        this.pane=pane;
        Focusable=ClipToBounds=true;
        AutomationProperties.SetName(this,"Screen canvas. Drag an element or its lower right handle. Use the arrow keys to move.");
        PointerPressed+=Begin;
        PointerMoved+=Move;
        PointerReleased+=End;
        PointerCaptureLost+=(_,_)=>Cancel();
        KeyDown+=KeyInput;
    }
    internal void Test(bool enabled)
    {
        Cancel();
        Testing=enabled;
        focus=enabled ? preview.FocusNext(-1,false) : -1;
        Focus();
        InvalidateVisual();
    }
    internal void Cancel()
    {
        var old=gesture;
        gesture=null;
        delta=default;
        if (old?.Pointer.Captured==this) old.Value.Pointer.Capture(null);
        InvalidateVisual();
    }
    private int Index
    {
        get
        {
            if (preview.Source is not {} component) return -1;
            if (Testing) return focus<component.Count ? focus : -1;
            for (int i=0;i<component.Count;i++) if (component.Id(i)==pane.Selected) return i;
            return -1;
        }
    }
    private void Invoke(int i)
    {
        if (preview.Source is not {} source || i<0 || i>=source.Count) return;
        focus=i;
        InvalidateVisual();
        pane.Activate(source.Id(i),source.Style(i).Action);
    }
    private void KeyInput(object? sender,KeyEventArgs e)
    {
        if (e.Key==Key.Escape) {if (Testing) pane.ToggleTest();else Cancel();}
        else if (Testing)
        {
            if (e.Key is Key.Return or Key.Space) Invoke(focus);
            else if (e.Key is Key.Tab or Key.Left or Key.Up or Key.Down or Key.Right)
            {
                focus=preview.FocusNext(focus,e.Key is Key.Left or Key.Up || e.KeyModifiers.HasFlag(KeyModifiers.Shift));
                InvalidateVisual();
            }
            else return;
        }
        else if (e.Key==Key.Delete) pane.Remove();
        else if (e.Key is Key.Left or Key.Up or Key.Down or Key.Right && Index>0)
        {
            int amount=e.KeyModifiers.HasFlag(KeyModifiers.Shift) ? 10 : 1;
            int x=e.Key==Key.Left ? -amount : e.Key==Key.Right ? amount : 0;
            int y=e.Key==Key.Up ? -amount : e.Key==Key.Down ? amount : 0;
            pane.Move(pane.Selected,preview.Region(Index).Area,x,y,e.KeyModifiers.HasFlag(KeyModifiers.Alt),pane.Version);
        }
        else return;
        e.Handled=true;
    }
    private void Begin(object? sender,PointerPressedEventArgs e)
    {
        if (preview.Source is not {} source || gesture!=null || !e.GetCurrentPoint(this).Properties.IsLeftButtonPressed) return;
        Focus();
        e.Handled=true;
        var pt=e.GetPosition(this);
        if (Testing) {Invoke(preview.Target((float)pt.X,(float)pt.Y));return;}
        int found=Index;
        var current=found>0 ? preview.Region(found).Area : default;
        bool resize=found>0 && Math.Abs(pt.X-current.Right)<13 && Math.Abs(pt.Y-current.Bottom)<13;
        if (!resize)
        {
            found=-1;
            for (int i=source.Count-1;i>=0;i--)
                if (preview.Region(i).Visible.Contains((float)pt.X,(float)pt.Y)) {found=i;break;}
        }
        if (found<0) return;
        string id=source.Id(found);
        pane.Select(id);
        if (found==0 || !pane.Editable || id!=pane.Selected) return;
        gesture=new(e.Pointer,id,pt,preview.Region(found).Area,pane.Version,resize);
        e.Pointer.Capture(this);
    }
    private void Move(object? sender,PointerEventArgs e)
    {
        if (gesture is not {} initial || initial.Pointer!=e.Pointer) return;
        var distance=e.GetPosition(this)-initial.Point;
        double snap=e.KeyModifiers.HasFlag(KeyModifiers.Shift) ? 8 : 1;
        delta=new(Math.Round(distance.X/snap)*snap,Math.Round(distance.Y/snap)*snap);
        InvalidateVisual();
        e.Handled=true;
    }
    private void End(object? sender,PointerReleasedEventArgs e)
    {
        if (gesture is not {} initial || initial.Pointer!=e.Pointer) return;
        Move(sender,e);
        var distance=delta;
        Cancel();
        if (distance.Length>=1)
            pane.Move(initial.Id,initial.Bounds,(float)distance.X,(float)distance.Y,initial.Resize,initial.Version);
        e.Handled=true;
    }
    public override void Render(DrawingContext dc)
    {
        base.Render(dc);
        dc.FillRectangle(Brushes.Transparent,new(Bounds.Size));
        if (preview.Source==null || preview.Error!=null) return;
        if (!Testing)
            dc.DrawRectangle(null,new Pen(Brush("#536366"),1,DashStyle.Dash),
                new Rect(22,22,Math.Max(0,Bounds.Width-44),Math.Max(0,Bounds.Height-44)));
        int i=Index;
        if (i<0) return;
        var bounds=preview.Region(i);
        var r=Testing ? bounds.Visible : bounds.Area;
        var box=new Rect(r.X,r.Y,r.Width,r.Height);
        if (gesture is {} drag)
        {
            dc.DrawRectangle(null,new Pen(Muted,1,DashStyle.Dash),box);
            box=drag.Resize ? new(box.X,box.Y,Math.Max(1,box.Width+delta.X),Math.Max(1,box.Height+delta.Y)) :
                box.Translate(delta);
        }
        dc.DrawRectangle(null,new Pen(Testing ? gold : blue,Testing ? 4 : 2),box);
        if (!Testing && i>0)
        {
            dc.DrawRectangle(blue,new Pen(Inset,1),new Rect(box.Right-6,box.Bottom-6,12,12));
            var rule=preview.Source.Rule(i);
            dc.DrawEllipse(blue,new Pen(Inset,1),new Point(box.X+box.Width*rule.PivotX,box.Y+box.Height*rule.PivotY),5,5);
        }
    }
}
