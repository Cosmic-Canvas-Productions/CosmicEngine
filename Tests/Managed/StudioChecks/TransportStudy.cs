using ModelContextProtocol.Client;
using ModelContextProtocol.Protocol;
using System.Diagnostics;
using System.IO;
using System.Security.Cryptography;
using System.Text.Json;

namespace Cosmic.StudioChecks;

internal static partial class Checks
{
    // Use normal stdio and one real Studio process. No readiness probes,
    // rendering skips, waits between calls or control over its dispatcher.
    private static async Task Transport(string root,string bin,string host,string output,int trials)
    {
        if (trials<1 || trials>1024 || Directory.Exists(output))
            throw new ArgumentException("Supply a new output directory and 1 to 1024 trials");
        Directory.CreateDirectory(output);
        string scene=Path.Combine(root,"Samples","Games","Relay","Assets","Game.scene.json");
        string assets=Path.Combine(root,"Samples","Games","Orbit","Orbit.assets.json");
        string script=Path.Combine(bin,"Relay",Cosmic.Tools.GameWorkspace.HostConfiguration,"Relay.dll");
        string[] options=[host,"--scene",scene,"--catalog",assets,"--scripts",script,"--stdio",
            "--check",Path.Combine(output,"Review"),"--cache",Path.Combine(Path.GetDirectoryName(output)!,"StudioCache")];
        using var deadline=new CancellationTokenSource(TimeSpan.FromMinutes(6));
        long opening=Stopwatch.GetTimestamp();
        var token=deadline.Token;
        await using var client=await McpClient.CreateAsync(new StdioClientTransport(new()
        {
            Name="Studio round trips",Command="dotnet",Arguments=options,StandardErrorLines=Console.Error.WriteLine
        }),cancellationToken:token);
        var rows=new List<object>();
        int cycle=-3,count=0;
        double Elapsed(long start)=>Stopwatch.GetElapsedTime(start).TotalMilliseconds;
        async Task<CallToolResult> Send(string name,Dictionary<string,object?>? args=null,bool reject=false)
        {
            count++;
            var result=await client.CallToolAsync(name,args,cancellationToken:token);
            if ((result.IsError==true)!=reject)
                throw new InvalidOperationException(name+" unexpected response "+
                    string.Join(" ",result.Content.OfType<TextContentBlock>().Select(t=>t.Text)));
            return result;
        }
        async Task<JsonElement> Call(string name,Dictionary<string,object?>? args=null)=>
            (await Send(name,args)).StructuredContent!.Value;
        var initial=await Call("studio_status");
        string view=initial.GetProperty("view").GetString()!;
        string revision=initial.GetProperty("state").GetProperty("revision").GetString()!;
        string selected=initial.GetProperty("state").GetProperty("selection").GetString()!;
        Dictionary<string,object?> Request()=>new(){["revision"]=revision,["view"]=view};
        void CheckStatus(JsonElement status)
        {
            var state=status.GetProperty("state");
            Require(state.GetProperty("revision").GetString()==revision && status.GetProperty("view").GetString()==view &&
                state.GetProperty("selection").GetString()==selected && status.GetProperty("displayed").GetBoolean() &&
                status.GetProperty("width").GetInt32()==1280 && status.GetProperty("height").GetInt32()==720,
                "Waiting for a viewport returned the wrong frame or changed selection");
        }
        async Task Pick()
        {
            var request=Request();
            request["u"]=.5; request["v"]=.5;
            var result=await Call("studio_pick",request);
            CheckStatus(result.GetProperty("status"));
            Require(result.GetProperty("id").GetString()=="119","Wrong Relay center");
        }
        async Task<(int Bytes,string Digest)> Capture()
        {
            var result=await Send("studio_frame",Request());
            CheckStatus(JsonSerializer.Deserialize<JsonElement>(result.Content.OfType<TextContentBlock>().Single().Text));
            var image=result.Content.OfType<ImageContentBlock>().Single().DecodedData;
            Require(image.Length>1024 && image.Span.StartsWith(new byte[]{137,80,78,71,13,10,26,10}),"Invalid viewport PNG");
            return (image.Length,Convert.ToHexString(SHA256.HashData(image.Span)));
        }
        var original=await Capture();
        double first=Elapsed(opening);
        for (;cycle<trials;cycle++)
        {
            long start=Stopwatch.GetTimestamp();
            var state=await Call("studio_status");
            double status=Elapsed(start);
            CheckStatus(state);
            Require(!state.GetProperty("modified").GetBoolean(),"Undo did not restore the authored state");
            start=Stopwatch.GetTimestamp();
            await Pick();
            double pick=Elapsed(start);

            var stale=Request();
            start=Stopwatch.GetTimestamp();
            var rename=await Call("scene_rename",new(){["id"]="1",["revision"]=revision,["name"]="Object "+cycle});
            revision=rename.GetProperty("revision").GetString()!;
            double command=Elapsed(start);
            await Pick();
            double changeAndPick=Elapsed(start);
            await Send("studio_frame",stale,true);
            start=Stopwatch.GetTimestamp();
            var undo=await Call("scene_undo",new(){["revision"]=revision});
            revision=undo.GetProperty("revision").GetString()!;
            double revert=Elapsed(start);
            var frame=await Capture();
            double undoAndFrame=Elapsed(start);

            await Pick();
            start=Stopwatch.GetTimestamp();
            var again=await Capture();
            double sameFrame=Elapsed(start);
            Require(again==frame,"Read-only pick disturbed the displayed image");
            rows.Add(new {cycle,status,pick,command,changeAndPick,revert,undoAndFrame,sameFrame,
                bytes=frame.Bytes,sha256=frame.Digest});
        }
        var last=await Call("studio_status");
        CheckStatus(last);
        Require(!last.GetProperty("modified").GetBoolean(),"Undo left changes behind");
        string PathHash(string path)=>Convert.ToHexString(SHA256.HashData(File.ReadAllBytes(path)));
        var hashes=new[]{"Cosmic.Studio.dll","CosmicNative.dll","Cosmic.Authoring.dll","Cosmic.Transport.dll","Cosmic.dll","CosmicPhysics.dll"}
            .ToDictionary(file=>file,file=>PathHash(Path.Combine(Path.GetDirectoryName(host)!,file)));
        await File.WriteAllTextAsync(Path.Combine(output,"RoundTrips.json"),
            JsonSerializer.Serialize(new{host,hashes,count,first,initial=original.Digest,trials,rows}),token);
        Console.Error.WriteLine($"Studio MCP round trips passed. Calls={count} measured cycles={trials} first={first:0.00} ms");
    }
}
