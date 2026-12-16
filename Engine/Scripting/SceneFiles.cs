using Microsoft.Win32.SafeHandles;
using System.Runtime.InteropServices;

namespace Cosmic;

internal sealed class SceneLoadHandle(nint instance) : SceneFileHandle(instance)
{
    protected override bool ReleaseHandle() { Native.cosmic_scene_close(handle); return true; }
}

internal sealed class SceneCopyHandle(nint instance) : SceneFileHandle(instance)
{
    protected override bool ReleaseHandle() { Native.cosmic_copy_close(handle); return true; }
}

internal abstract class SceneFileHandle : SafeHandleZeroOrMinusOneIsInvalid
{
    internal SceneFileHandle(nint instance) : base(true) => SetHandle(instance);
}

internal static unsafe partial class Native
{
    [LibraryImport(Library)] internal static partial int cosmic_scene_begin(RuntimeHandle owner,Revision stamp,
        out nint load);
    [LibraryImport(Library)] internal static partial int cosmic_scene_prepare(SceneLoadHandle load,byte* bytes,
        uint size,ScriptRule* rules,uint count,uint validate,out uint objects);
    [LibraryImport(Library)] internal static partial int cosmic_scene_commit(RuntimeHandle owner,SceneLoadHandle load);
    [LibraryImport(Library)] internal static partial void cosmic_scene_close(nint load);
    [LibraryImport(Library)] internal static partial int cosmic_copy_begin(RuntimeHandle owner,Revision stamp,
        out nint copy);
    [LibraryImport(Library)] internal static partial int cosmic_copy_page(RuntimeHandle owner,SceneCopyHandle copy,
        out uint done);
    [LibraryImport(Library)] internal static partial int cosmic_copy_encode(SceneCopyHandle copy,out nint bytes,
        out uint size);
    [LibraryImport(Library)] internal static partial int cosmic_export_begin(RuntimeHandle owner,Revision stamp,
        out nint copy);
    [LibraryImport(Library,StringMarshalling=StringMarshalling.Utf8)]
    internal static partial int cosmic_copy_assets(SceneCopyHandle copy,string path);
    [LibraryImport(Library,StringMarshalling=StringMarshalling.Utf8)]
    internal static partial int cosmic_copy_character(SceneCopyHandle copy,string path,string motion);
    [LibraryImport(Library,StringMarshalling=StringMarshalling.Utf8)]
    internal static partial int cosmic_copy_indexed(SceneCopyHandle copy,string path,uint* ids,uint count);
    [LibraryImport(Library)] internal static partial void cosmic_copy_cancel(SceneCopyHandle copy);
    [LibraryImport(Library)] internal static partial void cosmic_copy_close(nint copy);
}

// A completed preparation contains a fully compiled edit world. After
// CommitScene the handle retains the *old* graph and history so disposal
// can release them away from the editor thread. Always dispose the handle.
public sealed class PreparedScene : IDisposable
{
    internal SceneLoadHandle Handle { get; }
    public Revision Expected { get; }
    public uint ObjectCount { get; }
    internal PreparedScene(SceneLoadHandle handle,Revision revision,uint count)
    {
        Handle=handle;
        Expected=revision;
        ObjectCount=count;
    }
    public void Dispose() => Handle.Dispose();
}

public sealed unsafe partial class Project
{
    public const int MaximumSceneBytes=64*1024*1024;

    // Pass bytes from a trusted path, or a scene produced by WriteAuthored.
    // Preparation parses data, binds the same immutable catalog and validates
    // the script schema. It never constructs the game's behaviours.
    public PreparedScene PrepareScene(Revision expected,ReadOnlySpan<byte> bytes,CancellationToken cancel=default)
    {
        if (bytes.IsEmpty || bytes.Length>MaximumSceneBytes) throw new ArgumentException("Invalid scene file size");
        cancel.ThrowIfCancellationRequested();
        SceneLoadHandle load;
        Dispatcher types;
        lock (gate)
        {
            Native.Check(Native.cosmic_scene_begin(owner,expected,out nint handle));
            load=new(handle);
            types=dispatcher;
        }
        try
        {
            var rules=types.DescribeRules();
            uint count;
            fixed (byte* data=bytes)
            fixed (Native.ScriptRule* schema=rules)
                Native.Check(Native.cosmic_scene_prepare(load,data,(uint)bytes.Length,schema,
                    (uint)rules.Length,types.HasAssembly ? 1u : 0u,out count));
            cancel.ThrowIfCancellationRequested();
            return new(load,expected,count);
        }
        catch { load.Dispose(); throw; }
    }

    // Only the original project and revision can accept this scene.
    // Success begins a new selection, diagnostic stream and edit history.
    public void CommitScene(PreparedScene pending) => CommitScene(pending,0);

    internal void CommitScene(PreparedScene pending,uint documentLevel)
    {
        ArgumentNullException.ThrowIfNull(pending);
        lock (gate)
        {
            if (documentLevel!=0 && library?.Contains(documentLevel)!=true)
                throw new InvalidOperationException("This level is not registered in the current project");
            Native.Check(Native.cosmic_scene_commit(owner,pending.Handle));
            editLevel=documentLevel;
        }
    }

    // Copy authored data only, including during play. Another edit during a
    // paged capture aborts before the first byte is written. Once captured,
    // a later edit cannot change the image. Use a fresh stream and publish
    // the result only on success, as stream I/O itself can fail midway.
    public void WriteAuthored(Revision expected,Stream destination,CancellationToken cancel=default)
    {
        ArgumentNullException.ThrowIfNull(destination);
        if (!destination.CanWrite) throw new ArgumentException("A writable scene destination is required");
        cancel.ThrowIfCancellationRequested();
        using var copy=BeginDocument(expected);
        WriteDocument(copy,destination,cancel);
    }

    // The scene and its immutable provider come from one stopped revision.
    // Use a private staging directory. Both files may exist if a later
    // step fails or is cancelled. Only the publisher can expose the pair.
    internal void WriteBuild(Revision expected,string folder,bool imported,CancellationToken cancel,
                             Func<uint[]>? stageLevels=null)
    {
        if (imported!=HasLibrary) throw new InvalidOperationException("The asset provider changed");
        cancel.ThrowIfCancellationRequested();
        using (var copy=BeginBuildCopy(expected))
        {
            string path=Path.Combine(folder,BuiltGame.Scene);
            using (var scene=new FileStream(path,FileMode.CreateNew,FileAccess.Write,FileShare.None))
            {
                WriteDocument(copy,scene,cancel);
                scene.Flush(true);
            }
            cancel.ThrowIfCancellationRequested();
            using var registration=cancel.UnsafeRegister(static value=>Native.cosmic_copy_cancel((SceneCopyHandle)value!),copy);
            string assets=Path.Combine(folder,imported ? BuiltGame.Pack : BuiltGame.Catalog);
            int code;
            if (Character!=null)
            {
                if (stageLevels!=null) throw new InvalidOperationException("Character games need a complete character pack");
                code=Native.cosmic_copy_character(copy,assets,Path.Combine(folder,BuiltGame.Motion));
            }
            else if (stageLevels==null) code=Native.cosmic_copy_assets(copy,assets);
            else
            {
                // A live edit can be a numbered level. Complete any relocation
                // of that scene before deriving the asset masks in file order.
                var ids=stageLevels();
                cancel.ThrowIfCancellationRequested();
                fixed (uint* first=ids) code=Native.cosmic_copy_indexed(copy,assets,first,(uint)ids.Length);
            }
            cancel.ThrowIfCancellationRequested();
            Native.Check(code);
        }
    }

    internal SceneCopyHandle BeginDocument(Revision expected)
    {
        lock (gate)
        {
            Native.Check(Native.cosmic_copy_begin(owner,expected,out nint handle));
            return new(handle);
        }
    }

    private void CompleteDocument(SceneCopyHandle copy,CancellationToken cancel)
    {
        while (true)
        {
            cancel.ThrowIfCancellationRequested();
            uint complete;
            lock (gate) Native.Check(Native.cosmic_copy_page(owner,copy,out complete));
            if (complete!=0) break;
        }
    }

    internal void WriteDocument(SceneCopyHandle copy,Stream destination,CancellationToken cancel)
    {
        CompleteDocument(copy,cancel);
        cancel.ThrowIfCancellationRequested();
        // Keep the native payload alive across arbitrary stream callbacks.
        bool acquired=false;
        try
        {
            copy.DangerousAddRef(ref acquired);
            Native.Check(Native.cosmic_copy_encode(copy,out nint bytes,out uint size));
            cancel.ThrowIfCancellationRequested();
            destination.Write(new ReadOnlySpan<byte>((void*)bytes,checked((int)size)));
        }
        finally { if (acquired) copy.DangerousRelease(); }
    }
}
