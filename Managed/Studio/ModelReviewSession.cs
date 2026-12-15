using Cosmic.Tools;

namespace Cosmic.Studio;

// Keep exactly one reviewed candidate alive. The worker owns every
// staged file and the native handle until a decision or shutdown. It
// never needs the dispatcher, even if the owner closes during import.
internal sealed class ModelReviewSession
{
    private sealed record Decision(string Digest,CancellationToken Cancel);
    private readonly TaskCompletionSource<ModelReview> prepared=new(TaskCreationOptions.RunContinuationsAsynchronously);
    private readonly TaskCompletionSource<Decision?> answer=new(TaskCreationOptions.RunContinuationsAsynchronously);
    private readonly Task<ModelPublished?> finished;

    internal ModelReviewSession(Shell owner,PrefabForm view,string revision,string name,ModelSelection source,
        CancellationToken cancel)
    {
        finished=owner.PrefabWork<ModelPublished?>(view,async (game,tools,stop)=>
        {
            using var draft=await game.PrepareModel(tools,revision,name,source,stop).ConfigureAwait(false);
            prepared.SetResult(draft.Review);
            var choice=await answer.Task.WaitAsync(stop).ConfigureAwait(false);
            if (choice==null) return null;
            using var lifetime=CancellationTokenSource.CreateLinkedTokenSource(stop,choice.Cancel);
            return await draft.Accept(choice.Digest,lifetime.Token).ConfigureAwait(false);
        },cancel);
    }

    internal async Task<ModelReview> Ready()
    {
        // Preparation can fail before the candidate is published.
        await Task.WhenAny(prepared.Task,finished).ConfigureAwait(false);
        if (finished.IsCompleted)
        {
            _=await finished.ConfigureAwait(false);
            throw new OperationCanceledException();
        }
        return await prepared.Task.ConfigureAwait(false);
    }

    internal async Task<ModelPublished> Accept(string digest,CancellationToken cancel)
    {
        if (!answer.TrySetResult(new Decision(digest,cancel)))
            throw new InvalidOperationException("Review this model again");
        return await finished.ConfigureAwait(false) ?? throw new InvalidOperationException("Review was discarded");
    }

    internal void Decline()=>answer.TrySetResult(null);

    internal Task Discard()
    {
        Decline();
        return finished;
    }
}
