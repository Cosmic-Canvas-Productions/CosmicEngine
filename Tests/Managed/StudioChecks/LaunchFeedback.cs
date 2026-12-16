using Cosmic.Studio;
using System.IO;
using System.Text.Json;

namespace Cosmic.StudioChecks;

internal static partial class Checks
{
    internal static void LaunchFeedback(string directory)
    {
        Require(!Path.Exists(directory),"Choose a fresh launch status directory");
        Directory.CreateDirectory(directory);
        string file=Path.Combine(directory,"Closing & Ω.jsonl");
        Guid id=Guid.NewGuid();
        string[] Request(string path)=>["--stdio","--launch-status",path,"--launch-id",id.ToString("D")];
        string State(string? line,int number)
        {
            using var doc=JsonDocument.Parse(line ?? throw new InvalidDataException("Missing feedback"));
            var root=doc.RootElement;
            Require(root.GetProperty("protocol").GetInt32()==1 && root.GetProperty("launchId").GetGuid()==id &&
                root.GetProperty("pid").GetInt32()==Environment.ProcessId &&
                root.GetProperty("sequence").GetInt32()==number,"Incorrect status correlation");
            return root.GetProperty("state").GetString()!;
        }

        string[] plain=["--stdio"];
        Require(LaunchStatus.Begin(ref plain)==null,"Unrequested observer");
        foreach (var (malformed,expected) in new (string[],string)[] {
            (["--launch-id",id.ToString("D")],"together"), (["--launch-status",file],"together"),
            (Request("relative.jsonl"),"absolute"), (Request(Path.Combine(directory,"NUL.jsonl")),"new .jsonl"),
            ([..Request(file),"--launch-status",file],"one absolute"),
            ([..Request(file),"--launch-id",id.ToString("D")],"one nonempty"),
            (["--launch-id",Guid.Empty.ToString(),"--launch-status",file],"nonempty") })
        {
            Reject(()=>{ var args=malformed; using var invalid=LaunchStatus.Begin(ref args); },expected);
            Require(!File.Exists(file),"A rejected request created a file");
        }
        var options=new Options("scene",null,null,null,false,null,null,null,null,true,false,false);
        var request=Request(file);
        using (var feedback=LaunchStatus.Begin(ref request)!)
        {
            Require(request is ["--stdio"],"Observer changed MCP options");
            using var stream=new FileStream(file,FileMode.Open,FileAccess.Read,FileShare.ReadWrite);
            using var reader=new StreamReader(stream);
            Require(State(reader.ReadLine(),1)=="starting","Missing live startup event");
            feedback.Opening(options);
            Require(State(reader.ReadLine(),2)=="opening","Missing live opening event");
            // Close the reader and then Studio before its first frame.
        }
        var closed=File.ReadAllLines(file);
        Require(closed.Length==3 && State(closed[^1],3)=="cancelled","Early close was not reported");

        file=Path.Combine(directory,"Ready.jsonl");
        request=Request(file);
        using (var feedback=LaunchStatus.Begin(ref request)!)
        {
            using (var reader=new FileStream(file,FileMode.Open,FileAccess.Read,FileShare.ReadWrite))
                Require(reader.Length>0,"Startup event was not flushed");
            feedback.Opening(options);
            feedback.Frame();
            feedback.Failed(new IOException("Later error"),"graphics");
        }
        var ready=File.ReadAllLines(file);
        Require(ready.Length==3 && State(ready[^1],3)=="ready","Lost observer or duplicate terminal event");
        Console.WriteLine("Launch status passed live reads, early close, disconnected reader and malformed requests");
    }
}
