using Cosmic.Tools;
using ModelContextProtocol;
using ModelContextProtocol.Server;
using System.ComponentModel;

namespace Cosmic.Studio;

internal sealed record AgentPosition(string Id,float X,float Y,float Z);
internal sealed record ProposalTicket(long Id,string Revision,string[] Changes);
internal sealed record AgentEvent(long Id,string Action,string Status,string Target,string? Revision,long? Parent,int Repeats,bool Reviewed);
internal sealed record AgentReview(DateTime Since,int Changes,int Completed,int Pending,int Issues,int Count,AgentEvent[] Events,
    DateTime? Oldest,DateTime? HistoryEvictedThrough);

internal sealed partial class AgentLink
{
    private sealed record Proposal(string Revision,SceneProposal Batch,AgentReceipt Receipt);
    private readonly Dictionary<long,Proposal> proposals=[];
    internal ProposalTicket Propose(string revision,AgentPosition[] changes)
    {
        if (changes is not {Length:>=1 and <=1024} || changes.Any(c=>c==null))
            throw new McpException("Propose one to 1,024 local positions.");
        return ProposeScene(revision,changes.Select(c=>new ProposedObject(c.Id,Position:[c.X,c.Y,c.Z])).ToArray(),
            null,false,"studio_propose");
    }

    internal ProposalTicket ProposeScene(string revision,ProposedObject[]? changes,EnvironmentEdit? environment,
        bool resetEnvironment,string tool="studio_propose_scene")
    {
        lock(s.Tools.Commands)
        lock(gate)
        {
            Guard();
            if (!Has(AgentAccess.Propose) || host.Link!=this || host.Session!=s || s.Closed)
                throw new McpException("Proposal access has expired.");
            if (s.Tools.Status().Revision!=revision || s.Project.State.Playing)
                throw new McpException("Use the latest stopped revision.");
            var batch=SceneProposal.Prepare(s,revision,changes,environment,resetEnvironment);
            // Leave room for non-proposal rows in the bounded Activity journal.
            if (proposals.Count>=160 || proposals.Values.Sum(x=>x.Batch.Bytes)+batch.Bytes>32*1024*1024)
                throw new McpException("Wait for local review of earlier proposals.");
            // Pending review always shows every change. Bound the persisted
            // summary so that many large batches cannot break history writes.
            int budget=4096;
            var summary=batch.Preview.TakeWhile(line=>(budget-=32+line.Length*2)>=0).ToArray();
            var receipt=new AgentReceipt(revision,"",false,summary,batch.Preview.Length-summary.Length);
            long serial=s.Activity.Record(Actor,tool,"Review proposed scene changes",ActivityState.Proposed,revision,
                batch.Target,receipt:receipt);
            proposals.Add(serial,new(revision,batch,receipt));
            return new(serial,revision,batch.Preview.ToArray());
        }
    }
    internal string? Preview(long record)
    {
        lock(gate) return proposals.TryGetValue(record,out var p) ? string.Join("\n",p.Batch.Preview) : null;
    }
    internal bool Pending(long record)
    {
        lock(gate) return proposals.ContainsKey(record);
    }
    private void CloseProposals()
    {
        lock (gate)
        {
            foreach (var (id,p) in proposals)
                s.Activity.Finish(id,"Proposal withdrawn · access ended",ActivityState.Cancelled,p.Batch.Target,p.Receipt);
            proposals.Clear();
        }
    }
    internal void Decide(long id,bool accept)
    {
        lock (s.Tools.Commands)
        lock (gate)
        {
            if (!proposals.TryGetValue(id,out var p)) throw new InvalidOperationException("The proposal has expired.");
            if (accept && s.Edits.AllPending>0)
                throw new InvalidOperationException("Finish pending drafts before accepting a proposal.");
            var batch=p.Batch;
            proposals.Remove(id);
            if (!accept || !Has(AgentAccess.Propose) || host.Link!=this || host.Session!=s || s.Closed)
            {
                s.Activity.Finish(id,accept ? "Proposal access expired" : "Declined locally",ActivityState.Denied,batch.Target,p.Receipt);
                return;
            }
            try
            {
                var state=s.Tools.ApplyVisuals(p.Revision,batch.Poses,batch.Components,batch.ChangeEnvironment,batch.Environment);
                s.Activity.Finish(id,"Approved in Studio · one undo step",ActivityState.Applied,batch.Target,
                    p.Receipt with {After=state.Revision,Undoable=state.CanUndo && state.Revision!=p.Revision});
            }
            catch
            {
                s.Activity.Finish(id,"Conflict · request a fresh proposal",ActivityState.Failed,batch.Target,p.Receipt);
                throw;
            }
        }
        s.Refresh();
    }

    internal AgentReview Review(int offset,int limit)
    {
        var summary=s.Activity.Review(true);
        var all=s.Activity.Entries().Where(x=>x.Actor==Actor).ToArray();
        if (offset<0 || offset>all.Length || limit is <1 or >64) throw new McpException("Choose a valid offset and 1 to 64 rows.");
        var recent=summary.Entries.Where(x=>x.Actor==Actor).ToArray();
        return new(summary.Since,recent.Count(x=>x.State is ActivityState.Applied or ActivityState.Saved),
            recent.Count(x=>x.State==ActivityState.Completed),recent.Count(x=>x.Live || x.State==ActivityState.Proposed),
            recent.Count(x=>x.Issue),all.Length,all.Skip(offset).Take(limit).Select(x=>new AgentEvent(
                x.Id,x.Title,x.State.ToString(),x.Target!=null && !Path.IsPathFullyQualified(x.Target) ? x.Target : "",
                x.Revision,x.Parent,x.Repeats,x.Reviewed)).ToArray(),all.LastOrDefault()?.Started,summary.LastEvictedAt);
    }
}

internal sealed partial class OrbitAgent
{
    [McpServerTool(Name="studio_session",ReadOnly=true,OpenWorld=false,UseStructuredContent=true)]
    [Description("Inspect this Studio session, effective host grants and active calls. The client label is supplied by the caller. Only a local user can grant permissions.")]
    public ConnectionInfo Connection()=>Link.Describe();

    [McpServerTool(Name="studio_activity",ReadOnly=true,OpenWorld=false,UseStructuredContent=true)]
    [Description("Host-recorded operations for this connection, newest first. Counts cover unreviewed operations and outstanding problems. Up to 64 rows per page.")]
    public AgentReview Activity(int offset=0,int limit=32)=>Link.Review(offset,limit);

    [McpServerTool(Name="studio_propose",Destructive=false,OpenWorld=false,UseStructuredContent=true)]
    [Description("Propose up to 1,024 local positions for explicit human review in Agent activity. This request cannot approve itself. Check studio_activity for its outcome.")]
    public Task<ProposalTicket> Propose(string revision,AgentPosition[] changes,CancellationToken cancellationToken)=>
        Ui(()=>Link.Propose(revision,changes),cancellationToken);

    [McpServerTool(Name="studio_propose_scene",Destructive=false,OpenWorld=false,UseStructuredContent=true)]
    [Description("Propose one undoable scene edit for local review. Use up to 1,024 distinct object IDs and/or sparse scene_environment settings or resetEnvironment. Objects accept parent (retains local), local (16 row-major values) or position, rotationDegrees (XYZ, yaw Y/pitch X/roll Z) and scale triples, materials (slot and asset ID), and lightProfile (innerRadians, outerRadians, moving). Check studio_activity for the local decision.")]
    public Task<ProposalTicket> ProposeScene(string revision,CancellationToken cancellationToken,
        ProposedObject[]? changes=null,EnvironmentEdit? environment=null,bool resetEnvironment=false)=>
        Ui(()=>Link.ProposeScene(revision,changes,environment,resetEnvironment),cancellationToken);

    [McpServerTool(Name="studio_save",Destructive=true,OpenWorld=false,UseStructuredContent=true)]
    [Description("Save the current document at its exact stopped revision. Requires a separate grant. Unrelated unsaved local edits block saving. Drafts remain private.")]
    public async Task<OrbitStatus> SaveAgent(string revision,CancellationToken cancellationToken)
    {
        var target=await Ui(()=>
        {
            Link.ConfirmSave(revision);
            string file=Path.GetFileName(Session.Document?.FileName) ?? throw new McpException("Open a saved document first.");
            Link.Target(file);
            return (file,work:Session.Save(cancel:cancellationToken,remote:true));
        },cancellationToken);
        await target.work;
        Link.Published(target.file);
        return await Status(cancellationToken);
    }
}
