using Cosmic;
using System.Runtime.CompilerServices;
using System.Runtime.InteropServices;

[assembly: DefaultDllImportSearchPaths(DllImportSearchPath.AssemblyDirectory | DllImportSearchPath.System32)]
[assembly: GameAction(1, "Dispatch", "Key.Space", "Mouse.Left", "Pad.South")]
[assembly: GameAction(2, "Reset", "Key.R", "Mouse.Middle", "Pad.North")]

namespace Switchyard;

// One blittable view of the entire playfield. An empty cart has Actor == 0.
// The slot is a rendering resource. A later actor may reuse it.
[StructLayout(LayoutKind.Sequential)]
internal struct Checkpoint
{
    internal ulong Tick, First;
    internal uint Version, Period, Pattern, Elapsed, Gate, Routes;
}

[StructLayout(LayoutKind.Sequential)]
internal struct Cart
{
    internal ulong Actor;
    internal uint Age, Route;
}

[InlineArray(12)]
internal struct Slots
{
    private Cart first;
}

[StructLayout(LayoutKind.Sequential)]
internal struct Frame
{
    internal Checkpoint State;
    internal uint Phase, Delivered, Matched, Score, Next, Countdown;
    internal Slots Carts;
}

internal static partial class Native
{
    [LibraryImport("Switchyard")]
    internal static partial uint sy_version();
    [LibraryImport("Switchyard")]
    internal static partial uint sy_open(uint period, uint pattern, out nint game, out Frame frame);
    [LibraryImport("Switchyard")]
    internal static partial uint sy_step(Session game, ulong tick, uint gate, uint pressed, out Frame frame);
    [LibraryImport("Switchyard")]
    internal static partial void sy_close(nint game);
}

internal sealed class Session : SafeHandle
{
    internal Session(uint period, uint pattern, out Frame frame) : base(0, true)
    {
        if (Unsafe.SizeOf<Frame>() != 256 || Unsafe.SizeOf<Checkpoint>() != 40 ||
            Unsafe.SizeOf<Cart>() != 16 || Marshal.OffsetOf<Frame>(nameof(Frame.Carts)) != 64 ||
            Native.sy_version() != 1)
            throw new InvalidOperationException("Incompatible Switchyard module");
        NativeBindings.Prepare(typeof(Native));
        uint status = Native.sy_open(period,pattern,out var ptr,out frame);
        if (status != 0 || ptr == 0) throw new InvalidOperationException($"Could not open Switchyard ({status})");
        SetHandle(ptr);
    }

    public override bool IsInvalid => handle == 0;
    protected override bool ReleaseHandle()
    {
        Native.sy_close(handle);
        return true;
    }
}

// One simulation per play. All components sign up in OnStart. Whichever
// runs first in a fixed update advances the clock. Everyone, including
// the controller, sees the same read-only frame regardless of scene order.
internal sealed class Dispatch : IDisposable
{
    private Session? session;
    private Frame frame;
    private uint registered;
    private const int Roles = 30; // carts, receipts, turnout, selector, clock and 3 drums
    private const uint Required = (1u << Roles) - 1;

    internal ref readonly Frame Open(int period, int pattern)
    {
        if (session != null) throw new InvalidOperationException("Duplicate Switchyard controller");
        session = new Session((uint)period,(uint)pattern,out frame);
        return ref frame;
    }

    internal void Register(int index)
    {
        if ((uint)index >= Roles || (registered & (1u << index)) != 0)
            throw new InvalidOperationException("Duplicate or invalid Switchyard slot");
        registered |= 1u << index;
    }

    internal ref readonly Frame Initial()
    {
        if (session == null || registered != Required)
            throw new InvalidOperationException("Switchyard needs a controller, turnout, selector, clock, 3 display drums, 12 carts and 12 signals");
        return ref frame;
    }

    internal ref readonly Frame Read(ScriptContext item)
    {
        ulong tick = item.Time.Tick;
        if (tick != frame.State.Tick)
        {
            if (session == null) throw new InvalidOperationException("No Switchyard session");
            uint gate = item.Move.Y > .5f ? 1u : item.Move.Y < -.5f ? 3u : 2u;
            uint presses = (item.Buttons.Pressed(1) ? 1u : 0u) | (item.Buttons.Pressed(2) ? 2u : 0u);
            uint status = Native.sy_step(session,tick,gate,presses,out frame);
            if (status != 0) throw new InvalidOperationException($"Switchyard tick {tick} failed ({status})");
        }
        return ref frame;
    }

    public void Dispose() => session?.Dispose();
}
