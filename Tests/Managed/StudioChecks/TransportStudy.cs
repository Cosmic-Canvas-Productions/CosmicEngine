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
    private static async Task Transport(string root,string bin,string host,string output,int trials,bool races)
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
            Interlocked.Increment(ref count);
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
        if (races)
        {
            var runs=new HashSet<string>();
            static string Revision(JsonElement state)=>state.GetProperty("revision").GetString()!;
            static ulong Tick(JsonElement state)=>ulong.Parse(state.GetProperty("tick").GetString()!,
                System.Globalization.CultureInfo.InvariantCulture);
            string? previous=null;
            async Task<CallToolResult> TryStep(string stamp,int ticks)
            {
                Interlocked.Increment(ref count);
                return await client.CallToolAsync("play_step",new Dictionary<string,object?>
                    {["revision"]=stamp,["ticks"]=ticks},cancellationToken:token);
            }
            for (int i=0;i<trials;++i)
            {
                var start=await Call("play_begin",new(){["revision"]=revision});
                string stamp=Revision(start);
                // Both commands must be in flight before awaiting the result.
                // The independent read may see either complete state.
                var read=Call("scene_status");
                var steps=await Task.WhenAll(TryStep(stamp,2),TryStep(stamp,3));
                var observed=await read;
                int winner=steps[0].IsError==true ? 1 : 0;
                Require(steps[winner].IsError!=true && steps[1-winner].IsError==true &&
                    steps[1-winner].Content.OfType<TextContentBlock>().Any(x=>x.Text.Contains("Stale scene revision")),
                    "Expected one accepted step and one stale MCP revision");
                var complete=steps[winner].StructuredContent!.Value;
                string changed=Revision(complete);
                Require(complete.GetProperty("tick").GetString()==(winner==0 ? "2" : "3") &&
                    (Revision(observed)==stamp || Revision(observed)==changed),"Torn MCP clock read");
                var resumed=await Call("studio_resume",new(){["revision"]=changed});
                string run=resumed.GetProperty("run").GetString()!;
                Require(!string.IsNullOrEmpty(run) && runs.Add(run),"Repeated Studio run token");
                if (previous!=null) await Send("studio_pause",new(){["run"]=previous},true);
                previous=run;
                // A fast local client can otherwise pause before the first
                // continuous tick. Observe progress before issuing the race.
                long started=Stopwatch.GetTimestamp();
                JsonElement moving;
                do
                {
                    await Task.Delay(10,token);
                    moving=await Call("scene_status");
                    Require(Stopwatch.GetElapsedTime(started)<TimeSpan.FromSeconds(10),
                        "Studio real-time clock did not progress");
                } while (Tick(moving)<=Tick(complete));
                var during=Call("studio_status");
                var snapshot=Call("scene_status");
                var paused=await Call("studio_pause",new(){["run"]=run});
                var seen=await during;
                var saved=paused.GetProperty("state");
                Require((await snapshot).GetProperty("playing").GetBoolean() &&
                    seen.GetProperty("state").GetProperty("playing").GetBoolean() &&
                    !paused.GetProperty("running").GetBoolean() && Tick(saved)>=Tick(moving),
                    "Studio lost the shared play session");
                await Send("studio_pause",new(){["run"]=run},true);
                var stop=await Call("play_end",new(){["revision"]=Revision(saved)});
                revision=Revision(stop);
                var status=await Call("studio_status");
                Require(!status.GetProperty("modified").GetBoolean() && !status.GetProperty("running").GetBoolean() &&
                    !status.GetProperty("failed").GetBoolean() && Revision(status.GetProperty("state"))==revision &&
                    !stop.GetProperty("playing").GetBoolean() && stop.GetProperty("selection").GetString()==selected,
                    "Concurrent commands failed to restore the edit world");
                rows.Add(new {cycle=i,winner,pausedAt=saved.GetProperty("tick").GetString()});
            }
            await using var file=File.Open(Path.Combine(output,"Races.json"),FileMode.CreateNew,FileAccess.Write);
            await JsonSerializer.SerializeAsync(file,new {trials,count,rows},cancellationToken:token);
            Console.Error.WriteLine($"Studio MCP contention passed. Calls={count} measured cycles={trials}");
            return;
        }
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
