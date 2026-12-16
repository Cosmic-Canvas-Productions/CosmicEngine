using Cosmic;
using ModelContextProtocol.Client;
using ModelContextProtocol.Protocol;
using System.Globalization;
using System.Security.Cryptography;
using System.Text.Json;
using static Checks.Program;

namespace Checks;

internal static partial class SwitchyardChecks
{
    // Discover the controller, then run one complete round using only
    // observations and controls from the live server. No manifest lookup.
    private static Task Agent(string folder, string script, string tools, string output,
                              InputReplay trace, bool preview)
    {
        List<string> args = [Path.GetFullPath(tools), "--stdio",
            "--scene", Path.GetFullPath(Path.Combine(folder,"Game.scene.json")),
            "--library", Path.GetFullPath(Path.Combine(folder,"Game.library.json")),
            "--scripts", Path.GetFullPath(script),
            "--replay", Path.GetFullPath(Path.Combine(output,"Express.creplay"))];
        if (preview) args.AddRange(["--preview","--preview-cache",Path.GetFullPath(Path.Combine(output,"Cache"))]);
        return Connect("dotnet",args.ToArray(),output,trace.ExpectedWorld.ToString("x16",CultureInfo.InvariantCulture),preview);
    }

    internal static async Task Generated(string config, string output, string expectedWorld)
    {
        var server = JsonSerializer.Deserialize<JsonElement>(await File.ReadAllTextAsync(config))
            .GetProperty("mcpServers").GetProperty("cosmic");
        var args = server.GetProperty("args").EnumerateArray().Select(a=>a.GetString()!).ToArray();
        Check(args.Contains("--stdio") && args.Contains("--replay") && args.Contains("--scripts") &&
              args.Contains("--library") && args.Contains("--diagnostics") && args.Contains("--reload-scripts") &&
              !args.Contains("--save-directory"),"Missing dispatch package options");
        Directory.CreateDirectory(output);
        await Connect(server.GetProperty("command").GetString()!,args,output,expectedWorld,args.Contains("--preview"));
    }

    private static async Task Connect(string command, string[] args, string output, string expected, bool preview)
    {
        using var limit = new CancellationTokenSource(TimeSpan.FromMinutes(6));
        var token = limit.Token;
        await using var client = await McpClient.CreateAsync(new StdioClientTransport(new()
        {
            Name = "Switchyard", Command = command, Arguments = args,
            StandardErrorLines = Console.Error.WriteLine
        }),cancellationToken:token);
        var toolsAvailable = await client.ListToolsAsync(cancellationToken:token);
        bool diagnostics = args.Contains("--diagnostics");
        McpChecks.Inventory(toolsAvailable.Select(t=>t.Name),scripts:true,library:true,preview:preview,
                            replay:true,observations:true,diagnostics:diagnostics,reload:args.Contains("--reload-scripts"));
        async Task<CallToolResult> Send(string name, Dictionary<string,object?>? values = null) =>
            await client.CallToolAsync(name,values,cancellationToken:token);
        async Task<JsonElement> Call(string name, Dictionary<string,object?>? values = null)
        {
            var result = await Send(name,values);
            if (result.IsError == true || result.StructuredContent == null)
                throw new Exception(name + " failed. " + string.Join(" ",result.Content.OfType<TextContentBlock>().Select(t=>t.Text)));
            return result.StructuredContent.Value;
        }

        static string Stamp(JsonElement state) => state.GetProperty("revision").GetString()!;
        string revision = Stamp(await Call("scene_status"));
        if (args.Contains("--reload-scripts"))
        {
            var build = await Call("scene_script_status");
            string? digest = build.GetProperty("onDisk").GetString();
            Check(digest?.Length == 64 && digest == build.GetProperty("active").GetString() &&
                  Stamp(build.GetProperty("state")) == revision,"Wrong Switchyard script build");
            var unchanged = await Call("scene_reload_scripts",new() { ["revision"]=revision,["onDisk"]=digest });
            Check(!unchanged.GetProperty("changed").GetBoolean() && Stamp(unchanged.GetProperty("state")) == revision,
                  "Unchanged Switchyard invalidated the MCP client");
        }
        async Task Change(string name, Dictionary<string,object?>? values = null)
        {
            values ??= [];
            values.Add("revision",revision);
            revision = Stamp(await Call(name,values));
        }
        async Task<JsonElement> Objects()
        {
            // Use the ordinary page size. Never combine object poses
            // from different ticks, even when the totals still agree.
            List<JsonElement> objects = [];
            HashSet<string> ids = [];
            int? total = null;
            do
            {
                var page = await Call("scene_list",new() { ["offset"]=objects.Count, ["limit"]=32 });
                var state = page.GetProperty("state");
                int count = state.GetProperty("objectCount").GetInt32();
                total ??= count;
                var rows = page.GetProperty("objects");
                Check(Stamp(state)==revision && count==total && count>0 &&
                      rows.GetArrayLength()==Math.Min(32,count-objects.Count), "Wrong dispatch scene snapshot");
                foreach (var row in rows.EnumerateArray())
                {
                    Check(ids.Add(row.GetProperty("id").GetString()!), "Duplicate object in dispatch scene");
                    objects.Add(row);
                }
            }
            while (objects.Count < total);
            return JsonSerializer.SerializeToElement(objects);
        }
        var edit = await Objects();
        var controller = edit.EnumerateArray().Single(o=>o.GetProperty("name").GetString()=="Dispatch console");
        string id = controller.GetProperty("id").GetString()!;
        string type = controller.GetProperty("scripts").EnumerateArray().Single().GetString()!;
        var description = await Call("scene_script_fields",new() { ["id"]=id,["script"]=type });
        Check(description.GetProperty("schema").GetArrayLength()==2 &&
              description.GetProperty("observations").GetArrayLength()==11, "Incomplete dispatch schema");
        var actions = (await Call("play_actions")).GetProperty("buttons");
        Check(actions[0].GetProperty("name").GetString()=="Dispatch" && actions[1].GetProperty("name").GetString()=="Reset",
              "Lost dispatch controls");

        async Task<Dictionary<string,JsonElement>> Watch()
        {
            var state = await Call("play_observe",new() { ["revision"]=revision,["id"]=id,["script"]=type });
            Check(Stamp(state.GetProperty("state"))==revision,"Observation advanced the clock");
            return state.GetProperty("fields").EnumerateArray()
                .ToDictionary(f=>f.GetProperty("name").GetString()!, f=>f.GetProperty("value"));
        }
        async Task<string> Preview(string file, bool repeated=false)
        {
            if (!preview) return "";
            var result = await Send("scene_preview",new() { ["revision"]=revision });
            string message=result.Content.OfType<TextContentBlock>().Single().Text;
            Check(result.IsError!=true && Stamp(JsonSerializer.Deserialize<JsonElement>(message))==revision,
                  "Preview failed. " + message);
            Check(result.Meta?["cosmic/previewCacheHit"]?.GetValue<bool>()==repeated,
                  $"Unexpected preview cache state for {file}, expected hit={repeated}");
            byte[] png=result.Content.OfType<ImageContentBlock>().Single().DecodedData.ToArray();
            await File.WriteAllBytesAsync(Path.Combine(output,file+".png"),png,token);
            return Convert.ToHexString(SHA256.HashData(png));
        }
        static int Value(Dictionary<string,JsonElement> info, string key) => info[key].GetProperty("integer").GetInt32();
        static string Phase(Dictionary<string,JsonElement> info) => info["Phase"].GetProperty("text").GetString()!;
        async Task Run(string label, bool images)
        {
            await Change("play_begin");
            var watch=await Watch();
            Check(Phase(watch)=="Waiting" && Value(watch,"Score")==0 && Value(watch,"Active")==1, "Stale game at tick zero");
            int period=Value(watch,"TicksPerCart");
            int locks=0;
            while (Value(watch,"Next")!=0)
            {
                int ticks=Value(watch,"TicksToSwitch");
                Check(ticks>0 && ticks<=2*period && locks<12,"Invalid countdown");
                float y=2-Value(watch,"Next");
                Dictionary<string,object?> step=new() { ["vertical"]=y,["ticks"]=ticks };
                if (locks==0) step.Add("taps",new[] {"Dispatch"});
                string before=revision;
                await Change("play_step",step);
                if (locks++==0)
                    Check((await Send("play_observe",new() { ["id"]=id,["script"]=type,["revision"]=before })).IsError==true,
                          "Observed a stale switch state");
                watch=await Watch();
                Check(Value(watch,"Gate")==2-y && Value(watch,"Elapsed")==(locks+1)*period &&
                      Value(watch,"Score")==Math.Max(0,locks-2),"MCP reached the wrong switch");
                if (images && locks==6) await Preview("Midway");
            }
            Check(locks==12,"Unrouted carts");
            await Change("play_step",new() { ["ticks"]=2*period,["vertical"]=2-Value(watch,"Gate") });
            var done=await Watch();
            Check(Phase(done)=="Complete" && Value(done,"Score")==12 && Value(done,"Delivered")==12 &&
                  Value(done,"Active")==0 && Value(done,"CorrectMask")==4095, "Automated route missed a cart");
            Console.WriteLine($"MCP {label} manifest={Value(done,"Manifest")} reached 12/12 after {Value(done,"Elapsed")} ticks using live observations");
        }

        var idle=await Preview("Board");
        Check(await Preview("Cached",true)==idle,"Cached image changed");
        await Run("standard",true);
        Check(MeridianChecks.Digest(await Objects())==expected,"MCP solved a different world");
        string complete=await Preview("Complete");
        Check(!preview || complete!=idle,"Scoreboard did not change");
        await Change("play_step",new() { ["taps"]=new[] { "Reset" } });
        var reset=await Objects();
        Check(Phase(await Watch())=="Waiting" && reset.GetArrayLength()==edit.GetArrayLength(), "Reset left carts running");
        for (int i=0; i<edit.GetArrayLength(); ++i)
        {
            Check(edit[i].GetProperty("id").GetString()==reset[i].GetProperty("id").GetString(),
                  "Reset changed scene identity");
            var before=edit[i].GetProperty("world");
            var after=reset[i].GetProperty("world");
            for (int j=0; j<16; ++j)
                if (BitConverter.SingleToUInt32Bits(before[j].GetSingle())!=BitConverter.SingleToUInt32Bits(after[j].GetSingle()))
                    throw new Exception($"Reset moved {edit[i].GetProperty("name")} [{j}] from {before[j]} to {after[j]}");
        }
        // Leave the lever in the middle for a full round. Only the
        // diamonds (deliveries 3, 6, 9 and 11) should earn a point.
        await Change("play_step",new() { ["taps"]=new[] { "Dispatch" }, ["ticks"]=1200 });
        await Change("play_step",new() { ["ticks"]=960 });
        var mixed=await Watch();
        Check(Phase(mixed)=="Complete" && Value(mixed,"Delivered")==12 &&
              Value(mixed,"Score")==4 && Value(mixed,"CorrectMask")==0x524 &&
              Value(mixed,"Active")==0 && Value(mixed,"Elapsed")==2160, "Incorrect neutral route ledger");
        string neutral=await Preview("Neutral");
        Check(!preview || (neutral!=idle && neutral!=complete), "Neutral route reused the wrong display");
        Console.WriteLine("MCP neutral route reached 4/12 with exactly deliveries 3, 6, 9 and 11 accepted");
        await Change("play_end");
        // Midway, Complete and Neutral have evicted Board from the
        // three-entry cache. Rendering the authored pose must reproduce it.
        Check(await Preview("Restored")==idle, "Ending play did not restore the authored image");

        // A second manifest at the fastest permitted rate. The same
        // client should route it without reading the recording.
        await Change("scene_set_script_fields",new() { ["id"]=id, ["script"]=type,
            ["values"]=new[] { new { field=1,integer=60 },new { field=2,integer=4 } } });
        await Run("express",false);
        await Change("play_end");
        await Change("scene_undo");
        await Change("play_begin");
        foreach (int ticks in new[] {1200,960})
        {
            var progress=await Call("play_replay",new() { ["revision"]=revision,["ticks"]=ticks });
            revision=Stamp(progress.GetProperty("state"));
            if (ticks==960)
                Check(progress.GetProperty("matched").GetBoolean() && progress.GetProperty("world").GetString()==expected,
                      "MCP replay diverged from direct input");
        }
        // Complete is now the oldest entry. The identical frozen scene
        // must reuse its pixels and report this replay's new revision.
        Check(Value(await Watch(),"Score")==12 && await Preview("Replay",true)==complete,
              "Recorded dispatch result differs");
        await Change("play_end");
        Check(MeridianChecks.Digest(await Objects())==MeridianChecks.Digest(edit),"Game changed the authored scene");
        if (diagnostics)
        {
            string? cursor = null;
            List<JsonElement> logs = [];
            do
            {
                var argsPage = new Dictionary<string,object?> { ["limit"]=13 };
                if (cursor != null) argsPage.Add("cursor",cursor);
                var page = await Call("play_logs",argsPage);
                Check(Stamp(page.GetProperty("state")) == revision && page.GetProperty("missed").GetString() == "0",
                      "Diagnostic read changed the game or lost deliveries");
                logs.AddRange(page.GetProperty("records").EnumerateArray());
                if (!page.GetProperty("more").GetBoolean()) break;
                cursor = page.GetProperty("next").GetString();
            } while (logs.Count <= 56);
            Check(logs.Count == 56 && logs.Select(line=>line.GetProperty("generation").GetString()).Distinct().Count() == 3 &&
                  logs.All(line=>line.GetProperty("objectId").GetString()==id && line.GetProperty("script").GetString()==type &&
                           !line.GetProperty("failed").GetBoolean() && !line.GetProperty("truncated").GetBoolean()) &&
                  logs.Count(line=>line.GetProperty("level").GetString()=="Warning") == 8,
                  "Dispatch history lost warning levels, object, component or generation");
            string Message(int i) => logs[i].GetProperty("message").GetString()!;
            Check(Message(0) == "Yard ready period=144 manifest=0" && Message(1) == "Dispatch started" &&
                  Message(14) == "Yard reset" && Message(28) == "Yard ready period=60 manifest=4",
                  "Reset or manifest history");
            foreach (int i in new[] {13,27,41,55})
                Check(Message(i) == (i == 27 ? "Delivery 12 matched=false score=4" : "Delivery 12 matched=true score=12") &&
                      logs[i].GetProperty("tick").GetString() == (i == 27 ? "4321" : i == 41 ? "900" : "2160"),
                      "Final delivery or diagnostics tick");
            Console.WriteLine("Recovered 56 messages over four schedules, three plays and eight missed shipments");
        }
        Console.WriteLine($"Switchyard MCP passed {toolsAvailable.Count} tools, reset, undo and replay world={expected}");
    }
}
