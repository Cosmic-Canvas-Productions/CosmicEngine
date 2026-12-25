using System.Numerics;
using Cosmic.Tools;

namespace Cosmic.Studio;

internal readonly record struct TuningKey(ulong Generation,ulong Object,ulong Script,uint Field);
internal readonly record struct TuningValue(ScriptField Original,ScriptField? Override,AssetKind Asset);
internal sealed record TuningField(TuningKey Key,ScriptFieldInfo Schema,ScriptField Original,ScriptField? Override);
internal enum CopyKind { Position, Transform, Tuning }
internal sealed record PlayPose(ulong Id,ulong Parent,string Name,Matrix4x4 Local);
internal sealed record PlayCapture(string Ticket,ulong Tick,string? Code,CopyKind Kind,
    PlayPose[] Items,TuningField[] Values,string? Edit=null);

internal sealed partial class StudioPlay
{
    // Only exposed fields belonging to the caller's script can register.
    // Prepare once before entering gameplay. Sampling never queries a project,
    // invokes game code or reflects on a running instance.
    private readonly Dictionary<ulong,Dictionary<uint,ScriptFieldInfo>> tuningSchemas=[];
    private readonly Dictionary<TuningKey,TuningValue> tunes=[];
    private ulong tuningGeneration;
    internal PlayCapture? Capture {get;private set;}
    private void PrepareTuning()
    {
        tunes.Clear();
        tuningSchemas.Clear();
        if (s.Game==null || source?.BindTuning(Sample)!=true) return;
        foreach (var script in s.Project.ScriptTypes)
        {
            var schema=s.Project.DescribeScript(script.Id);
            if (schema.Count!=0) tuningSchemas.Add(script.Id,schema.ToDictionary(f=>f.Id));
        }
    }
    private ScriptField Sample(ulong generation,ulong id,ScriptField value,AssetKind asset)
    {
        if (!Monitor.IsEntered(tools.Commands) || Frozen || id==0 ||
            value.Kind is ScriptFieldKind.Object or ScriptFieldKind.Draft ||
            !float.IsFinite(value.Vector.X) || !float.IsFinite(value.Vector.Y) || !float.IsFinite(value.Vector.Z) ||
            value.Text is {Length:>1024}) return value;
        if (generation!=tuningGeneration)
        {
            tunes.Clear();
            tuningGeneration=generation;
        }
        var key=new TuningKey(generation,id,value.Script,value.Id);
        if (tunes.TryGetValue(key,out var entry))
        {
            if (entry.Original.Kind!=value.Kind || entry.Asset!=asset) return value;
            if (entry.Original!=value) tunes[key]=entry with {Original=value};
            return entry.Override ?? value;
        }
        if (tuningSchemas.TryGetValue(value.Script,out var schema) && schema.TryGetValue(value.Id,out var field) &&
            field.Kind==value.Kind && field.Asset.GetValueOrDefault()==asset) tunes.Add(key,new(value,null,asset));
        return value;
    }
    internal TuningField[] Fields(SceneObject item)
    {
        lock (tools.Commands)
        {
            if (tunes.Count==0 || Frozen || s.Project.State.Revision.Generation!=tuningGeneration) return [];
            var result=new List<TuningField>();
            foreach (ulong script in item.Scripts)
            {
                if (!tuningSchemas.TryGetValue(script,out var schema)) continue;
                foreach (var member in schema.Values)
                {
                    var key=new TuningKey(tuningGeneration,item.Id,script,member.Id);
                    if (tunes.TryGetValue(key,out var tune)) result.Add(new(key,member,tune.Original,tune.Override));
                }
            }
            return result.ToArray();
        }
    }
    private SceneState Paused(string revision)
    {
        var state=s.Project.State;
        if (tools.Status().Revision!=revision || !state.Playing || stream.Running || state.EnteringLevel.HasValue)
            throw new InvalidOperationException("Pause at a stable tick and inspect the current state.");
        return state;
    }
    internal void Tune(string revision,TuningField field,float? value)
    {
        if (field.Schema.Kind!=ScriptFieldKind.Float ||
            value is {} n && (!float.IsFinite(n) || n<(float?)field.Schema.Minimum || n>(float?)field.Schema.Maximum))
            throw new ArgumentOutOfRangeException(nameof(value),"Enter a finite value within the exposed field limits.");
        TuneValue(revision,field,value.HasValue ? new ScriptField(field.Key.Script,field.Key.Field,value.Value) : null);
    }
    internal void TuneValue(string revision,TuningField field,ScriptField? value,ulong[]? selection=null)
    {
        lock (tools.Commands)
        {
            Paused(revision);
            if (Frozen) throw new InvalidOperationException("Tuning is frozen during recording, replay and reference runs.");
            var current=Fields(s.Project.Find(field.Key.Object)).SingleOrDefault(x=>x.Key==field.Key);
            if (current!=field) throw new InvalidOperationException("This field changed. Review it again.");
            if (value is {} proposed)
            {
                if (proposed.Script!=field.Key.Script || proposed.Id!=field.Key.Field || proposed.Kind!=field.Schema.Kind)
                    throw new ArgumentException("Supply a matching value for the selected script and field.");
                s.Project.ValidateTuning(proposed);
            }
            if (selection==null) tunes[field.Key]=tunes[field.Key] with {Override=value};
            else
            {
                if (selection.Length is <1 or >Project.MaximumSceneObjects || selection[^1]!=field.Key.Object ||
                    selection.Distinct().Count()!=selection.Length)
                    throw new InvalidOperationException("Inspect the current selection first.");
                // Validate the entire selection before replacing any value.
                // Each member keeps its own original, including different defaults.
                foreach (var id in selection)
                    if (!tunes.ContainsKey(field.Key with {Object=id}))
                        throw new InvalidOperationException($"Object #{id} has not sampled {field.Schema.Name}. Nothing changed.");
                foreach (var id in selection)
                {
                    var key=field.Key with {Object=id};
                    tunes[key]=tunes[key] with {Override=value};
                }
            }
        }
        s.Report("Tuning applies on the next fixed update.");
        s.Refresh();
    }
    internal bool OriginalDocument(SceneState state)=>state.Playing && !state.InLevel &&
        state.Revision.Generation==tools.RunIdentity && (!state.LevelId.HasValue || state.LevelId==state.EditLevelId);
    internal PlayCapture Collect(string revision,ulong[] selected,CopyKind kind)
    {
        lock (tools.Commands)
        {
            var state=Paused(revision);
            if (!OriginalDocument(state))
                throw new InvalidOperationException("Only objects in the original document can be copied back.");
            if (selected.Length is <1 or >Project.MaximumSceneObjects || selected.Distinct().Count()!=selected.Length || !Enum.IsDefined(kind))
                throw new InvalidOperationException("Select distinct objects from the current document.");
            var objects=selected.Select(s.Project.Find).ToArray();
            TuningField[] fields=kind!=CopyKind.Tuning ? [] :
                objects.SelectMany(Fields).Where(v=>v.Override!=null).ToArray();
            if (kind==CopyKind.Tuning && fields.Length==0)
                throw new InvalidOperationException("No sampled fields in this selection have been tuned.");
            if (fields.Length>Project.MaximumSceneObjects &&
                fields.Select(f=>(f.Key.Object,f.Key.Script)).Distinct().Count()>Project.MaximumSceneObjects)
                throw new InvalidOperationException($"Capture at most {Project.MaximumSceneObjects:N0} tuned components per undo step.");
            var ids=fields.Select(v=>v.Key.Object).ToHashSet();
            var items=objects.Where(obj=>kind!=CopyKind.Tuning || ids.Contains(obj.Id))
                .Select(o=>new PlayPose(o.Id,o.Parent,o.Name,o.Local)).ToArray();
            return Capture=new(Guid.NewGuid().ToString("N"),state.GameTick,source?.Current?.Digest,kind,items,fields);
        }
    }
    internal void Discard(string ticket)
    {
        lock (tools.Commands)
        {
            if (ticket!=Capture?.Ticket) throw new InvalidOperationException("Selection changed.");
            Capture=null;
        }
    }
    internal void Apply(string ticket)
    {
        lock (tools.Commands)
        {
            var batch=Capture;
            if (batch==null || batch.Ticket!=ticket || batch.Edit!=tools.Status().Revision ||
                s.Project.State.Playing || s.Compiling || !s.Activation.IsCompleted || batch.Code!=source?.Current?.Digest)
                throw new InvalidOperationException("The selected changes are stale. Review the current scene and build.");
            var ids=batch.Items.Select(x=>x.Id).ToHashSet();
            if (s.Edits.Drafts.Any(d=>d.Objects.Any(ids.Contains) && (batch.Kind switch
                {
                    CopyKind.Tuning=>d.Key.Property.Kind==PropertyKind.Script && batch.Values.Any(v=>
                        v.Key.Script==d.Key.Property.Script && v.Key.Field==d.Key.Property.Field && d.Objects.Contains(v.Key.Object)),
                    CopyKind.Transform=>d.Key.Property.Kind is PropertyKind.Position or PropertyKind.Rotation or PropertyKind.Scale,
                    _=>d.Key.Property.Kind==PropertyKind.Position
                }))) throw new InvalidOperationException("A draft targets a selected property. Resolve the draft first.");
            var edits=new List<Placement>();
            foreach (var item in batch.Items)
            {
                var old=s.Project.Find(item.Id);
                if (old.Name!=item.Name || old.Parent!=item.Parent)
                    throw new InvalidOperationException("A placement changed. Capture again.");
                var next=old.Local;
                if (batch.Kind==CopyKind.Position) next.Translation=item.Local.Translation;
                if (batch.Kind==CopyKind.Transform) next=item.Local;
                if (next!=old.Local) edits.Add(new(item.Id.ToString(),item.Parent.ToString(),EditService.Matrix(next)));
            }
            if (batch.Kind==CopyKind.Tuning)
            {
                var patches=batch.Values.GroupBy(x=>(x.Key.Object,x.Key.Script)).Select(group=>
                    new ComponentPatch(group.Key.Object.ToString(),group.Key.Script.ToString(),
                        group.Select(x=>SceneTools.DescribeField(x.Override!.Value)).ToArray())).ToArray();
                tools.PatchScriptFields(batch.Edit,patches);
            }
            else if (edits.Count!=0) tools.TransformBatch(batch.Edit,edits.ToArray());
            else throw new InvalidOperationException("All selected values already match.");
            Capture=null;
        }
        s.Refresh();
    }
}
