using System.Runtime.CompilerServices;
using System.Runtime.InteropServices;

namespace Cosmic;

/// <summary>
/// Read one snapshot on the script thread, calculate using only copied values,
/// then apply results on the script thread in query order. Each call receives
/// its own copy of the job. Keep TryRead and Compute free of side effects.
/// Compute may run concurrently and must never access the live project,
/// game statics, callbacks or shared mutable state.
/// </summary>
public interface ISceneJob<TInput,TResult> where TInput:unmanaged where TResult:unmanaged
{
    bool TryRead(SceneItem item,out TInput input);
    TResult Compute(in TInput input);
    void Apply(SceneItem item,in TResult result);
}

/// <summary>Rows accepted by the job and the maximum concurrent ranges available to this run.</summary>
public readonly record struct SceneJobResult(int Count,int Lanes);

/// <summary>
/// A reusable, bounded job buffer. Allocate once per driver, then use from
/// Start, Ready or fixed updates. Jobs always join before returning. If a
/// read or computation fails, no Apply call runs. An error in Apply aborts
/// the enclosing scene transaction when allowed to escape the callback.
/// </summary>
public sealed unsafe class SceneBatch<TJob,TInput,TResult>
    where TJob:unmanaged,ISceneJob<TInput,TResult>
    where TInput:unmanaged where TResult:unmanaged
{
    private readonly TInput[] inputs;
    private readonly TResult[] results;
    private readonly SceneHandle[] targets;
    private readonly Action<int,int> calculate;
    private readonly object failureLock=new();
    private TJob prototype;
    private int running;
    private int firstFailure;
    private Exception? problem;

    public int Capacity=>targets.Length;
    public int Grain {get;}

    public SceneBatch(int capacity,int grain=128)
    {
        if (capacity is <1 or >Project.MaximumSceneObjects) throw new ArgumentOutOfRangeException(nameof(capacity));
        if (grain<1) throw new ArgumentOutOfRangeException(nameof(grain));
        inputs=new TInput[capacity];
        results=new TResult[capacity];
        targets=new SceneHandle[capacity];
        Grain=grain;
        calculate=Compute;
    }

    public SceneJobResult Run(SceneQuery selection,TJob job)
    {
        if (Interlocked.Exchange(ref running,1)!=0)
            throw new InvalidOperationException("This scene batch is already running.");
        int count=0;
        try
        {
            var scene=selection.Source;
            while (selection.MoveNext())
            {
                var item=selection.Current;
                var reader=job;
                if (!reader.TryRead(item,out var sample)) continue;
                if (count==Capacity)
                    throw new InvalidOperationException($"Scene batch exceeds {Capacity:N0} rows at object {item.Id}.");
                targets[count]=item.Handle;
                inputs[count++]=sample;
            }
            if (count==0) return default;
            prototype=job;
            firstFailure=count;
            uint lanes;
            var handle=GCHandle.Alloc(calculate);
            try
            {
                Native.Check(Native.SceneJobs.cosmic_gameplay_calculate(scene.Generation,(uint)count,(uint)Grain,
                    &Native.SceneJobs.Dispatch,GCHandle.ToIntPtr(handle),out lanes));
            }
            finally { handle.Free(); }
            if (problem!=null)
                throw new InvalidOperationException($"Scene computation failed at row {firstFailure}, object {targets[firstFailure].Id}.",problem);
            for (int i=0;i<count;++i)
            {
                var writer=job;
                writer.Apply(scene.Get(targets[i]),in results[i]);
            }
            return new(count,(int)lanes);
        }
        finally
        {
            Array.Clear(targets,0,count);
            problem=null;
            Volatile.Write(ref running,0);
        }
    }

    private void Compute(int first,int count)
    {
        // Keep the earliest failing row deterministic even when a worker
        // evaluating a later chunk reports an exception first.
        for (int i=first;i<first+count;++i)
        {
            var worker=prototype;
            try { results[i]=worker.Compute(in inputs[i]); }
            catch (Exception ex)
            {
                lock (failureLock)
                    if (i<firstFailure) { firstFailure=i; problem=ex; }
                return;
            }
        }
    }
}


internal static unsafe partial class Native
{
    internal static partial class SceneJobs
    {
        [LibraryImport(Library)]
        internal static partial int cosmic_gameplay_calculate(ulong generation,uint count,uint grain,
            delegate* unmanaged[Cdecl]<nint,uint,uint,int> calculate,nint context,out uint lanes);

        [UnmanagedCallersOnly(CallConvs=[typeof(CallConvCdecl)])]
        internal static int Dispatch(nint context,uint first,uint count)
        {
            try
            {
                ((Action<int,int>)GCHandle.FromIntPtr(context).Target!)((int)first,(int)count);
                return 0;
            }
            catch { return 1; }
        }
    }
}
