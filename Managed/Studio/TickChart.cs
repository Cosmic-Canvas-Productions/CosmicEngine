using System.Globalization;
using System.Windows;
using System.Windows.Input;
using System.Windows.Media;

namespace Cosmic.Studio;

// One value per column, retaining narrow peaks even when the history is
// longer than the plot. A click selects the same record that was drawn.
// Keyboard navigation can still visit every original sample.
internal sealed class TickChart : FrameworkElement
{
    private static readonly CultureInfo Inv=CultureInfo.InvariantCulture;
    private static readonly Typeface Face=new("Consolas");
    private static readonly Brush Label=Color(0xFFA8B3C2), Mint=Color(0xFF77E4C8),
        Amber=Color(0xFFFFBD75), Alert=Color(0xFFFF8296), Area=Color(0x242FBEA1), Paper=Color(0xFF101419);
    private static readonly Pen GridLine=Line(Color(0xFF27313A),1), Curve=Line(Mint,1.3),
        CursorLine=Line(Color(0xBBB9CBDB),1), BudgetLine=Line(Amber,1,true),
        GenerationLine=Line(Color(0xFF59718C),1,true), FocusLine=Line(Mint,1);
    private const double MarginLeft=62, MarginRight=13, MarginTop=13, MarginBottom=23;
    private const double Budget=1e9/120;
    private readonly int[] maxima=new int[Project.ProfileHistory];
    private readonly byte[] flags=new byte[Project.ProfileHistory];
    private TickSample[] samples=[];
    private int count, selected, columns;
    private double ceiling;
    internal int AboveScale { get; private set; }
    internal string Unit=>ceiling<1_000_000 ? "µs" : ceiling<1_000_000_000 ? "ms" : "s";
    private double UnitSize=>ceiling<1_000_000 ? 1e3 : ceiling<1_000_000_000 ? 1e6 : 1e9;

    internal event Action<int>? Picked;
    internal int Columns=>columns;
    internal int IndexAt(double x)=>columns==0 ? -1 :
        maxima[(int)Math.Round(Math.Clamp((x-MarginLeft)/PlotWidth,0,1)*(columns-1))];
    internal double X(int column)=>MarginLeft+PlotWidth*(columns<=1 ? .5 : column/(columns-1d));
    private double PlotWidth=>Math.Max(1,ActualWidth-MarginLeft-MarginRight);

    private static Brush Color(uint argb)
    {
        var brush=new SolidColorBrush(System.Windows.Media.Color.FromArgb(
            (byte)(argb>>24),(byte)(argb>>16),(byte)(argb>>8),(byte)argb));
        brush.Freeze();
        return brush;
    }

    private static Pen Line(Brush brush,double thickness,bool broken=false)
    {
        var pen=new Pen(brush,thickness) { LineJoin=PenLineJoin.Round };
        if (broken) pen.DashStyle=DashStyles.Dash;
        pen.Freeze();
        return pen;
    }

    internal void Update(TickSample[] data,int length,int choice,ulong scaleTo)
    {
        samples=data;
        count=length;
        selected=choice;
        // A readable vertical scale for both long stalls and short ticks.
        double target=Math.Max(1000d,scaleTo*1.07);
        double unit=Math.Pow(10,Math.Floor(Math.Log10(target)));
        ceiling=Math.Ceiling(target/unit*2)*unit/2;
        AboveScale=0;
        for (int i=0;i<length;++i) if (data[i].TotalNs>ceiling) ++AboveScale;
        Bucket();
        InvalidateVisual();
    }

    internal void Inspect(int choice)
    {
        selected=choice;
        InvalidateVisual();
    }

    protected override void OnRenderSizeChanged(SizeChangedInfo info)
    {
        base.OnRenderSizeChanged(info);
        Bucket();
    }

    private void Bucket()
    {
        columns=Math.Min(count,(int)PlotWidth);
        if (columns==0) return;
        for (int col=0;col<columns;col++)
        {
            int from=col*count/columns, to=(col+1)*count/columns;
            int highest=from;
            byte marks=0;
            for (int n=from;n<to;n++)
            {
                ref readonly var value=ref samples[n];
                if (value.TotalNs>samples[highest].TotalNs) highest=n;
                if (value.FailedStage!=TickStage.Complete) marks|=1;
                if (n>0 && value.Generation!=samples[n-1].Generation) marks|=2;
            }
            maxima[col]=highest;
            flags[col]=marks;
        }
    }

    protected override void OnMouseLeftButtonDown(MouseButtonEventArgs e)
    {
        base.OnMouseLeftButtonDown(e);
        int hit=IndexAt(e.GetPosition(this).X);
        if (hit<0) return;
        Focus();
        Picked?.Invoke(hit);
        e.Handled=true;
    }

    protected override void OnKeyDown(KeyEventArgs e)
    {
        base.OnKeyDown(e);
        if (count==0) return;
        int n=e.Key switch { Key.Home=>0, Key.End=>count-1, Key.Left=>Math.Max(0,selected-1),
            Key.Right=>Math.Min(count-1,selected+1), _=>-1 };
        if (n<0) return;
        Picked?.Invoke(n);
        e.Handled=true;
    }

    protected override void OnGotKeyboardFocus(KeyboardFocusChangedEventArgs e)
    {
        base.OnGotKeyboardFocus(e);
        InvalidateVisual();
    }

    protected override void OnLostKeyboardFocus(KeyboardFocusChangedEventArgs e)
    {
        base.OnLostKeyboardFocus(e);
        InvalidateVisual();
    }

    protected override void OnRender(DrawingContext dc)
    {
        base.OnRender(dc);
        dc.DrawRectangle(Brushes.Transparent,IsKeyboardFocused ? FocusLine : null,new Rect(RenderSize));
        if (columns==0 || ActualHeight<65 || ActualWidth<200) return;
        double right=ActualWidth-MarginRight,bottom=ActualHeight-MarginBottom;
        double height=bottom-MarginTop;
        double Y(double time)=>bottom-height*Math.Min(1,time/ceiling);
        Point At(int i)=>new(X(i),Y(samples[maxima[i]].TotalNs));
        double scale=VisualTreeHelper.GetDpi(this).PixelsPerDip;
        void Text(string s,Brush color,double x,double y,double alignment=0)
        {
            var label=new FormattedText(s,Inv,FlowDirection.LeftToRight,Face,11.5,color,scale);
            dc.DrawText(label,new Point(x-alignment*label.Width,y-label.Height/2));
        }
        for (int step=0;step<=4;step++)
        {
            double value=ceiling*step/4, y=Y(value);
            dc.DrawLine(GridLine,new(MarginLeft,y),new(right,y));
            if (Budget<ceiling && Math.Abs(Y(Budget)-y)<13) continue;
            double axis=value/UnitSize;
            string label=axis.ToString(axis>=100_000 ? "0.#E+0" : axis>=1000 ? "0.#" : "0.##",Inv);
            Text(label,Label,MarginLeft-9,y,1);
        }
        if (Budget<ceiling)
        {
            double y=Y(Budget);
            dc.DrawLine(BudgetLine,new(MarginLeft,y),new(right,y));
            Text(Unit=="s" ? "0.0083" : "8.33",Amber,MarginLeft-9,y,1);
        }
        var shape=new StreamGeometry();
        using (var context=shape.Open())
        {
            context.BeginFigure(new(X(0),bottom),true,true);
            context.LineTo(At(0),false,false);
            for (int col=1;col<columns;col++) context.LineTo(At(col),true,true);
            context.LineTo(new(X(columns-1),bottom),false,false);
        }
        shape.Freeze();
        dc.DrawGeometry(Area,Curve,shape);
        for (int col=0;col<columns;col++)
        {
            if ((flags[col]&2)!=0)
                dc.DrawLine(GenerationLine,new(X(col),MarginTop),new(X(col),bottom));
            if ((flags[col]&1)!=0) dc.DrawEllipse(Alert,null,new(X(col),MarginTop-5),2.6,2.6);
            ref readonly var peak=ref samples[maxima[col]];
            if (peak.TotalNs>ceiling)
            {
                double x=X(col);
                var edge=peak.OverBudget ? BudgetLine.Brush : Curve.Brush;
                // The raw time and the selected index remain untouched.
                // A cap at the top of the column marks a clipped peak.
                dc.DrawRectangle(edge,null,new Rect(x-3,MarginTop-1.5,6,3));
            }
            else if (peak.OverBudget) dc.DrawEllipse(Amber,null,At(col),2,2);
        }
        if (selected>=0 && selected<count)
        {
            int col=((selected+1)*columns-1)/count;
            double x=X(col);
            ref readonly var item=ref samples[selected];
            var point=new Point(x,Y(item.TotalNs));
            dc.DrawLine(CursorLine,new(x,MarginTop),new(x,bottom));
            dc.DrawEllipse(Paper,null,point,5,5);
            dc.DrawEllipse(item.FailedStage!=TickStage.Complete ? Alert : item.OverBudget ? Amber : Mint,null,point,3.8,3.8);
        }
        string Number(int n)=>"#"+samples[n].Sequence.ToString(Inv);
        if (count==1) Text(Number(0),Label,X(0),bottom+13,.5);
        else
        {
            Text(Number(0),Label,MarginLeft,bottom+13);
            if (columns>8) Text(Number(maxima[columns/2]),Label,X(columns/2),bottom+13,.5);
            Text(Number(count-1),Label,right,bottom+13,1);
        }
    }

}
