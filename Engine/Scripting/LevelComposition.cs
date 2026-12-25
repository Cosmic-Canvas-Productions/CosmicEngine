using System.Numerics;
using System.Runtime.InteropServices;

namespace Cosmic;

[Flags]
public enum LevelLayerOptions
{
    None=0,
    /// <summary>Keep additional camera components. The host scene's cameras are always present.</summary>
    IncludeCameras=1,
    /// <summary>Explicitly allow this layer's world-wide settings to differ from the host.</summary>
    UseHostSettings=2
}

/// <summary>
/// Source scene bytes, a stable offset for object IDs and an optional rigid placement.
/// Reserve disjoint ranges through each source's highest assigned ID, including deleted objects.
/// Script IDs, meshes and materials stay in the shared project namespace.
/// </summary>
public readonly record struct LevelLayer(ReadOnlyMemory<byte> Scene,ulong IdOffset=0,
    Matrix4x4? Placement=null,LevelLayerOptions Options=LevelLayerOptions.None)
{
    public ulong ObjectId(ulong localId)=>localId==0 ? 0 : checked(IdOffset+localId);
}

internal static unsafe partial class CompositionNative
{
    private const string Library="CosmicNative";
    [LibraryImport(Library)] internal static partial int cosmic_composition_begin(out nint stack);
    [LibraryImport(Library)] internal static partial int cosmic_composition_add(nint stack,byte* data,uint size,
        ulong offset,in Matrix4x4 placement,uint flags);
    [LibraryImport(Library)] internal static partial int cosmic_composition_encode(nint stack,out byte* data,out uint size);
    [LibraryImport(Library)] internal static partial void cosmic_composition_close(nint stack);
}

public sealed unsafe partial class Project
{
    /// <summary>
    /// Compose concurrent districts into one ordinary, independently validated scene. The
    /// first source owns global settings. Parent links, component references and body
    /// velocities are transformed with their layer. No project or source file is modified.
    /// </summary>
    public static byte[] ComposeLevel(ReadOnlySpan<LevelLayer> layers,CancellationToken cancellation=default)
    {
        if (layers.IsEmpty) throw new ArgumentException("Supply at least one layer",nameof(layers));
        cancellation.ThrowIfCancellationRequested();
        Native.Check(CompositionNative.cosmic_composition_begin(out nint stack));
        try
        {
            foreach (ref readonly var layer in layers)
            {
                cancellation.ThrowIfCancellationRequested();
                var placement=layer.Placement ?? Matrix4x4.Identity;
                fixed (byte* bytes=layer.Scene.Span)
                    Native.Check(CompositionNative.cosmic_composition_add(stack,bytes,(uint)layer.Scene.Length,
                        layer.IdOffset,in placement,(uint)layer.Options));
            }
            cancellation.ThrowIfCancellationRequested();
            Native.Check(CompositionNative.cosmic_composition_encode(stack,out var data,out uint size));
            cancellation.ThrowIfCancellationRequested();
            return new ReadOnlySpan<byte>(data,checked((int)size)).ToArray();
        }
        finally { CompositionNative.cosmic_composition_close(stack); }
    }

    /// <summary>Build a candidate world with all layers active together, using the current project's provider.</summary>
    public PreparedLevel PrepareLayeredLevel(Revision expected,ReadOnlySpan<LevelLayer> layers,
        LevelBudget? budget=null,CancellationToken cancellation=default)
    {
        if (budget!=null) ValidateBudget(budget);
        return PrepareLevel(expected,ComposeLevel(layers,cancellation),budget,cancellation);
    }
}
