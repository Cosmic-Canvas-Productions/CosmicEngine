using ModelContextProtocol;
using System.Diagnostics;

namespace Cosmic.Tools;

internal sealed record ProjectBuild(Snapshot State,bool Succeeded,bool Changed,bool Cached,
    string Sources,string? Active,double Milliseconds,string Output,string? Issue,ScriptMigration Migration);

internal sealed partial class SceneTools
{
    internal void RequireEditing(string revision)=>Access(()=>
    {
        if (Expected(revision).Playing) throw new McpException("Stop play before editing project code");
        return true;
    });

    internal (Snapshot State,string? Active) ActiveScripts()=>
        Access(()=>(Describe(project.State),scriptUpdates?.Current?.Digest));
}

internal sealed partial class GameWorkspace
{
    private ProjectBuild? last;
    private string? accepted;
    internal string? AcceptedSources=>Volatile.Read(ref accepted);
    internal ProjectBuild? Last=>Volatile.Read(ref last);

    // All filesystem work, validation, reflection and compiler activity are
    // off the dispatcher and outside both scene locks. The final commit
    // uses the same revision check as any other scene operation.
    internal Task<ProjectBuild> Build(SceneTools tools,string revision,string expected,CancellationToken cancel,
        bool force=false)=>Task.Run(()=>Execute(tools,revision,expected,false,force,cancel),cancel);

    internal Task<ProjectBuild> Start(SceneTools tools,CancellationToken cancel=default)=>
        Task.Run(()=>Execute(tools,tools.Status().Revision,null,true,false,cancel),cancel);

    // The compiler suppresses Directory.Build.props and .targets. Custom
    // projects can still import arbitrary build inputs. Let MSBuild
    // evaluate them on every request and retain their output for recovery
    // only. Receipts from such builds cannot be reused after a return to
    // the default project.
    private static readonly string[] AmbientFiles=[
        "Directory.Build.rsp",
        "Directory.Packages.props","MSBuild.rsp","global.json",".editorconfig",".globalconfig"
    ];

    private string? ReuseKey(CodeIndex source)
    {
        if (!source.Standard) return null;
        for (var dir=new DirectoryInfo(Root);dir!=null;dir=dir.Parent)
            foreach (var name in AmbientFiles)
                if (File.Exists(Path.Combine(dir.FullName,name))) return null;
        // Invalidate receipts from compilers that embedded scratch paths.
        return System.Runtime.InteropServices.RuntimeInformation.FrameworkDescription+" / portable-paths-1";
    }

    private async Task<ProjectBuild> Execute(SceneTools tools,string revision,string? expected,
        bool starting,bool force,CancellationToken cancel)
    {
        cancel.ThrowIfCancellationRequested();
        tools.RequireEditing(revision);
        long start=Stopwatch.GetTimestamp();
        using var lease=Lease();
        tools.RequireEditing(revision);
        var source=Capture(cancel);
        string inputs=source.Digest;
        string? compiler=ReuseKey(source);
        if (!starting && inputs!=expected) throw new McpException("Project sources changed. Inspect them again");
        DropPending();
        string output="";
        Receipt? previous=null;
        ProjectBuild Result(bool success,bool changed,bool cached,string? issue,ScriptChange? commit=null)
        {
            var active=tools.ActiveScripts();
            var value=new ProjectBuild(commit?.State ?? active.State,success,changed,cached,inputs,commit?.Active ?? active.Active,
                Stopwatch.GetElapsedTime(start).TotalMilliseconds,output,issue,commit?.Migration ?? default);
            if (success) Volatile.Write(ref accepted,inputs);
            else if (cached) Volatile.Write(ref accepted,previous?.Sources);
            Volatile.Write(ref last,value);
            return value;
        }
        void Verify()
        {
            var current=Capture(cancel);
            if (inputs!=current.Digest || compiler!=ReuseKey(current))
                throw new McpException("A source or project file changed during the build. Inspect it again");
        }
        Task<ScriptChange> Use(ScriptImage image)=>
            tools.ReplaceBuild(revision,image.Digest,image,Verify,cancel);

        try { previous=LoadReceipt(); }
        catch (Exception error) when (CacheIssue(error))
        {
            output="Ignored an unreadable Studio build receipt. "+error.Message+Environment.NewLine;
            EnsureBuilds();
        }
        if (!force && compiler!=null && previous?.Compiler==compiler && previous.Sources==inputs)
        {
            try
            {
                var change=await Use(LoadBundle(previous,cancel)).ConfigureAwait(false);
                return Result(true,change.Changed,true,null,change);
            }
            catch (Exception error) when (CacheIssue(error))
            {
                output+="Ignored an unreadable Studio build. "+error.Message+Environment.NewLine;
                previous=null;
            }
            catch (McpException error) when (starting)
            {
                // A compatible source digest can still be paired with a
                // scene edited in another tool. Let it open for repair.
                return Result(false,false,false,error.Message);
            }
        }

        string failure;
        // An SDK build that exits successfully without emitting Game.dll
        // must never pick up an earlier file in the user's bin directory.
        // Keep both compiler scratch and output separate from IDE builds.
        string transient=Path.Combine(Builds,".compile-"+Guid.NewGuid().ToString("N"));
        if (Path.Exists(transient)) throw new IOException("Build scratch directory collision");
        Directory.CreateDirectory(transient);
        try
        {
            tools.RequireEditing(revision);
            var report=await ProjectCompiler.Run(this,Path.GetRelativePath(Root,transient),cancel).ConfigureAwait(false);
            output+=report.Output;
            Verify();
            tools.RequireEditing(revision);
            if (report.ExitCode==0)
            {
                var (tag,image)=StoreBundle(transient,inputs,compiler,cancel);
                ScriptChange change;
                try { change=await Use(image).ConfigureAwait(false); }
                catch { Retire(tag); throw; }
                return Result(true,change.Changed,false,Accept(tag,previous),change);
            }
            failure="The C# build failed. See the compiler output.";
        }
        catch (Exception error) when (CacheIssue(error) || error is TimeoutException or McpException or
                                      System.ComponentModel.Win32Exception)
        {
            if (!starting) tools.RequireEditing(revision);
            failure=error.Message;
        }
        finally
        {
            try { Directory.Delete(transient,recursive:true); }
            catch (Exception error) when (CacheIssue(error))
            { Console.Error.WriteLine("Unable to remove the SDK output folder. "+error.Message); }
        }

        // An explicitly opened trusted project can survive a broken source
        // edit on disk. A failed manual build never changes active code.
        if (starting && previous!=null)
        {
            try
            {
                var change=await Use(LoadBundle(previous,cancel)).ConfigureAwait(false);
                return Result(false,change.Changed,true,failure+" Using the last compatible build.",change);
            }
            catch (Exception error) when (CacheIssue(error) || error is McpException)
            { failure+=" The previous build is unavailable. "+error.Message; }
        }
        return Result(false,false,false,failure);
    }
}
