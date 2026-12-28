using System.Runtime.CompilerServices;
using System.Runtime.ExceptionServices;
using System.Runtime.InteropServices;

namespace Cosmic;

public sealed record ModelAsset(Guid GameId,Guid Id,string Name,uint File,uint? Scene,
                                uint Objects,uint Meshes,uint Materials)
{
    public ulong ImageLight {get;init;}
}

/// <summary>Measured totals for the candidate library before publication.
/// Payload counts distinct streams. Cooked bytes count every reference.
/// Resources and lighting charts have separate admission budgets.</summary>
[StructLayout(LayoutKind.Sequential)]
public readonly record struct ModelBudget(ulong PreviousPayloadBytes,ulong PayloadBytes,ulong CookedBytes,
    ulong ResourceBytes,ulong ResourceCapacity,ulong ChartBytes,ulong ChartCapacity,
    uint GeometryStreams,uint PixelStreams);

internal sealed record ModelAddition(Prefab Assembly,string Digest,byte[] Recipe,
    ulong FirstMesh,ulong FirstMaterial,uint Meshes,uint Materials,uint Files,ModelBudget Budget,string[] Warnings) : IDisposable
{
    internal ulong ImageLight {get;init;}
    public void Dispose() => Assembly.Dispose();
}

internal static unsafe partial class Native
{
    [StructLayout(LayoutKind.Sequential)]
    internal struct ModelInfo
    {
        internal fixed byte Project[16];
        internal fixed byte Id[16];
        internal nint Name;
        internal uint File, HasScene, Scene, Objects, Meshes, Materials;
    }
    [StructLayout(LayoutKind.Sequential)]
    internal struct ModelRequest
    {
        internal byte* File;
        internal byte* Stage;
        internal byte** Meshes;
        internal byte* Name;
        internal uint MeshCount, HasScene, Scene, NameBytes;
        internal fixed byte Project[16];
        internal fixed byte Id[16];
    }
    [StructLayout(LayoutKind.Sequential)]
    internal struct ModelPreview
    {
        internal byte* Recipe;
        internal byte* Digest;
        internal ulong FirstMesh, FirstMaterial;
        internal uint Bytes, Meshes, Materials, Files, Warnings, Reserved;
    }
    [LibraryImport(Library)]
    internal static partial int cosmic_model_info(RuntimeHandle owner,uint index,out ModelInfo result);
    [LibraryImport(Library)]
    internal static partial int cosmic_model_image_light(RuntimeHandle owner,uint index,out ulong result);
    [LibraryImport(Library)]
    internal static partial ulong cosmic_prefab_model_light(PrefabHandle assembly);
    [LibraryImport(Library)]
    internal static unsafe partial int cosmic_library_image_lights(RuntimeHandle owner,ulong* ids,uint capacity,out uint count);
    [LibraryImport(Library)]
    internal static partial int cosmic_load_read_model(LoadHandle load,uint index,out PrefabHandle assembly);
    [LibraryImport(Library)]
    internal static partial int cosmic_load_prepare_model(LoadHandle load,in ModelRequest request,
                                                          out ModelPreview info,out PrefabHandle assembly);
    [LibraryImport(Library)]
    internal static partial int cosmic_load_model_warning(LoadHandle load,uint index,out nint message);
    [LibraryImport(Library)]
    internal static partial int cosmic_load_model_budget(LoadHandle load,out ModelBudget result);
    [LibraryImport(Library)]
    internal static partial int cosmic_load_verify_model(LoadHandle load,byte* prior,uint priorBytes,
                                                        byte* next,uint nextBytes);
    [LibraryImport(Library)]
    internal static partial int cosmic_load_commit_model(RuntimeHandle owner,Revision stamp,LoadHandle load,
                                                        delegate* unmanaged[Cdecl]<nint,int> publish,nint state);
}

public sealed partial class Project
{
    // Keep source-library preview, project tools and Studio in sync
    // with content::LoadStats::recipeCapacity.
    internal const int MaximumRecipeBytes=64<<20;

    /// <summary>Embedded environment light IDs, including earlier sources retained by reimport.</summary>
    public unsafe ulong[] ImageLights()
    {
        lock (gate)
        {
            Native.Check(Native.cosmic_library_image_lights(owner,null,0,out uint count));
            if (count==0) return [];
            var lights=new ulong[count];
            fixed (ulong* ids=lights)
            {
                Native.Check(Native.cosmic_library_image_lights(owner,ids,count,out uint written));
                if (written!=count) throw new InvalidOperationException("The image light catalog changed.");
            }
            return lights;
        }
    }

    // GameId identifies the owning project. Only source libraries with
    // authored model entries can be used to reconstruct a hierarchy.
    public unsafe ModelAsset ModelAt(uint index)
    {
        lock (gate)
        {
            Native.Check(Native.cosmic_model_info(owner,index,out var item));
            Native.Check(Native.cosmic_model_image_light(owner,index,out var light));
            string name=Marshal.PtrToStringUTF8(item.Name)!;
            GC.KeepAlive(owner);
            return new(new Guid(new ReadOnlySpan<byte>(item.Project,16),bigEndian:true),
                       new Guid(new ReadOnlySpan<byte>(item.Id,16),bigEndian:true),name,item.File,
                       item.HasScene!=0 ? item.Scene : null,item.Objects,item.Meshes,item.Materials) {ImageLight=light};
        }
    }

    // The returned detached prefab belongs to the captured revision.
    // Instantiate with that revision to reject edits or library changes
    // which arrived while the recipe and glTF hierarchy were being read.
    public async Task<Prefab> ReadModelAsync(Revision expected,uint index,CancellationToken cancel=default)
    {
        cancel.ThrowIfCancellationRequested();
        // Capture the installed, immutable library under the same gate as a
        // writer. Preview and placement each own a cancellation token and
        // a native snapshot, but neither may acquire or release a writer's lease.
        LoadHandle load;
        lock (gate) Native.Check(Native.cosmic_load_begin(owner,expected,out load));
        using (load)
            return await Task.Run(()=>ReadModel(load,index,cancel),cancel).ConfigureAwait(false);
    }

    private static Prefab ReadModel(LoadHandle load,uint index,CancellationToken cancel)
    {
        cancel.ThrowIfCancellationRequested();
        using var registration=cancel.UnsafeRegister(static value=>Native.cosmic_load_cancel((LoadHandle)value!),load);
        int code=Native.cosmic_load_read_model(load,index,out var result);
        try
        {
            cancel.ThrowIfCancellationRequested();
            Native.Check(code);
            return new Prefab(result);
        }
        catch { result.Dispose(); throw; }
    }

    internal sealed partial class Reload
    {
        // Pack the UTF-8 strings into one buffer. All pointers have call
        // lifetime only. No handle or native view is borrowed across an await.
        internal unsafe ModelAddition PrepareModel(string file,string stage,string name,Guid id,
            uint? scene,IReadOnlyList<string> meshes,CancellationToken cancel)
        {
            cancel.ThrowIfCancellationRequested();
            if (project.GameId==Guid.Empty || id==Guid.Empty)
                throw new InvalidOperationException("Import requires model and project identities");
            if (meshes.Count>65536) throw new ArgumentOutOfRangeException(nameof(meshes));
            static int Size(string text,int limit)
            {
                ArgumentException.ThrowIfNullOrEmpty(text);
                if (text.Length>limit || text.Contains('\0')) throw new ArgumentException("Invalid model text");
                int bytes=StrictUtf8.GetByteCount(text);
                return bytes<=limit ? bytes : throw new ArgumentException("Model text is too long");
            }
            int label=Size(name,Prefab.MaxNameBytes);
            int length=checked(Size(file,131072)+Size(stage,131072)+label+3);
            foreach (var mesh in meshes) length=checked(length+1+Size(mesh,1024));
            if (length>9*1024*1024) throw new ArgumentException("Mesh selection exceeds the project recipe budget");
            byte[] data=GC.AllocateUninitializedArray<byte>(length);
            nint[] pointers=GC.AllocateUninitializedArray<nint>(meshes.Count);
            int offset=0;
            int Write(string text)
            {
                int start=offset;
                offset+=StrictUtf8.GetBytes(text,data.AsSpan(offset));
                data[offset++]=0;
                return start;
            }
            using var registration=cancel.UnsafeRegister(static value=>Native.cosmic_load_cancel((LoadHandle)value!),load);
            int code;
            Native.ModelPreview preview;
            PrefabHandle assembly;
            fixed (byte* bytes=data)
            fixed (nint* names=pointers)
            {
                var input=new Native.ModelRequest
                {
                    File=bytes+Write(file), Stage=bytes+Write(stage), Name=bytes+Write(name), NameBytes=(uint)label,
                    Meshes=(byte**)names, MeshCount=(uint)pointers.Length, HasScene=scene.HasValue ? 1u : 0u,
                    Scene=scene.GetValueOrDefault()
                };
                project.GameId.TryWriteBytes(new Span<byte>(input.Project,16),bigEndian:true,out _);
                id.TryWriteBytes(new Span<byte>(input.Id,16),bigEndian:true,out _);
                for (int i=0;i<pointers.Length;++i) pointers[i]=(nint)(bytes+Write(meshes[i]));
                code=Native.cosmic_load_prepare_model(load,in input,out preview,out assembly);
            }
            try
            {
                cancel.ThrowIfCancellationRequested();
                Native.Check(code);
                if (preview.Bytes is 0 or >MaximumRecipeBytes || preview.Recipe==null || preview.Digest==null ||
                    (preview.FirstMesh==0)!=(preview.Meshes==0) || (preview.FirstMaterial==0)!=(preview.Materials==0) ||
                    (preview.Meshes!=0 && preview.Materials==0) ||
                    preview.Files==0 || preview.Reserved!=0 || preview.Warnings>4096)
                    throw new InvalidDataException("Invalid model preview");
                Native.Check(Native.cosmic_load_model_budget(load,out var budget));
                if (budget.ResourceBytes>budget.ResourceCapacity || budget.ChartBytes>budget.ChartCapacity ||
                    budget.PayloadBytes>budget.CookedBytes || (budget.GeometryStreams!=0 && budget.PixelStreams==0) ||
                    (preview.Materials!=0 && budget.PixelStreams==0) ||
                    (preview.Meshes!=0 && budget.GeometryStreams==0))
                    throw new InvalidDataException("Invalid prepared model budget");
                var warnings=new string[preview.Warnings];
                for (uint i=0;i<warnings.Length;++i)
                {
                    Native.Check(Native.cosmic_load_model_warning(load,i,out var message));
                    warnings[i]=Marshal.PtrToStringUTF8(message)!;
                }
                var digest=Hash(preview.Digest);
                var recipe=new ReadOnlySpan<byte>(preview.Recipe,checked((int)preview.Bytes)).ToArray();
                GC.KeepAlive(load);
                var imageLight=Native.cosmic_prefab_model_light(assembly);
                var model=new Prefab(assembly);
                if (model.GameId!=project.GameId || model.Id!=id || model.Name!=name || model.Objects<1 ||
                    model.Scripts!=0 || model.HasBody || model.Inputs.Count!=0 ||
                    (model.Meshes==0)!=(preview.Meshes==0) ||
                    (model.Meshes==0 && model.Cameras==0 && model.Lights==0 && imageLight==0) ||
                    (model.Meshes==0 && preview.Materials!=0 && model.Lights==0) ||
                    model.Meshes>=model.Objects || model.Cameras>=model.Objects || model.Lights>=model.Objects)
                    throw new InvalidDataException("Expected a model group with meshes, cameras or lighting");
                return new(model,digest,recipe,preview.FirstMesh,preview.FirstMaterial,
                           preview.Meshes,preview.Materials,preview.Files,budget,warnings) {ImageLight=imageLight};
            }
            catch { assembly.Dispose(); throw; }
        }

        internal unsafe void VerifyModel(byte[] prior,byte[] next,CancellationToken cancel)
        {
            cancel.ThrowIfCancellationRequested();
            using var registration=cancel.UnsafeRegister(static value=>Native.cosmic_load_cancel((LoadHandle)value!),load);
            int code;
            fixed (byte* before=prior)
            fixed (byte* after=next)
                code=Native.cosmic_load_verify_model(load,before,(uint)prior.Length,after,(uint)next.Length);
            cancel.ThrowIfCancellationRequested();
            Native.Check(code);
        }

        private sealed class Publication(Action publish)
        {
            internal Exception? Error;
            internal void Run() => publish();
        }

        [UnmanagedCallersOnly(CallConvs=[typeof(CallConvCdecl)])]
        private static int PublishModel(nint state)
        {
            var call=(Publication)GCHandle.FromIntPtr(state).Target!;
            try { call.Run(); return 0; }
            catch (Exception error) { call.Error=error; return 1; }
        }

        // A synchronous, one-shot file switch under the revision guard.
        // Never allow an exception to cross the unmanaged callback.
        internal unsafe void CommitModel(Action publish,CancellationToken cancel)
        {
            ArgumentNullException.ThrowIfNull(publish);
            var call=new Publication(publish);
            var state=GCHandle.Alloc(call);
            try
            {
                lock (project.gate)
                {
                    cancel.ThrowIfCancellationRequested();
                    int code=Native.cosmic_load_commit_model(project.owner,stamp,load,&PublishModel,GCHandle.ToIntPtr(state));
                    if (call.Error!=null) ExceptionDispatchInfo.Throw(call.Error);
                    Native.Check(code);
                    project.RefreshCharacter();
                }
            }
            finally { state.Free(); }
        }
    }
}
