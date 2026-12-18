// Read the actual snippet from the packaged Project.ps1 in a fresh local test ZIP.
// Talk JSON-RPC over the supplied program's stdin and stdout. No engine references.
using System.Diagnostics;
using System.IO;
using System.Security.Cryptography;
using System.Text;
using System.Text.Json;

internal sealed class ReviewMcp : IDisposable
{
    readonly Process studio;
    internal ReviewMcp(Process? process=null)=>studio=process??new();
    public void Dispose()=>limit.Dispose();
    internal string[] Negotiate()
    {
        var clientInfo=new {name="CosmicInteractiveReview",version="1.0"};
        Receive("initialize",new {protocolVersion="2025-06-18",capabilities=new {},clientInfo});
        Send(new {jsonrpc="2.0",method="notifications/initialized"});
        var info=Tool("studio_session");
        return info.GetProperty("grants").EnumerateArray().Select(e=>e.GetString()!).ToArray();
    }
    readonly CancellationTokenSource limit=new(TimeSpan.FromSeconds(110));
    readonly JsonSerializerOptions pretty=new(){WriteIndented=true};
    readonly Stopwatch clock=Stopwatch.StartNew();
    int next;
    static string Hash(string file)
    {
        using var stream=File.OpenRead(file);
        return Convert.ToHexString(SHA256.HashData(stream));
    }
    static void Check(bool state,string message)
    {
        if(!state) throw new InvalidDataException(message);
    }
    void Save(string file,object data)=>File.WriteAllText(file+".json",JsonSerializer.Serialize(data,pretty));
    void Send(object message)
    {
        studio.StandardInput.WriteLine(JsonSerializer.Serialize(message));
        studio.StandardInput.Flush();
    }
    JsonElement Receive(string method,object args,bool reject=false)
    {
        int id=++next;
        Send(new {jsonrpc="2.0",id,method,@params=args});
        for(int i=0;i<64;i++)
        {
            var line=studio.StandardOutput.ReadLineAsync(limit.Token).AsTask().GetAwaiter().GetResult()
                ??throw new EndOfStreamException("No response to "+method);
            var msg=JsonSerializer.Deserialize<JsonElement>(line);
            if(!msg.TryGetProperty("id",out var received)) continue;
            Check(received.GetInt32()==id,"Unexpected response ID");
            var haveResult=msg.TryGetProperty("result",out var result);
            bool error=msg.TryGetProperty("error",out _) ||
                (haveResult && result.TryGetProperty("isError",out var failed) && failed.GetBoolean());
            if(reject || error) Save($"Reply-{id}",msg);
            File.AppendAllText("Calls.txt",$"{clock.Elapsed.TotalSeconds:F2}s  {id}  {method}  failed={error}  bytes={Encoding.UTF8.GetByteCount(line)}{Environment.NewLine}");
            Check(error==reject,"Result mismatch for "+method);
            return haveResult ? result : msg.GetProperty("error");
        }
        throw new TimeoutException(method);
    }
    internal JsonElement Tool(string name,object? args=null,bool reject=false)
    {
        File.AppendAllText("Calls.txt","  "+name+Environment.NewLine);
        var r=Receive("tools/call",new {name,arguments=args ?? new {}},reject);
        return reject ? r : r.GetProperty("structuredContent");
    }
    void Exercise()
    {
        var proof=JsonSerializer.Deserialize<JsonElement>(File.ReadAllText("Verified.json"));
        var clientInfo=new {name="CosmicLocalReview",version="1.0"};
        var hello=Receive("initialize",new {protocolVersion="2025-06-18",capabilities=new {},clientInfo});
        Save("Hello",hello);
        Send(new {jsonrpc="2.0",method="notifications/initialized"});
        var names=new SortedSet<string>(StringComparer.Ordinal);
        string? cursor=null;
        do
        {
            var discovery=Receive("tools/list",cursor==null?new {}:new {cursor});
            foreach(var item in discovery.GetProperty("tools").EnumerateArray())
                Check(names.Add(item.GetProperty("name").GetString()!),"Duplicate tool.");
            cursor=discovery.TryGetProperty("nextCursor",out var page) ? page.GetString() : null;
            Check(names.Count<1024,"Unexpected pagination");
        }while(cursor!=null);
        Save("Tools",names);
        string[] required=["studio_session","studio_status","scene_status","studio_panels","studio_project"];
        string[] forbidden=["studio_health","studio_package_apply","studio_package_preview","studio_export_game","studio_package_activate","studio_save","scene_position","play_begin",
            "studio_write_script","studio_build_scripts","studio_editor_source","studio_propose","studio_workspace"];
        Check(names.IsSupersetOf(required) && !names.Overlaps(forbidden),"Unexpected tool permissions.");
        var session=Tool("studio_session");
        Save("Session",session);
        Check(session.GetProperty("connected").GetBoolean() && !session.GetProperty("canActivatePackages").GetBoolean() &&
            session.GetProperty("grants").EnumerateArray().Select(e=>e.GetString()).SequenceEqual(["Inspect"]),"Expected inspection only.");
        var project=Tool("studio_project");
        Save("Project",project);
        var pin=JsonSerializer.Deserialize<JsonElement>(File.ReadAllText("Fresh/Bellwater/Game.cosmicversion"));
        Check(project.GetProperty("name").GetString()=="Bellwater" &&
            project.GetProperty("project").GetGuid()==pin.GetProperty("projectId").GetGuid() &&
            project.GetProperty("state").GetProperty("objectCount").GetInt32()==349 &&
            (!project.TryGetProperty("sources",out var source) || source.ValueKind==JsonValueKind.Null) &&
            pin.GetProperty("preferredEngine").GetProperty("contentId").GetString()==proof.GetProperty("kit").GetString(),
            "Invalid project identity or source access.");
        var before=Tool("studio_status");
        Save("Status",before);
        var revision=before.GetProperty("state").GetProperty("revision").GetString();
        Check(!string.IsNullOrEmpty(revision),"Missing scene revision.");
        Save("Panels",Tool("studio_panels"));
        Tool("scene_position",new {revision,id="1",x=1,y=2,z=3},true);
        Tool("studio_health",null,true);
        Tool("studio_package_apply",new {token="unapproved"},true);
        Tool("studio_package_activate",new {id="com.cosmic.selection"},true);
        var after=Tool("studio_status");
        Save("After",after);
        Check(after.GetProperty("state").GetProperty("revision").GetString()==revision,"Read-only request changed revision.");
        studio.StandardInput.Close();
        Thread.Sleep(1500);
        studio.Refresh();
        Check(!studio.HasExited && StudioWindows.Title(studio).Contains("Bellwater",StringComparison.Ordinal),
            "Editor did not remain open after disconnect.");
        Check(StudioWindows.Close(studio) && studio.WaitForExit(17000) && studio.ExitCode==0,"Editor did not close normally.");
        Save("Client",new {status="Passed",discovered=names.Count,rejected=4,refused=new[]{"scene_position","studio_health","studio_package_apply","studio_package_activate"},connected=session.GetProperty("connected"),
            protocol=hello.GetProperty("protocolVersion"),tools=required,objects=349,grants=session.GetProperty("grants"),
            preservedRevision=true,windowSurvivedDisconnect=true,seconds=clock.Elapsed.TotalSeconds});
    }
    static string Normalize(string s)=>Path.GetFullPath(s);
    int Verify()
    {
        var root=Normalize("Fresh");
        var game=Normalize(Path.Combine(root,"Bellwater"));
        var files=Directory.EnumerateFiles(game,"*",SearchOption.AllDirectories).ToDictionary(f=>f,Hash);
        Check(files.Count==36,"Expected unmodified project.");
        var config=JsonSerializer.Deserialize<JsonElement>(File.ReadAllText("Mcp.json")).GetProperty("mcpServers").GetProperty("cosmic");
        var program=config.GetProperty("command").GetString()!;
        string[] args=config.GetProperty("args").EnumerateArray().Select(e=>e.GetString()!).ToArray();
        string[] expected=[Normalize("Fresh/Studio/bin/Cosmic.Studio/release/Cosmic.Studio.dll"),
            "--project",Path.Combine(game,"Game.cosmicproject"),"--trust-project","--cache",Normalize("Viewport Cache"),
            "--profile",Normalize("MCP Profile"),"--mcp-read-only","--stdio"];
        Check(program=="dotnet" && args.SequenceEqual(expected,StringComparer.OrdinalIgnoreCase),
            "Expected the generated read-only configuration for the review build.");
        studio.StartInfo=new(program)
        {
            WorkingDirectory=root,UseShellExecute=false,CreateNoWindow=true,
            RedirectStandardInput=true,RedirectStandardOutput=true,RedirectStandardError=true,
            StandardInputEncoding=new UTF8Encoding(false),StandardOutputEncoding=Encoding.UTF8,StandardErrorEncoding=Encoding.UTF8
        };
        foreach(string arg in args) studio.StartInfo.ArgumentList.Add(arg);
        Check(studio.Start(),"Failed to start Studio.");
        var output=studio.StandardError.ReadToEndAsync();
        try
        {
            Exercise();
            foreach(var file in files) Check(Hash(file.Key)==file.Value,"Source changed "+file.Key);
            return 0;
        }
        finally
        {
            if(!studio.HasExited)
            {
                StudioWindows.Close(studio);
                if(!studio.WaitForExit(15000)) {studio.Kill();studio.WaitForExit(5000);}
            }
            if(output.Wait(5000)) File.WriteAllText("Studio.log",output.Result);
            studio.Dispose();limit.Dispose();
        }
    }
    internal static int Run()=>new ReviewMcp().Verify();
}
