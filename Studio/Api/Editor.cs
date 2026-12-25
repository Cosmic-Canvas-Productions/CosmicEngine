using System.Numerics;
using Cosmic.UI;

namespace Cosmic.Editor.UI;

/// <summary>Registered IDs use a publisher prefix, for example studio.lighting.
/// The host owns the top-level window, workspace and simulation lifecycle.</summary>
[AttributeUsage(AttributeTargets.Class,Inherited=false)]
public sealed class ToolAttribute(string id,string title) : Attribute
{
    public string Id {get;}=id;
    public string Title {get;}=title;
}

public readonly record struct Target(ulong Id,string Name,Vector3 Position)
{
    public ulong Parent {get;init;}
    public Matrix4x4 Local {get;init;}
    public int MaterialSlots {get;init;}
}
/// <summary>Replace a selected object's local matrix, keeping its parent.</summary>
public readonly record struct ObjectTransform(ulong Id,Matrix4x4 Local);
public sealed record Selection(string Revision,ulong Session,bool Playing,IReadOnlyList<Target> Objects);

/// <summary>Snapshots become stale after a committed edit. Capture on the
/// dispatcher and pass the exact snapshot back for a validated mutation.</summary>
public interface IEditorContext
{
    Selection Capture();
    /// <summary>Scene-wide authoring for trusted tools. Each operation takes
    /// a snapshot from Capture, including operations on unselected objects.</summary>
    ISceneEditor Scene=>throw new NotSupportedException("This host does not provide scene-wide editing.");
    void Position(Selection expected,ulong id,Vector3 position);
    /// <summary>Apply distinct transforms from the current selection as one undoable change.
    /// Invalid objects, invalid transforms and stale snapshots reject the batch.</summary>
    void SetTransforms(Selection expected,IReadOnlyList<ObjectTransform> changes);
    /// <summary>Set one zero-based material slot, preserving its siblings.
    /// Pass a material from PickAsset and the same selection used for the picker.</summary>
    void AssignMaterial(Selection expected,ulong id,int slot,AssetInfo material);
    void Select(Selection expected,ulong id);
    /// <summary>Load a saved, validated project layout with its companion styles.</summary>
    Component ReadScreen(string name);
    /// <summary>Open a Studio asset chooser. Callbacks expire with the provider and scene.</summary>
    void PickAsset(Selection expected,AssetKind kind,Action<AssetInfo> selected);
    void Report(string message);
    CancellationToken Lifetime {get;}
}

public interface IView
{
    void Label(string text,bool heading=false);
    void Button(string caption,Action run);
    void Text(string id,string label,string initial,Action<string> commit);
    void Component(Component component,Action<string,int> activated,double height);
    /// <summary>Request a new draw after a button or input callback returns.
    /// Multiple requests are combined. Keep paging state on the window.</summary>
    void Refresh()=>throw new NotSupportedException("This host does not support redrawing a tool.");
}

public interface IEditorWindow
{
    void Draw(IEditorContext context,IView view);
}
/// <summary>Opt in to a new Draw when the selection or document changes,
/// including undo. The same window instance is reused. Keep Draw free of
/// side effects and give editable controls stable IDs across redraws.</summary>
public interface ISelectionWindow : IEditorWindow {}
public interface IEditorCommand
{
    void Execute(IEditorContext context);
}

public sealed record Field(string Id,string Name,string Type,double? Minimum,double? Maximum);
public sealed record Schema(ulong Script,string Name,IReadOnlyList<Field> Fields);
public sealed record Property(string Id,string Label,string? Help=null);
public sealed record Section(string Title,IReadOnlyList<Property> Fields,string? Description=null);

/// <summary>The host binds each field to its typed editor. Returning null
/// requests the built-in Inspector. A failed provider also falls back.</summary>
public interface ICustomInspector
{
    ulong Script { get; }
    Section? Describe(Schema schema);
}
/// <summary>Arrange the host's validated component editors in a different
/// order, with an optional heading and summary. Each editor must appear once.
/// Receives component metadata only. Object values and drafts remain live.</summary>
public sealed record InspectorSection(string Id,string Title);
public sealed record InspectorLayout(IReadOnlyList<string> Order,string? Heading=null,string? Summary=null);
public interface IInspectorPanel
{
    InspectorLayout Arrange(IReadOnlyList<InspectorSection> sections);
}
public enum Drawer { Default, Slider, Multiline }
public sealed record Condition(string BooleanField,bool EqualsValue);
/// <summary>Presentation only. The project still validates values and
/// permissions. A condition with unknown or mixed input keeps the field
/// visible. No gameplay constructors run to predict a default value.</summary>
public sealed record Presentation(Drawer Kind,string? Help=null,string? Unit=null)
{
    public string? Header {get;init;}
    public bool ReadOnly {get;init;}
    public Condition? DisplayWhen {get;init;}
}
public interface IPropertyDrawer
{
    ulong Script {get;}
    string Field {get;}
    Presentation Describe(Field field);
}
