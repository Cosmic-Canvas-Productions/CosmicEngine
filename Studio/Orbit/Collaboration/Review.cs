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
    private sealed record Proposal(Placement[] Positions,ProposalTicket Ticket,string Target);
    private readonly Dictionary<long,Proposal> proposals=[];
    internal ProposalTicket Propose(string revision,AgentPosition[] changes)
    {
        if (changes is not {Length:>=1 and <=16} || s.Tools.Status().Revision!=revision || s.Project.State.Playing)
            throw new McpException("Use the latest stopped revision and one to sixteen positions.");
        var ids=new HashSet<ulong>();
        var moves=new List<Placement>();
        var preview=new List<string>();
        foreach (var c in changes)
        {
            if (c==null || !ulong.TryParse(c.Id,out ulong id) || id==0 || id.ToString()!=c.Id || !ids.Add(id) ||
                !float.IsFinite(c.X) || !float.IsFinite(c.Y) || !float.IsFinite(c.Z))
                throw new McpException("Choose distinct object IDs and finite coordinates.");
            var obj=s.Project.Find(id);
            var matrix=EditService.Matrix(obj.Local);
            preview.Add(FormattableString.Invariant($"#{id}  ({matrix[12]}, {matrix[13]}, {matrix[14]}) → ({c.X}, {c.Y}, {c.Z})"));
            matrix[12]=c.X;matrix[13]=c.Y;matrix[14]=c.Z;
            moves.Add(new(c.Id,obj.Parent.ToString(),matrix));
        }
        lock(gate)
        {
            Guard();
            if (proposals.Count>=12) throw new McpException("Wait for local review of earlier proposals.");
            string target="Objects "+string.Join(", ",ids);
            long serial=s.Activity.Record(Actor,"studio_propose","Review proposed local positions",ActivityState.Proposed,revision,
                target,receipt:new(revision,"",false,preview.ToArray(),0));
            var ticket=new ProposalTicket(serial,revision,preview.ToArray());
            proposals.Add(serial,new(moves.ToArray(),ticket,target));
            return ticket;
        }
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
                s.Activity.Finish(id,"Proposal withdrawn · access ended",ActivityState.Cancelled,p.Target,
                    new(p.Ticket.Revision,"",false,p.Ticket.Changes,0));
            proposals.Clear();
        }
    }
    internal void Decide(long id,bool accept)
    {
        lock (s.Tools.Commands)
        lock (gate)
        {
            if (!proposals.TryGetValue(id,out var p)) throw new InvalidOperationException("The proposal has expired.");
            if (accept && (s.Edits.Pending>0 || host.Extensions.Drafts.Count>0))
                throw new InvalidOperationException("Finish pending drafts before accepting a proposal.");
            var ticket=p.Ticket;
            var receipt=new AgentReceipt(ticket.Revision,"",false,ticket.Changes,0);
            proposals.Remove(id);
            if (!accept || !Has(AgentAccess.Propose))
            {
                s.Activity.Finish(id,"Declined locally",ActivityState.Denied,p.Target,receipt);
                return;
            }
            try
            {
                var state=s.Tools.TransformBatch(ticket.Revision,p.Positions);
                s.Activity.Finish(id,"Approved in Studio · one undo step",ActivityState.Applied,p.Target,
                    receipt with {After=state.Revision,Undoable=state.CanUndo && state.Revision!=ticket.Revision});
            }
            catch
            {
                s.Activity.Finish(id,"Conflict · request a fresh proposal",ActivityState.Failed,p.Target,receipt);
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
    [Description("Propose up to 16 local positions for explicit human review in Agent activity. This request cannot approve itself. Check studio_activity for its outcome.")]
    public Task<ProposalTicket> Propose(string revision,AgentPosition[] changes,CancellationToken cancellationToken)=>
        Ui(()=>Link.Propose(revision,changes),cancellationToken);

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
