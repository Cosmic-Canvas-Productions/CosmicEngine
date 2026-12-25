using System.Diagnostics;
using System.Runtime.InteropServices;
using Cosmic.Tools.Packages;
using Permission=Cosmic.Tools.Packages.Permission;

namespace Cosmic.Studio;

[StructLayout(LayoutKind.Sequential)]
internal readonly record struct Isolation(uint Phase,uint Error,uint AppContainer,uint LessPrivileged,uint Capabilities,
    uint FileRead,uint FileWrite,uint Connect,uint Cleanup,uint ExitCode,uint StrictNetwork);
internal sealed record WorkerResult(byte[] Rgba,int Width,int Height,Isolation Isolation,double Milliseconds);
internal sealed class WorkerException(Isolation stats) : Exception(
    $"Worker refused · stage {stats.Phase} · Win32 0x{stats.Error:X8} · exit {stats.ExitCode:X8} · "+
    $"AppContainer {stats.AppContainer} · LPAC {stats.LessPrivileged} · capabilities {stats.Capabilities} · "+
    $"file {stats.FileRead}/{stats.FileWrite} · loopback {stats.Connect} · cleanup {stats.Cleanup}")
{
    internal Isolation Statistics=>stats;
}

internal static partial class RestrictedWorker
{
    [StructLayout(LayoutKind.Sequential)]
    private readonly record struct Result(uint Magic,uint Status,uint Bytes,uint Width,uint Height);
    [DllImport("CosmicGuard",EntryPoint="cosmic_restricted_v1",ExactSpelling=true)]
    private static extern unsafe int Run(char* scratch,char* probe,byte* executable,int binarySize,
        byte* input,int length,byte* output,int size,int limit,nint cancel,int fullWait,Result* result,Isolation* status);

    internal static Task<WorkerResult> Thumbnail(PackageStore store,string id,byte[] input,CancellationToken cancel,
        int milliseconds=10000,bool fullWait=false)=>Task.Run(()=>
    {
        var (result,output,stats,elapsed)=Execute(store,id,"cosmic.thumbnail.v1",null,input,256*256*4,
            milliseconds,cancel,fullWait);
        if (result is not {Width:>0 and <=256,Height:>0 and <=256} || result.Bytes!=result.Width*result.Height*4)
            throw new WorkerException(stats);
        Array.Resize(ref output,(int)result.Bytes);
        return new WorkerResult(output,(int)result.Width,(int)result.Height,stats,elapsed);
    },cancel);

    private static (Result Result,byte[] Output,Isolation Isolation,double Milliseconds) Execute(PackageStore store,
        string id,string protocol,string? hash,byte[] input,int capacity,int milliseconds,CancellationToken cancel,bool fullWait=false)
    {
        cancel.ThrowIfCancellationRequested();
        var set=store.Read();
        var entry=set.Resolved.Packages.Single(p=>p.Id==id);
        var tree=store.Verified(entry,cancel);
        if (!store.Allowed(set,entry).HasFlag(Permission.Worker) || tree.Native || tree.Hooks ||
            tree.Spec.Worker is not {Architecture:"win-x64"} tool || tool.Protocol!=protocol || hash!=null && hash!=entry.Hash)
            throw new InvalidOperationException("No reviewed isolated converter is available.");
        if (input.Length is 0 or >67108864) throw new ArgumentOutOfRangeException(nameof(input));
        if (capacity is <1 or >67108864) throw new ArgumentOutOfRangeException(nameof(capacity));
        if (milliseconds is <1 or >30000) throw new ArgumentOutOfRangeException(nameof(milliseconds));
        var binary=tree.FileBytes(tool.File);
        string staging=Path.Combine(store.Profile,"Cache","Restricted");
        Directory.CreateDirectory(staging);
        Cosmic.Tools.Packages.Data.Regular(staging,true);
        string check=Path.Combine(AppContext.BaseDirectory,"CosmicGuardCheck.exe");
        var output=GC.AllocateUninitializedArray<byte>(capacity);
        Result result=default;
        Isolation stats=default;
        int success;
        var start=Stopwatch.GetTimestamp();
        using var signal=new ManualResetEvent(false);
        using var registration=cancel.UnsafeRegister(static value=>((ManualResetEvent)value!).Set(),signal);
        unsafe
        {
            fixed (char* directory=staging,probe=check)
            fixed (byte* exe=binary,source=input,pixels=output)
                success=Run(directory,probe,exe,binary.Length,source,input.Length,pixels,output.Length,milliseconds,
                    signal.SafeWaitHandle.DangerousGetHandle(),fullWait ? 1 : 0,&result,&stats);
        }
        double elapsed=Stopwatch.GetElapsedTime(start).TotalMilliseconds;
        cancel.ThrowIfCancellationRequested();
        if (success!=1 || stats is not {Phase:30,AppContainer:1,LessPrivileged:1,Capabilities:0,FileRead:5,FileWrite:5,
            Connect:10013 or 10060 or 258,Cleanup:0,ExitCode:0} || (fullWait && stats.Connect==258) ||
            result is not {Magic:0x31305743,Status:0} || result.Bytes>capacity)
            throw new WorkerException(stats);
        var now=store.Read();
        if (now.Stamp!=set.Stamp || !store.Allowed(now,entry).HasFlag(Permission.Worker))
            throw new InvalidOperationException("Worker approval changed during conversion. Output discarded.");
        _=store.Verified(entry,cancel);
        return (result,output,stats,elapsed);
    }
}
