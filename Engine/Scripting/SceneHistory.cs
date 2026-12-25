using System.Runtime.InteropServices;

namespace Cosmic;

/// <summary>Retained edit payload and the number of reachable actions in each direction.</summary>
public readonly record struct SceneHistory(ulong Bytes, ulong ByteLimit, uint Undo, uint Redo, uint ActionLimit);

internal static unsafe partial class Native
{
    [StructLayout(LayoutKind.Sequential)]
    internal struct HistoryInfo
    {
        public ulong Bytes, ByteLimit;
        public uint Undo, Redo, ActionLimit, Reserved;
    }
    [LibraryImport(Library)]
    internal static partial int cosmic_history(RuntimeHandle owner,Revision stamp,uint mode,
        uint actions,ulong bytes,uint size,out HistoryInfo info);
}

public sealed unsafe partial class Project
{
    public const int MaximumSceneObjects=262_144;
    public const uint DefaultHistoryActions=128;
    public const ulong DefaultHistoryBytes=64UL*1024*1024;

    private SceneHistory ReadHistory(Revision expected,uint mode,uint actionLimit,ulong byteLimit)
    {
        lock (gate)
        {
            Native.Check(Native.cosmic_history(owner,expected,mode,actionLimit,byteLimit,
                (uint)sizeof(Native.HistoryInfo),out var info));
            return new(info.Bytes,info.ByteLimit,info.Undo,info.Redo,info.ActionLimit);
        }
    }

    /// <summary>Current history for the active scene. Does not include graph or allocator overhead.</summary>
    public SceneHistory History=>ReadHistory(default,0,0,0);

    /// <summary>Preview the contiguous range retained by a change without applying it.</summary>
    public SceneHistory PreviewHistory(Revision expected,uint actionLimit,ulong byteLimit)=>
        ReadHistory(expected,1,actionLimit,byteLimit);

    /// <summary>
    /// Set limits for this editor session. Reductions that would lose actions
    /// require allowDiscard. Closest edits are retained, undo wins ties.
    /// No authored state changes. Read the updated Revision after applying.
    /// </summary>
    public SceneHistory ConfigureHistory(Revision expected,uint actionLimit,ulong byteLimit,bool allowDiscard=false)=>
        ReadHistory(expected,allowDiscard ? 3u : 2u,actionLimit,byteLimit);

    /// <summary>
    /// Encode a paged, immutable copy and return the exact scene file length.
    /// Uses the same limits as WriteAuthored. Does not publish a file.
    /// </summary>
    public int MeasureAuthored(Revision expected,CancellationToken cancel=default)
    {
        cancel.ThrowIfCancellationRequested();
        using var copy=BeginDocument(expected);
        CompleteDocument(copy,cancel);
        cancel.ThrowIfCancellationRequested();
        Native.Check(Native.cosmic_copy_encode(copy,out _,out uint size));
        cancel.ThrowIfCancellationRequested();
        return checked((int)size);
    }
}
