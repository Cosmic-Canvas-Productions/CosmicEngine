using Cosmic.UI;
using System.Runtime.InteropServices;

namespace Cosmic.Studio;

[StructLayout(LayoutKind.Sequential)]
internal readonly record struct CanvasStatistics(double PrepareMs,double GpuMs,double CoveredPixels,
    ulong Hits,ulong Misses,ulong Evictions,uint CachedBytes,uint Entries,uint Instances,uint QuadBytes,uint MaskBytes,uint ReservedBytes);

internal sealed unsafe partial class Display
{
    [LibraryImport("CosmicNative")]
    private static partial int cosmic_view_canvas_stats(nint view,out CanvasStatistics result,uint bytes);
    internal CanvasStatistics CanvasStats()
    {
        Native.Check(cosmic_view_canvas_stats(view,out var values,(uint)sizeof(CanvasStatistics)));
        return values;
    }
}

internal sealed class ScreenDrawing(GameActions actions)
{
    internal GameActions Actions=>actions;
    internal UiFrame Frame {get;}=new(actions);
    internal int TransferBytes=>Frame.Commands.Length*64+Frame.Text.Length*2;
    internal void Update(GameSurface surface,ulong tick)
    {
        Frame.Begin(tick);
        Frame.Select(1,1);
        surface.Draw(new GameUI(Frame,tick,1));
        Frame.Finish();
    }
    internal int Resolve(int width,int height)=>Frame.Present(width,height).Commands.Length;
}
