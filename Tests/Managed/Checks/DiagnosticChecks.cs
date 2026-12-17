using Cosmic;
using ModelContextProtocol.Client;
using ModelContextProtocol.Protocol;
using System.Diagnostics;
using System.Globalization;
using System.Numerics;
using System.Runtime.InteropServices;
using System.Text;
using System.Text.Json;
using static Checks.Program;

namespace Checks;

// An earlier probe logged a short string during startup, hiding a
// one-time allocation in the first short message on the simulation thread.
[Script(2207)]
public sealed class DelayedLog : Behaviour
{
    private readonly string text = "A\0" + new string('B',508) + "\0C";
    public override void FixedUpdate(ScriptContext item)
    {
        if (item.Time.Tick > 359)
            item.Log(text.AsSpan(0,(int)item.Time.Tick-359),LogLevel.Warning);
    }
}

[Script(2201)]
public sealed class LogProbe : Behaviour, IPlayReady
{
    public override void OnStart(ScriptContext item) => item.Log("start Ω");
    public void OnReady(ScriptContext item) => item.Log("ready",LogLevel.Warning);
    public override void FixedUpdate(ScriptContext item)
    {
        item.Log($"tick={item.Time.Tick:D6} id={item.ObjectId:x16} Ω");
    }
}

[Script(2202)]
public sealed class TextProbe : Behaviour
{
    internal static Project? Owner;
    public override void OnStart(ScriptContext item)
    {
        string prefix = new('a',510);
        item.Log(prefix+"🌍");
        item.Log(prefix+"Ω");
        item.Log("\ud800\0\r\n");
        item.Log($"{prefix}b🌍 never");
        item.Log($"gain={1.25f:F2} {true}", LogLevel.Error);
        item.Log(string.Empty);
        item.Log($"{prefix}{99999:d5}");
        item.Log($"{new string('Ω', 257)}");
        item.Log($"{new string('x', 1048576)}{Bad()}");
        try { item.Log("invalid",(LogLevel)3); throw new Exception("Invalid log level accepted"); }
        catch (ArgumentOutOfRangeException) { }
        try { Owner!.ReadProfile(0,[]); throw new Exception("Read profile recursively in a callback"); }
        catch (InvalidOperationException) { }
        try { Owner!.SetProfile(default,0,ProfileMode.Phases); throw new Exception("Profiled recursively in a callback"); }
        catch (InvalidOperationException) { }
        try { Owner!.ReadDiagnostics(0,[]); throw new Exception("Read recursively in a callback"); }
        catch (InvalidOperationException) { }
    }

    private static int Bad() => throw new Exception("Evaluated arguments after truncation");
}

[Script(2203)]
public sealed class BadConstructor : Behaviour
{
    public BadConstructor() => throw new InvalidOperationException("cannot construct controller");
}

[Script(2204)]
public sealed class BadReady : Behaviour, IPlayReady
{
    public void OnReady(ScriptContext item) => throw new InvalidOperationException("track not ready");
}

[Script(2205)]
public sealed class BadShutdown : Behaviour
{
    public sealed class Cleanup : IDisposable
    {
        public void Dispose() => throw new InvalidOperationException("dispose failure");
    }

    public override void OnStart(ScriptContext item) => item.Shared<Cleanup>();
    public override void FixedUpdate(ScriptContext item)
    {
        item.Local.M41 += 3;
        if (item.Time.Tick == 3) throw new InvalidOperationException("drive stopped Ω");
    }
    public override void OnStop() => throw new InvalidOperationException("stop failure");
}

[Script(2206)]
public sealed class BadDescription : Behaviour
{
    public sealed class Error : Exception
    {
        public override string Message => throw new NotSupportedException();
    }

    public override void FixedUpdate(ScriptContext item) => throw new Error();
}

internal static class DiagnosticChecks
{
    private static void Throughput(string empty, string path)
    {
        Check(Marshal.SizeOf<DiagnosticEntry>() == 632 && Marshal.SizeOf<DiagnosticPage>() == 32, "Diagnostic ABI");
        using var game = new Project(empty, typeof(LogProbe).Assembly, true);
        game.CreateBatch(game.State.Revision, [new("Probe", Scripts:[2201])]);
        game.SaveNew(game.State.Revision,path);
        Span<DiagnosticEntry> data = stackalloc DiagnosticEntry[Project.MaxDiagnosticPage];
        Check(game.ReadDiagnostics(0,data) is { Count:0, Next:0, Latest:0, Missed:0, More:false }, "Initial log");
        try { game.ReadDiagnostics(0,new DiagnosticEntry[33]); throw new Exception("Oversized log read"); }
        catch (ArgumentOutOfRangeException) { }
        game.Play(game.State.Revision);
        var zero = game.State.Revision;
        Check(game.ReadDiagnostics(0,data) is { Count:2, Next:2, Latest:2, Missed:0, More:false } &&
              data[0] is { Phase:LogPhase.Start, Level:LogLevel.Info, Message:"start Ω", Tick:0 } &&
              data[1] is { Phase:LogPhase.Ready, Level:LogLevel.Warning, Message:"ready", Tick:0 } &&
              game.State.Revision == zero, "Startup log or side effects");
        var first = data[0];
        game.Advance(zero,1);
        long cold = game.ScriptAllocatedBytes;
        game.Advance(game.State.Revision,65535);
        long bytes = game.ScriptAllocatedBytes;
        const ulong latest = 65538;
        var state = game.State;
        Check(game.ReadDiagnostics(0,[]) is { Count:0, Next:0, Latest:latest, Missed:latest-256, More:true },
              "A capacity query consumed records or counted unread ones as overwritten");
        ulong after = 0, timestamp = first.Nanoseconds;
        Span<byte> copy = stackalloc byte[512];
        for (int p = 0; p < 8; ++p)
        {
            var page = game.ReadDiagnostics(after,data);
            Check(page.Count == data.Length && page.Latest == latest && page.Missed == (p == 0 ? latest-256 : 0) &&
                  page.Next == latest-256+(ulong)(p+1)*32 && page.More == (p != 7), "Bad page boundary");
            ulong sequence = page.Next-32;
            foreach (ref readonly var v in data)
            {
                string expected = $"tick={v.Tick:D6} id=0000000000000001 Ω";
                var size = v.CopyMessage(copy);
                Check(v.Sequence == v.Tick+2 && v.Sequence == ++sequence &&
                      v.Generation == first.Generation && v.Generation > 0 && v.Nanoseconds >= timestamp &&
                      v is { Phase:LogPhase.FixedUpdate, Category:"script", Level:LogLevel.Info, Failed:false,
                             Truncated:false, Script:2201, ObjectId:1 } &&
                      v.Message == expected && Encoding.UTF8.GetString(copy[..size]) == expected,
                      "Lost log order, provenance or message");
                timestamp = v.Nanoseconds;
            }
            after = page.Next;
        }
        Check(first.Message == "start Ω" && game.ReadDiagnostics(after,data) is { Count:0, More:false, Missed:0 },
              "Record retained a live view into reused memory");
        long start = GC.GetAllocatedBytesForCurrentThread();
        ulong check = 0;
        for (int i = 0; i < 65536; ++i)
        {
            var page = game.ReadDiagnostics(latest-1,data[..1]);
            check += page.Next + (uint)data[0].CopyMessage(copy);
        }
        long reads = GC.GetAllocatedBytesForCurrentThread()-start;
        Console.WriteLine($"Diagnostics over 65536 updates allocated {cold} callback bytes on first tick, {bytes-cold} later and {reads} on 65536 page reads");
        Check(bytes == 0 && reads == 0 && game.State == state && check > latest*65536,
              "Logging or its reader allocated memory or mutated play");
        game.Stop(state.Revision);
        Check(game.ReadDiagnostics(latest-1,data) is { Count:1, Next:latest }, "Stop cleared the log");
        game.Play(game.State.Revision);
        Check(game.ReadDiagnostics(latest,data) is { Count:2, Missed:0, Next:latest+2 } &&
              data[0].Generation != first.Generation && data[0].Tick == 0, "Restart did not separate generations");
        for (int i=0; i<128; ++i)
        {
            var cursor = latest+2+(ulong)i;
            var racing = Task.Run(() =>
            {
                Span<DiagnosticEntry> entries = stackalloc DiagnosticEntry[1];
                var page = game.ReadDiagnostics(cursor,entries);
                if (page.Count > 0) Check(entries[0].Sequence == cursor+1 && entries[0].Tick == cursor-latest-1, "Torn read");
                return page;
            });
            game.Advance(game.State.Revision,1);
            var outcome = racing.Result;
            Check(outcome.Count <= 1 && outcome.Next == cursor+outcome.Count && outcome.Latest == outcome.Next,
                  "Mixed two tick boundaries in a page");
        }
        game.Stop(game.State.Revision);
    }

    private static void Text(string empty)
    {
        using var game = new Project(empty, typeof(TextProbe).Assembly);
        game.CreateBatch(game.State.Revision,[new("Unicode", Scripts:[2202])]);
        var old = CultureInfo.CurrentCulture;
        try
        {
            TextProbe.Owner = game;
            var alternate = (CultureInfo)CultureInfo.InvariantCulture.Clone();
            alternate.NumberFormat.NumberDecimalSeparator = ",";
            CultureInfo.CurrentCulture = alternate;
            game.Play(game.State.Revision);
        }
        finally { TextProbe.Owner = null; CultureInfo.CurrentCulture = old; }
        var records = new DiagnosticEntry[12];
        Check(game.ReadDiagnostics(0,records) is { Count:9, Latest:9 }, "Invalid calls reached the log");
        string prefix = new('a',510);
        (string Text, bool Truncated)[] expected = [
            (prefix,true),(prefix+"Ω",false),("\ufffd?\r\n",false),(prefix+"b",true),("gain=1.25 true",false),
            ("",false),(prefix,true),(new string('Ω',256),true),(new string('x',512),true)
        ];
        for (int i=0; i<expected.Length; ++i)
            Check(records[i].Message == expected[i].Text && records[i].Truncated == expected[i].Truncated &&
                  records[i].Level == (i == 4 ? LogLevel.Error : LogLevel.Info) && !records[i].Failed,
                  $"UTF-8 cut, formatting or severity at message {i}");
        game.Stop(game.State.Revision);
    }

    private static void Failure(string empty, string path)
    {
        using var game = new Project(empty, typeof(LogProbe).Assembly);
        game.CreateBatch(game.State.Revision,[new("Parent"),new("Driver",Scripts:[2205])]);
        game.SaveNew(game.State.Revision,path);
        var entries = new DiagnosticEntry[6];
        ulong cursor = 0, generation = 0;
        void Expect(ulong script, LogPhase stage, string text, uint tick = 0, int count = 1)
        {
            game.SetScripts(game.State.Revision,2,[script]);
            try
            {
                game.Play(game.State.Revision);
                if (tick != 0) game.Advance(game.State.Revision,tick);
                game.Stop(game.State.Revision);
                throw new Exception("Expected play failure");
            }
            catch (InvalidOperationException failure)
            {
                Check(failure.Message.Contains(text, StringComparison.OrdinalIgnoreCase) &&
                      (script != 2206 || failure.InnerException is BadDescription.Error), "Wrong error " + failure.Message);
            }
            var restored = game.State;
            var page = game.ReadDiagnostics(cursor,entries);
            Check(!restored.Playing && game.Find(2).Local == Matrix4x4.Identity && game.State == restored &&
                  page.Count == count && !page.More && page.Missed == 0 && entries[0].Generation != generation,
                  $"Script {script} lost the failure record or rollback, got {page.Count} entries");
            generation = entries[0].Generation;
            for (int i=0; i<page.Count; ++i)
            {
                ref readonly var v = ref entries[i];
                LogPhase phase = i == 0 ? stage : i == 1 ? LogPhase.Stop : LogPhase.Dispose;
                Check(v.Sequence == ++cursor && v.Phase == phase && v.Level == LogLevel.Error &&
                      v.Failed && v.Tick == tick && v.Generation == generation && v.Category == "script" &&
                      v.ObjectId == (phase == LogPhase.Dispose ? 0ul : 2ul) &&
                      v.Script == (phase is LogPhase.Dispose or LogPhase.Commit ? 0ul : script) &&
                      v.Message.Contains(i == 0 ? text : i == 2 ? "dispose failure" :
                                         script == 2205 ? "stop failure" : "secondary shutdown",StringComparison.OrdinalIgnoreCase),
                      $"Wrong log detail for {script}, {v.Phase} {v.ObjectId} {v.Script} {v.Tick} {v.Message}");
            }
        }
        Expect(2205,LogPhase.FixedUpdate,"drive stopped Ω",3,3);
        Expect(999999,LogPhase.Bind,"No trusted component");
        Expect(2203,LogPhase.Bind,"cannot construct");
        Expect(2002,LogPhase.Start,"startup exception");
        Expect(2204,LogPhase.Ready,"track not ready");
        Expect(2003,LogPhase.FixedUpdate,"tick exception",1,2);
        Expect(2004,LogPhase.Commit,"Nonfinite",1,2);
        Expect(2005,LogPhase.Stop,"shutdown exception");
        Expect(2206,LogPhase.FixedUpdate,"without a readable message",1);
        game.SetScripts(game.State.Revision,2,[2201]);
        game.Play(game.State.Revision);
        game.Advance(game.State.Revision,1);
        game.Stop(game.State.Revision);
        Check(game.ReadDiagnostics(cursor,entries).Count == 3 && !entries[0].Failed &&
              entries[0].Generation != generation && entries[2].Tick == 1, "Next play inherited a failed generation");
        Console.WriteLine("C# logs retained bind, start, ready, tick, commit, stop and disposal failures after rollback and restart");
    }

    private static void Burst(string empty)
    {
        using var game = new Project(empty, typeof(BadShutdown).Assembly);
        game.CreateBatch(game.State.Revision,Enumerable.Range(1,512)
            .Select(i => new NewObject($"Cargo {i}",Scripts:[2205])).ToArray());
        game.Play(game.State.Revision);
        try { game.Advance(game.State.Revision,3); throw new Exception("Batch unexpectedly finished"); }
        catch (InvalidOperationException failure) when (failure.Message.Contains("drive stopped Ω")) { }
        Check(!game.State.Playing, "Cleanup burst left the project running");
        Span<DiagnosticEntry> data = stackalloc DiagnosticEntry[32];
        var first = game.ReadDiagnostics(0,data);
        Check(first is { Count:32, Next:32, Latest:35, More:true, Missed:0 } &&
              data[0] is { Phase:LogPhase.FixedUpdate, ObjectId:1, Script:2205, Tick:3, Message:"drive stopped Ω" },
              "A cleanup burst overwrote the primary failure");
        for (int i=1; i<32; ++i)
            Check(data[i].Phase == LogPhase.Stop && data[i].ObjectId == (ulong)(513-i), "Cleanup order");
        Check(game.ReadDiagnostics(first.Next,data) is { Count:3, Next:35, Latest:35, Missed:0, More:false } &&
              data[0] is { Phase:LogPhase.Stop, ObjectId:481, Script:2205 } &&
              data[1] is { ObjectId:0, Script:0, Phase:LogPhase.Stop, Failed:true, Message:"480 additional cleanup failures" } &&
              data[2] is { ObjectId:0, Script:0, Phase:LogPhase.Dispose, Message:"dispose failure" },
              "Incomplete cleanup failure summary");
        Console.WriteLine("All 512 failing stops counted and primary tick failure retained ahead of teardown diagnostics");
    }

    private static async Task Cli(string host, string path, string bad, CancellationToken token)
    {
        const string prefix = "Cosmic diagnostics ";
        string[] scripts = ["--scripts",typeof(LogProbe).Assembly.Location];
        async Task<string> Run(string scene, bool ok, params string[] arguments)
        {
            var info = new ProcessStartInfo("dotnet")
            {
                UseShellExecute = false, CreateNoWindow = true,
                RedirectStandardOutput = true, RedirectStandardError = true
            };
            foreach (var value in new[] {host,"--scene",scene}.Concat(arguments)) info.ArgumentList.Add(value);
            using var child = Process.Start(info)!;
            var output = child.StandardOutput.ReadToEndAsync();
            var log = child.StandardError.ReadToEndAsync();
            try { await child.WaitForExitAsync(token); }
            finally
            {
                if (!child.HasExited) { child.Kill(); await child.WaitForExitAsync(); }
            }
            string json = await output, text = await log;
            Check((child.ExitCode == 0) == ok && (ok || json.Length == 0), "Unexpected CLI result " + text);
            if (ok) Check(JsonSerializer.Deserialize<JsonElement>(json).ValueKind == JsonValueKind.Object,
                          "Damaged scene output");
            return text;
        }
        static JsonElement[] Pages(string text) => text.Split('\n')
            .Where(s => s.StartsWith(prefix,StringComparison.Ordinal))
            .Select(s => JsonSerializer.Deserialize<JsonElement>(s.AsSpan(prefix.Length))).ToArray();
        string quiet = await Run(path,true,[.. scripts,"--ticks","3"]);
        Check(!quiet.Contains(prefix), "Opted into logging without a flag");
        string full = await Run(path,true,[.. scripts,"--ticks","300","--diagnostics"]);
        var pages = Pages(full);
        Check(pages.Length == 8 && pages[0].GetProperty("missed").GetString() == "46" &&
              pages.All(p => p.GetProperty("records").GetArrayLength() == 32 && !p.GetProperty("state").GetProperty("playing").GetBoolean()) &&
              pages[7].GetProperty("records")[31].GetProperty("tick").GetString() == "300" &&
              !pages[7].GetProperty("more").GetBoolean(), "Error stream did not contain every retained record");
        var faults = Pages(await Run(bad,false,[.. scripts,"--ticks","10","--diagnostics"]));
        Check(faults.Length == 1 && faults[0].GetProperty("records").GetArrayLength() == 3, "Missing CLI failure details");
        var stop = Pages(await Run(bad,false,[.. scripts,"--ticks","2","--diagnostics"]));
        Check(stop.Length == 1 && stop[0].GetProperty("records").GetArrayLength() == 2, "Missing CLI stop details");
        await Run(bad,false,[.. scripts,"--ticks","2"]);
        await Run(path,false,"--diagnostics","--ticks","1");
        await Run(path,false,[.. scripts,"--diagnostics","--inspect"]);
        await Run(path,false,[.. scripts,"--diagnostics"]);
        await Run(path,false,[.. scripts,"--diagnostics","--diagnostics","--ticks","1"]);
        const string label = "Cosmic profile ";
        static JsonElement Profile(string text) => JsonSerializer.Deserialize<JsonElement>(
            text.Split('\n').Single(s=>s.StartsWith(label,StringComparison.Ordinal)).AsSpan(label.Length));
        var profileFile=Path.ChangeExtension(path,"timing-"+Guid.NewGuid().ToString("N")+".csv");
        var failedFile=Path.ChangeExtension(bad,"timing-"+Guid.NewGuid().ToString("N")+".csv");
        var trace = await Run(path,true,[.. scripts,"--ticks","300","--diagnostics","--profile","scripts",
            "--profile-csv",profileFile]);
        var report = Profile(trace);
        Check(!quiet.Contains(label) && !full.Contains(label) && Pages(trace).Length==8 &&
              report.GetProperty("count").GetInt32()==300 && report.GetProperty("failed").GetInt32()==0 &&
              report.GetProperty("worst").GetProperty("managed").GetProperty("slowest")
                    .GetProperty("script").GetString()=="2201","CLI profiling mixed output or omitted the slow callback");
        var original=File.ReadAllBytes(profileFile);
        var loaded=TickCapture.Load(profileFile);
        Check(loaded.Statistics.Count==300 && loaded.Statistics.P99Ns==report.GetProperty("p99Ns").GetUInt64() &&
              loaded.Samples[299].Tick==300,"Timing file does not describe the measured scene");
        await Run(path,false,[.. scripts,"--ticks","1","--profile","phases","--profile-csv",profileFile]);
        Check(File.ReadAllBytes(profileFile).SequenceEqual(original),"A second command overwrote a profile");
        await Run(path,false,[.. scripts,"--ticks","1","--profile-csv",failedFile]);
        var failed = Profile(await Run(bad,false,[.. scripts,"--ticks","10","--profile","phases",
            "--profile-csv",failedFile]));
        var aborted=TickCapture.Load(failedFile);
        Check(aborted.Statistics.Count==3 && aborted.Samples[2].FailedStage==TickStage.Dispatch,
              "CLI lost a failed tick from the CSV");
        Check(failed.GetProperty("count").GetInt32()==3 && failed.GetProperty("failed").GetInt32()==1,
              "CLI lost a failed tick");
        await Run(path,false,[.. scripts,"--profile","off","--ticks","1"]);
        await Run(path,false,[.. scripts,"--profile","scripts","--profile","phases","--ticks","1"]);
        await Run(path,false,[.. scripts,"--profile","phases","--stdio"]);
        Console.WriteLine("CLI isolated diagnostic pages on stderr and withheld scene output after update or stop failures");
    }

    private static async Task Agent(string host, string path, string bad, CancellationToken token)
    {
        static string Read(JsonElement data, string key) => data.GetProperty(key).GetString()!;
        static string Stamp(JsonElement state) => Read(state,"revision");
        string? foreignTrace=null;
        async Task<string> Open(string source, string? stale)
        {
            await using var client = await McpClient.CreateAsync(new StdioClientTransport(new()
            {
                Name = "Diagnostic probe", Command = "dotnet",
                Arguments = [host,"--scene",source,"--scripts",typeof(LogProbe).Assembly.Location,"--diagnostics","--stdio"],
                StandardErrorLines = Console.Error.WriteLine
            }),cancellationToken:token);
            var inventory = await client.ListToolsAsync(cancellationToken:token);
            McpChecks.Inventory(inventory.Select(t => t.Name),scripts:true,observations:true,diagnostics:true,ui:true);
            async Task<JsonElement> Call(string name, Dictionary<string,object?>? data = null, bool ok = true)
            {
                var response = await client.CallToolAsync(name,data,cancellationToken:token);
                Check((response.IsError != true) == ok && (!ok || response.StructuredContent != null),
                      name+" failed expectations "+string.Join(" ",response.Content.OfType<TextContentBlock>().Select(t => t.Text)));
                return ok ? response.StructuredContent!.Value : default;
            }
            Task<JsonElement> Logs(string cursor, int limit, bool ok = true) =>
                Call("play_logs",new() { ["cursor"]=cursor,["limit"]=limit },ok);
            var initial = await Call("play_logs");
            var cursor = Read(initial,"next");
            var edit = Stamp(initial.GetProperty("state"));
            Check(initial.GetProperty("records").GetArrayLength() == 0 && !initial.GetProperty("more").GetBoolean() &&
                  Read(initial,"latest") == "0" && Read(initial,"missed") == "0" && cursor.EndsWith(".log.0"),
                  "New host has an old log");
            foreach (string invalid in new[] { "",cursor+"0",cursor[..^1]+"1",cursor[..^1]+"+0",
                                               cursor[..^1]+"18446744073709551616",edit })
                await Logs(invalid,1,false);
            if (stale != null) await Logs(stale,16,false);
            await Logs(cursor,0,false);
            await Logs(cursor,33,false);
            const string trace="play_trace", setTrace="play_set_trace";
            var fresh=await Call(trace,new(){ ["limit"]=0 });
            var memory=fresh.GetProperty("memory");
            Check(memory.GetProperty("historyLimitBytes").GetUInt64()>0 &&
                  memory.GetProperty("scratch").GetProperty("limitBytes").GetUInt64()>0 &&
                  memory.GetProperty("traceBytes").GetUInt64()==0 &&
                  (!memory.TryGetProperty("gpu",out var device) || device.ValueKind==JsonValueKind.Null),
                  "Invalid memory baseline before trace capture");
            string start=Read(fresh,"next"), original=Read(fresh,"version");
            Check(!fresh.GetProperty("capture").GetProperty("enabled").GetBoolean() &&
                  Read(fresh,"tail")==start && Stamp(fresh.GetProperty("state"))==edit, "Trace started enabled");
            foreach (var invalid in new[]{ "", cursor, start+"0", start[..^1]+"1", original, foreignTrace ?? edit })
                await Call(trace,new(){ ["cursor"]=invalid },false);
            foreignTrace=start;
            foreach (var limit in new[]{ -1,65 }) await Call(trace,new(){ ["limit"]=limit },false);
            await Call(setTrace,new(){ ["version"]=start,["enabled"]=true },false);
            var contested=await Task.WhenAll(Enumerable.Range(0,2).Select(async _ => await client.CallToolAsync(setTrace,
                new Dictionary<string,object?> { ["version"]=original,["enabled"]=true },cancellationToken:token)));
            Check(contested.Count(r=>r.IsError==true)==1,"Stale concurrent trace change was accepted");
            var tracing=contested.Single(r=>r.IsError!=true).StructuredContent!.Value;
            Check(tracing.GetProperty("memory").GetProperty("traceBytes").GetUInt64()>0,
                  "Missing trace ring allocation");
            Check(Stamp(tracing.GetProperty("state"))==edit && tracing.GetProperty("capture").GetProperty("enabled").GetBoolean(),
                  "Arming trace changed play state");
            const string sample = "play_timings", configure = "play_set_profiling", summary = "play_timing_summary";
            var capture = (await Call(summary)).GetProperty("capture");
            string version = Read(capture,"version"), baseline = Read(capture,"latest");
            Check(Read(capture,"mode")=="off" && capture.GetProperty("retained").GetInt32()==0 &&
                  Stamp(capture.GetProperty("state"))==edit, "New host has profiling data");
            await Call(sample,new() { ["limit"]=33 },false);
            await Call(summary,new() { ["limit"]=2049 },false);
            foreach (var invalid in new[] {cursor,baseline+"0",baseline[..^1]+"1",version,"",stale ?? edit})
                await Call(sample,new() { ["cursor"]=invalid },false);
            await Call(configure,new() { ["version"]=version,["mode"]="bad" },false);
            await Call(configure,new() { ["version"]=cursor,["mode"]="scripts" },false);
            var pair = await Task.WhenAll(Enumerable.Range(0,2).Select(async _ => await client.CallToolAsync(configure,
                new Dictionary<string,object?> { ["version"]=version,["mode"]="scripts" },cancellationToken:token)));
            Check(pair.Count(r=>r.IsError==true)==1,"Stale concurrent profile change was accepted");
            var armed = pair.Single(r=>r.IsError!=true).StructuredContent!.Value;
            Check(Read(armed,"mode")=="scripts" && Stamp(armed.GetProperty("state"))==edit,
                  "Profiling altered the edit revision");
            await Call(configure,new() { ["version"]=version,["mode"]="off",["clear"]=true },false);
            var play = Stamp(await Call("play_begin",new() { ["revision"]=edit }));
            if (source == bad)
            {
                await Call("play_step",new() { ["revision"]=play,["ticks"]=5 },false);
                var state = await Call("scene_status");
                var items = await Logs(cursor,3);
                var records = items.GetProperty("records");
                Check(!state.GetProperty("playing").GetBoolean() && Stamp(state) != play &&
                      Stamp(state) == Stamp(items.GetProperty("state")) && records.GetArrayLength() == 3 &&
                      Read(records[0],"objectId") == "2" && Read(records[0],"script") == "2205" &&
                      Read(records[0],"phase") == "FixedUpdate" && Read(records[0],"message") == "drive stopped Ω" &&
                      Read(records[1],"phase") == "Stop" && Read(records[2],"phase") == "Dispose" &&
                      records.EnumerateArray().All(v => Read(v,"tick") == "3" && v.GetProperty("failed").GetBoolean()),
                      "MCP failed command erased its own diagnostics or changed the edit revision");
                var failures = await Call(summary);
                var failureRows = (await Call(sample)).GetProperty("records");
                var failedEvents=(await Call(trace,new(){ ["limit"]=64 })).GetProperty("capture").GetProperty("events");
                Check(failedEvents.EnumerateArray().Any(e=>Read(e,"kind")=="gameplay" && Read(e,"tick")=="3" &&
                      e.GetProperty("failed").GetBoolean()),"Missing failed gameplay event");
                Check(failureRows.GetArrayLength()==3 && failures.GetProperty("failed").GetInt32()==1 &&
                      Read(failureRows[2],"failedStage")=="Dispatch" &&
                      Read(failureRows[2].GetProperty("managed").GetProperty("slowest"),"phase")=="FixedUpdate",
                      "Failed command lost its timing record");
                return Read(items,"next");
            }
            var step = Stamp(await Call("play_step",new() { ["revision"]=play,["ticks"]=300 }));
            var engines=await Task.WhenAll(Enumerable.Range(0,2).Select(_=>Call(trace,new(){ ["cursor"]=start,["limit"]=64 })));
            var engineEvents=engines[0].GetProperty("capture").GetProperty("events");
            Check(engines[0].GetRawText()==engines[1].GetRawText() && engines[0].GetProperty("more").GetBoolean() &&
                  Stamp(engines[0].GetProperty("state"))==step && engineEvents.GetArrayLength()==64 &&
                  engineEvents.EnumerateArray().Any(e=>Read(e,"kind")=="gameplay" && Read(e,"tick")=="1") &&
                  engineEvents.EnumerateArray().Any(e=>Read(e,"kind")=="managedAllocation" && Read(e,"unit")=="bytes"),
                  "Engine trace lost an event or changed state between readers");
            var follow=await Call(trace,new(){ ["cursor"]=Read(engines[0],"tail") });
            Check(!follow.GetProperty("more").GetBoolean() &&
                   follow.GetProperty("capture").GetProperty("events").GetArrayLength()==0,"Tail returned past events");
            var firstSample = await Call(sample,new(){ ["cursor"]=baseline,["limit"]=32 });
            var duplicate = await Call(sample,new(){ ["cursor"]=baseline,["limit"]=32 });
            var firstTick = firstSample.GetProperty("records")[0];
            Check(firstSample.GetRawText()==duplicate.GetRawText() &&
                  firstSample.GetProperty("records").GetArrayLength()==32 && firstSample.GetProperty("more").GetBoolean() &&
                  Read(firstTick,"tick")=="1" && Read(firstTick,"mode")=="scripts" &&
                  Read(firstTick.GetProperty("managed").GetProperty("slowest"),"id")=="1" &&
                  Read(firstTick.GetProperty("managed").GetProperty("slowest"),"script")=="2201" &&
                  Read(firstTick.GetProperty("managed").GetProperty("slowest"),"phase")=="FixedUpdate",
                  "Attribution changed when a second client read the same page");
            var lastSample = await Call(summary,new(){["limit"]=7});
            Check(lastSample.GetProperty("count").GetInt32()==7 &&
                  lastSample.GetProperty("capture").GetProperty("retained").GetInt32()==300 &&
                  ulong.Parse(Read(lastSample.GetProperty("worst"),"tick"),CultureInfo.InvariantCulture)>293 &&
                  Stamp(lastSample.GetProperty("capture").GetProperty("state"))==step, "Wrong tail or timing revision");
            var first = await Logs(cursor,1);
            Check(Read(first,"missed") == "46" && Read(first,"latest") == "302" &&
                  Read(first.GetProperty("records")[0],"sequence") == "47" &&
                  Read(first.GetProperty("records")[0],"message") == "tick=000045 id=0000000000000001 Ω" &&
                  first.GetProperty("more").GetBoolean() && Stamp(first.GetProperty("state")) == step, "MCP log boundary");
            string next = Read(first,"next");
            var twins = await Task.WhenAll(Logs(next,32),Logs(next,32));
            Check(twins[0].GetRawText() == twins[1].GetRawText(), "Reading logs advanced a shared cursor");
            int seen = 1;
            do
            {
                var page = await Logs(next,32);
                Check(Read(page,"missed") == "0" && Stamp(page.GetProperty("state")) == step, "MCP log side effects");
                foreach (var item in page.GetProperty("records").EnumerateArray())
                {
                    Check(Read(item,"sequence") == (47+seen).ToString(CultureInfo.InvariantCulture), "Gap in log");
                    ++seen;
                }
                next = Read(page,"next");
                if (!page.GetProperty("more").GetBoolean()) break;
            } while (seen < 256);
            var stopped = Stamp(await Call("play_end",new() { ["revision"]=step }));
            var retained = await Logs(cursor,1);
            Check(seen == 256 && (await Logs(next,1)).GetProperty("records").GetArrayLength() == 0 &&
                  Read(retained,"next") == Read(first,"next") && Stamp(retained.GetProperty("state")) == stopped,
                  "Stopped host lost the journal");
            var again = Stamp(await Call("play_begin",new() { ["revision"]=stopped }));
            var latest = await Logs(next,2);
            Check(Read(latest,"latest") == "304" && latest.GetProperty("records").GetArrayLength() == 2 &&
                  Read(latest.GetProperty("records")[0],"generation") != Read(first.GetProperty("records")[0],"generation"),
                  "Generation boundary broke continuation");
            var phased=await Call(configure,new(){ ["version"]=Read(armed,"version"),["mode"]="phases" });
            Check(Stamp(phased.GetProperty("state"))==again, "Mode change consumed a game tick");
            var firstHalf = Stamp(await Call("play_step",new() { ["revision"]=again,["ticks"]=1200 }));
            var longRun = Stamp(await Call("play_step",new() { ["revision"]=firstHalf,["ticks"]=853 }));
            var wrap = await Call(sample,new(){ ["cursor"]=Read(phased,"latest"),["limit"]=1 });
            var wrapped = wrap.GetProperty("records")[0];
            Check(Read(wrap,"missed")=="5" && Read(wrapped,"tick")=="6" &&
                  Read(wrapped,"mode")=="phases" && Read(wrapped,"generation")!=Read(firstTick,"generation") &&
                  Read(wrapped,"sequence")=="306" && wrap.GetProperty("capture").GetProperty("retained").GetInt32()==2048,
                  "Lost timing window boundary after a long second play");
            await Call("play_end",new() { ["revision"]=longRun });
            var off=await Call(configure,new(){ ["version"]=Read(phased,"version"),["mode"]="off",["clear"]=true });
            var clear=await Call(sample,new(){ ["cursor"]=baseline });
            Check(off.GetProperty("retained").GetInt32()==0 && Read(clear,"missed")=="2353" &&
                  Read(clear,"next")==Read(off,"latest") && !clear.GetProperty("more").GetBoolean(),
                  "Clear lost the timing cursor");
            Console.WriteLine("MCP profiling recovered 2,048 samples, rejected a stale mode and preserved independent readers");
            var session=Stamp(await Call("scene_status"));
            var resumed=Stamp(await Call("play_begin",new(){ ["revision"]=session }));
            for (int i=0;i<2;++i)
                resumed=Stamp(await Call("play_step",new(){ ["revision"]=resumed,["ticks"]=1200 }));
            await Call("play_end",new(){ ["revision"]=resumed });
            var stoppedTrace=await Call(setTrace,new(){ ["version"]=Read(tracing,"version"),["enabled"]=false });
            var remaining=(await Call(trace,new(){ ["cursor"]=start, ["limit"]=1 })).GetProperty("capture");
            ulong total=ulong.Parse(Read(remaining,"latest"),CultureInfo.InvariantCulture);
            Check(!remaining.GetProperty("enabled").GetBoolean() && total>8192 &&
                  remaining.GetProperty("retained").GetInt32()==8192 &&
                  ulong.Parse(Read(remaining,"missed"),CultureInfo.InvariantCulture)==total-8192,
                  "Overwrite reporting or stop lost trace entries");
            await Call(setTrace,new(){ ["version"]=Read(tracing,"version"),["enabled"]=false,["clear"]=true },false);
            var empty=(await Call(setTrace,new(){ ["version"]=Read(stoppedTrace,"version"),["enabled"]=false,
                                                 ["clear"]=true })).GetProperty("capture");
            Check(empty.GetProperty("retained").GetInt32()==0 && Read(empty,"missed")==Read(remaining,"latest") &&
                  empty.GetProperty("counters").GetRawText()==remaining.GetProperty("counters").GetRawText(),
                  "Clear lost lifetime counters or sequence continuity");
            Console.WriteLine("MCP engine trace passed independent readers, version races, retention, clear and wrap");
            return cursor;
        }
        string previous = await Open(path,null);
        await Open(bad,previous);
        Console.WriteLine("MCP logs passed independent readers, overwrite counts, invalid and foreign cursors, stop, replay and rollback");
    }

    private static void FirstWrite(string empty)
    {
        using var game = new Project(empty,typeof(DelayedLog).Assembly,true);
        game.CreateBatch(game.State.Revision,[new("Delayed",Scripts:[2207])]);
        game.Play(game.State.Revision);
        game.Advance(game.State.Revision,359);
        Span<DiagnosticEntry> row = stackalloc DiagnosticEntry[1];
        Span<byte> bytes = stackalloc byte[512];
        for (int length=1; length<=512; ++length)
        {
            game.Advance(game.State.Revision,1);
            Check(game.ScriptAllocatedBytes==0,$"First {length}-byte message allocated {game.ScriptAllocatedBytes} bytes");
            var page = game.ReadDiagnostics((ulong)length-1,row);
            Check(page.Count==1 && page.Next==(ulong)length && row[0].Tick==(ulong)(359+length) &&
                  row[0].Level==LogLevel.Warning && !row[0].Truncated && row[0].CopyMessage(bytes)==length,
                  "Delayed message had the wrong size or tick");
            for (int i=0; i<length; ++i)
                Check(bytes[i]==(i switch { 0=>'A', 1 or 510=>'?', 511=>'C', _=>'B' }),"Embedded zero replacement");
        }
        game.Stop(game.State.Revision);
        Console.WriteLine("First warning at tick 360 and each message length through 512 bytes allocated no callback memory");
    }

    internal static async Task Run(string empty, string root, string host)
    {
        FirstWrite(empty);
        var path = Path.Combine(root,"Journal Ω.scene.json");
        var bad = Path.Combine(root,"Fault Ω.scene.json");
        Throughput(empty,path);
        Text(empty);
        Failure(empty,bad);
        Burst(empty);
        using var limit = new CancellationTokenSource(TimeSpan.FromSeconds(75));
        await Cli(Path.GetFullPath(host),path,bad,limit.Token);
        await Agent(Path.GetFullPath(host),path,bad,limit.Token);
    }
}
