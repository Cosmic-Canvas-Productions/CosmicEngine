using Cosmic.Tools;
using ModelContextProtocol;
using ModelContextProtocol.Server;
using System.ComponentModel;

namespace Cosmic.Studio;
internal sealed record AgentTune(string Script,uint Field,string Name,double? Minimum,double? Maximum,
    float? Original,float? Override,Member Schema,Setting Source,Setting? Replacement);
internal sealed record AgentTuning(string Revision,string Id,AgentTune[] Values,bool Frozen,bool OriginalDocument);
internal sealed partial class OrbitAgent
{
    private AgentTuning TuningValues(string revision,string id)
    {
        if (Session.Tools.Status().Revision!=revision || !Session.State.Playing || Session.Player.Stream.Running)
            throw new McpException("Pause at the inspected revision to observe tuning.");
        var debug=Session.Debugger;
        var fields=debug.Fields(Session.Project.Find(Numeric(id)));
        return new(revision,id,fields.Select(f=>new AgentTune(f.Key.Script.ToString(),f.Key.Field,
            f.Schema.Name,f.Schema.Minimum,f.Schema.Maximum,
            f.Schema.Kind==ScriptFieldKind.Float ? f.Original.Number : null,
            f.Schema.Kind==ScriptFieldKind.Float ? f.Override?.Number : null,SceneTools.DescribeMember(f.Schema),
            SceneTools.DescribeField(f.Original),f.Override is {} value ? SceneTools.DescribeField(value) : null)).ToArray(),
            debug.Frozen,debug.OriginalDocument(Session.Project.State));
    }

    [McpServerTool(Name="studio_tuning",ReadOnly=true,OpenWorld=false,UseStructuredContent=true)]
    [Description("Inspect gameplay fields explicitly exposed for live tuning on a paused object. Recording, reference and replay runs freeze tuning.")]
    public Task<AgentTuning> Tuning(string revision,string id,CancellationToken cancellationToken)=>
        Ui(()=>TuningValues(revision,id),cancellationToken);

    [McpServerTool(Name="studio_tune",Destructive=false,OpenWorld=false,UseStructuredContent=true)]
    [Description("Override a sampled float until Stop, or omit value to clear it. Supply the original value and current override if present. No edit-mode writes.")]
    public Task<AgentTuning> Tune(string revision,string id,string script,uint field,float original,
        CancellationToken cancellationToken,float? prior=null,float? value=null)=>Ui(()=>
    {
        var debug=Session.Debugger;
        var found=debug.Fields(Session.Project.Find(Numeric(id))).SingleOrDefault(f=>f.Key.Script.ToString()==script && f.Key.Field==field);
        if (found==null || found.Schema.Kind!=ScriptFieldKind.Float || found.Original.Number!=original || found.Override?.Number!=prior)
            throw new McpException("Tuning changed or unavailable. Inspect studio_tuning again.");
        debug.Tune(revision,found,value);
        return TuningValues(revision,id);
    },cancellationToken);

    [McpServerTool(Name="studio_tune_value",Destructive=false,OpenWorld=false,UseStructuredContent=true)]
    [Description("Temporarily override a sampled field in paused Play. Copy source and any replacement from studio_tuning as original and prior. Supply value with the same field and one matching boolean, integer, number, vector or text. Omit value to clear it. No edit-mode writes.")]
    public Task<AgentTuning> TuneValue(string revision,string id,string script,Setting original,
        CancellationToken cancellationToken,Setting? prior=null,Setting? value=null)=>Ui(()=>
    {
        var debug=Session.Debugger;
        var key=Numeric(script);
        var source=SceneTools.ReadField(original,key);
        var found=debug.Fields(Session.Project.Find(Numeric(id))).SingleOrDefault(f=>f.Key.Script==key && f.Key.Field==source.Id);
        if (found==null || found.Original!=source || found.Override!=(prior==null ? (ScriptField?)null : SceneTools.ReadField(prior,key)))
            throw new McpException("Tuning changed or unavailable. Inspect studio_tuning again.");
        debug.TuneValue(revision,found,value==null ? null : SceneTools.ReadField(value,key));
        return TuningValues(revision,id);
    },cancellationToken);

    private InputReplay? recording;
    private ulong? capturing;

    [McpServerTool(Name="studio_replay",Destructive=false,OpenWorld=false,UseStructuredContent=true)]
    [Description("Begin 'record', 'reference' or 'replay' from Edit. Defaults to a paused clock. Use play_step then 'finish' at the paused revision to seal this connection's recording, then play_end. Use studio_resume or play_replay to advance a replay. Existing local recordings are protected.")]
    public Task<OrbitStatus> ReplayControl(string revision,string action,CancellationToken cancellationToken,bool continuous=false)=>Ui(()=>
    {
        var debug=Session.Debugger;
        if (Session.Tools.Status().Revision!=revision) throw new McpException("Stale Studio revision.");
        if (action=="finish")
        {
            if (capturing!=Session.Tools.RunIdentity || !debug.Recording || Session.Player.Stream.Running)
                throw new McpException("Pause this connection's active recording first.");
            recording=debug.Finish();
            capturing=null;
        }
        else
        {
            Session.Tools.RequireEditing(revision);
            if (action is not ("record" or "reference" or "replay")) throw new McpException("Use record, finish, reference or replay.");
            if (action=="record" && debug.Trace!=null && debug.Trace!=recording)
                throw new McpException("Save or close the local recording in Studio first.");
            debug.Begin(action=="replay",continuous,action=="reference");
            capturing=action=="record" ? Session.Tools.RunIdentity : null;
        }
        return Describe();
    },cancellationToken);
}
