using Microsoft.Win32.SafeHandles;
using System.Runtime.InteropServices;

namespace Cosmic.Studio;

// Thread-confined one-shot timer. The worker always measures elapsed
// time on waking. The timer never counts ticks or advances the scene.
internal sealed partial class PlayDeadline : WaitHandle
{
    private readonly WaitHandle[] handles;
    private readonly AutoResetEvent changed;
    private bool highResolution;

    [LibraryImport("kernel32.dll")]
    private static partial nint CreateWaitableTimerExW(nint attributes,nint name,uint flags,uint access);
    [LibraryImport("kernel32.dll")]
    private static partial int SetWaitableTimer(nint handle,in long due,int period,nint callback,nint parameter,int resume);

    internal PlayDeadline(AutoResetEvent changed,bool allowTimer=true)
    {
        this.changed=changed;
        handles=[changed,this];
        if (!allowTimer) return;
        const uint createHighResolution=0x2, synchronize=0x100000, modifyState=0x2;
        var timer=CreateWaitableTimerExW(0,0,createHighResolution,synchronize|modifyState);
        if (timer==0) return;
        SafeWaitHandle=new SafeWaitHandle(timer,true);
        highResolution=true;
    }

    internal bool HighResolution => highResolution;

    internal void Wait(long nanoseconds)
    {
        if (nanoseconds<=0) return;
        if (highResolution)
        {
            // Negative values are relative times in 100 ns units.
            long due=-((nanoseconds+99)/100);
            if (SetWaitableTimer(SafeWaitHandle.DangerousGetHandle(),in due,0,0,0,0)!=0)
            {
                WaitAny(handles);
                return;
            }
            highResolution=false;
        }
        // Never fail a play because this machine lacks precise wakes.
        changed.WaitOne((int)((nanoseconds+999_999)/1_000_000));
    }
}
