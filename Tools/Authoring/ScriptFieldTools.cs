using ModelContextProtocol;
using ModelContextProtocol.Server;
using System.ComponentModel;
using System.Numerics;
using System.Text.Json.Serialization;

namespace Cosmic.Tools;

[JsonUnmappedMemberHandling(JsonUnmappedMemberHandling.Disallow)]
internal sealed record Setting(uint Field, string? Script = null, bool? Boolean = null, int? Integer = null,
                               float? Number = null, float[]? Vector = null, string? Text = null,
                               string? Target = null, int? TargetIndex = null);
internal sealed record Member(uint Field, string Name, string Type, double? Minimum, double? Maximum,
                              string? Asset=null,IReadOnlyList<ScriptOption>? Options=null,bool Flags=false);
internal sealed record FormerMember(uint Field,string Type,uint Target);
[JsonUnmappedMemberHandling(JsonUnmappedMemberHandling.Disallow)]
internal sealed record ComponentSettings(string Id, string Script, Setting[] Values);
[JsonUnmappedMemberHandling(JsonUnmappedMemberHandling.Disallow)]
internal sealed record ComponentPatch(string Id, string Script, Setting[]? Values = null, uint[]? Reset = null);
internal sealed record Inspector(Snapshot State, string Script, string? Id, bool Registered,
                                 Member[] Schema, Setting[] Values, Member[] Observations,
                                 FormerMember[] Former, ScriptMigration LastMigration);
internal sealed record Observation(string Name, string Type, Setting Value);
internal sealed record Readings(Snapshot State, string Id, string Script, Observation[] Fields);

internal sealed record ObservationRow(string Id, Setting[] Values);
internal sealed record ObservationBatch(Snapshot State, string Script, Member[] Columns, ObservationRow[] Rows);
internal sealed record BindingIssue(string Id,string Script,uint Field,uint Action,string Reason);
internal sealed record BindingPage(Snapshot State,SceneHistory History,ulong Current,ulong Historical,ulong FormerValues,
                                   ulong Offset,bool More,BindingIssue[] Issues);

internal sealed partial class SceneTools
{
    private static string Label(ScriptFieldKind kind) => kind switch
    {
        ScriptFieldKind.Bool => "boolean", ScriptFieldKind.Int => "integer",
        ScriptFieldKind.Float => "number", ScriptFieldKind.Vector3 => "vector",
        ScriptFieldKind.Text => "text", ScriptFieldKind.Object => "target",
        _ => throw new McpException("Unknown field type")
    };

    internal static Setting DescribeField(ScriptField field) => field.Kind switch
    {
        ScriptFieldKind.Bool => new(field.Id, Boolean: field.Boolean),
        ScriptFieldKind.Int => new(field.Id, Integer: field.Integer),
        ScriptFieldKind.Float => new(field.Id, Number: field.Number),
        ScriptFieldKind.Vector3 => new(field.Id, Vector: [field.Vector.X, field.Vector.Y, field.Vector.Z]),
        ScriptFieldKind.Text => new(field.Id, Text: field.Text),
        ScriptFieldKind.Object => new(field.Id, Target: Number(field.Target)),
        _ => throw new McpException("Invalid stored field")
    };

    internal static ScriptField ReadField(Setting setting, ulong? owner = null)
    {
        if (setting == null || setting.Field == 0) throw new McpException("Supply a nonzero field number");
        ulong script = setting.Script == null ? owner ?? throw new McpException("Each draft field needs a script ID")
                                              : Id(setting.Script);
        if (owner.HasValue && script != owner.Value) throw new McpException("Field belongs to another component");
        int count = (setting.Boolean.HasValue ? 1 : 0) + (setting.Integer.HasValue ? 1 : 0) +
                    (setting.Number.HasValue ? 1 : 0) + (setting.Vector == null ? 0 : 1) +
                    (setting.Text == null ? 0 : 1) + (setting.Target == null ? 0 : 1) +
                    (setting.TargetIndex.HasValue ? 1 : 0);
        if (count != 1) throw new McpException("Supply exactly one typed value per script field");
        uint id = setting.Field;
        if (setting.Boolean is bool flag) return new(script, id, flag);
        if (setting.Integer is int integer) return new(script, id, integer);
        if (setting.Number is float number) return new(script, id, number);
        if (setting.Text is string text) return new(script, id, text);
        if (setting.Vector is [var x, var y, var z]) return new(script, id, new Vector3(x,y,z));
        if (setting.Target is string target) return ScriptField.Reference(script, id, Id(target));
        if (setting.TargetIndex is int index && !owner.HasValue) return ScriptField.Draft(script, id, index);
        throw new McpException("Vectors require three numbers. A targetIndex can only refer to a creation batch.");
    }

    private static ScriptField[] ReadFields(Setting[] values, ulong? script = null)
    {
        if (values == null || values.Length > (script.HasValue ? 64 : 256))
            throw new McpException("Supply up to 64 fields per script and 256 per object");
        var fields = new ScriptField[values.Length];
        for (int i = 0; i < fields.Length; ++i) fields[i] = ReadField(values[i], script);
        return fields;
    }

    [McpServerTool(Name = "scene_review_scripts", ReadOnly = true, OpenWorld = false, UseStructuredContent = true)]
    [Description("Check the stopped scene and optionally retained history against loaded script IDs, saved fields and migration rules. No script is created. Supply the same revision and increasing offsets to page the issues. Action zero means the current scene. Other actions count from the oldest retained edit, starting at one. Only current issues prevent play. Script loading and runtime-only checks are separate.")]
    public BindingPage ReviewScripts(string revision,bool includeHistory=true,ulong offset=0,int limit=128)=>Access(()=>
    {
        if (limit is <0 or >256) throw new McpException("Choose up to 256 script issues per page.");
        var state=Expected(revision);
        var result=project.ReviewScripts(state.Revision,includeHistory:includeHistory,offset:offset,capacity:limit);
        return new BindingPage(Describe(state),project.History,result.Current,result.Historical,result.FormerValues,offset,result.HasMore,
            result.Issues.Select(i=>new BindingIssue(Number(i.Object),Number(i.Script),i.Field,i.Action,i.Reason.ToString())).ToArray());
    });

    [McpServerTool(Name = "scene_script_fields", ReadOnly = true, OpenWorld = false, UseStructuredContent = true)]
    [Description("Inspect C# settings and live observation names by script ID. Optionally supply object id to include saved overrides. Former keys name the old field, type and current target. Use only current fields for edits. LastMigration counts changes across the project on its last successful script or document load. Missing settings use script initializers. Use play_observe at the current play revision to read live values. An unloaded script has registered=false and its stored values remain readable. The tool does not run constructors.")]
    public Inspector ScriptFields(string script, string? id = null) => Access(() =>
    {
        ulong asset = Id(script);
        if (asset == 0) throw new McpException("Supply a nonzero script ID");
        bool registered = project.ScriptTypes.Any(type => type.Id == asset);
        if (id == null && !registered) throw new McpException("No registered component with this script ID");
        var schema = project.DescribeScript(asset).Select(DescribeMember).ToArray();
        Setting[] values = id == null ? [] : project.GetScriptFields(Id(id), asset).Select(DescribeField).ToArray();
        var observations = ObservationSchema(asset);
        var former=project.DescribeFormerFields(asset).Select(field =>
            new FormerMember(field.Id,Label(field.Kind),field.Target)).ToArray();
        return new Inspector(Describe(project.State), script, id, registered, schema, values, observations,
                             former,project.LastScriptMigration);
    });

    internal static Member DescribeMember(ScriptFieldInfo field)=>
        new(field.Id,field.Name,Label(field.Kind),field.Minimum,field.Maximum,field.Asset?.ToString(),field.Options,field.Flags);

    private Member[] ObservationSchema(ulong script) => project.DescribeObservations(script)
        .Select(field => new Member(field.Id,field.Name,Label(field.Kind),null,null)).ToArray();

    [McpServerTool(Name = "play_observe_batch", ReadOnly = true, OpenWorld = false, UseStructuredContent = true)]
    [Description("Inspect one script on multiple live objects at a single revision. Supply 1 to 128 decimal object IDs. Rows preserve ID order, including repeats. Each row has one value per column, in field ID order. The entire result may contain up to 128 values. Fails as a unit for a missing component or invalid value. Discover observations with scene_script_fields.")]
    public ObservationBatch ObserveBatch(string revision, string script, string[] ids) => Access(() =>
    {
        var state = Expected(revision);
        if (ids == null || ids.Length is < 1 or > 128) throw new McpException("Supply 1 to 128 object IDs");
        ulong asset = Id(script);
        var columns = ObservationSchema(asset);
        if (columns.Length == 0) throw new McpException("This script has no observable fields");
        if (ids.Length * columns.Length > 128)
            throw new McpException($"Request at most {128 / columns.Length} objects for this script");
        var keys = Array.ConvertAll(ids,Id);
        var fields = new ScriptField[ids.Length * columns.Length];
        project.ReadObservations(state.Revision,asset,keys,fields);
        var rows = new ObservationRow[ids.Length];
        for (int i = 0; i < rows.Length; ++i)
        {
            var values = new Setting[columns.Length];
            for (int j = 0; j < values.Length; ++j) values[j] = DescribeField(fields[i * columns.Length + j]);
            rows[i] = new(ids[i],values);
        }
        return new ObservationBatch(Describe(state),script,columns,rows);
    });

    [McpServerTool(Name = "play_observe", ReadOnly = true, OpenWorld = false, UseStructuredContent = true)]
    [Description("Inspect an attached script's read-only live fields at an exact play revision. Use scene_script_fields to discover observations. No saved overrides or play values are changed. Only available when a trusted script declares observations.")]
    public Readings Observe(string revision, string id, string script) => Access(() =>
    {
        var state = Expected(revision);
        var asset = Id(script);
        var schema = project.DescribeObservations(asset);
        var fields = project.Observe(state.Revision,Id(id),asset);
        var values = new Observation[fields.Length];
        for (int i = 0; i < fields.Length; ++i)
            values[i] = new(schema[i].Name, Label(fields[i].Kind), DescribeField(fields[i]));
        return new Readings(Describe(state),id,script,values);
    });

    [McpServerTool(Name = "scene_patch_script_fields", Destructive = true, OpenWorld = false, UseStructuredContent = true)]
    [Description("Change only named settings on up to 262144 attached components. Inspect scene_script_fields for the schema. Each change needs an object id and script (ID strings) plus values to assign, reset (numeric field IDs for script defaults), or both. Each value has field and one of boolean, integer, number, vector (three numbers), text or target (object ID string, 0 to clear). Name 1 to 64 distinct fields per component. Other overrides, including links, survive. Each object and script pair must be unique. One revision and undo step for all changes.")]
    public Snapshot PatchScriptFields(string revision, ComponentPatch[] changes) =>
        Change(revision, stamp =>
        {
            if (changes is not { Length: >= 1 and <= Project.MaximumSceneObjects })
                throw new McpException($"Expected 1 to {Project.MaximumSceneObjects} components");
            static ScriptFieldPatch Read(ComponentPatch change)
            {
                if (change == null) throw new McpException("Missing component patch");
                var script = Id(change.Script);
                return new(Id(change.Id), script, ReadFields(change.Values ?? [], script), change.Reset);
            }
            if (changes.Length == 1)
            {
                var one = Read(changes[0]);
                project.PatchScriptFields(stamp, one.ObjectId, one.Script, one.Values, one.Reset);
                return;
            }
            var patches = new ScriptFieldPatch[changes.Length];
            for (int i = 0; i < changes.Length; ++i) patches[i] = Read(changes[i]);
            project.PatchScriptFieldsBatch(stamp, patches);
        });

    [McpServerTool(Name = "scene_set_script_fields", Destructive = true, OpenWorld = false, UseStructuredContent = true)]
    [Description("Replace the complete saved override list of one attached script in one undo action. Inspect scene_script_fields first. Each value needs its numeric field and exactly one of boolean, integer, number, vector (three numbers), text or target (object ID string, 0 to clear). Omitted fields revert to initializers. To change only some fields use scene_patch_script_fields.")]
    public Snapshot SetScriptFields(string revision, string id, string script, Setting[] values) =>
        Change(revision, stamp =>
        {
            ulong asset = Id(script);
            if (!project.ScriptTypes.Any(type => type.Id == asset)) throw new McpException("Unknown script ID");
            project.SetScriptFields(stamp, Id(id), asset, ReadFields(values, asset));
        });

    [McpServerTool(Name = "scene_set_script_fields_batch", Destructive = true, OpenWorld = false, UseStructuredContent = true)]
    [Description("Apply up to 262144 component overrides in one revision and undo action. Each entry supplies id, script and the complete values list as in scene_set_script_fields. To retain omitted fields use scene_patch_script_fields. Each object and script pair must be unique. A failed entry leaves the entire selection unchanged.")]
    public Snapshot SetScriptFieldsBatch(string revision, ComponentSettings[] changes) =>
        Change(revision, stamp =>
        {
            if (changes is not { Length: >= 1 and <= Project.MaximumSceneObjects })
                throw new McpException($"Expected 1 to {Project.MaximumSceneObjects} components");
            var edits = new ScriptFieldEdit[changes.Length];
            for (int i = 0; i < changes.Length; ++i)
            {
                var change = changes[i] ?? throw new McpException("Missing component edit");
                var script = Id(change.Script);
                edits[i] = new(Id(change.Id), script, ReadFields(change.Values, script));
            }
            project.SetScriptFieldsBatch(stamp, edits);
        });
}

