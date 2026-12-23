using System.Diagnostics;
using Avalonia.VisualTree;

namespace Cosmic.Studio;

// Sample the published BGRA buffer while its render-queue reservation is
// still valid. Keep counts only. No bitmap lock or second GPU copy.
internal sealed class DisplayHistogram
{
    internal const int Bins=128;
    internal readonly int[] Red=new int[Bins],Green=new int[Bins],Blue=new int[Bins],Luma=new int[Bins];
    internal int Samples {get;private set;}
    internal int Black {get;private set;}
    internal int White {get;private set;}
    internal int Peak {get;private set;}
    internal CameraExposure Exposure {get;private set;}
    internal long Updated {get;private set;}

    internal void Measure(ReadOnlySpan<uint> pixels,int width,int height,CameraExposure exposure,long timestamp)
    {
        Array.Clear(Red);
        Array.Clear(Green);
        Array.Clear(Blue);
        Array.Clear(Luma);
        Samples=Black=White=Peak=0;
        // A fixed screen-space grid with staggered rows avoids flicker as
        // the meter refreshes. Visit at most 128 × 72 samples at any size.
        int dx=(width+127)/128,dy=(height+71)/72;
        uint phase=0;
        for (int y=dy/2;y<height;y+=dy)
        {
            var row=pixels.Slice(y*width,width);
            phase=unchecked(phase+0x9e3779b9u);
            int start=(int)(((ulong)phase*(uint)dx)>>32);
            for (int x=start;x<width;x+=dx)
            {
                uint packed=row[x];
                int r=(int)(packed>>16)&255,g=(int)(packed>>8)&255,b=(int)packed&255;
                // Rec. 709 luma on the displayed code values, after tone
                // mapping, optics and the Game HUD.
                int luma=(54*r+183*g+19*b+128)>>8;
                ++Red[r>>1];
                ++Green[g>>1];
                ++Blue[b>>1];
                ++Luma[luma>>1];
                if (luma<=4) ++Black;
                if (luma>=251) ++White;
                ++Samples;
            }
        }
        for (int i=0;i<Bins;++i)
            Peak=Math.Max(Peak,Math.Max(Math.Max(Red[i],Green[i]),Math.Max(Blue[i],Luma[i])));
        Exposure=exposure;
        Updated=timestamp;
    }
}

internal sealed partial class WorldView
{
    internal readonly DisplayHistogram Histogram=new();
    private void MeasureImage(RenderQueue.Presentation result)
    {
        if (Settings.Shading!=Shading.Lit) return;
        // Keep the final stopped frame even if it immediately follows a
        // moving one. Limit continuous previews to ten samples per second.
        bool moving=session.Player.Stream.Running || Navigating || result.Request.Lighting!=null ||
            result.Request.Gesture.Object!=0;
        if (moving && Histogram.Updated!=0 &&
            Stopwatch.GetElapsedTime(Histogram.Updated,LastPresented).TotalMilliseconds<100) return;
        result.Pixels.Read((Histogram,renderWidth,renderHeight,result.Exposure,LastPresented),
            static (pixels,state)=>state.Histogram.Measure(pixels,state.renderWidth,state.renderHeight,
                                                          state.Exposure,state.LastPresented));
    }
}

internal sealed partial class LightingPane
{
    private readonly TextBlock meterSource=Label("",12,Fore,true);
    private readonly TextBlock meterValue=Label("",12,Muted);
    private readonly TextBlock blacks=Label("",12,Muted),whites=Label("",12,Muted);
    private readonly HistogramPlot graph=new(){Height=58};
    private readonly DispatcherTimer meterClock=new(){Interval=TimeSpan.FromMilliseconds(125)};
    private long measuredAt;
    internal DisplayHistogram? Reading=>graph.Data;

    private Control ExposureGraph()
    {
        var row=Column(Across("*,Auto",meterSource,meterValue),graph,Across("*,Auto",blacks,whites));
        row.Spacing=3;
        var panel=Surface(row,Strip,8,5);
        var page=pages["Camera"].Frame;
        meterClock.Tick+=(_,_)=>UpdateGraph();
        void Active()
        {
            if (closed || !Root.IsAttachedToVisualTree() || !page.IsEffectivelyVisible)
            {
                meterClock.Stop();
                graph.Data=null;
                return;
            }
            UpdateGraph();
            meterClock.Start();
        }
        Root.AttachedToVisualTree+=(_,_)=>Active();
        Root.DetachedFromVisualTree+=(_,_)=>meterClock.Stop();
        page.PropertyChanged+=(_,e)=>{if (e.Property==Visual.IsVisibleProperty) Active();};
        Root.PropertyChanged+=(_,e)=>{if (e.Property==Visual.IsVisibleProperty) Active();};
        return panel.Hint("The colors show the displayed RGB channels. White shows luma. Height uses a square root scale. Black and white count samples at or below 4 and at or above 251. EV100 is measured before bias.");
    }

    private void UpdateGraph()
    {
        var view=CameraView();
        var data=view is {Loaded:true,Failed:false} && view.Histogram.Samples>0 ? view.Histogram : null;
        if (data!=null && graph.Data==data && measuredAt==data.Updated) return;
        graph.Data=data;
        graph.InvalidateVisual();
        if (data==null)
        {
            meterSource.Text="Waiting for a lit frame";
            meterValue.Text=blacks.Text=whites.Text="";
            return;
        }
        measuredAt=data.Updated;
        var reading=data.Exposure;
        meterSource.Text=view!.Game ? "Game" : "Scene";
        meterValue.Text=reading.Automatic==0 ? $"Manual   ·   EV100 {reading.Ev100:0.00}" :
            $"EV100 {reading.Ev100:0.00}   ·   Target {reading.Target:0.00}";
        blacks.Text=$"Black {100.0*data.Black/data.Samples:0.0}%";
        whites.Text=$"White {100.0*data.White/data.Samples:0.0}%";
    }

    private sealed class HistogramPlot:Control
    {
        internal DisplayHistogram? Data;
        private static readonly Pen GridLine=new(Brush("#365E708A"));
        private static readonly Pen Red=new(Brush("#EBFF726F"),1.15),Green=new(Brush("#EB6BE1AD"),1.15),
            Blue=new(Brush("#EB79A9FF"),1.15),White=new(Brush("#E6F3F4FC"),1.3);
        private static readonly IBrush RedArea=Brush("#36FF716C"),GreenArea=Brush("#366ADD9D"),BlueArea=Brush("#4380A6FF");

        public override void Render(DrawingContext dc)
        {
            double w=Bounds.Width,h=Bounds.Height;
            if (w<2 || h<4) return;
            dc.FillRectangle(Inset,new Rect(Bounds.Size));
            for (int i=1;i<4;i++) dc.DrawLine(GridLine,new(i*w/4,0),new(i*w/4,h));
            dc.DrawLine(GridLine,new(0,h/2),new(w,h/2));
            if (Data is not {Peak:>0} data) return;
            double scale=(h-4)/Math.Sqrt(data.Peak);
            void Trace(int[] bins,Pen pen,IBrush? fill)
            {
                var path=new StreamGeometry();
                using (var ctx=path.Open())
                {
                    Point At(int i)=>new(1+i*(w-2)/(bins.Length-1),h-1-Math.Sqrt(bins[i])*scale);
                    ctx.BeginFigure(At(0),fill!=null);
                    for (int i=1;i<bins.Length;i++) ctx.LineTo(At(i));
                    if (fill!=null) {ctx.LineTo(new(w-1,h-1));ctx.LineTo(new(1,h-1));}
                    ctx.EndFigure(fill!=null);
                }
                dc.DrawGeometry(fill,pen,path);
            }
            Trace(data.Red,Red,RedArea);
            Trace(data.Green,Green,GreenArea);
            Trace(data.Blue,Blue,BlueArea);
            Trace(data.Luma,White,null);
        }
    }
}
