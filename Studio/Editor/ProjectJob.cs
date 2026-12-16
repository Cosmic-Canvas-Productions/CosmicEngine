using Cosmic.Tools;

namespace Cosmic.Studio;

// A dialog owns at most one project job. Start and join run on the
// dispatcher. The worker must never need the dispatcher to complete.
// Closing Studio cancels and joins all work before releasing the player.
internal sealed class ProjectJob
{
    private Task? running;
    internal bool Busy=>Volatile.Read(ref running) is { IsCompleted:false };

    internal Task<T> Start<T>(GameWorkspace game,Func<GameWorkspace,CancellationToken,Task<T>> action,
        CancellationToken cancel,CancellationToken shutdown)=>
        Start(token=>action(game,token),cancel,shutdown);

    internal Task<T> Start<T>(Func<CancellationToken,Task<T>> action,CancellationToken cancel,CancellationToken shutdown)
    {
        if (Busy) throw new InvalidOperationException("A previous project operation is still in progress");
        cancel.ThrowIfCancellationRequested();
        var job=Task.Run(async ()=>
        {
            using var lifetime=CancellationTokenSource.CreateLinkedTokenSource(cancel,shutdown);
            lifetime.Token.ThrowIfCancellationRequested();
            return await action(lifetime.Token).ConfigureAwait(false);
        },cancel);
        Volatile.Write(ref running,job);
        return Observe(job);
    }

    private async Task<T> Observe<T>(Task<T> job)
    {
        try { return await job.ConfigureAwait(false); }
        finally { _=Interlocked.CompareExchange(ref running,null,job); }
    }

    internal void Finish()
    {
        var job=Volatile.Read(ref running);
        if (job==null) return;
        try { job.GetAwaiter().GetResult(); }
        catch (OperationCanceledException) { }
        catch (Exception) when (job.IsFaulted) { /* Observed by the dialog. */ }
        _=Interlocked.CompareExchange(ref running,null,job);
    }
}
