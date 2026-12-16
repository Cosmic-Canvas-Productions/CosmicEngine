using System.Numerics;
using System.Runtime.InteropServices;
using Microsoft.Win32.SafeHandles;

[assembly: DefaultDllImportSearchPaths(DllImportSearchPath.AssemblyDirectory | DllImportSearchPath.System32)]

namespace Cosmic;

[StructLayout(LayoutKind.Sequential)]
public readonly record struct Revision(ulong Generation, ulong Edit, ulong Tick);

[StructLayout(LayoutKind.Sequential)]
public readonly record struct TransformChange(ulong Id, ulong Parent, Matrix4x4 Local);

internal sealed class RuntimeHandle : SafeHandleZeroOrMinusOneIsInvalid
{
    private GCHandle context;
    public nint Context => GCHandle.ToIntPtr(context);
    internal void Bind(Dispatcher dispatcher) => context.Target = dispatcher;

    // Activation temporarily needs two independent callback targets. Once
    // both callbacks finish, keep the exact handle stored by the new world.
    internal void Adopt(ref GCHandle provisional)
    {
        GCHandle old = context;
        context = provisional;
        provisional = old;
    }

    public RuntimeHandle(nint instance, Dispatcher dispatcher) : base(true)
    {
        SetHandle(instance);
        // Project owns the dispatcher. It stays live across every synchronous
        // call through Dispatcher.Check. A strong GCHandle would keep an
        // abandoned project alive if any active component retained its owner.
        context = GCHandle.Alloc(dispatcher, GCHandleType.Weak);
    }

    protected override bool ReleaseHandle()
    {
        Native.cosmic_close(handle);
        if (context.IsAllocated) context.Free();
        return true;
    }
}

internal static unsafe partial class Native
{
    private const string Library = "CosmicNative";
    internal const uint Version = 50;
    internal const uint StartWrites=1, StopHeader=2, EveryCommit=4;
    internal const uint TrackBodies = 1, TrackPools = 2, TrackScripts = 3;
    internal const uint HiddenSelf = 1, HiddenAncestor = 2;
    internal const int NotifyCommit = 0x434d4954;
    internal const uint Committed = 3;

    [StructLayout(LayoutKind.Sequential)]
    internal struct Status
    {
        public Revision Stamp;
        public ulong Selection;
        public uint Count, Flags, Assets, Reserved;
    }

    [StructLayout(LayoutKind.Sequential)]
    internal struct Asset
    {
        public ulong Id;
        public nint Name, Source;
        public uint Slots;
        public AssetKind Kind;
    }

    [StructLayout(LayoutKind.Sequential)]
    internal struct Components
    {
        public ulong Mesh;
        public ulong* Materials;
        public uint MaterialCount, Flags;
        public float Fov, Red, Green, Blue, Range, Radius;
    }

    [StructLayout(LayoutKind.Sequential)]
    internal struct Item
    {
        public ulong Id, Parent;
        public Components Parts;
        public uint ScriptCount, Hidden;
        public Matrix4x4 Local, World;
        public nint Name;
        public ulong* Scripts;
        public RigidBody* Body;
    }

    [StructLayout(LayoutKind.Sequential)]
    internal struct Creation
    {
        public ulong Parent;
        public uint ParentIndex, NameBytes;
        public byte* Name;
        public Matrix4x4 Local;
        public Components Parts;
        public ulong* Scripts;
        public uint ScriptCount, Reserved;
        public Field* Fields;
        public uint FieldCount, ReservedFields;
        public RigidBody* Body;
    }

    [StructLayout(LayoutKind.Explicit, Size = 32)]
    internal struct Field
    {
        [FieldOffset(0)] public ulong Script;
        [FieldOffset(8)] public uint Id;
        [FieldOffset(12)] public ScriptFieldKind Kind;
        [FieldOffset(16)] public int Integer;
        [FieldOffset(16)] public Vector3 Vector;
        [FieldOffset(16)] public ulong Target;
        [FieldOffset(16)] public nint Text;
        [FieldOffset(24)] public uint LengthOrRow;
    }

    [StructLayout(LayoutKind.Sequential)]
    internal struct FieldEdit
    {
        public ulong ObjectId, Script;
        public Field* Fields;
        public uint FieldCount, Reserved;
    }

    [StructLayout(LayoutKind.Sequential)]
    internal struct FieldPatch
    {
        public ulong ObjectId, Script;
        public Field* Fields;
        public uint* Reset;
        public uint FieldCount, ResetCount;
    }

    [StructLayout(LayoutKind.Sequential)]
    internal struct Row
    {
        public ulong Id;
        public Matrix4x4 Local, World;
    }

    [StructLayout(LayoutKind.Sequential)]
    internal struct Binding
    {
        public ulong Script;
        public uint Row;
        public ushort FieldCount, Parented;
    }

    [StructLayout(LayoutKind.Sequential)]
    internal struct RowUpdates
    {
        public ulong* Words;
        public uint Rows, Enabled;
    }

    [StructLayout(LayoutKind.Sequential)]
    internal struct Startup
    {
        public ulong* Words;
        public uint Rows, Flags;
    }

    [StructLayout(LayoutKind.Sequential)]
    internal struct RowVisibility
    {
        public byte Hidden, LocalVisible;
    }

    [StructLayout(LayoutKind.Sequential)]
    internal struct PoolRule
    {
        public ulong Script;
        public uint Capacity, Reserved;
    }

    [StructLayout(LayoutKind.Sequential)]
    internal struct SpawnEntry
    {
        public ulong Prototype;
        public uint RootRow, Ordinal;
    }

    [StructLayout(LayoutKind.Sequential)]
    internal struct SpawnTable
    {
        public SpawnEntry* Entries;
        public uint* Membership;
        public uint Count, Reserved;
    }

    [StructLayout(LayoutKind.Sequential)]
    internal struct Call
    {
        public uint Version, Phase;
        public ulong Generation, Tick;
        public double Seconds, Delta;
        public uint RowCount, BindingCount;
        public Row* Rows;
        public Binding* Bindings;
        public Vector2 Move;
        public Field* Fields;
        public uint FieldCount, Reserved;
        public ButtonState Buttons;
        public Journal Journal;
        public InitialBody* Bodies;
        public uint BodyCount, ReservedBodies;
        public ScenePhysics* Physics;
        public RowUpdates* Updates;
        public CallbackMetrics* Metrics;
        public ProfileMode ProfileMode;
        public uint ReservedProfile;
        public RowVisibility* Visibility;
        public SpawnTable* Spawns;
        public Startup* Start;
    }

    internal static void VerifyLayout(uint version)
    {
        if (IntPtr.Size != 8 || sizeof(Revision) != 24 || sizeof(TransformChange) != 80 ||
            sizeof(Components) != 48 || sizeof(Item) != 224 || sizeof(Creation) != 176 || sizeof(Field) != 32 ||
            sizeof(FieldEdit) != 32 || sizeof(FieldPatch) != 40 || sizeof(ScriptRule) != 40 || sizeof(ScriptMigration) != 32 ||
            sizeof(LevelLimits) != 64 || sizeof(LevelUsage) != 88 || sizeof(LevelInputs) != 104 ||
            sizeof(VisualBounds) != 32 || sizeof(Status) != 48 || sizeof(Asset) != 32 || sizeof(SnapshotKey) != 40 ||
            sizeof(ModelInfo) != 64 || sizeof(ModelRequest) != 80 || sizeof(ModelPreview) != 56 ||
            sizeof(LibraryStats) != 144 || sizeof(Source) != 24 || sizeof(Origin) != 96 ||
            sizeof(RigidBody) != 80 || sizeof(InitialBody) != 88 || sizeof(BodyChange) != 96 ||
            sizeof(ScenePhysics) != 40 || sizeof(RowUpdates) != 16 || sizeof(RowVisibility) != 2 || sizeof(Startup) != 16 || sizeof(Call) != 200 ||
            sizeof(PoolRule) != 16 || sizeof(SpawnEntry) != 16 || sizeof(SpawnTable) != 24 ||
            sizeof(CallbackMetrics) != 120 || sizeof(TickSample) != 200 || sizeof(ProfilePage) != 40 ||
            sizeof(Journal) != 16 || sizeof(DiagnosticEntry) != 632 ||
            sizeof(DiagnosticPage) != 32 || sizeof(ButtonState) != 24 ||
            sizeof(Binding) != 16 || sizeof(TickInput) != 24 ||
            sizeof(PrefabInfo) != 160 || sizeof(PrefabInput) != 40 || sizeof(Placement) != 88 ||
            sizeof(PrefabInstances) != 48 || sizeof(Row) != 136 || version != Version)
            throw new NotSupportedException("Incompatible Cosmic native runtime");
    }

    internal static void Check(int code)
    {
        if (code != 0) throw new InvalidOperationException(Marshal.PtrToStringUTF8(cosmic_error()));
    }

    [LibraryImport(Library)] internal static partial uint cosmic_version();
    [LibraryImport(Library)] private static partial nint cosmic_error();
    [LibraryImport(Library, StringMarshalling = StringMarshalling.Utf8)]
    internal static partial int cosmic_open(string path, string? catalog, uint workerLimit, out nint result);
    [LibraryImport(Library)] internal static partial void cosmic_close(nint owner);
    [LibraryImport(Library)] internal static partial int cosmic_status(RuntimeHandle owner, out Status result);
    [LibraryImport(Library)] internal static partial int cosmic_asset(RuntimeHandle owner, uint index, out Asset result);
    [LibraryImport(Library)] internal static partial int cosmic_asset_users(RuntimeHandle owner, AssetKind kind, ulong id,
        uint offset, ulong* items, uint capacity, out uint written, out uint next);
    [LibraryImport(Library)] internal static partial int cosmic_reload_assets(RuntimeHandle owner, Revision stamp);
    [LibraryImport(Library, StringMarshalling = StringMarshalling.Utf8)]
    internal static partial int cosmic_snapshot(RuntimeHandle owner, Revision stamp, string scene, string catalog);
    [LibraryImport(Library)] internal static partial int cosmic_spawn_index(RuntimeHandle owner, Revision stamp, ulong id, out uint index);
    [LibraryImport(Library)] internal static partial int cosmic_object(RuntimeHandle owner, ulong id, uint slot, out Item result);
    [LibraryImport(Library)] internal static partial int cosmic_get_fields(RuntimeHandle owner, ulong id, ulong script,
        Field* fields, uint capacity, out uint written);
    [LibraryImport(Library)] internal static partial int cosmic_set_fields(RuntimeHandle owner, Revision stamp, ulong id,
        ulong script, Field* fields, uint count);
    [LibraryImport(Library)] internal static partial int cosmic_set_fields_batch(RuntimeHandle owner, Revision stamp,
        FieldEdit* edits, uint count);
    [LibraryImport(Library)] internal static partial int cosmic_patch_fields_batch(RuntimeHandle owner, Revision stamp,
        FieldPatch* patches, uint count);
    [LibraryImport(Library, StringMarshalling = StringMarshalling.Utf8)]
    internal static partial int cosmic_save_new(RuntimeHandle owner, Revision stamp, string path);
    [LibraryImport(Library, StringMarshalling = StringMarshalling.Utf8)]
    internal static partial int cosmic_create(RuntimeHandle owner, Revision stamp, ulong parent, string name);
    [LibraryImport(Library, StringMarshalling = StringMarshalling.Utf8)]
    internal static partial int cosmic_rename(RuntimeHandle owner, Revision stamp, ulong id, string name);
    [LibraryImport(Library)] internal static partial int cosmic_create_batch(RuntimeHandle owner, Revision stamp,
        Creation* items, uint count, out ulong firstId);
    [LibraryImport(Library, StringMarshalling = StringMarshalling.Utf8)]
    internal static partial int cosmic_group(RuntimeHandle owner, Revision stamp, string name, ulong* members,
        uint count, Matrix4x4* pivot, RigidBody* body, out ulong root);
    [LibraryImport(Library)] internal static partial nint cosmic_body_root_issue(ulong parent, in Matrix4x4 local);
    [LibraryImport(Library)] internal static partial int cosmic_duplicate(RuntimeHandle owner, Revision stamp, ulong id);
    [LibraryImport(Library)] internal static partial int cosmic_components(RuntimeHandle owner, Revision stamp,
        ulong id, in Components components);
    [LibraryImport(Library)] internal static partial int cosmic_transforms(RuntimeHandle owner, Revision stamp,
        TransformChange* items, uint count);
    [LibraryImport(Library)] internal static partial int cosmic_scripts(RuntimeHandle owner, Revision stamp,
        ulong id, ulong* scripts, uint count);
    [LibraryImport(Library)] internal static partial int cosmic_select(RuntimeHandle owner, Revision stamp, ulong id);
    [LibraryImport(Library)] internal static partial int cosmic_erase(RuntimeHandle owner, Revision stamp, ulong id);
    [LibraryImport(Library)] internal static partial int cosmic_undo(RuntimeHandle owner, Revision stamp);
    [LibraryImport(Library)] internal static partial int cosmic_redo(RuntimeHandle owner, Revision stamp);
    [LibraryImport(Library)] internal static partial int cosmic_play_pooled(RuntimeHandle owner, Revision stamp,
        delegate* unmanaged[Cdecl]<nint, Call*, int> callback, nint context, PoolRule* rules, uint count);
    [LibraryImport(Library)] internal static partial int cosmic_advance(RuntimeHandle owner, Revision stamp, uint ticks,
        Vector2 move);
    [LibraryImport(Library)] internal static partial int cosmic_advance_actions(RuntimeHandle owner, Revision stamp,
        uint ticks, Vector2 move, ulong held, ulong pulses);
    [LibraryImport(Library)] internal static partial int cosmic_advance_samples(RuntimeHandle owner, Revision stamp,
        TickInput* samples, uint ticks);
    [LibraryImport(Library)] internal static partial int cosmic_stop(RuntimeHandle owner, Revision stamp);
}
