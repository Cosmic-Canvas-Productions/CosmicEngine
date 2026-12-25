using System.Numerics;
using System.Runtime.InteropServices;

namespace Cosmic;

internal enum PhysicalKind : uint
{
    Cancel,Connect,Disconnect,PadButton,PadAxis,Key,Button,Motion,Wheel,Text,Pause
}

// See Interop/PhysicalEvent.h. Text is borrowed only for the duration of a callback.
[StructLayout(LayoutKind.Sequential)]
internal readonly struct PhysicalEvent
{
    internal readonly PhysicalKind Kind;
    internal readonly uint Device,Code;
    internal readonly int Value;
    internal readonly float X,Y,DX,DY;
    internal readonly uint Width,Height;
    internal readonly nint Text;

    internal void Apply(GameInputRouter router,UiControl? hit=null)
    {
        switch (Kind)
        {
            case PhysicalKind.Cancel: router.Cancel();break;
            case PhysicalKind.Connect: router.Connect(Device);break;
            case PhysicalKind.Disconnect: router.Disconnect(Device);break;
            case PhysicalKind.PadButton: router.PadButton(Device,(int)Code,Value!=0);break;
            case PhysicalKind.PadAxis: router.PadAxis(Device,(int)Code,(short)Value);break;
            case PhysicalKind.Key: router.Key(Code,Value!=0);break;
            case PhysicalKind.Button:
            case PhysicalKind.Motion:
                if (Width>0 && Height>0)
                {
                    float scale=Math.Min(Width/GameUI.Width,Height/GameUI.Height);
                    router.Motion(new(X/Width,Y/Height),new Vector2(DX,DY)/scale);
                }
                if (Kind==PhysicalKind.Button) router.MouseButton((int)Code,Value!=0,hit);
                break;
            case PhysicalKind.Wheel: router.Wheel(new(X,Y));break;
            case PhysicalKind.Text: router.Text(Marshal.PtrToStringUTF8(Text));break;
            case PhysicalKind.Pause: router.DiscardPulses();break;
            default: throw new InvalidDataException("Unknown physical input event");
        }
    }
}
