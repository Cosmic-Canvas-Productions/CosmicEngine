using Cosmic;
using System.Runtime.CompilerServices;
using System.Runtime.InteropServices;

internal static unsafe partial class Program
{
    [StructLayout(LayoutKind.Sequential)]
    private struct UiBuffer
    {
        internal UiCommand* Commands;
        internal char* Text;
        internal uint Count,Units,Width,Height;
    }

    private sealed partial class PlayerDriver
    {
        internal UiFrame? ActiveUI=>game.PlayerBindings.Scripts.ActiveUI;
    }

    // Both player paths are single-threaded. Read only the published frame,
    // copy it before the next tick and never retain a pointer to managed data.
    private static UiFrame? UiOwner(nint context)=>GCHandle.FromIntPtr(context).Target switch
    {
        Dispatcher scripts=>scripts.ActiveUI,
        PlayerDriver driver=>driver.ActiveUI,
        _=>throw new InvalidOperationException("Inactive UI player")
    };

    [UnmanagedCallersOnly(CallConvs=[typeof(CallConvCdecl)])]
    private static int ReadUI(nint context,UiBuffer* buffer)
    {
        try
        {
            if (buffer==null || buffer->Commands==null || buffer->Text==null ||
                buffer->Count!=GameUI.CommandLimit || buffer->Units!=GameUI.TextLimit) return 1;
            var frame=UiOwner(context);
            if (frame==null) { buffer->Count=buffer->Units=0; return 0; }
            var resolved=frame.Present(checked((int)buffer->Width),checked((int)buffer->Height));
            resolved.Commands.CopyTo(new Span<UiCommand>(buffer->Commands,(int)buffer->Count));
            frame.Text.CopyTo(new Span<char>(buffer->Text,(int)buffer->Units));
            buffer->Count=(uint)frame.Commands.Length;
            buffer->Units=(uint)frame.Text.Length;
            return 0;
        }
        catch { return 1; }
    }

    [UnmanagedCallersOnly(CallConvs=[typeof(CallConvCdecl)])]
    private static int HitUI(nint context,int width,int height,float x,float y)
    {
        try { return UiOwner(context)?.Hit(width,height,x,y) ?? 0; }
        catch { return -1; }
    }
}
