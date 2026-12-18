using System.Diagnostics;
using ModelContextProtocol;

namespace Cosmic.Tools;

internal sealed record PendingBuild(ulong Session,string Sources,string? Compiled,string Output,
    double Milliseconds,string? Error)
{
    internal bool Succeeded=>Error==null && Compiled!=null;
}

// A pending receipt is never the last-known-good cache. Preparation during
// Play only inspects the PE closure. No pending assembly or type is loaded
// until the stopped project validates its history and dependencies.
internal sealed partial class GameWorkspace
{
    private Receipt? candidate;
    private PendingBuild? staged;
    internal PendingBuild? Staged=>Volatile.Read(ref staged);

    private void DropPending()
    {
        if (candidate is { } old) Retire(old);
        candidate=null;
        Volatile.Write(ref staged,null);
    }

    internal Task<PendingBuild> Stage(SceneTools tools,ulong generation,string expected,CancellationToken cancel)=>
        Task.Run(async ()=>
    {
        using var access=Lease();
        void Check()
        {
            cancel.ThrowIfCancellationRequested();
            if (!tools.SamePlaySession(generation,true))
                throw new McpException("The selected Play session has ended.");
        }
        Check();
        long start=Stopwatch.GetTimestamp();
        var index=Capture(cancel);
        if (index.Digest!=expected) throw new McpException("Source selection is stale.");
        // Once an authorized new save enters compilation the old pending
        // result can no longer become active, including on failure or cancel.
        DropPending();
        var compiler=ReuseKey(index);
        EnsureBuilds();
        string output="";
        PendingBuild Result(string? issue)
        {
            var value=new PendingBuild(generation,expected,candidate?.Managed,output,
                Stopwatch.GetElapsedTime(start).TotalMilliseconds,issue);
            Volatile.Write(ref staged,value);
            return value;
        }
        var temporary=Path.Combine(Builds,".pending-"+Guid.NewGuid().ToString("N"));
        if (Path.Exists(temporary)) throw new IOException("Build scratch directory collision.");
        Directory.CreateDirectory(temporary);
        try
        {
            var report=await ProjectCompiler.Run(this,Path.GetRelativePath(Root,temporary),cancel).ConfigureAwait(false);
            output=report.Output;
            Check();
            var latest=Capture(cancel);
            if (latest.Digest!=expected || compiler!=ReuseKey(latest))
                throw new McpException("Sources changed during compilation. Build the latest version.");
            if (report.ExitCode!=0) return Result("Compilation failed. Active gameplay is unchanged.");
            var built=StoreBundle(temporary,expected,compiler,cancel);
            candidate=built.Tag;
            try { Check(); }
            catch { DropPending(); throw; }
            return Result(null);
        }
        catch (Exception ex) when (CacheIssue(ex) || ex is TimeoutException or System.ComponentModel.Win32Exception)
        { return Result(ex.Message); }
        finally { CleanTemporary(temporary); }
    },cancel);

    internal Task<ProjectBuild> PublishStopped(SceneTools tools,ulong generation,string revision,CancellationToken cancel)=>
        Task.Run(async ()=>
    {
        using var access=Lease();
        if (candidate==null || Staged is not {Succeeded:true} pending || pending.Session!=generation)
            throw new McpException("There is no compatible queued build for this session.");
        var tag=candidate;
        void Verify()
        {
            cancel.ThrowIfCancellationRequested();
            var source=Capture(cancel);
            if (tag.Sources!=source.Digest || tag.Compiler!=ReuseKey(source))
                throw new McpException("The queued build is stale. Compile the latest sources.");
        }
        long start=Stopwatch.GetTimestamp();
        try
        {
            tools.RequireEditing(revision);
            if (!tools.SamePlaySession(generation,true))
                throw new McpException("The stopped scene changed. Review sources and build again.");
            Verify();
            var prior=LoadReceipt();
            var image=LoadBundle(tag,cancel);
            var change=await tools.ReplaceBuild(revision,tag.Managed,image,Verify,cancel).ConfigureAwait(false);
            candidate=null;
            Volatile.Write(ref staged,null);
            Volatile.Write(ref accepted,tag.Sources);
            var result=new ProjectBuild(change.State,true,change.Changed,false,tag.Sources,change.Active,
                Stopwatch.GetElapsedTime(start).TotalMilliseconds,pending.Output,Accept(tag,prior),change.Migration);
            Volatile.Write(ref last,result);
            return result;
        }
        catch (Exception ex)
        {
            DropPending();
            Volatile.Write(ref staged,pending with {Compiled=null,Error=ex.Message});
            throw;
        }
    },cancel);
}

internal sealed partial class SceneTools
{
    // Compilation may finish after an explicit Stop. Only the exact returned
    // edit revision can receive that build. A crash or replacement document
    // has no matching handoff, even if it happens to contain the same IDs.
    internal bool SamePlaySession(ulong generation,bool allowStopped=false)=>Access(()=>
    {
        var current=project.State;
        return RunIdentity==generation && (current.Playing ||
            allowStopped && stopped!=null && stopped==Describe(current).Revision);
    });
}
