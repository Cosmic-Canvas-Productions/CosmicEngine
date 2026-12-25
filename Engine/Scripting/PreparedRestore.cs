namespace Cosmic;

/// <summary>
/// A single attempt to restore a save in its original project. Loading
/// a different level builds a detached world first. Dispose unused plans
/// to release any incoming scene and physics storage.
/// </summary>
public sealed class PreparedRestore : IDisposable, IAsyncDisposable
{
    internal sealed record Candidate(Project Owner,Dispatcher Bindings,LevelLibrary? Index,LevelBudget Budget,
        uint Document,SaveSnapshot Data,PreparedLevel? Incoming);

    private Candidate? candidate;
    public Revision Origin { get; }
    public uint? LevelId { get; }
    public LevelUsage? Usage { get; }

    internal PreparedRestore(Revision revision,uint? level,Candidate source)
    {
        candidate=source;
        Origin=revision;
        LevelId=level;
        Usage=source.Incoming?.Usage;
    }

    internal Candidate Claim(Project project,Revision revision)
    {
        var current=Volatile.Read(ref candidate);
        if (current==null || current.Owner!=project || Origin!=revision ||
            !ReferenceEquals(Interlocked.CompareExchange(ref candidate,null,current),current))
            throw new InvalidOperationException("The prepared checkpoint is stale, foreign or already consumed");
        return current;
    }

    public void Dispose()=>Interlocked.Exchange(ref candidate,null)?.Incoming?.Dispose();

    public ValueTask DisposeAsync()=>
        Interlocked.Exchange(ref candidate,null)?.Incoming?.DisposeAsync() ?? default;
}

public sealed partial class Project
{
    /// <summary>
    /// Check the save identity and prepare any destination on a worker.
    /// No behaviour is created or invoked until Restore on the owner.
    /// The original edit revision must still be current at activation.
    /// </summary>
    public Task<PreparedRestore> PrepareRestoreAsync(Revision expected,SaveSnapshot restore,
                                                    CancellationToken cancellation=default)
    {
        ArgumentNullException.ThrowIfNull(restore);
        if (GameId==Guid.Empty || GameId!=restore.GameId)
            throw new ArgumentException("Save belongs to a different game",nameof(restore));
        cancellation.ThrowIfCancellationRequested();
        var position=LevelPosition.Read(restore);
        PreparedRestore.Candidate source;
        uint target;
        LevelRequest request;
        lock (ScriptGate)
        {
            var state=State;
            if (state.Playing || state.Revision!=expected)
                throw new InvalidOperationException("Restoring a checkpoint requires the current edit revision");
            source=new(this,dispatcher,library,levelBudget,editLevel,restore,null);
            if (library==null)
            {
                if (position.HasValue) throw new InvalidDataException("This save needs a registered game level");
                return Task.FromResult(new PreparedRestore(expected,null,source));
            }
            // Validate both the current ID and any saved prefetch before
            // allocating a second world. Legacy saves always address Start.
            target=position?.Begin(library,restore.Options).Current ?? 0;
            if (target==editLevel) return Task.FromResult(new PreparedRestore(expected,target,source));
            request=BeginLevelLocked(expected,levelBudget,cancellation,initial:true);
        }

        // Even a warm file may finish its first read synchronously. Keep
        // open, hashing, parsing and solver construction outside both gates.
        // Cancellation must still run the delegate to release the request.
        try
        {
            return Task.Run(async ()=>
            {
                var ready=await GameRun.Read(request,source.Index!,default,source.Document,target,cancellation)
                    .ConfigureAwait(false);
                try
                {
                    cancellation.ThrowIfCancellationRequested();
                    return new PreparedRestore(expected,target,source with { Incoming=ready });
                }
                catch { ready.Dispose(); throw; }
            });
        }
        catch { request.Close(); throw; }
    }

    /// <summary>Activate a prepared checkpoint once on the play owner.</summary>
    public void Restore(Revision expected,PreparedRestore prepared,CancellationToken cancellation=default) =>
        RestorePrepared(expected,prepared,null,cancellation);

    private void RestorePrepared(Revision expected,PreparedRestore prepared,CheckpointWriter? writer,
                                 CancellationToken cancellation)
    {
        ArgumentNullException.ThrowIfNull(prepared);
        var source=prepared.Claim(this,expected);
        var level=source.Incoming;
        try
        {
            lock (ScriptGate)
            {
                cancellation.ThrowIfCancellationRequested();
                var state=State;
                if (state.Playing || state.Revision!=expected || dispatcher!=source.Bindings ||
                    !ReferenceEquals(library,source.Index) || levelBudget!=source.Budget || editLevel!=source.Document)
                    throw new InvalidOperationException("The project changed while preparing this checkpoint");
                StartWithSave(expected,source.Data,writer,level);
                // On success the run has taken over retirement. Otherwise
                // the rejected or abandoned candidate still belongs here.
                level=null;
            }
        }
        finally { level?.Dispose(); }
    }

    // Synchronous hosts use the same detached preparation and ownership
    // checks. They never hold the project gate while waiting for file I/O.
    internal void PlayWithProgress(Revision expected,SaveSnapshot? restore,CheckpointWriter? writer,
                                   CancellationToken cancellation=default)
    {
        if (restore==null)
        {
            lock (ScriptGate)
            {
                cancellation.ThrowIfCancellationRequested();
                StartWithSave(expected,null,writer,null);
            }
            return;
        }
        using var pending=PrepareRestoreAsync(expected,restore,cancellation).GetAwaiter().GetResult();
        RestorePrepared(expected,pending,writer,cancellation);
    }
}
