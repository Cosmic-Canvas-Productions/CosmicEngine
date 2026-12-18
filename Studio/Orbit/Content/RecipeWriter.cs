using System.Runtime.CompilerServices;
using System.Runtime.ExceptionServices;
using System.Runtime.InteropServices;
using System.Text.Json;
using System.Text.Json.Nodes;
using Cosmic.Tools;

namespace Cosmic.Studio;

internal sealed record LibraryPublication(string Digest,string Backup,string? Warning);
internal static unsafe partial class Host
{
    [LibraryImport(Library)]
    internal static partial int cosmic_studio_prepare_revision(LoadHandle load,byte* prior,uint priorBytes,
        byte* recipe,uint recipeBytes,byte* digest);
    [LibraryImport(Library)]
    internal static partial int cosmic_studio_verify_revision(LoadHandle load);
}

// One asset publication uses the same scene revision, file lease, native
// catalog validator and replace-with-backup protocol as model addition.
internal sealed unsafe class RecipeWriter(Session s)
{
    private sealed class Commit(Action apply)
    {
        internal Exception? Error;
        internal void Publish()=>apply();
    }
    [UnmanagedCallersOnly(CallConvs=[typeof(CallConvCdecl)])]
    private static int Publish(nint state)
    {
        var call=(Commit)GCHandle.FromIntPtr(state).Target!;
        try {call.Publish();return 0;}
        catch (Exception e) {call.Error=e;return 1;}
    }
    private void Install(LoadHandle job,Revision stamp,Action apply)
    {
        var commit=new Commit(apply);
        var pin=GCHandle.Alloc(commit);
        try
        {
            s.Project.WithSceneHandle(owner=>
            {
                var code=Native.cosmic_load_commit_model(owner,stamp,job,&Publish,GCHandle.ToIntPtr(pin));
                if (commit.Error!=null) ExceptionDispatchInfo.Throw(commit.Error);
                Native.Check(code);
                return true;
            });
        }
        finally {pin.Free();}
    }

    // Called on the content worker while holding the cooperating writer lease.
    internal LibraryPublication Apply(GameWorkspace game,string revision,Action<JsonObject> change,
        ActivityJob activity,Action? reviewed=null)
    {
        var cancel=activity.Token;
        cancel.ThrowIfCancellationRequested();
        activity.Update("Reading the accepted library");
        var prior=SceneStorage.Read(game.Assets);
        var document=JsonNode.Parse(prior.Bytes,documentOptions:new(){MaxDepth=20,AllowDuplicateProperties=false})
            ?.AsObject() ?? throw new InvalidDataException("Invalid asset recipe.");
        change(document);
        var next=JsonSerializer.SerializeToUtf8Bytes(document,StudioProfile.Json);
        Revision stamp;
        LoadHandle Open()
        {
            lock (s.Tools.Commands)
            {
                s.Tools.CheckReview(game,revision);
                stamp=s.Project.State.Revision;
                return s.Project.WithSceneHandle(owner=>
                {
                    Native.Check(Native.cosmic_load_begin(owner,stamp,out var load));
                    return load;
                });
            }
        }
        using var request=Open();
        using var registration=cancel.UnsafeRegister(static value=>Native.cosmic_load_cancel((LoadHandle)value!),request);
        activity.Update("Compiling mesh and material inputs");
        Span<byte> digest=stackalloc byte[32];
        int code;
        fixed (byte* before=prior.Bytes)
        fixed (byte* recipe=next)
        fixed (byte* hash=digest)
            code=Host.cosmic_studio_prepare_revision(request,before,(uint)prior.Bytes.Length,recipe,(uint)next.Length,hash);
        cancel.ThrowIfCancellationRequested();
        Native.Check(code);
        reviewed?.Invoke();
        activity.Update("Rechecking files and reference compatibility");
        code=Host.cosmic_studio_verify_revision(request);
        cancel.ThrowIfCancellationRequested();
        Native.Check(code);
        var result=SceneStorage.WriteRecipe(prior.Scene,next,cancel,publish=>
        {
            lock (s.Tools.Commands)
            {
                s.Tools.CheckReview(game,revision);
                activity.Committing("Publishing the verified library");
                Install(request,stamp,publish);
            }
        });
        s.Invalidate();
        return new(Convert.ToHexStringLower(digest),result.Scene.Backup!,result.Warning);
    }
}
