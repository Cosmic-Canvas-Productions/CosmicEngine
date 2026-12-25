using Cosmic;
using System.Runtime.CompilerServices;
using System.Runtime.InteropServices;

internal static unsafe partial class Program
{
    [StructLayout(LayoutKind.Sequential)]
    private readonly record struct InputDriver(nint Context,nint Submit,uint SpaceBound,uint HoldFrames);

    [LibraryImport(Library,StringMarshalling=StringMarshalling.Utf8)]
    private static partial int cosmic_player_run_workers(string scene,string catalog,string? capture,string? cache,string? csv,
        in Settings settings,delegate* unmanaged[Cdecl]<nint,Native.Call*,int> callback,nint context,
        out Report report,byte* error,uint length,string? telemetryPath,InputDriver* input,uint workers);

    [LibraryImport(Library,StringMarshalling=StringMarshalling.Utf8)]
    private static partial int cosmic_player_run_configured(string scene,string catalog,string? capture,string? cache,string? csv,
        in Settings settings,delegate* unmanaged[Cdecl]<nint,Native.Call*,int> callback,nint context,
        out Report report,byte* error,uint length,string? telemetryPath,InputDriver* input,uint workers,in WindowOptions window);

    // SDL is the event source. The managed provider owns the full input sample through
    // script dispatch, recording and replay. Native code only borrows its compact prefix.
    private sealed class PlayerInput(GameActions actions,Dispatcher scripts,PlayerDriver? driver,
                                    InputRun[] authored,InputReplay? replay,bool testEvents)
    {
        private readonly GameInputRouter router=new(actions);
        private int run;
        private TickInput Scheduled(ulong tick)
        {
            while (run<authored.Length && tick>(ulong)authored[run].End) run++;
            if (run==authored.Length) return default;
            ulong previous=run==0 ? 0 : (ulong)authored[run-1].End;
            return tick==previous+1 ? authored[run].First : authored[run].Held;
        }
        internal Exception? Failure {get; private set;}
        private ulong? generation;
        private uint holdFrames,heldTicks,presses,releases;

        internal InputDriver Describe(GCHandle handle,uint hold)
        {
            holdFrames=hold;
            if (sizeof(InputDriver)!=24 || sizeof(PhysicalEvent)!=48)
                throw new InvalidOperationException("Mismatched Player input ABI");
            bool space=actions.Buttons.Concat(actions.Movement).Any(a=>a.Controls.Contains("Key.Space"));
            return new(GCHandle.ToIntPtr(handle),
                (nint)(delegate* unmanaged[Cdecl]<nint,PhysicalEvent*,ulong,CompactTick*,int>)&Submit,
                space ? 1u : 0u,hold);
        }

        internal void VerifyHold()
        {
            if (holdFrames==0) return;
            if (heldTicks!=4*holdFrames || presses!=1 || releases!=1)
                throw new InvalidDataException($"Window hold delivered {heldTicks} ticks, {presses} presses and {releases} releases");
            Console.WriteLine($"Window hold ticks={heldTicks} presses={presses} releases={releases}");
        }

        [UnmanagedCallersOnly(CallConvs=[typeof(CallConvCdecl)])]
        private static int Submit(nint context,PhysicalEvent* item,ulong tick,CompactTick* compact)
        {
            PlayerInput? source=null;
            try
            {
                source=GCHandle.FromIntPtr(context).Target as PlayerInput;
                if (source==null) return -1;
                return source.Process(item,tick,compact);
            }
            catch (Exception error)
            {
                if (source!=null) source.Failure??=error;
                return -1;
            }
        }

        private int Process(PhysicalEvent* item,ulong tick,CompactTick* compact)
        {
            if (replay==null && (authored.Length==0 || testEvents))
            {
                if (driver==null) scripts.ApplyInputRequests(router);
                else driver.ApplyInputRequests(router);
            }
            if (driver!=null && generation!=driver.Generation)
            {
                if (generation.HasValue) router.ReleasePointer();
                generation=driver.Generation;
            }
            if (item!=null)
            {
                UiControl? hit=null;
                bool handled=item->Kind==PhysicalKind.Key && (router.WaitingForBinding!=null ||
                    router.Bound((int)item->Code));
                if (item->Kind is PhysicalKind.Button or PhysicalKind.Key && item->Value!=0)
                {
                    var frame=driver==null ? scripts.ActiveUI : driver.ActiveUI;
                    if (frame!=null && item->Kind==PhysicalKind.Button && item->Code==1 &&
                        item->Width>0 && item->Height>0)
                    {
                        int w=checked((int)item->Width),h=checked((int)item->Height);
                        hit=UiTarget.Find(frame.Present(w,h).Targets,w,h,item->X,item->Y);
                    }
                    if (frame!=null && item->Kind==PhysicalKind.Key && item->Code is 41 or 44 or 62 or 63 or 64 or 72)
                    {
                        var focus=UiTarget.Focus(frame.Targets);
                        handled|=focus.Mode==UiInputMode.Modal || focus.OwnsKeyboard;
                    }
                }
                item->Apply(router,hit);
                return hit is {} target ? Math.Max(1,target.Action) : handled ? 1 : 0;
            }
            if (compact==null || tick==0) return -1;
            TickInput sample=replay!=null ? replay[checked((int)(tick-1))] :
                authored.Length!=0 && !testEvents ? Scheduled(tick) : router.Advance();
            if (testEvents && authored.Length!=0 && (tick>(ulong)authored[^1].End || sample!=Scheduled(tick)))
                throw new InvalidDataException($"Window events differ from the expected input at tick {tick}.");
            if (holdFrames!=0)
                foreach (var hit in sample.Interactions)
                {
                    if (hit.Pressed) ++presses;
                    if (hit.Released) ++releases;
                    if (hit.Down) ++heldTicks;
                }
            *compact=sample.Compact;
            if (driver==null) scripts.PendingInput=sample;
            else driver.PendingInput=sample;
            return 0;
        }
    }
}
