using System.Numerics;
using Cosmic.Tools;

namespace Cosmic.Studio;

internal readonly record struct TuningKey(ulong Generation,ulong Object,ulong Script,uint Field);
internal readonly record struct TuningValue(float Original,float? Override);
internal sealed record TuningField(TuningKey Key,ScriptFieldInfo Schema,float Original,float? Override);
internal enum CopyKind { Position, Transform, Tuning }
internal sealed record PlayPose(ulong Id,ulong Parent,string Name,Matrix4x4 Local);
internal sealed record PlayCapture(string Ticket,ulong Tick,string? Code,CopyKind Kind,
    PlayPose[] Items,TuningField[] Values,string? Edit=null);

internal sealed partial class StudioPlay
{
    // Bounded and keyed by the native world generation, including transitions.
    // Gameplay opts into sampling. Never reflect on running script instances.
    private readonly Dictionary<TuningKey,TuningValue> tunes=new(2048);
    internal PlayCapture? Capture {get;private set;}
    private float Sample(ulong generation,ulong id,ulong script,uint field,float value)
    {
        if (!Monitor.IsEntered(tools.Commands) || Frozen || !float.IsFinite(value)) return value;
        var key=new TuningKey(generation,id,script,field);
        if (tunes.TryGetValue(key,out var entry))
        {
            if (entry.Original!=value) tunes[key]=entry with {Original=value};
            return entry.Override ?? value;
        }
        if (tunes.Count<2048) tunes.Add(key,new(value,null));
        return value;
    }
    internal TuningField[] Fields(SceneObject item)
    {
        if (tunes.Count==0 || Frozen) return [];
        var result=new List<TuningField>();
        var generation=s.Project.State.Revision.Generation;
        foreach (ulong script in item.Scripts)
        foreach (var member in s.Project.DescribeScript(script))
        {
            var key=new TuningKey(generation,item.Id,script,member.Id);
            if (member.Kind==ScriptFieldKind.Float && tunes.TryGetValue(key,out var tune))
                result.Add(new(key,member,tune.Original,tune.Override));
        }
        return result.ToArray();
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
        lock (tools.Commands)
        {
            Paused(revision);
            if (Frozen) throw new InvalidOperationException("Tuning is frozen during recording, replay and reference runs.");
            var current=Fields(s.Project.Find(field.Key.Object)).SingleOrDefault(x=>x.Key==field.Key);
            if (current!=field) throw new InvalidOperationException("This field changed. Review it again.");
            if (value is {} n && (!float.IsFinite(n) || n<field.Schema.Minimum || n>field.Schema.Maximum))
                throw new ArgumentOutOfRangeException(nameof(value),"Enter a finite value within the exposed field limits.");
            tunes[field.Key]=new(field.Original,value);
        }
        s.Report("Tuning applies on the next fixed update.");
        s.Refresh();
    }
    internal PlayCapture Collect(string revision,ulong[] selected,CopyKind kind)
    {
        lock (tools.Commands)
        {
            var state=Paused(revision);
            if (state.InLevel || state.Revision.Generation!=tools.RunIdentity ||
                state.LevelId.HasValue && state.LevelId!=state.EditLevelId)
                throw new InvalidOperationException("Only objects in the original document can be copied back.");
            if (selected.Length is <1 or >1024 || selected.Distinct().Count()!=selected.Length || !Enum.IsDefined(kind))
                throw new InvalidOperationException("Select between one and 1,024 distinct objects.");
            var objects=selected.Select(s.Project.Find).ToArray();
            TuningField[] fields=kind!=CopyKind.Tuning ? [] :
                objects.SelectMany(Fields).Where(v=>v.Override!=null).ToArray();
            if (kind==CopyKind.Tuning && fields.Length==0)
                throw new InvalidOperationException("No sampled fields in this selection have been tuned.");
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
                        group.Select(x=>new Setting(x.Key.Field,Number:x.Override)).ToArray())).ToArray();
                tools.PatchScriptFields(batch.Edit,patches);
            }
            else if (edits.Count!=0) tools.TransformBatch(batch.Edit,edits.ToArray());
            else throw new InvalidOperationException("All selected values already match.");
            Capture=null;
        }
        s.Refresh();
    }
}
