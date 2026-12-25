namespace Cosmic.Editor.UI;

/// <summary>Detached values from one revision. Continue at Next until it is null.</summary>
public sealed record ObjectPage(int Count,int? Next,IReadOnlyList<SceneObject> Objects);

/// <summary>Replace the complete mesh, camera and light set on one object.
/// A null component removes it. Omit the profile on an existing light to
/// preserve its beam and mobility.</summary>
public readonly record struct RenderComponents(ulong Id,MeshComponent? Mesh,CameraComponent? Camera,
    LightComponent? Light,LightSettings? Profile=null);

/// <summary>Use the inspected digest and input order for placement. A
/// concurrent publication of the prefab invalidates this snapshot.</summary>
public sealed record PrefabSource(Guid Id,string Name,string Digest,string RootName,System.Numerics.Matrix4x4 Local,
    uint Objects,uint Meshes,uint Lights,uint Cameras,bool HasBody,IReadOnlyList<PrefabInput> Inputs);

/// <summary>Run on the editor dispatcher. Mutations require a live, published
/// tool, a stopped project and the exact document and selection captured by
/// IEditorContext.Capture. Each nonempty change creates one undo step. Capture
/// again after edits. Commands never save the scene or grant file access.</summary>
public interface ISceneEditor
{
    ObjectPage Read(Selection expected,int offset=0,int limit=256);
    SceneObject Find(Selection expected,ulong id);
    IReadOnlyList<AssetInfo> Assets(Selection expected,AssetKind kind);
    IReadOnlyList<ScriptType> ScriptTypes(Selection expected);
    IReadOnlyList<ScriptFieldInfo> DescribeScript(Selection expected,ulong script);
    IReadOnlyList<ScriptField> Fields(Selection expected,ulong id,ulong script);

    /// <summary>Create up to 1,024 objects including forward parent and
    /// script references. Return the assigned persistent IDs in input order.</summary>
    IReadOnlyList<ulong> Create(Selection expected,IReadOnlyList<NewObject> objects);
    void Delete(Selection expected,IReadOnlyList<ulong> branches);
    IReadOnlyList<ulong> Duplicate(Selection expected,IReadOnlyList<ulong> branches);
    void Reparent(Selection expected,IReadOnlyList<ulong> branches,ulong parent,bool keepWorld=true);
    /// <summary>Apply explicit local poses and parents together with component edits.</summary>
    void Apply(Selection expected,IReadOnlyList<TransformChange> poses,IReadOnlyList<RenderComponents> components);
    void SetBodies(Selection expected,IReadOnlyList<BodyEdit> changes);
    void SetScripts(Selection expected,ulong id,IReadOnlyList<ulong> scripts);
    void PatchFields(Selection expected,IReadOnlyList<ScriptFieldPatch> patches);

    Task<IReadOnlyList<string>> ListPrefabs(Selection expected);
    Task<PrefabSource> ReadPrefab(Selection expected,string name);
    /// <summary>Configure each copy with a parent, local transform, name and
    /// input bindings. Place the whole group with one undo step.</summary>
    Task<PrefabInstances> Place(Selection expected,PrefabSource prefab,IReadOnlyList<PrefabPlacement> placements);
}
