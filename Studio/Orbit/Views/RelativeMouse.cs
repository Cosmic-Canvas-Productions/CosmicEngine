using System.Runtime.InteropServices;

namespace Cosmic.Studio;

// Physical mice can keep turning after the Windows cursor reaches a display
// edge. Never warp the desktop cursor or request input from the background.
// Absolute devices and hosts with another mouse consumer keep Avalonia deltas.
internal sealed unsafe partial class RelativeMouse : IDisposable
{
    [StructLayout(LayoutKind.Sequential)]
    private struct Device
    {
        internal ushort Page,Usage;
        internal uint Flags;
        internal nint Window;
    }

    [StructLayout(LayoutKind.Sequential)]
    private struct Header
    {
        internal uint Type,Size;
        internal nint Device,Parameter;
    }

    [StructLayout(LayoutKind.Explicit,Size=24)]
    private struct Mouse
    {
        [FieldOffset(0)] internal ushort Flags;
        [FieldOffset(12)] internal int X;
        [FieldOffset(16)] internal int Y;
    }

    [StructLayout(LayoutKind.Sequential)]
    private struct Packet
    {
        internal Header Header;
        internal Mouse Mouse;
    }

    [LibraryImport("user32.dll")]
    private static partial uint GetRegisteredRawInputDevices(Device* devices,ref uint count,uint size);
    [LibraryImport("user32.dll")]
    private static partial int RegisterRawInputDevices(Device* devices,uint count,uint size);
    [LibraryImport("user32.dll")]
    private static partial uint GetRawInputData(nint handle,uint command,Packet* data,ref uint bytes,uint headerSize);

    // Registration belongs to the whole process. Don't displace a package,
    // a controller library or another window, including a whole-page claim.
    private static bool Available(nint owner)
    {
        uint count=64;
        var devices=stackalloc Device[(int)count];
        uint found=GetRegisteredRawInputDevices(devices,ref count,(uint)sizeof(Device));
        if (found>64) return false;
        for (int i=0;i<found;i++)
        {
            var d=devices[i];
            if (d.Page==1 && d.Usage is 0 or 2) return owner!=0 && d.Window==owner && d.Usage==2 && d.Flags==0;
        }
        return owner==0;
    }

    private readonly TopLevel root;
    private readonly nint handle;
    private Action<Vector>? turn;
    private Vector pending;
    private bool posted;
    internal bool Turning {get;private set;}

    private RelativeMouse(TopLevel root,nint handle,Action<Vector> turn)=>
        (this.root,this.handle,this.turn)=(root,handle,turn);

    internal static RelativeMouse? TryStart(Control view,Action<Vector> turn)
    {
        var root=TopLevel.GetTopLevel(view);
        if (!OperatingSystem.IsWindows() || root==null || root.TryGetPlatformHandle()?.Handle is not nint hwnd ||
            hwnd==0 || !Available(0)) return null;
        var device=new Device {Page=1,Usage=2,Window=hwnd};
        if (RegisterRawInputDevices(&device,1,(uint)sizeof(Device))==0) return null;
        var input=new RelativeMouse(root,hwnd,turn);
        Win32Properties.AddWndProcHookCallback(root,input.Message);
        return input;
    }

    private nint Message(nint hwnd,uint msg,nint wParam,nint lParam,ref bool handled)
    {
        const uint WM_INPUT=0x00ff,RID_INPUT=0x10000003;
        if (msg!=WM_INPUT || hwnd!=handle || wParam!=0 || turn==null) return 0;
        uint size=(uint)sizeof(Packet);
        Packet data;
        if (GetRawInputData(lParam,RID_INPUT,&data,ref size,(uint)sizeof(Header))==sizeof(Packet) &&
            data.Header.Type==0 && data.Header.Device!=0)
            Accumulate(data.Mouse.X,data.Mouse.Y,(data.Mouse.Flags&1)!=0);
        // Leave WM_INPUT unhandled for DefWindowProc's mandatory cleanup.
        return 0;
    }

    // One dispatch per batch, even with a high-polling-rate mouse. Movement
    // remains in logical pixels at the DPI of the window owning the Scene.
    internal void Accumulate(int x,int y,bool absolute)
    {
        if (turn==null) return;
        if (absolute) {Flush(); Turning=false; return;}
        if (x==0 && y==0) return;
        Turning=true;
        pending+=new Vector(x,y)/root.RenderScaling;
        if (posted) return;
        posted=true;
        Dispatch.UIThread.Post(Flush,DispatcherPriority.Input);
    }

    internal void Flush()
    {
        posted=false;
        var delta=pending;
        pending=default;
        if (delta!=default) turn?.Invoke(delta);
    }

    public void Dispose()
    {
        if (turn==null) return;
        turn=null;
        Win32Properties.RemoveWndProcHookCallback(root,Message);
        if (!Available(handle)) return;
        var remove=new Device {Page=1,Usage=2,Flags=1}; // RIDEV_REMOVE requires a null target.
        RegisterRawInputDevices(&remove,1,(uint)sizeof(Device));
    }
}
