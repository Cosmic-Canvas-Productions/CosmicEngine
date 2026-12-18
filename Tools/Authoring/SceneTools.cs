using ModelContextProtocol;
using ModelContextProtocol.Protocol;
using ModelContextProtocol.Server;
using System.ComponentModel;
using System.Globalization;
using System.Numerics;
using System.Text.Json.Serialization;

namespace Cosmic.Tools;

internal sealed record Snapshot(string Revision, string Selection, uint ObjectCount, bool Playing,
                                string Tick, bool CanUndo, bool CanRedo, bool HasCatalog, uint AssetCount,
                                [property:JsonIgnore(Condition=JsonIgnoreCondition.WhenWritingNull)] string? RestoredTick=null,
                                [property:JsonIgnore(Condition=JsonIgnoreCondition.WhenWritingNull)] string? GameTick=null)
{
    [JsonIgnore(Condition=JsonIgnoreCondition.WhenWritingDefault)]
    public bool InLevel { get; init; }
    [JsonIgnore(Condition=JsonIgnoreCondition.WhenWritingNull)]
    public string? EditLevelId { get; init; }
    [JsonIgnore(Condition=JsonIgnoreCondition.WhenWritingNull)]
    public string? LevelId { get; init; }
    [JsonIgnore(Condition=JsonIgnoreCondition.WhenWritingNull)]
    public string? LevelResult { get; init; }
    [JsonIgnore(Condition=JsonIgnoreCondition.WhenWritingNull)]
    public string? EnteringLevel { get; init; }
}
internal sealed record Model(string Asset, string[] Materials);
internal sealed record Lamp(float[] Intensity, float Range, float Radius);
internal sealed record Components(
    [property: JsonRequired, JsonIgnore(Condition = JsonIgnoreCondition.Never)] Model? Mesh,
    [property: JsonRequired, JsonIgnore(Condition = JsonIgnoreCondition.Never)] CameraComponent? Camera,
    [property: JsonRequired, JsonIgnore(Condition = JsonIgnoreCondition.Never)] Lamp? Light);
internal sealed record Item(string Id, string Parent, string Name, float[] Local, float[] World,
                            Components Components, string[] Scripts, bool CanHostBody, bool Visible, bool VisibleInHierarchy,
                            [property:JsonIgnore(Condition=JsonIgnoreCondition.WhenWritingNull)] BodySpec? Body);
internal sealed record Page(Snapshot State, Item[] Objects);
internal sealed record Saved(Snapshot State, string File);
internal sealed record Asset(string Kind, string Id, string Name, string Source, uint MaterialSlots);
internal sealed record AssetsPage(Snapshot State, Asset[] Assets);
internal sealed record UsersPage(Snapshot State, string[] Objects, uint Next);
internal sealed record ScriptInfo(string Id, string Name, int PoolSize,bool Animated);
internal sealed record Catalogue(ScriptInfo[] Scripts);
internal sealed record InputActions(IReadOnlyList<ActionDefinition> Buttons, IReadOnlyList<ActionDefinition> Movement);
internal sealed record InputStep(int Ticks, float Horizontal, float Vertical, string[] Held, string[] Taps);
internal sealed record InputsPage(int Hertz, int Ticks, int Offset, int Next, string ExpectedWorld, InputStep[] Steps);
internal sealed record ReplayProgress(Snapshot State, int Remaining, string ExpectedWorld, string? World, bool? Matched);
internal sealed record Placement(string Id, string Parent, float[] Local);
[JsonUnmappedMemberHandling(JsonUnmappedMemberHandling.Disallow)]
internal sealed record Draft(string Name, string? Parent = null, int? ParentIndex = null,
                             float[]? Local = null, Components? Components = null, string[]? Scripts = null,
                             string? ImportedMesh = null, Setting[]? Fields = null, BodySpec? Body = null);
internal sealed record Created(Snapshot State, string[] Ids);

internal sealed partial class SceneTools(Project project, string? output, ScenePreview? preview, GameActions actions,
                                         InputReplay? replay, ScriptSource? scriptUpdates = null,
                                         Func<GameActions,GameActions>? applyBindings = null)
{
    private readonly object gate = new();
    private string session = Guid.NewGuid().ToString("N");

    private static string Number(ulong id) => id.ToString(CultureInfo.InvariantCulture);
    private static ulong Id(string value)
    {
        if (!ulong.TryParse(value, NumberStyles.None, CultureInfo.InvariantCulture, out var id) || Number(id) != value)
            throw new McpException("Expected a decimal object or asset ID string");
        return id;
    }

    private static float[] Matrix(Matrix4x4 m) =>
        [m.M11, m.M12, m.M13, m.M14, m.M21, m.M22, m.M23, m.M24,
         m.M31, m.M32, m.M33, m.M34, m.M41, m.M42, m.M43, m.M44];

    private static Matrix4x4 ReadMatrix(float[]? m)
    {
        if (m is not { Length: 16 }) throw new McpException("Supply 16 local matrix values per transform");
        return new(m[0], m[1], m[2], m[3], m[4], m[5], m[6], m[7],
                   m[8], m[9], m[10], m[11], m[12], m[13], m[14], m[15]);
    }

    private static ulong[] ReadScripts(string[] scripts)
    {
        if (scripts == null || scripts.Length > 64) throw new McpException("Supply at most 64 script IDs");
        return scripts.Select(Id).ToArray();
    }

    internal static Item Describe(SceneObject obj)
    {
        var mesh = obj.Mesh is { } m ? new Model(Number(m.Asset), m.Materials.Select(Number).ToArray()) : null;
        var light = obj.Light is { } l ? new Lamp([l.Intensity.X, l.Intensity.Y, l.Intensity.Z], l.Range, l.Radius) : null;
        return new(Number(obj.Id), Number(obj.Parent), obj.Name, Matrix(obj.Local), Matrix(obj.World),
                   new(mesh, obj.Camera, light), obj.Scripts.Select(Number).ToArray(), obj.CanHostBody,
                   obj.Visible, obj.VisibleInHierarchy, obj.Body is { } body ? Describe(body) : null);
    }

    private Snapshot Describe(SceneState state)
    {
        var stamp = state.Revision;
        string token = $"{session}.{stamp.Generation:x}.{stamp.Edit:x}.{stamp.Tick:x}";
        var origin = state.RestoredTick;
        return new(token, Number(state.Selection), state.Count, state.Playing, Number(stamp.Tick),
                   state.CanUndo, state.CanRedo, state.HasCatalog, state.AssetCount,
                   origin.HasValue ? Number(origin.Value) : null,
                   origin.HasValue || state.LevelId.HasValue ? Number(state.GameTick) : null)
        {
            InLevel=state.InLevel,
            EditLevelId=state.EditLevelId.HasValue ? Number(state.EditLevelId.Value) : null,
            LevelId=state.LevelId.HasValue ? Number(state.LevelId.Value) : null,
            EnteringLevel=state.EnteringLevel.HasValue ? Number(state.EnteringLevel.Value) : null,
            LevelResult=state.LevelId.HasValue ? project.LastLevelVisit?.Result.ToString() : null
        };
    }

    // SDK requests may arrive concurrently. A command, its revision check
    // and the returned snapshot form one operation on this project.
    // Optional interactive request scope. The session gate is held for
    // both permission verification and mutation observations.
    internal Action? CheckAccess {get;set;}
    internal Action<bool>? ObserveChange {get;set;}
    internal Snapshot CurrentUnderLock()
    {
        if (!Monitor.IsEntered(gate)) throw new SynchronizationLockException();
        return Describe(project.State);
    }
    private T Access<T>(Func<T> operation)
    {
        lock (gate)
        {
            if (ending) throw new McpException("The scene session is closing");
            CheckAccess?.Invoke();
            try { return operation(); }
            catch (Exception error) when (error is InvalidOperationException or ArgumentException)
            {
                throw new McpException(error.Message, error);
            }
        }
    }

    private SceneState Expected(string revision)
    {
        var current = project.State;
        if (revision != Describe(current).Revision)
            throw new McpException("Stale scene revision. Inspect the scene before retrying.");
        return current;
    }

    // A window can request one dispatcher turn when a write completes.
    // Reads never trigger more reads. A failing command can also restore
    // the edit world or emit diagnostics, so always notify after a write.
    internal event Action? Invalidated;
    private T Mutate<T>(Func<T> operation)
    {
        try
        {
            if (ObserveChange is not {} observe) return Access(operation);
            return Access(()=>
            {
                observe(false);
                var result=operation();
                observe(true);
                return result;
            });
        }
        finally { Invalidated?.Invoke(); }
    }

    internal Snapshot Change(string revision, Action<Revision> apply) => Mutate(() =>
    {
        apply(Expected(revision).Revision);
        return Describe(project.State);
    });

    [McpServerTool(Name = "scene_status", ReadOnly = true, OpenWorld = false, UseStructuredContent = true)]
    [Description("Inspect the project, edit history and play clock. Tick counts this play generation. InLevel identifies a transient scene. A registered game reports editLevelId for the authored document. During play it also reports levelId, total gameTick and the latest levelResult. A restored session also reports restoredTick and gameTick, including the saved progress. Supply the returned revision with every mutation.")]
    public Snapshot Status() => Access(() => Describe(project.State));

    [McpServerTool(Name = "scene_list", ReadOnly = true, OpenWorld = false, UseStructuredContent = true)]
    [Description("Read up to 128 objects in document order. IDs are decimal strings, 0 means no parent. Matrices use column order with translation at offsets 12 through 14. During play visible is the local setting. visibleInHierarchy includes all ancestors.")]
    public Page List(int offset = 0, int limit = 32) => Access(() =>
    {
        var current = project.State;
        if (offset < 0 || offset > current.Count || limit is < 1 or > 128)
            throw new McpException("Invalid offset or limit");
        var items = new Item[Math.Min((int)current.Count - offset, limit)];
        for (int i = 0; i < items.Length; ++i) items[i] = Describe(project.At((uint)(offset + i)));
        return new Page(Describe(current), items);
    });

    [McpServerTool(Name = "scene_get", ReadOnly = true, OpenWorld = false, UseStructuredContent = true)]
    [Description("Read one scene object by persistent ID, including its world transform, optional authored body and ordered script IDs. During play visible controls meshes and lights. Check visibleInHierarchy for the combined result. Scripts and bodies keep running. Use play_physics for live velocities.")]
    public Page Get(string id) => Access(() => new Page(Describe(project.State), [Describe(project.Find(Id(id)))]));

    [McpServerTool(Name = "scene_assets", ReadOnly = true, OpenWorld = false, UseStructuredContent = true)]
    [Description("List up to 128 project meshes and materials by kind and persistent ID. Each mesh specifies its required number of material slots. The source is a provider key. For behaviours use scene_script_types.")]
    public AssetsPage Assets(int offset = 0, int limit = 32) => Access(() =>
    {
        var current = project.State;
        if (offset < 0 || offset > current.AssetCount || limit is < 1 or > 128)
            throw new McpException("Invalid offset or limit");
        var assets = new Asset[Math.Min((int)current.AssetCount - offset, limit)];
        for (int i = 0; i < assets.Length; ++i) assets[i] = Describe(project.AssetAt((uint)(offset + i)));
        return new AssetsPage(Describe(current), assets);
    });

    [McpServerTool(Name = "scene_asset_users", ReadOnly = true, OpenWorld = false, UseStructuredContent = true)]
    [Description("List persistent IDs of objects using a mesh, material or script in this scene. Set kind to mesh, material or script. Start at offset 0. Pass next as offset while it is nonzero and the returned revision is unchanged.")]
    public UsersPage AssetUsers(string kind, string id, int offset = 0, int limit = 32) => Access(() =>
    {
        var type = kind switch
        {
            "mesh" => AssetKind.Mesh,
            "material" => AssetKind.Material,
            "script" => AssetKind.Script,
            _ => throw new McpException("Use mesh, material or script")
        };
        if (offset < 0 || limit is < 1 or > 128) throw new McpException("Invalid offset or limit");
        Span<ulong> ids = stackalloc ulong[limit];
        var page = project.AssetUsers(type, Id(id), (uint)offset, ids);
        var objects = new string[page.Count];
        for (int i = 0; i < objects.Length; ++i) objects[i] = Number(ids[i]);
        return new UsersPage(Describe(project.State), objects, page.Next);
    });

    [McpServerTool(Name = "scene_reload_assets", Destructive = false, OpenWorld = false, UseStructuredContent = true)]
    [Description("Reload the catalog or imported library selected by the host. Edit mode only. A concurrent edit, invalid input or missing asset required by undo or redo rejects the candidate. Inspect scene_asset_sources for import statistics.")]
    public async Task<Snapshot> ReloadAssets(string revision, CancellationToken cancellationToken)
    {
        cancellationToken.ThrowIfCancellationRequested();
        if (!project.HasLibrary) return Change(revision, project.ReloadAssets);
        using var request = Access(() => project.BeginReload(Expected(revision).Revision));
        try
        {
            await Task.Run(() => request.Prepare(cancellationToken), cancellationToken);
            return Change(revision, _ => request.Commit(cancellationToken));
        }
        catch (InvalidOperationException error) { throw new McpException(error.Message, error); }
    }

    [McpServerTool(Name = "scene_script_types", ReadOnly = true, OpenWorld = false, UseStructuredContent = true)]
    [Description("List IDs, component names and per-root pool sizes in the trusted game assembly. Zero means an ordinary component.")]
    public Catalogue ScriptTypes() => new(project.ScriptTypes.Select(s => new ScriptInfo(Number(s.Id),s.Name,s.PoolSize,s.Animated)).ToArray());

    [McpServerTool(Name = "scene_create", Destructive = false, OpenWorld = false, UseStructuredContent = true)]
    [Description("Create and select a transform object in memory. The selection field contains its new ID.")]
    public Snapshot Create(string revision, string name, string parent = "0") =>
        Change(revision, stamp => project.Create(stamp, name, Id(parent)));

    [McpServerTool(Name = "scene_rename", Destructive = false, OpenWorld = false, UseStructuredContent = true)]
    [Description("Change the name of a scene object in edit mode. Names use up to 1024 UTF-8 bytes. The persistent ID, selection, parent and components stay unchanged. Empty clears the name.")]
    public Snapshot Rename(string revision, string id, string name) =>
        Change(revision, stamp => project.Rename(stamp, Id(id), name));

    [McpServerTool(Name = "scene_create_batch", Destructive = false, OpenWorld = false, UseStructuredContent = true)]
    [Description("Create 1 to 1024 named objects in one undo action. Supply an optional parent ID or zero-based parentIndex, local matrix (default identity), components as in scene_get, scripts as ID strings and an optional body as in scene_set_bodies. A fields entry supplies script ID, field number and one value from scene_script_fields. Use targetIndex to link to another new object by zero-based batch index. For imported projects choose importedMesh for default materials or components.mesh for explicit overrides. Forward references are allowed. Returns state and new IDs in input order. Invalid batches change nothing.")]
    public Created CreateBatch(string revision, Draft[] objects)
    {
        ulong first = 0;
        var state = Change(revision, stamp =>
        {
            if (objects is not { Length: >= 1 and <= 1024 }) throw new McpException("Supply 1 to 1024 objects");
            var edits = new NewObject[objects.Length];
            for (int i = 0; i < edits.Length; ++i)
            {
                var draft = objects[i];
                if (draft?.Name == null) throw new McpException("Each object needs a name");
                if (draft.Parent != null && draft.ParentIndex != null)
                    throw new McpException("Supply parent or parentIndex, not both");
                var parts = draft.Components;
                var (mesh, light) = parts == null ? (null, null) : ReadComponents(parts);
                edits[i] = new(draft.Name, draft.Parent == null ? 0 : Id(draft.Parent), draft.ParentIndex,
                    draft.Local == null ? null : ReadMatrix(draft.Local), mesh, parts?.Camera, light,
                    draft.Scripts == null ? null : ReadScripts(draft.Scripts),
                    draft.ImportedMesh == null ? null : Id(draft.ImportedMesh),
                    draft.Fields == null ? null : ReadFields(draft.Fields)) { Body=ReadBody(draft.Body) };
            }
            first = project.CreateBatch(stamp, edits);
        });
        var ids = new string[objects.Length];
        for (int i = 0; i < ids.Length; ++i) ids[i] = Number(first + (ulong)i);
        return new(state, ids);
    }

    [McpServerTool(Name = "scene_group", Destructive = true, OpenWorld = false, UseStructuredContent = true)]
    [Description("Move 1 to 1024 disjoint branches under a new selected root in one undo action. Supply a name and a list of member ID strings. Their IDs and world poses are preserved. They stop following their previous parents. The optional pivot is a 16-number world matrix as in scene_get. It defaults to world axes at the first member's position. Supply a body as in scene_set_bodies to put physics on the new root when the visual is scaled or parented. Existing body roots and overlapping branches are rejected. Returns the new root ID in selection.")]
    public Snapshot Group(string revision, string name, string[] members, float[]? pivot=null, BodySpec? body=null) =>
        Change(revision, stamp =>
        {
            if (members is not { Length: >=1 and <=1024 }) throw new McpException("Supply 1 to 1024 group members");
            Span<ulong> ids=stackalloc ulong[members.Length];
            for (int i=0;i<ids.Length;++i) ids[i]=Id(members[i]);
            project.Group(stamp,ids,name,pivot==null ? null : ReadMatrix(pivot),ReadBody(body));
        });

    [McpServerTool(Name = "scene_duplicate", Destructive = false, OpenWorld = false, UseStructuredContent = true)]
    [Description("Copy an object and its descendants with new IDs in one undo action. The copy keeps the original parent. Selection returns the new root ID.")]
    public Snapshot Duplicate(string revision, string id) => Change(revision, stamp => project.Duplicate(stamp, Id(id)));

    [McpServerTool(Name = "scene_components", Destructive = true, OpenWorld = false, UseStructuredContent = true)]
    [Description("Replace the mesh, camera and light on an object together. Supply all three fields from scene_get.components, using null to remove a component. Mesh material IDs follow primitive order. Light intensity is linear RGB in candela, range and radius in metres. Bodies, scripts and transforms are unaffected.")]
    public Snapshot SetComponents(string revision, string id, Components components) => Change(revision, stamp =>
    {
        var (mesh, light) = ReadComponents(components);
        project.SetComponents(stamp, Id(id), mesh, components.Camera, light);
    });

    private static (MeshComponent? Mesh, LightComponent? Light) ReadComponents(Components components)
    {
        if (components == null) throw new McpException("Supply components");
        MeshComponent? mesh = null;
        LightComponent? light = null;
        if (components.Mesh is { } m)
        {
            if (m.Materials is not { Length: >= 1 and <= 65536 }) throw new McpException("Invalid material list");
            mesh = new(Id(m.Asset), m.Materials.Select(Id).ToArray());
        }
        if (components.Light is { } l)
        {
            if (l.Intensity is not { Length: 3 } c) throw new McpException("Supply RGB intensity");
            light = new(new(c[0], c[1], c[2]), l.Range, l.Radius);
        }
        return (mesh, light);
    }

    [McpServerTool(Name = "scene_select", Destructive = false, OpenWorld = false, UseStructuredContent = true)]
    [Description("Select a scene object in edit mode. Use ID 0 to clear selection.")]
    public Snapshot Select(string revision, string id) => Change(revision, stamp => project.Select(stamp, Id(id)));

    [McpServerTool(Name = "scene_position", Destructive = false, OpenWorld = false, UseStructuredContent = true)]
    [Description("Set a local position in metres, preserving the parent, rotation and scale. The change is undoable.")]
    public Snapshot Position(string revision, string id, float x, float y, float z) => Change(revision, stamp =>
    {
        var obj = project.Find(Id(id));
        var local = obj.Local;
        local.Translation = new Vector3(x, y, z);
        project.Transform(stamp, obj.Id, obj.Parent, local);
    });

    [McpServerTool(Name = "scene_reparent", Destructive = false, OpenWorld = false, UseStructuredContent = true)]
    [Description("Move an object under a new parent while retaining its local transform. Parent 0 makes a root.")]
    public Snapshot Reparent(string revision, string id, string parent) => Change(revision, stamp =>
    {
        var obj = project.Find(Id(id));
        project.Transform(stamp, obj.Id, Id(parent), obj.Local);
    });

    [McpServerTool(Name = "scene_transform_batch", Destructive = false, OpenWorld = false, UseStructuredContent = true)]
    [Description("Set 1 to 1024 transforms as one undoable edit. Each entry supplies id, parent and a 16-number local matrix as in scene_get. IDs must be unique. Only the final parent hierarchy must be acyclic. Invalid edits leave the whole scene unchanged.")]
    public Snapshot TransformBatch(string revision, Placement[] changes) => Change(revision, stamp =>
    {
        if (changes is not { Length: >= 1 and <= 1024 }) throw new McpException("Supply 1 to 1024 transforms");
        var edits = new TransformChange[changes.Length];
        for (int i = 0; i < changes.Length; ++i)
        {
            var change = changes[i] ?? throw new McpException("Invalid transform");
            edits[i] = new(Id(change.Id), Id(change.Parent), ReadMatrix(change.Local));
        }
        project.TransformBatch(stamp, edits);
    });

    [McpServerTool(Name = "scene_scripts", Destructive = false, OpenWorld = false, UseStructuredContent = true)]
    [Description("Replace the ordered script asset IDs on one object. Empty detaches all. Only components in the assembly supplied at startup can run.")]
    public Snapshot Scripts(string revision, string id, string[] scripts) =>
        Change(revision, stamp => project.SetScripts(stamp, Id(id), ReadScripts(scripts)));

    [McpServerTool(Name = "scene_delete", Destructive = true, OpenWorld = false, UseStructuredContent = true)]
    [Description("Delete a scene object and its descendants in memory as one undoable operation.")]
    public Snapshot Delete(string revision, string id) => Change(revision, stamp => project.Erase(stamp, Id(id)));

    [McpServerTool(Name = "scene_undo", OpenWorld = false, UseStructuredContent = true)]
    [Description("Undo the last edit and restore its selection.")]
    public Snapshot Undo(string revision) => Change(revision, project.Undo);

    [McpServerTool(Name = "scene_redo", OpenWorld = false, UseStructuredContent = true)]
    [Description("Redo the next edit in history.")]
    public Snapshot Redo(string revision) => Change(revision, project.Redo);

    [McpServerTool(Name = "play_begin", OpenWorld = false, UseStructuredContent = true)]
    [Description("Create an isolated play world and start the attached scripts from the trusted game assembly.")]
    public Snapshot Play(string revision) => Change(revision, stamp =>
    {
        BeforePlay?.Invoke();
        project.Play(stamp);
        StartClock();
    });

    // The host can observe a complete run (including MCP and restores).
    // The generated scene token changes on a level switch. The session
    // identity stays fixed from a successful play_begin to play_end.
    internal ulong RunIdentity { get; private set; }
    private string? stopped;
    internal Action? BeforePlay { get; set; }
    internal Action? Started { get; set; }
    internal Action<SceneState>? Stopping { get; set; }
    internal Action? Stopped { get; set; }
    internal Action<SceneState,uint,TickInput>? Stepped { get; set; }
    // Physics inspection is opt-in. The ordinary path still advances a
    // whole batch directly. When tracing, observe each committed tick so
    // a momentary contact isn't lost between UI presentations.
    internal Action<Revision>? InspectTick { get; set; }
    internal void Follow(Revision revision,InputReplay recording,int count)
    {
        if (InspectTick is not {} sample) {project.AdvanceRecorded(revision,recording,count);return;}
        for (int i=0;i<count;i++)
        {
            project.AdvanceRecorded(revision,recording,1);
            revision=project.State.Revision;
            sample(revision);
        }
    }
    internal bool FollowingRecording { get; set; }
    internal void UseRecording(InputReplay? recording)
    {
        lock (gate) replay=recording;
    }

    private void StartClock()
    {
        stopped=null;
        RunIdentity=project.State.Revision.Generation;
        Started?.Invoke();
    }

    [McpServerTool(Name = "play_actions", ReadOnly = true, OpenWorld = false, UseStructuredContent = true)]
    [Description("Inspect named game buttons and their physical bindings. Use exact button names in play_step held and taps. For movement, send horizontal and vertical axes directly.")]
    public InputActions Actions() => Access(() => new InputActions(actions.Buttons, actions.Movement));

    [McpServerTool(Name = "play_inputs", ReadOnly = true, OpenWorld = false, UseStructuredContent = true)]
    [Description("Inspect the recording supplied by the operator. Offset counts elapsed ticks, starting at zero. Each step can be sent to play_step with a fresh revision. Use next as the new offset until it equals ticks. The simulation does not advance.")]
    public InputsPage Inputs(int offset = 0, int limit = 16)
    {
        var (recording,mappings)=Access(()=>(replay,actions));
        if (recording == null || offset < 0 || offset > recording.Ticks || limit is < 1 or > 16)
            throw new McpException("Expected a recording offset and 1 to 16 steps");
        string[] Names(ulong mask) => mask == 0 ? [] : mappings.Buttons.Where(a => (mask & (1UL << (a.Id-1))) != 0)
            .Select(a => a.Name).ToArray();
        int next = offset;
        var steps = new List<InputStep>(limit);
        while (next < recording.Ticks && steps.Count < limit)
        {
            int count = recording.RunLength(next, 1200);
            var sample = recording.Samples[next];
            steps.Add(new(count, sample.Move.X, sample.Move.Y, Names(sample.Buttons.Held), Names(sample.Buttons.Pulses)));
            next += count;
        }
        return new(InputReplay.Hertz, recording.Ticks, offset, next,
                   recording.ExpectedWorld.ToString("x16", CultureInfo.InvariantCulture), steps.ToArray());
    }

    [McpServerTool(Name = "play_replay", OpenWorld = false, UseStructuredContent = true)]
    [Description("Advance the next 1 to 1200 ticks from the operator's recording, starting at the current input position across levels. Omit ticks to run up to 1200 or the end. Use play_begin first. At the end, matched compares the route, world poses and visibility with the recording. The play world remains open for inspection even on a mismatch.")]
    public ReplayProgress Replay(string revision, int? ticks = null) => Mutate(() =>
    {
        var state = Expected(revision);
        if (replay == null || !state.Playing || state.RunTick >= (ulong)replay.Ticks)
            throw new McpException("Start play and request ticks before the end of the recording");
        int remaining = replay.Ticks - (int)state.RunTick;
        int count = ticks ?? Math.Min(1200, remaining);
        if (count is < 1 or > 1200 || count > remaining)
            throw new McpException("Request 1 to 1200 ticks within the recording");
        Follow(state.Revision, replay, count);
        var after = project.State;
        remaining -= count;
        ulong? world = remaining == 0 ? project.WorldDigest(after.Revision) : null;
        return new ReplayProgress(Describe(after), remaining,
            replay.ExpectedWorld.ToString("x16", CultureInfo.InvariantCulture),
            world?.ToString("x16", CultureInfo.InvariantCulture), world.HasValue ? world == replay.ExpectedWorld : null);
    });

    [McpServerTool(Name = "play_step", OpenWorld = false, UseStructuredContent = true)]
    [Description("Run 1 to 1200 ticks at 120 Hz. Both axes range from -1 to 1. Supply all held button names for this step, omitting a previous hold releases it. Each tap reports a press and release on the first tick. Use play_actions to inspect a trusted game's controls.")]
    public Snapshot Step(string revision, int ticks = 1, float horizontal = 0, float vertical = 0,
                         string[]? held = null, string[]? taps = null) => Change(revision, stamp =>
    {
        if (ticks is < 1 or > 1200) throw new McpException("Supply 1 to 1200 ticks");
        if (FollowingRecording) throw new McpException("Replay owns the input stream. Use recorded input or stop Play.");
        var input=new TickInput(new(horizontal,vertical), actions.Sample(held,taps));
        var before=Stepped==null ? default : project.State;
        if (InspectTick is {} sample)
        {
            var buttons=input.Buttons;
            for (int i=0;i<ticks;i++)
            {
                project.Advance(stamp,1,input.Move,buttons);
                stamp=project.State.Revision;
                sample(stamp);
                buttons=buttons with {Pulses=0};
            }
        }
        else project.Advance(stamp, (uint)ticks, input.Move, input.Buttons);
        Stepped?.Invoke(before,(uint)ticks,input);
    });

    [McpServerTool(Name = "play_end", OpenWorld = false, UseStructuredContent = true)]
    [Description("Stop scripts, discard play changes and return to the edit world.")]
    public Snapshot Stop(string revision) => Change(revision, stamp =>
    {
        if (Stopping!=null && project.State.Playing) Stopping(project.State);
        project.Stop(stamp);
        if (Stopped!=null) stopped=Describe(project.State).Revision;
        Stopped?.Invoke();
    });

    [McpServerTool(Name = "scene_preview", ReadOnly = true, OpenWorld = false)]
    [Description("Render a 640 by 360 PNG from the current edit or play state using the accepted assets and first scene camera. Pass the current revision. The simulation does not advance. One preview may run at a time.")]
    public Task<CallToolResult> Preview(string revision, CancellationToken cancellationToken)
    {
        if (preview == null) throw new McpException("Preview is disabled for this session");
        return preview.Render(() => Access(() =>
        {
            var current = Expected(revision);
            return (Describe(current), project.Freeze(current.Revision));
        }), project.HasLibrary, cancellationToken);
    }

    // Only copies made by this process are eligible for Studio reopening.
    // The path is never supplied by a client. Keep bounded metadata only.
    private readonly Queue<DiskScene> copies=new(32);
    internal bool CanSave => output!=null;
    internal DiskScene Copy(string file) => Access(() =>
        copies.FirstOrDefault(saved=>Path.GetFileName(saved.FileName)==file) ??
            throw new McpException("Choose one of this session's 32 most recent scene copies"));

    internal void InstallScene(PreparedScene load,uint documentLevel=0)
    {
        string next=Guid.NewGuid().ToString("N");
        Mutate(() =>
        {
            project.CommitScene(load,documentLevel);
            session=next; // invalidate old revision and diagnostic cursor tokens together
            return true;
        });
    }

    [McpServerTool(Name = "scene_save_copy", Destructive = false, OpenWorld = false, UseStructuredContent = true)]
    [Description("Save the specified edit revision as a new uniquely named scene in the output directory approved at startup. The source is never overwritten. The returned state identifies the captured version.")]
    public async Task<Saved> SaveCopy(string revision,CancellationToken cancellationToken)
    {
        if (output == null) throw new McpException("Saving is disabled for this session");
        string file = $"Cosmic-{Guid.NewGuid():N}.scene.json";
        var capture=Access(() =>
        {
            var current=Expected(revision);
            if (current.Playing) throw new McpException("Exit play before saving the authored scene");
            return (State:Describe(current),Copy:project.BeginDocument(current.Revision));
        });
        using var copy=capture.Copy;
        try
        {
            var entry=await Task.Run(()=>SceneStorage.Create(Path.Combine(output,file),
                stream=>project.WriteDocument(copy,stream,cancellationToken),cancellationToken),cancellationToken);
            lock (gate)
            {
                if (copies.Count==32) copies.Dequeue();
                copies.Enqueue(entry);
            }
            return new(capture.State,file);
        }
        catch (InvalidOperationException error) { throw new McpException(error.Message,error); }
        catch (Exception error) when (error is IOException or UnauthorizedAccessException)
        {
            throw new McpException("Cannot create the requested copy", error);
        }
    }
}
