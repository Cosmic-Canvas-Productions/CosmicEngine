using ModelContextProtocol.Client;
using ModelContextProtocol.Protocol;
using System.Diagnostics;
using System.Numerics;
using System.Text.Json;
using static Checks.Program;

namespace Checks;

internal static partial class SwitchyardChecks
{
    internal static async Task AgentSoak(string folder, string script, string tools, int cycles, string output)
    {
        if (cycles is < 1 or > 100_000) throw new ArgumentOutOfRangeException(nameof(cycles));
        var start = new ProcessStartInfo("dotnet")
        {
            WorkingDirectory = Path.GetFullPath(folder), UseShellExecute = false, CreateNoWindow = true,
            RedirectStandardInput = true, RedirectStandardOutput = true,
            ArgumentList =
            {
                Path.GetFullPath(tools), "--stdio", "--scene", "Game.scene.json",
                "--library", "Game.library.json", "--scripts", Path.GetFullPath(script)
            }
        };
        using var rows = new StreamWriter(new FileStream(output,FileMode.CreateNew,FileAccess.Write));
        await McpSoak.WithServer(start, TimeSpan.FromMinutes(5 + cycles / 150.0),
            (client,server,token) => DispatchRounds(client,server,cycles,rows,token));
    }

    private static async Task DispatchRounds(McpClient client, Process server, int cycles,
                                              StreamWriter rows, CancellationToken token)
    {
        long calls = 0;
        Task<CallToolResult> Send(string name, Dictionary<string,object?> args)
        {
            ++calls;
            return client.CallToolAsync(name,args,cancellationToken:token).AsTask();
        }
        static JsonElement Read(CallToolResult result)
        {
            if (result.IsError == true || result.StructuredContent == null)
                throw new Exception(string.Join(" ",result.Content.OfType<TextContentBlock>().Select(t=>t.Text)));
            return result.StructuredContent.Value;
        }
        static string Stamp(JsonElement state) => state.GetProperty("revision").GetString()!;
        string revision = Stamp(Read(await Send("scene_status",[])));
        void Accept(JsonElement state, bool playing, int tick)
        {
            string stamp = Stamp(state);
            Check(revision!=stamp && state.GetProperty("playing").GetBoolean()==playing &&
                  state.GetProperty("tick").GetString()==tick.ToString(System.Globalization.CultureInfo.InvariantCulture),
                  "The server published an invalid play revision");
            revision = stamp;
        }
        static Dictionary<string,object?> Controller() => new() { ["id"]="1", ["script"]="5101" };
        Dictionary<string,object?> Reading()
        {
            var args = Controller();
            args.Add("revision",revision);
            return args;
        }
        async Task Change(string name, bool playing, int tick, Dictionary<string,object?>? args=null)
        {
            args ??= [];
            args.Add("revision",revision);
            Accept(Read(await Send(name,args)),playing,tick);
        }
        rows.WriteLine("Round,Period,Pattern,Miss,Score,CorrectMask,Ticks,Calls,ReadBeforeStep,FirstStepMs,RoundMs,PrivateBytes,WorkingSetBytes,Handles");
        long total = 0;
        int reads = 0;
        for (int i=0; i<cycles; ++i)
        {
            long start = Stopwatch.GetTimestamp();
            // The interval and pattern cycles are coprime. A complete
            // 1,446-round pass exercises every supported configuration.
            // Reverse both the planted mistake and the request order
            // on the next pass through the same configuration.
            int period=60+(i*137)%241, pattern=i%6;
            bool perfect = i%2 == i/1446%2;
            int miss = perfect ? -1 : i/2%12;
            int ScoreMask(int arrivals) => ((1<<arrivals)-1) & ~(miss<0 ? 0 : 1<<miss);
            int CheckReading(JsonElement reading, int elapsed)
            {
                Check(Stamp(reading.GetProperty("state"))==revision,"An observation crossed a revision");
                var fields = reading.GetProperty("fields");
                int Number(int slot) => fields[slot].GetProperty("value").GetProperty("integer").GetInt32();
                int expected = Math.Max(0,elapsed/period-3);
                int locks = Math.Max(0,elapsed/period-1);
                int next = locks>=12 ? 0 : Target(pattern,locks);
                int wait = next==0 ? 0 : (locks+2)*period-elapsed;
                var phase = fields[0].GetProperty("value").GetProperty("text").GetString();
                Check(phase==(elapsed==0 ? "Waiting" : expected==12 ? "Complete" : "Running") &&
                      Number(1)==BitOperations.PopCount((uint)ScoreMask(expected)) && Number(2)==expected &&
                      Number(4)==next && Number(5)==wait && Number(7)==ScoreMask(expected) && Number(8)==elapsed &&
                      Number(9)==period && Number(10)==pattern, $"Incorrect dispatch at round {i+1}, tick {elapsed}");
                return Number(4);
            }
            var edits = Controller();
            edits.Add("values",new[] { new { field=1,integer=period },new { field=2,integer=pattern } });
            await Change("scene_set_script_fields",false,0,edits);
            await Change("play_begin",true,0);
            int elapsed = 0;
            bool before = false;
            double firstMs = 0;
            for (int shipment=0;shipment<12;++shipment)
            {
                int target = CheckReading(Read(await Send("play_observe",Reading())),elapsed);
                int route = shipment == miss ? target%3+1 : target;
                int ticks = shipment==0 ? 2*period : period;
                Dictionary<string,object?> step = new() { ["ticks"]=ticks, ["vertical"]=2-route };
                elapsed += ticks;
                if (shipment>0)
                {
                    await Change("play_step",true,elapsed,step);
                    continue;
                }

                // Race two equivalent commands, plus a read of their
                // common predecessor. Vary launch order across rounds.
                step.Add("taps",new[] { "Dispatch" });
                step.Add("revision",revision);
                var old = Reading();
                long first = Stopwatch.GetTimestamp();
                var read = perfect ? Send("play_observe",old) : null;
                var a = Send("play_step",step);
                var b = Send("play_step",step);
                read ??= Send("play_observe",old);
                await Task.WhenAll(a,b,read);
                firstMs = Stopwatch.GetElapsedTime(first).TotalMilliseconds;
                Check((a.Result.IsError==true)!=(b.Result.IsError==true),"Expected exactly one accepted dispatch");
                if (read.Result.IsError!=true)
                {
                    CheckReading(Read(read.Result),0);
                    ++reads;
                    before=true;
                }
                Accept(Read(a.Result.IsError==true ? b.Result : a.Result),true,elapsed);
                Check((await Send("play_observe",old)).IsError==true,"An expired read returned data");
            }
            CheckReading(Read(await Send("play_observe",Reading())),elapsed);
            elapsed += 2*period;
            await Change("play_step",true,elapsed,new() { ["ticks"]=2*period });
            var last = Reading();
            var done = Read(await Send("play_observe",last));
            CheckReading(done,elapsed);
            int score = done.GetProperty("fields")[1].GetProperty("value").GetProperty("integer").GetInt32();
            int mask = done.GetProperty("fields")[7].GetProperty("value").GetProperty("integer").GetInt32();
            await Change("play_end",false,0);
            Check((await Send("play_observe",last)).IsError==true,"A stopped service still published values");
            await Change("scene_undo",false,0);
            var restored = Read(await Send("scene_script_fields",Controller()));
            Check(Stamp(restored.GetProperty("state"))==revision && restored.GetProperty("values").GetArrayLength()==0,
                  "A dispatch override survived undo");
            total += elapsed;
            double ms = Stopwatch.GetElapsedTime(start).TotalMilliseconds;
            server.Refresh();
            rows.WriteLine(FormattableString.Invariant(
                $"{i+1},{period},{pattern},{miss},{score},{mask},{elapsed},{calls},{(before?1:0)},{firstMs:F3},{ms:F3},{server.PrivateMemorySize64},{server.WorkingSet64},{server.HandleCount}"));
            if ((i+1)%128==0) rows.Flush();
        }
        Console.WriteLine($"Switchyard stdio server passed {cycles} rounds, {total} ticks, {calls} calls, {cycles} conflicts, {reads} early reads and {cycles-reads} rejected competing reads");
    }
}
