using Cosmic.Tools;
using System.IO;
using System.Text.Json;

namespace Cosmic.Studio;

// Optional, one-way startup feedback. Keep stdout exclusively for MCP.
// Hub owns the private directory and supplies a fresh path for each request.
internal sealed class LaunchStatus : IDisposable
{
    private readonly FileStream file;
    private readonly Guid id;
    private readonly object gate=new();
    private int sequence;
    private bool terminal;
    private Guid? projectId;
    private string? installation;
    private bool scriptsReady,frameReady;
    private string? repair;

    internal static LaunchStatus? Begin(ref string[] arguments)
    {
        if (!arguments.Contains("--launch-status") && !arguments.Contains("--launch-id")) return null;
        Guid? id=null;
        string? path=null;
        List<string> remaining=[];
        for (int i=0;i<arguments.Length;i++)
        {
            switch (arguments[i])
            {
                case "--launch-id":
                    if (id!=null || ++i==arguments.Length || !Guid.TryParseExact(arguments[i],"D",out var parsed) ||
                        parsed==Guid.Empty) throw new ArgumentException("Supply one nonempty launch GUID");
                    id=parsed;
                    break;
                case "--launch-status":
                    if (path!=null || ++i==arguments.Length || !Path.IsPathFullyQualified(arguments[i]))
                        throw new ArgumentException("Supply one absolute launch status path");
                    path=Path.GetFullPath(arguments[i]);
                    break;
                default: remaining.Add(arguments[i]); break;
            }
        }
        if (id==null || path==null || Path.GetDirectoryName(path) is not {} parent)
            throw new ArgumentException("Supply --launch-id GUID and --launch-status NEW_FILE together");
        Metadata.DirectoryPath(parent);
        if (!Path.GetExtension(path).Equals(".jsonl",StringComparison.OrdinalIgnoreCase) ||
            !Metadata.LocalName(Path.GetFileName(path))) throw new ArgumentException("Use a new .jsonl status file");
        static bool Inside(string root,string child)
        {
            var relative=Path.GetRelativePath(root,child);
            return !Path.IsPathRooted(relative) && relative!=".." &&
                !relative.StartsWith(".."+Path.DirectorySeparatorChar,StringComparison.Ordinal);
        }
        if (Inside(GameWorkspace.RuntimeRoot,path)) throw new ArgumentException("Keep status outside the installation");
        for (int i=0;i+1<remaining.Count;i++)
        {
            if (remaining[i]!="--project") continue;
            string project=Path.GetFullPath(remaining[i+1]);
            if (Path.GetFileName(project).Equals(GameWorkspace.FileName,StringComparison.OrdinalIgnoreCase))
                project=Path.GetDirectoryName(project)!;
            if (Inside(project,path)) throw new ArgumentException("Keep status outside the project");
        }
        arguments=remaining.ToArray();
        return new(path,id.Value);
    }

    private LaunchStatus(string path,Guid correlation)
    {
        id=correlation;
        file=new FileStream(path,FileMode.CreateNew,FileAccess.Write,FileShare.Read);
        Send("starting");
    }

    private void Send(string state,string? code=null,string? message=null,bool final=false)
    {
        lock (gate)
        {
            if (terminal) return;
            terminal=final;
            try
            {
                if (message is {Length:>1024}) message=message[..1024];
                var bytes=JsonSerializer.SerializeToUtf8Bytes(new {
                    protocol=1, launchId=id, sequence=++sequence, pid=Environment.ProcessId,
                    utc=DateTimeOffset.UtcNow, state, code, message, projectId, contentId=installation,
                    engine=ReleaseProfile.Current.Version
                },Metadata.Json);
                file.Write(bytes);
                file.WriteByte((byte)'\n');
                file.Flush(true);
            }
            catch (Exception error) when (error is IOException or UnauthorizedAccessException)
            {
                // A disconnected observer cannot take down a running editor.
                terminal=true;
                Console.Error.WriteLine("Launch status unavailable. "+error.Message);
            }
        }
    }

    internal void Opening(Options options)
    {
        projectId=options.Workspace?.Id;
        installation=ProjectVersion.ActiveKit?.ContentId;
        Send("opening");
        scriptsReady=options.Workspace==null;
    }

    internal void Scripts(string? issue)
    {
        repair=issue;
        scriptsReady=true;
        Complete();
    }

    internal void Frame()
    {
        frameReady=true;
        Complete();
    }

    private void Complete()
    {
        if (!frameReady || !scriptsReady) return;
        if (repair!=null) Send("repair","scripts",repair,true);
        else Send("ready",final:true);
    }

    internal void Failed(Exception error,string stage)
    {
        var cause=error.GetBaseException();
        string code=cause switch
        {
            UnauthorizedAccessException=>"access",
            FileNotFoundException or DirectoryNotFoundException=>"missing-file",
            DllNotFoundException or BadImageFormatException=>"runtime",
            TimeoutException=>"timeout",
            ArgumentException=>"arguments",
            InvalidDataException or JsonException=>"compatibility",
            _=>stage
        };
        Send("failed",code,cause.Message,true);
    }

    public void Dispose()
    {
        Send("cancelled","closed","Studio closed during startup",true);
        file.Dispose();
    }
}
