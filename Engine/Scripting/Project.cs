using System.Numerics;
using System.Reflection;
using System.Runtime.InteropServices;

namespace Cosmic;

public readonly record struct SceneState(Revision Revision, ulong Selection, uint Count,
                                         bool Playing, bool CanUndo, bool CanRedo, bool HasCatalog, uint AssetCount)
{
    public bool InLevel { get; init; }
    /// <summary>The document in the editor. Zero is the game's starting scene.</summary>
    public uint? EditLevelId { get; init; }
    /// <summary>The current gameplay level. Null outside a registered run.</summary>
    public uint? LevelId { get; init; }
    /// <summary>A committed entry requested at this tick, awaiting owner activation.</summary>
    public uint? EnteringLevel { get; init; }
    /// <summary>Input position across all level changes in this run.</summary>
    public ulong RunTick => checked(Revision.Tick+RunOrigin);
    /// <summary>Game tick at the start of this restored session, if any.</summary>
    public ulong? RestoredTick { get; init; }
    /// <summary>Game progress including the saved origin and earlier levels in this run.</summary>
    public ulong GameTick => checked((RestoredTick ?? 0)+RunTick);
    internal ulong RunOrigin { get; init; }
}
public enum AssetKind : uint { Mesh = 1, Material = 2, Script = 3, Sound = 4, TransformTrack = 5 }
public sealed record AssetInfo(AssetKind Kind, ulong Id, string Name, string Source, uint Slots);
public readonly record struct ReferencePage(uint Count, uint Next);
public sealed record MeshComponent(ulong Asset, ulong[] Materials);
public readonly record struct MaterialVariantSlot(int Slot,ulong Original,ulong Material);
public sealed record MaterialVariant(uint Index,string Name,IReadOnlyList<MaterialVariantSlot> Slots);
/// <summary>Meshes sharing one model use the same group and variant indices.</summary>
public sealed record MaterialVariantSet(ulong Group,IReadOnlyList<MaterialVariant> Variants)
{
    /// <summary>Restore participating slots, then apply one named choice. Other overrides remain intact.</summary>
    public ulong[] Resolve(ReadOnlySpan<ulong> current,uint? index)
    {
        var result=current.ToArray();
        foreach (var variant in Variants)
            foreach (var choice in variant.Slots) result[choice.Slot]=choice.Original;
        if (index is {} key)
            foreach (var variant in Variants)
                if (variant.Index==key)
                    foreach (var choice in variant.Slots) result[choice.Slot]=choice.Material;
        return result;
    }
}
public sealed record CameraComponent(float VerticalFovRadians)
{
    public CameraSettings Settings { get; init; } = new();
}
/// <summary>Extended shapes use the local radius and the object's linear transform.
/// A rectangle spans local XY and emits towards local −Z.</summary>
public enum LightShape { Punctual, Rectangle, Sphere, Volume }
/// <summary>Distance falloff for a local light, normalized at one metre.</summary>
public enum LightDecay { Quadratic, Constant, Linear, Cubic }
/// <summary>Linear RGB candela or directional lux. Local distances are in metres.
/// Zero radius selects an ideal point. Zero range leaves inverse-square falloff unbounded.</summary>
public sealed record LightComponent(Vector3 Intensity, float Range, float Radius);
/// <summary>Half angles in radians. A point light has two zero angles. Moving is independent of the beam shape.</summary>
public readonly record struct LightSettings(float InnerRadians, float OuterRadians, bool Moving)
{
    /// <summary>A parallel beam along local -Z. Set both angles to zero and supply RGB illuminance in lux.</summary>
    public bool Directional { get; init; }
    public LightShape Shape { get; init; }
    public LightDecay Decay { get; init; }
    /// <summary>Keep an explicitly closed spot at zero angles. Positive outer angles always form a beam.</summary>
    public bool ExplicitCone { get; init; }
    public bool Unshadowed { get; init; }
    public bool Disabled { get; init; }
}
public sealed record SceneObject(ulong Id, ulong Parent, string Name, Matrix4x4 Local, Matrix4x4 World,
                                 MeshComponent? Mesh, CameraComponent? Camera, LightComponent? Light, ulong[] Scripts)
{
    /// <summary>Captured with the other components. Null only when this object has no light.</summary>
    public LightSettings? LightProfile { get; init; }
    private readonly StoredParticles? particles;
    /// <summary>Particle settings and elapsed time captured with the other components.</summary>
    public ParticleState? Particles
    {
        get => particles?.State;
        init => particles = value is { } state ? new(state) : null;
    }
    // Check just the pose. The edit still validates all authored settings
    // and the current revision before committing anything.
    public bool CanHostBody => Parent==0 && Native.cosmic_body_root_issue(Parent,Local)==0;
    public bool Visible { get; init; } = true;
    public bool VisibleInHierarchy { get; init; } = true;
    private readonly StoredBody? body;
    public BodyDefinition? Body
    {
        get => body?.Value;
        init => body = value is { } definition ? new(definition) : null;
    }
}

// A headless project serializes tool commands. The native session owns the
// scene, revisions, history, simulation clock and lifetime of the play world.
public sealed unsafe partial class Project : IDisposable
{
    public const uint DefaultWorkerLimit=4, MaximumWorkerLimit=64;
    /// <summary>Maximum lanes per computation team, counting the caller. Some readers use fewer.</summary>
    public uint WorkerLimit { get; }

    private readonly object gate = new();
    private readonly RuntimeHandle owner;
    internal string? LibraryPath { get; }
    private readonly bool measureAllocations;
    private Dispatcher dispatcher;
    private long previousCallbackBytes;

    public Project(string sceneFile, Assembly? trustedScripts = null, bool measureAllocations = false,
                   uint workerLimit = DefaultWorkerLimit, string? catalogFile = null, string? libraryFile = null)
        : this(Guid.Empty,sceneFile,trustedScripts,measureAllocations,workerLimit,catalogFile,libraryFile) { }

    public Project(Guid gameId, string sceneFile, Assembly? trustedScripts = null, bool measureAllocations = false,
                   uint workerLimit = DefaultWorkerLimit, string? catalogFile = null, string? libraryFile = null)
        : this(gameId,sceneFile,trustedScripts,measureAllocations,workerLimit,catalogFile,libraryFile,null) { }

    /// <summary>
    /// Open an editable source recipe with a private, disposable conversion cache.
    /// Use a trusted directory outside the asset tree. Every input is still
    /// hashed. Inspect Library.Cache for this revision's cache outcome.
    /// </summary>
    public static Project OpenEditable(Guid gameId, string sceneFile, string libraryFile, string cacheDirectory,
                                       Assembly? trustedScripts = null, bool measureAllocations = false,
                                       uint workerLimit = DefaultWorkerLimit)
    {
        ArgumentException.ThrowIfNullOrWhiteSpace(libraryFile);
        ArgumentException.ThrowIfNullOrWhiteSpace(cacheDirectory);
        return new Project(gameId,sceneFile,trustedScripts,measureAllocations,workerLimit,null,libraryFile,
                           Path.GetFullPath(cacheDirectory));
    }

    internal delegate int PlayerLibraryOpener(string scene,string library,uint workers,out nint runtime);

    // The player has already selected the level index. Pin it for both
    // execution and verification, including the absence of an index.
    internal static Project OpenPlayer(Guid id,string file,Assembly? scripts,bool measure,
        string provider,bool imported,LevelLibrary? levels,PlayerLibraryOpener? open=null,uint workerLimit=DefaultWorkerLimit) =>
        new(id,file,scripts,measure,workerLimit,imported ? null : provider,imported ? provider : null,null,false,levels,open);

    internal (RuntimeHandle Owner,Dispatcher Scripts) PlayerBindings => (owner,dispatcher);

    private Project(Guid gameId, string sceneFile, Assembly? trustedScripts, bool measureAllocations,
                    uint workerLimit, string? catalogFile, string? libraryFile, string? cache,
                    bool discover=true,LevelLibrary? levels=null,PlayerLibraryOpener? open=null)
    {
        if (catalogFile != null && libraryFile != null) throw new ArgumentException("Choose one asset provider");
        if (workerLimit is 0 or >MaximumWorkerLimit) throw new ArgumentOutOfRangeException(nameof(workerLimit));
        WorkerLimit=workerLimit;
        Native.VerifyLayout(Native.cosmic_version());
        NativeBindings.Prepare(typeof(Native));
        this.measureAllocations = measureAllocations;
        GameId = gameId;
        dispatcher = new Dispatcher(trustedScripts, measureAllocations);
        var path = Path.GetFullPath(sceneFile);
        library=discover ? LevelLibrary.Discover(Path.GetDirectoryName(path)!) : levels;
        dispatcher.DataFiles=new(library?.Root ?? Path.GetDirectoryName(path)!);
        HasLibrary = libraryFile != null;
        LibraryPath = libraryFile == null ? null : Path.GetFullPath(libraryFile);
        nint instance;
        if (open!=null)
        {
            if (LibraryPath==null || cache!=null)
                throw new ArgumentException("Custom content requires a library without a recipe cache");
            Native.Check(open(path,LibraryPath,workerLimit,out instance));
        }
        else if (LibraryPath != null && cache != null)
            Native.Check(Native.cosmic_open_library_cached(path, LibraryPath, cache, workerLimit, out instance));
        else if (LibraryPath != null)
            Native.Check(Native.cosmic_open_library(path, LibraryPath, workerLimit, out instance));
        else
            Native.Check(Native.cosmic_open(path, catalogFile == null ? null : Path.GetFullPath(catalogFile),
                                             workerLimit, out instance));
        owner = new RuntimeHandle(instance, dispatcher);
        try
        {
            if (LibraryPath!=null)
            {
                Character=DescribeCharacter();
                dispatcher.UseCharacter(Character);
            }
            // The first Play, editor read and command-line export must see
            // the same keys as a later Open or script replacement.
            // An unrelated alias in another component must not turn a
            // repairable document into a strict migration. When this file
            // uses an alias, validate and publish the whole change atomically.
            if (dispatcher.HasMigrations && ReviewScripts(State.Revision,includeHistory:false,capacity:0).FormerValues!=0)
            {
                var stamp=State.Revision;
                using var prepared=new PreparedScripts(gate,stamp,dispatcher);
                PublishScripts(stamp,prepared);
            }
        }
        catch { owner.Dispose(); throw; }
    }

    public SceneState State
    {
        get
        {
            lock (gate)
            {
                Native.Check(Native.cosmic_status(owner, out var value));
                var levels=journey?.Controls;
                return new(value.Stamp, value.Selection, value.Count,
                           (value.Flags & 1) != 0, (value.Flags & 2) != 0, (value.Flags & 4) != 0,
                           (value.Flags & 8) != 0, value.Assets)
                {
                    InLevel=(value.Flags & 16)!=0,
                    EditLevelId=library==null ? null : editLevel,
                    LevelId=levels?.Current is uint id && id!=LevelLibrary.External ? id : null,
                    EnteringLevel=journey?.EnteringLevel,
                    RestoredTick=(value.Flags & 1)!=0 ? dispatcher.RestoredTick : null,
                    RunOrigin=levels?.Origin ?? 0
                };
            }
        }
    }

    public long ScriptAllocatedBytes { get { lock (gate) return previousCallbackBytes+dispatcher.AllocatedBytes; } }
    public IReadOnlyList<ScriptType> ScriptTypes { get { lock (gate) return dispatcher.ScriptTypes; } }
    internal ReadOnlySpan<Native.PoolRule> PoolRules { get { lock (gate) return dispatcher.PoolRules; } }
    public GameActions Actions { get { lock (gate) return dispatcher.Actions; } }

    // The Studio bridge publishes immutable renderer data on its own
    // thread. Never return borrowed scene data through this callback.
    internal T WithSceneHandle<T>(Func<RuntimeHandle,T> publish)
    {
        lock (gate) return publish(owner);
    }

    private SceneObject Snapshot(ulong id, uint index)
    {
        lock (gate)
        {
            var lens=new CameraSettings();
            Native.Item item;
            Native.LampProfile profile;
            Native.ParticlePacket particles=default;
            if (Native.Particles.Available)
                Native.Check(Native.Particles.cosmic_object_v3(owner,id,index,out item,out profile,out lens,
                    out particles,(uint)sizeof(Native.ParticlePacket)));
            else if (Native.Cameras.Available)
                Native.Check(Native.Cameras.cosmic_object_v2(owner,id,index,out item,out profile,out lens));
            else Native.Check(Native.cosmic_object_profiled(owner,id,index,out item,out profile));
            var name = Marshal.PtrToStringUTF8(item.Name)!;
            var scripts = new ReadOnlySpan<ulong>(item.Scripts, checked((int)item.ScriptCount)).ToArray();
            var parts = item.Parts;
            var materials = new ReadOnlySpan<ulong>(parts.Materials, checked((int)parts.MaterialCount)).ToArray();
            BodyDefinition? body=item.Body==null ? null : item.Body->Read();
            GC.KeepAlive(owner);
            return new(item.Id, item.Parent, name, item.Local, item.World,
                       (parts.Flags & 4) != 0 ? new(parts.Mesh, materials) : null,
                       (parts.Flags & 1) != 0 ? new(parts.Fov) { Settings=lens } : null,
                       (parts.Flags & 2) != 0 ? new(new(parts.Red, parts.Green, parts.Blue), parts.Range, parts.Radius) : null,
                       scripts) { Body=body, LightProfile=(parts.Flags & 2)!=0 ? profile.Read() : null,
                           Particles=particles.State, Visible=(item.Hidden & Native.HiddenSelf)==0,
                           VisibleInHierarchy=item.Hidden==0 };
        }
    }

    public SceneObject Find(ulong id) => id != 0 ? Snapshot(id, 0) : throw new ArgumentOutOfRangeException(nameof(id));
    public SceneObject At(uint index) => Snapshot(0, index);

    public AssetInfo AssetAt(uint index)
    {
        lock (gate)
        {
            Native.Check(Native.cosmic_asset(owner, index, out var asset));
            var name = Marshal.PtrToStringUTF8(asset.Name)!;
            var source = Marshal.PtrToStringUTF8(asset.Source)!;
            GC.KeepAlive(owner);
            return new(asset.Kind, asset.Id, name, source, asset.Slots);
        }
    }

    /// <summary>Artist-authored alternate material bindings for one mesh in the current catalog.</summary>
    public MaterialVariantSet MaterialVariants(ulong mesh)
    {
        lock (gate)
        {
            Native.Check(Native.cosmic_asset_variants(owner,mesh,null,0,out uint count,out ulong group));
            if (count==0) return new(0,[]);
            var entries=new Native.MaterialChoice[checked((int)count)];
            fixed (Native.MaterialChoice* output=entries)
            {
                Native.Check(Native.cosmic_asset_variants(owner,mesh,output,count,out uint written,out group));
                if (written!=count) throw new InvalidOperationException("The material catalog changed during inspection.");
            }
            List<MaterialVariant> variants=[];
            for (int first=0;first<entries.Length;)
            {
                var index=entries[first].Variant;
                int end=first+1;
                while (end<entries.Length && entries[end].Variant==index) end++;
                var slots=new MaterialVariantSlot[end-first];
                for (int i=first;i<end;i++)
                    slots[i-first]=new(checked((int)entries[i].Slot),entries[i].Original,entries[i].Material);
                variants.Add(new(index,Marshal.PtrToStringUTF8(entries[first].Name)!,slots));
                first=end;
            }
            GC.KeepAlive(owner);
            return new(group,variants);
        }
    }

    public ReferencePage AssetUsers(AssetKind kind, ulong id, uint offset, Span<ulong> result)
    {
        lock (gate)
        {
            if (kind==AssetKind.Sound) return SoundUsers(id,offset,result);
            fixed (ulong* ids = result)
            {
                Native.Check(Native.cosmic_asset_users(owner, kind, id, offset, ids, (uint)result.Length,
                                                       out var written, out var next));
                return new(written, next);
            }
        }
    }

    public void ReloadAssets(Revision expected)
    {
        if (!HasLibrary)
        {
            lock (gate) Native.Check(Native.cosmic_reload_assets(owner, expected));
            return;
        }
        using var request = BeginReload(expected);
        request.Prepare(default);
        request.Commit(default);
    }

    public void SaveNew(Revision expected, string file)
    {
        lock (gate) Native.Check(Native.cosmic_save_new(owner, expected, Path.GetFullPath(file)));
    }

    public void Create(Revision expected, string name, ulong parent = 0)
    {
        _ = NameBytes(name);
        lock (gate) Native.Check(Native.cosmic_create(owner, expected, parent, name));
    }

    public void Rename(Revision expected, ulong id, string name)
    {
        _ = NameBytes(name);
        lock (gate) Native.Check(Native.cosmic_rename(owner, expected, id, name));
    }

    public void Transform(Revision expected, ulong id, ulong parent, Matrix4x4 local) =>
        TransformBatch(expected, [new(id, parent, local)]);

    // Wrap disjoint branches in a selected root, retaining their IDs,
    // scripts and world poses. By default the pivot uses world axes and
    // the first member's world position. Return the new persistent ID.
    public ulong Group(Revision expected, ReadOnlySpan<ulong> members, string name,
                       Matrix4x4? pivot = null, BodyDefinition? body = null)
    {
        if (members.Length is < 1 or >= MaximumSceneObjects) throw new ArgumentOutOfRangeException(nameof(members));
        _ = NameBytes(name);
        var world=pivot.GetValueOrDefault();
        using var pins=new Native.BodyPins();
        var definition=body is { } value ? Native.RigidBody.Pack(in value,pins) : default;
        lock (gate)
        fixed (ulong* ids=members)
        {
            Native.Check(Native.cosmic_group(owner,expected,name,ids,(uint)members.Length,
                pivot.HasValue ? &world : null,body.HasValue ? &definition : null,out ulong root));
            return root;
        }
    }

    public void Duplicate(Revision expected, ulong id)
    {
        lock (gate) Native.Check(Native.cosmic_duplicate(owner, expected, id));
    }

    public void SetComponents(Revision expected, ulong id, MeshComponent? mesh, CameraComponent? camera, LightComponent? light)
        => SetComponents(expected,id,mesh,camera,light,null);

    /// <summary>Replace components in one undoable edit. Omit the profile to retain an existing beam.
    /// Supply two zero angles and clear ExplicitCone to replace a spotlight with a point light.</summary>
    public void SetComponents(Revision expected, ulong id, MeshComponent? mesh, CameraComponent? camera,
                              LightComponent? light, LightSettings? profile)
    {
        if (light==null && profile.HasValue) throw new ArgumentException("A light profile requires a lamp",nameof(profile));
        lock (gate)
        {
            fixed (ulong* ids = mesh?.Materials)
            {
                var parts = PackComponents(mesh, ids, camera, light);
                var packed=Native.LampProfile.Pack(profile.GetValueOrDefault());
                if (camera!=null && Native.Cameras.Available)
                {
                    var lens=camera.Settings;
                    Native.Check(Native.Cameras.cosmic_components_v2(owner,expected,id,in parts,profile.HasValue ? &packed : null,&lens));
                }
                else
                {
                    if (camera!=null) Native.Cameras.Require(camera.Settings);
                    Native.Check(Native.cosmic_components_profiled(owner,expected,id,in parts,profile.HasValue ? &packed : null));
                }
            }
        }
    }

    public void TransformBatch(Revision expected, ReadOnlySpan<TransformChange> changes)
    {
        lock (gate)
        {
            fixed (TransformChange* items = changes)
                Native.Check(Native.cosmic_transforms(owner, expected, items, (uint)changes.Length));
        }
    }

    public void SetScripts(Revision expected, ulong id, ReadOnlySpan<ulong> scripts)
    {
        lock (gate)
        {
            fixed (ulong* ids = scripts) Native.Check(Native.cosmic_scripts(owner, expected, id, ids, (uint)scripts.Length));
        }
    }

    public void Select(Revision expected, ulong id)
    {
        lock (gate) Native.Check(Native.cosmic_select(owner, expected, id));
    }

    public void Erase(Revision expected, ulong id)
    {
        lock (gate) Native.Check(Native.cosmic_erase(owner, expected, id));
    }

    public void Undo(Revision expected)
    {
        lock (gate) Native.Check(Native.cosmic_undo(owner, expected));
    }

    public void Redo(Revision expected)
    {
        lock (gate) Native.Check(Native.cosmic_redo(owner, expected));
    }

    // A monitor serializes different callers but allows same-thread
    // recursion. Never close the active handle or consume the dispatcher's
    // pending exception from a user callback on this project.
    private object ScriptGate => Monitor.IsEntered(gate)
        ? throw new InvalidOperationException("Recursive calls from a project callback are not supported")
        : gate;

    public void Play(Revision expected)
    {
        lock (ScriptGate) LaunchLocked(expected);
    }

    private void LaunchLocked(Revision expected,PreparedLevel? incoming=null)
    {
        BeginRun(expected);
        try
        {
            replayOrigin=OriginFor(dispatcher.RestoreOnStart);
            if (journey is { } run && run.Controls.Current!=editLevel)
                ActivateLevelLocked(expected,incoming ?? throw new InvalidOperationException("Prepare the saved level first"),
                    run.Controls,dispatcher.RestoreOnStart!);
            else
            {
                if (Character!=null) _=CharacterSlots(expected);
                fixed (Native.PoolRule* rules = dispatcher.PoolRules)
                    dispatcher.Check(Native.cosmic_play_pooled(owner,expected,&Dispatcher.Dispatch,owner.Context,
                                                               rules,(uint)dispatcher.PoolRules.Length));
            }
            previousCallbackBytes=0;
            journey?.BeginPreparation(State.Revision,incoming);
        }
        catch
        {
            EndRun();
            throw;
        }
    }

    public void Advance(Revision expected, uint ticks, Vector2 move = default)
    {
        lock (ScriptGate)
        {
            if (journey!=null) AdvanceRun(expected,ticks,new TickInput(move,default));
            else dispatcher.Check(Native.cosmic_advance(owner, expected, ticks, move));
        }
    }

    public void Advance(Revision expected, uint ticks, Vector2 move, ButtonInput buttons)
        =>AdvanceInput(expected,ticks,new TickInput(move,buttons));

    public void AdvanceInput(Revision expected,uint ticks,TickInput input)
    {
        lock (ScriptGate)
        {
            dispatcher.Actions.Validate(input);
            if (journey!=null) AdvanceRun(expected,ticks,input);
            else ApplyInput(expected,ticks,input);
        }
    }

    private void ApplyInput(Revision expected,uint ticks,in TickInput input)
    {
        dispatcher.PendingInput=input;
        try
        {
            dispatcher.Check(Native.cosmic_advance_actions(owner,expected,ticks,input.Move,
                input.Buttons.Held,input.Buttons.Pulses));
        }
        finally { dispatcher.PendingInput=default; }
    }

    // Hash matrix bits in document order, independent of the native player's
    // implementation. Read directly into stack values to avoid per-object
    // copies of names, material slots and script lists.
    public ulong WorldDigest(Revision expected)
    {
        lock (ScriptGate) return DigestLocked(expected);
    }

    private ulong DigestLocked(Revision expected)
    {
        var state = State;
        if (state.Revision != expected) throw new InvalidOperationException("Stale scene revision");
        ulong hash = 14695981039346656037;
        for (uint i = 0; i < state.Count; ++i)
        {
            Native.Check(Native.cosmic_object(owner, 0, i, out var item));
            foreach (uint value in MemoryMarshal.Cast<Matrix4x4, uint>(new ReadOnlySpan<Matrix4x4>(in item.World)))
                hash = unchecked((hash ^ value) * 1099511628211);
            // Preserve the digest of every pre-visibility recording. A hidden
            // object adds one tagged word immediately after its world pose.
            if (item.Hidden != 0)
                hash = unchecked((hash ^ (0x56495300u | item.Hidden)) * 1099511628211);
        }
        if (dispatcher.AnimationCount!=0) hash=dispatcher.AnimationDigest(hash,state.GameTick);
        return journey?.Digest(hash) ?? hash;
    }

    // The local simulation tick and its route origin are the replay cursor.
    // With no scripted crossings, send the complete slice across the ABI
    // once, including continuous input that changes on every fixed tick.
    private void RecordedLocked(Revision expected, InputReplay replay, int ticks)
    {
        if (dispatcher.RequestsActive)
            throw new InvalidOperationException("Use ordinary play without checkpoint requests for input replay");
        if (!replay.Compatible(dispatcher.Actions)) throw new ArgumentException("Different game actions");
        ulong cursor=checked(expected.Tick+(journey?.Controls.Origin ?? 0));
        if (ticks <= 0 || cursor >= (ulong)replay.Ticks || ticks > replay.Ticks - (int)cursor)
            throw new ArgumentOutOfRangeException(nameof(ticks), "The requested ticks are outside the recording");
        int position=checked((int)cursor),end=position+ticks;
        var checks=replay.Checks;
        int mark=replay.IndexAtOrAfter(position);
        if (!checks.IsEmpty)
        {
            replay.MatchStart(replayOrigin);
            if (checks[mark].Tick==position)
                InputReplay.Compare(checks[mark++],MeasureLocked(position));
        }
        while (position<end)
        {
            var page=replay.Page(position,out int offset);
            int next=Math.Min(end,position+page.Ticks-offset);
            if (mark<checks.Length) next=Math.Min(next,checks[mark].Tick);
            int count=next-position;
            var slice=page.Samples.Slice(offset,count);
            if (journey!=null) expected=AdvanceRun(expected,(uint)count,default,slice);
            else if (page.Extended)
            {
                foreach (ref readonly var sample in slice)
                {
                    ApplyInput(expected,1,sample);
                    expected=expected with {Tick=expected.Tick+1};
                }
            }
            else
            {
                fixed (CompactTick* samples = page.Compact.AsSpan(offset,count))
                    dispatcher.Check(Native.cosmic_advance_samples(owner, expected, samples, (uint)count));
                expected=expected with {Tick=expected.Tick+(uint)count};
            }
            position=next;
            if (mark<checks.Length && checks[mark].Tick==position)
                InputReplay.Compare(checks[mark++],MeasureLocked(position));
        }
    }

    // Follow this recording for the next exact number of ticks. Interleave
    // with Advance to branch or inspect the final poses with WorldDigest.
    public void AdvanceRecorded(Revision expected, InputReplay replay, int ticks)
    {
        ArgumentNullException.ThrowIfNull(replay);
        lock (ScriptGate) RecordedLocked(expected, replay, ticks);
    }

    // Advance a fresh play session. As with ordinary fixed updates, script
    // failures end play. A world mismatch leaves the final poses inspectable.
    public ulong AdvanceReplay(Revision expected, InputReplay replay)
    {
        ArgumentNullException.ThrowIfNull(replay);
        lock (ScriptGate)
        {
            var state = State;
            if (state.Revision != expected || !state.Playing || state.RunTick != 0)
                throw new InvalidOperationException("Start a fresh play session before replay");
            RecordedLocked(expected, replay, replay.Ticks);
            expected = journey!=null ? State.Revision : expected with { Tick = (uint)replay.Ticks };
            ulong world = DigestLocked(expected);
            if (world != replay.ExpectedWorld)
                throw new InvalidOperationException($"Replay diverged at {replay.Ticks} ticks. Expected {replay.ExpectedWorld:x16}, got {world:x16}");
            return world;
        }
    }

    private void StopLocked(Revision expected)
    {
        try
        {
            if (journey is { Waiting:true } && dispatcher.NeedsSettledLevel)
                expected=SettleLevelLocked(expected);
            dispatcher.Check(Native.cosmic_stop(owner,expected));
        }
        finally
        {
            if ((journey!=null || audio?.Device!=null) && !State.Playing)
            {
                audio?.Close();
                EndRun();
            }
        }
    }

    public void Stop(Revision expected)
    {
        lock (ScriptGate) StopLocked(expected);
    }

    public void Dispose()
    {
        lock (ScriptGate)
        {
            if (owner.IsClosed) return;
            try
            {
                var state = State;
                if (state.Playing) StopLocked(state.Revision);
            }
            finally
            {
                try { EndRun(); }
                finally
                {
                    try { owner.Dispose(); }
                    finally { audio?.Dispose(); audio=null; }
                }
            }
        }
    }
}
