using System.Diagnostics.CodeAnalysis;
using System.Numerics;
using System.Runtime.InteropServices;

namespace Cosmic;

[Flags]
public enum SceneParts : uint
{
    None=0,Camera=1,Light=2,Mesh=4,Body=8,Scripts=16,Visible=32,Pooled=64,Particles=128
}

/// <summary>One object in one play world and, for a pooled member, one activation.
/// Save IDs for intentional lookups in a new world. Retain handles for the current lifetime.</summary>
public readonly record struct SceneHandle
{
    internal object? Identity { get; }
    internal uint Slot { get; }
    public ulong Id { get; }
    public ulong Activation { get; }
    public bool IsSet=>Id!=0;
    internal SceneHandle(object identity,uint slot,ulong id,ulong activation)
        =>(Identity,Slot,Id,Activation)=(identity,slot,id,activation);
}

public readonly record struct SceneLight(Vector3 Intensity,float Range,float Radius,LightSettings Profile=default);

/// <summary>Committed scene sample for one callback. Edits publish with all other
/// script, physics and visibility changes only after the phase succeeds.</summary>
public readonly unsafe ref partial struct SceneItem
{
    private readonly PlayScope scope;
    private readonly ulong generation;
    private readonly Native.GameObject snapshot;
    private readonly SpawnHandle lifetime;
    internal SceneItem(PlayScope scope,ulong generation,scoped in Native.GameObject item,SpawnHandle lifetime)
    {
        this.scope=scope;
        this.generation=generation;
        snapshot=item;
        this.lifetime=lifetime;
    }

    public ulong Id=>snapshot.Item.Id;
    public ulong ParentId=>snapshot.Item.Parent;
    /// <summary>Original authored object ID, also for a copied child inside a pool.</summary>
    public ulong SourceId=>snapshot.Source;
    public SceneHandle Handle=>new(scope.Identity!,snapshot.Slot,Id,lifetime.Serial);
    public SpawnHandle Lifetime=>lifetime;
    public Matrix4x4 Local=>snapshot.Item.Local;
    public Matrix4x4 World=>snapshot.Item.World;
    public bool Visible=>(snapshot.Item.Hidden&Native.HiddenSelf)==0;
    public bool VisibleInHierarchy=>snapshot.Item.Hidden==0;
    public ReadOnlySpan<byte> NameUtf8=>MemoryMarshal.CreateReadOnlySpanFromNullTerminated((byte*)snapshot.Item.Name);
    public string Name=>Marshal.PtrToStringUTF8(snapshot.Item.Name)!;
    public ulong Mesh=>snapshot.Item.Parts.Mesh;
    /// <summary>Transform controller or mesh ID for CharacterInfo.SourceFor, or zero when neither is present.</summary>
    public ulong AnimationTarget
    {
        get
        {
            Native.Check(Native.cosmic_gameplay_animation_target(generation,Id,snapshot.Slot,out ulong target));
            return target;
        }
    }
    public ReadOnlySpan<ulong> Materials=>new(snapshot.Item.Parts.Materials,(int)snapshot.Item.Parts.MaterialCount);
    public ReadOnlySpan<ulong> Scripts=>new(snapshot.Item.Scripts,(int)snapshot.Item.ScriptCount);
    public float? CameraFov=>(snapshot.Item.Parts.Flags&1)!=0 ? snapshot.Item.Parts.Fov : null;
    /// <summary>Projection, output and viewport from the same committed sample as CameraFov.</summary>
    public CameraSettings? Camera
    {
        get
        {
            if (CameraFov==null) return null;
            if (!Native.Cameras.Available) return new CameraSettings();
            Native.Check(Native.Cameras.cosmic_gameplay_camera(generation,Id,snapshot.Slot,out var lens));
            return lens;
        }
    }
    public SceneLight? Light
    {
        get
        {
            var parts=snapshot.Item.Parts;
            return (parts.Flags&2)==0 ? null : new(new(parts.Red,parts.Green,parts.Blue),
                parts.Range,parts.Radius,snapshot.Profile.Read());
        }
    }

    public SceneParts Parts
    {
        get
        {
            var flags=(SceneParts)snapshot.Item.Parts.Flags;
            if (snapshot.Item.Body!=null || TryGetBody(out _)) flags|=SceneParts.Body;
            if (snapshot.Item.ScriptCount!=0) flags|=SceneParts.Scripts;
            if (VisibleInHierarchy) flags|=SceneParts.Visible;
            if (snapshot.Member!=uint.MaxValue) flags|=SceneParts.Pooled;
            return flags;
        }
    }

    public bool TryGetBody(out BodyHandle body)
    {
        body=default;
        return scope.Physics!=null && scope.Physics.Find(Id,out body);
    }

    /// <summary>Returns the first matching attachment in authored order. Use it
    /// in this callback and keep a SceneHandle for subsequent lookups.</summary>
    public bool TryGetComponent<T>([NotNullWhen(true)] out T? component) where T:class
    {
        for (uint i=0;i<snapshot.Item.ScriptCount;++i)
            if (scope.Components![snapshot.First+i] is T result)
            {
                component=result;
                return true;
            }
        component=null;
        return false;
    }

    public Behaviour ComponentAt(int index)
    {
        if ((uint)index>=snapshot.Item.ScriptCount) throw new ArgumentOutOfRangeException(nameof(index));
        return scope.Components![snapshot.First+index];
    }

    private void Stage(Native.GameEdit edit)
    {
        if (Id==0) throw new InvalidOperationException("Empty scene item");
        if (edit.Operation is Native.GameOp.Local or Native.GameOp.World or Native.GameOp.Parent or Native.GameOp.KeepWorld &&
            TryGetBody(out _)) throw new InvalidOperationException("Use physics commands to move a body");
        edit.Id=Id;
        edit.Slot=snapshot.Slot;
        Native.Check(Native.Gameplay.cosmic_gameplay_edit(generation,in edit));
        // A transform controller keeps its track when its visual changes.
        // Compare to the committed mesh, so A -> B -> A cancels the edit.
        if (edit.Operation==Native.GameOp.Mesh && scope.Targets?.Find(snapshot.First,snapshot.Item.ScriptCount) is {} actor &&
            AnimationTarget==Mesh)
        {
            actor.PendingTarget=edit.Parts.Mesh==Mesh ? null : edit.Parts.Mesh;
            scope.Targets.Dirty|=actor.PendingTarget.HasValue;
        }
        if (snapshot.Member!=uint.MaxValue) scope.ResetPooledScene=true;
    }

    public void SetLocal(Matrix4x4 local)=>Stage(new() { Operation=Native.GameOp.Local,Matrix=local });
    /// <summary>Resolve against the final parent pose, even when both objects move in this phase.</summary>
    public void SetWorld(Matrix4x4 world)=>Stage(new() { Operation=Native.GameOp.World,Matrix=world });

    public void Reparent(SceneHandle parent,bool keepWorld=true)
    {
        if (!new GameplayScene(scope,generation).TryGet(parent,out _))
            throw new InvalidOperationException("Empty or expired gameplay parent");
        Stage(new() { Operation=keepWorld ? Native.GameOp.KeepWorld : Native.GameOp.Parent,Target=parent.Id });
    }
    public void Detach(bool keepWorld=true)=>Stage(new() {
        Operation=keepWorld ? Native.GameOp.KeepWorld : Native.GameOp.Parent });
    public void SetVisible(bool visible)=>Stage(new() { Operation=Native.GameOp.Visible,Target=visible ? 1UL : 0 });
    public void SetMaterial(int slot,ulong material)
    {
        ArgumentOutOfRangeException.ThrowIfNegative(slot);
        Stage(new() { Operation=Native.GameOp.Material,Index=(uint)slot,Target=material });
    }
    public void SetMesh(ulong mesh,scoped ReadOnlySpan<ulong> materials)
    {
        fixed (ulong* ids=materials)
            Stage(new() { Operation=Native.GameOp.Mesh,Parts=new() { Flags=4,Mesh=mesh,
                Materials=ids,MaterialCount=(uint)materials.Length } });
    }
    public void ClearMesh()=>Stage(new() { Operation=Native.GameOp.Mesh });
    public void SetLight(SceneLight light)=>Stage(new() {
        Operation=Native.GameOp.Light,Profile=Native.LampProfile.Pack(light.Profile),
        Parts=new() { Flags=2,Red=light.Intensity.X,Green=light.Intensity.Y,Blue=light.Intensity.Z,
            Range=light.Range,Radius=light.Radius } });
    public void ClearLight()=>Stage(new() { Operation=Native.GameOp.Light });
    public void SetCamera(float verticalFovRadians)=>Stage(new() {
        Operation=Native.GameOp.Camera,Parts=new() { Flags=1,Fov=verticalFovRadians } });
    /// <summary>Replace all camera settings together at the phase boundary.</summary>
    public void SetCamera(float verticalFovRadians,CameraSettings settings)
    {
        if (Id==0) throw new InvalidOperationException("Empty scene item");
        Native.Cameras.Require(settings);
        if (!Native.Cameras.Available) { SetCamera(verticalFovRadians); return; }
        Native.Check(Native.Cameras.cosmic_gameplay_set_camera(generation,Id,snapshot.Slot,verticalFovRadians,in settings));
        if (snapshot.Member!=uint.MaxValue) scope.ResetPooledScene=true;
    }
    public void ClearCamera()=>Stage(new() { Operation=Native.GameOp.Camera });
}

/// <summary>Access the complete live scene, including script-free objects.
/// Dormant pool members are excluded. Queries observe one committed sample.</summary>
public readonly ref struct GameplayScene
{
    private readonly PlayScope scope;
    private readonly ulong generation;
    internal GameplayScene(PlayScope scope,ulong generation)
    {
        this.scope=scope;
        this.generation=generation;
    }

    internal bool Read(ulong id,uint slot,out SceneItem item,out bool end)
    {
        Native.Check(Native.Gameplay.cosmic_gameplay_object(generation,id,slot,out var raw));
        end=raw.Item.Id==0;
        item=default;
        if (end) return false;
        SpawnHandle handle=default;
        if (raw.Member!=uint.MaxValue &&
            (scope.Spawns==null || !scope.Spawns.TryLive(raw.Member,out handle))) return false;
        item=new(scope,generation,in raw,handle);
        return true;
    }

    /// <summary>Resolve a runtime ID from a hit, contact or other current-world query.</summary>
    public bool TryGet(ulong id,out SceneItem item)
    {
        item=default;
        return id!=0 && Read(id,0,out item,out _);
    }
    public bool TryGet(SceneHandle handle,out SceneItem item)
    {
        if (handle.Id!=0 && ReferenceEquals(handle.Identity,scope.Identity) &&
            Read(0,handle.Slot,out item,out _) && item.Id==handle.Id && item.Lifetime.Serial==handle.Activation) return true;
        item=default;
        return false;
    }
    public bool TryGet(SpawnHandle handle,out SceneItem item)
    {
        item=default;
        return scope.Spawns?.Status(handle) is SpawnStatus.Active or SpawnStatus.Retiring &&
            TryGet(handle.ObjectId,out item);
    }
    public SceneItem Get(ulong id)=>TryGet(id,out var item) ? item :
        throw new InvalidOperationException($"Object {id} is missing or inactive");
    public SceneItem Get(SceneHandle handle)=>TryGet(handle,out var item) ? item :
        throw new InvalidOperationException($"Scene handle {handle.Id} expired");
    internal ulong Generation=>generation;
    public SceneQuery Query(SceneParts required=SceneParts.None)=>new(this,new SceneFilter(required));
    public SceneQuery Query(SceneFilter filter)=>new(this,filter);
}

public ref struct SceneQuery
{
    private readonly GameplayScene scene;
    private readonly SceneFilter filter;
    private uint next;
    public SceneItem Current { get; private set; }
    internal SceneQuery(GameplayScene scene,SceneFilter filter)
    {
        this.scene=scene;
        this.filter=filter;
    }
    internal readonly GameplayScene Source=>scene;
    public readonly ComponentQuery<T> Components<T>() where T:class=>new(this);
    public readonly SceneQuery GetEnumerator()=>this;
    public bool MoveNext()
    {
        for (;;)
        {
            bool found=scene.Read(0,next,out var item,out bool end);
            if (end) { Current=default; return false; }
            ++next;
            if (found && filter.Matches(item))
            {
                Current=item;
                return true;
            }
        }
    }
}

internal sealed unsafe partial class SpawnBook
{
    internal bool TryLive(uint index,out SpawnHandle handle)
    {
        handle=default;
        if (index>=slots.Length || !slots[index].Live) return false;
        handle=Handle((int)index);
        return true;
    }
}

internal static unsafe partial class Native
{
    internal const uint GameplayCommands=0x100;
    [StructLayout(LayoutKind.Sequential)]
    internal struct GameObject
    {
        public Item Item;
        public LampProfile Profile;
        public uint First;
        public ulong Source;
        public uint Member,Slot;
    }
    internal enum GameOp : uint { Local=1,World,Parent,KeepWorld,Visible,Mesh,Material,Light,Camera }
    [StructLayout(LayoutKind.Sequential)]
    internal struct GameEdit
    {
        public uint Slot;
        public GameOp Operation;
        public ulong Id,Target;
        public Matrix4x4 Matrix;
        public Components Parts;
        public LampProfile Profile;
        public uint Index;
    }

    // Additive imports. Older hosts still run games using the original ABI.
    internal static partial class Gameplay
    {
        [LibraryImport(Library)]
        internal static partial int cosmic_gameplay_object(ulong generation,ulong id,uint slot,out GameObject item);
        [LibraryImport(Library)]
        internal static partial int cosmic_gameplay_edit(ulong generation,in GameEdit edit);
        [LibraryImport(Library)]
        internal static partial int cosmic_gameplay_asset(ulong generation,AssetKind kind,ulong id);
        [LibraryImport(Library)]
        internal static partial int cosmic_gameplay_restore(ulong generation,uint instance);
    }
}
