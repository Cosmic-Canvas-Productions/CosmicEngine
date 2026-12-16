using Cosmic;
using ModelContextProtocol.Client;
using ModelContextProtocol.Protocol;
using System.Diagnostics;
using System.Numerics;
using System.Text.Json;
using static Checks.Program;

namespace Checks;

public abstract class LiveBase : Behaviour
{
    [Observe(3)] public readonly bool Ready = true;
}

[Script(2160)]
public sealed class LiveProbe : LiveBase
{
    [Expose(1)] public ObjectReference Target;
    [Expose(2)] public int Start;
    [Observe(7)] public ObjectReference Link;
    [Observe(6)] public Vector3 Position;
    [Observe(4)] public int Score;
    [Observe(5)] public float Progress;
    [Observe(8)] public string Name = "Route Ω ✦";
    public int Hidden = 7;
    public string NotAField => throw new InvalidOperationException("Unexpected script evaluation");
    internal static int Constructors;
    internal static LiveProbe? First;

    public LiveProbe() => ++Constructors;
    public override void OnStart(ScriptContext item)
    {
        if (item.ObjectId == 1) First = this;
        Score = Start;
        Link = Target;
    }

    public override void FixedUpdate(ScriptContext item)
    {
        Score = Start + (int)item.Time.Tick;
        Progress = item.Move.X;
        Position = new(Score, Progress, item.Move.Y);
    }
}

internal static class ObservationChecks
{
    private static void Reject(Action operation)
    {
        try { operation(); }
        catch (Exception error) when (error is InvalidOperationException or ArgumentException) { return; }
        throw new Exception("Invalid live field operation succeeded");
    }

    private static void Local(string empty, string path)
    {
        using (var bare = new Project(empty))
            Check(!bare.HasObservations && bare.DescribeObservations(2160).Count == 0, "Exposed an unloaded observation");
        using var game = new Project(empty, typeof(LiveProbe).Assembly, true);
        int start = LiveProbe.Constructors;
        var schema = game.DescribeObservations(2160);
        Check(game.HasObservations && game.DescribeObservations(2101).Count == 0 &&
              game.DescribeScript(2160).Count == 2 && schema.Select(i => i.Id).SequenceEqual([3u,4u,5u,6u,7u,8u]) &&
              schema[0].Name == "Ready" && schema[1].Name == "Score" &&
              schema[4].Kind == ScriptFieldKind.Object && schema[5].Name == "Name",
              "Wrong live schema, inheritance or sort order");
        game.CreateBatch(game.State.Revision, [
            new("First", Scripts:[2160,2102], Fields:[ScriptField.Draft(2160,1,1), new(2160,2,100)]),
            new("Second", Scripts:[2160], Fields:[new(2160,2,-10)]), new("Third")
        ]);
        var edit = game.State.Revision;
        game.SaveNew(edit,path);
        Reject(() => game.SetScriptFields(edit,1,2160,[new(2160,4,42)]));
        Reject(() => game.Observe(edit,1,2160));
        Check(LiveProbe.Constructors == start && game.State.Revision == edit, "Live inspection ran code or edited the scene");
        game.Play(edit);
        var play = game.State.Revision;
        Reject(() => game.Observe(edit,1,2160));
        Reject(() => game.Observe(play,1,2102));
        Reject(() => game.Observe(play,3,2160));
        Reject(() => game.Observe(play,0,2160));
        var zero = game.Observe(play,1,2160);
        Check(zero.SequenceEqual([new(2160,3,true),new(2160,4,100),new(2160,5,0f),new(2160,6,Vector3.Zero),
                                  ScriptField.Reference(2160,7,2),new(2160,8,"Route Ω ✦")]) &&
              game.Observe(play,2,2160)[4].Target == 0, "Wrong initial live values");
        ulong[] order = [2,1,2];
        ScriptField sentinel = new(7,8,"unchanged");
        ScriptField[] result = new ScriptField[19];
        Array.Fill(result,sentinel);
        Check(game.ReadObservations(play,2160,order,result) == 18 &&
              result.AsSpan(6,6).SequenceEqual(zero) &&
              result.AsSpan(0,6).SequenceEqual(game.Observe(play,2,2160)) &&
              result.AsSpan(12,6).SequenceEqual(result.AsSpan(0,6)) &&
              result[^1] == sentinel && game.State.Revision == play, "Batch order, length or live values");
        var many = Enumerable.Repeat(1ul,1024).ToArray();
        var all = new ScriptField[1024*6];
        Check(game.ReadObservations(play,2160,many,all) == all.Length &&
              all.AsSpan(all.Length-6).SequenceEqual(zero), "Maximum observation batch");
        void InvalidBatch(Revision revision, ulong component, ulong[] keys, int length=19)
        {
            Array.Fill(result,sentinel);
            Reject(() => game.ReadObservations(revision,component,keys,result.AsSpan(0,length)));
            Check(result.All(value => value == sentinel), "Failed observation changed output bytes");
        }
        InvalidBatch(edit,2160,order);
        InvalidBatch(play,2160,[]);
        InvalidBatch(play,2160,[..many,2]);
        InvalidBatch(play,2160,order,17);
        InvalidBatch(play,2102,order);
        InvalidBatch(play,2160,[2,1,3]);
        InvalidBatch(play,2160,[2,0]);
        // Warm both sizes before sampling. The pool may allocate on first use.
        game.ReadObservations(play,2160,order,result);
        long beforeReads = GC.GetAllocatedBytesForCurrentThread();
        for (int i = 0; i < 2048; ++i)
            Check(game.ReadObservations(play,2160,order,result) == 18 &&
                  result[7].Integer == 100 && result[16].Target == 0, "Warm batch");
        Check(!System.Runtime.CompilerServices.RuntimeFeature.IsDynamicCodeCompiled ||
              GC.GetAllocatedBytesForCurrentThread() == beforeReads, "Warm live reads allocated");
        zero[1] = default;
        Check(game.Observe(play,1,2160)[1].Integer == 100,"Client changed a live field");
        game.Advance(play,65536,new(.25f,-1));
        var stamp = game.State.Revision;
        Check(game.ScriptAllocatedBytes == 0 && game.Observe(stamp,1,2160)[3].Vector == new Vector3(65636,.25f,-1) &&
              game.Observe(stamp,2,2160)[1].Integer == 65526, "Observation updated the wrong instance or allocated per tick");
        Reject(() => game.Observe(play,1,2160));
        var live = LiveProbe.First!;
        var expired = live.Link;
        void Invalid()
        {
            Reject(() => game.Observe(stamp,1,2160));
            InvalidBatch(stamp,2160,[2,1]);
        }
        live.Progress = float.NaN;
        Invalid();
        live.Progress = 0;
        live.Position.Z = float.NegativeInfinity;
        Invalid();
        live.Position.Z = 0;
        foreach (var text in new[] { null, "null\0", "\ud800", new string('Ω', 513) })
        {
            live.Name = text!;
            Invalid();
        }
        live.Name = new string('Ω', 512);
        Check(game.Observe(stamp,1,2160)[5].Text == live.Name && game.State.Revision == stamp, "Text boundary or revision");
        game.Stop(stamp);
        Reject(() => game.Observe(stamp,1,2160));
        Reject(() => game.Observe(game.State.Revision,1,2160));
        InvalidBatch(stamp,2160,order);
        game.Play(game.State.Revision);
        stamp = game.State.Revision;
        Reject(() => game.Observe(play,1,2160));
        var current = LiveProbe.First!;
        var fresh = current.Link;
        current.Link = expired;
        Invalid();
        current.Link = fresh;
        Check(game.Observe(stamp,1,2160)[1].Integer == 100 && current.Name == "Route Ω ✦", "Live values leaked across sessions");
        // Whichever call wins the gate, the read must either match the
        // supplied tick or be rejected. Never return the later tick.
        for (int i = 0; i < 128; ++i)
        {
            var before = game.State.Revision;
            var read = Task.Run(() =>
            {
                try { return game.Observe(before,1,2160); }
                catch (InvalidOperationException) { return null; }
            });
            var batch = Task.Run(() =>
            {
                var values = new ScriptField[18];
                try { game.ReadObservations(before,2160,order,values); return values; }
                catch (InvalidOperationException) { return null; }
            });
            game.Advance(before,1);
            Check(batch.Result == null || (batch.Result[1].Integer == i-10 &&
                  batch.Result[7].Integer == 100+i && batch.Result[13].Integer == i-10),
                  "Field batch crossed a tick boundary");
            Check(read.Result == null || read.Result[1].Integer == 100 + i, "Read crossed a tick boundary");
            Check(game.Observe(game.State.Revision,1,2160)[1].Integer == 101 + i, "Lost a live update");
        }
        game.Stop(game.State.Revision);
        LiveProbe.First = null;
        Console.WriteLine("C# six live types, bad data, stale links, 128 concurrent scalar and batch reads and 65536 ticks with zero callback bytes passed");
    }

    internal static async Task Run(string empty, string root, string host)
    {
        string path = Path.Combine(root,"Live Ω.scene.json");
        Local(empty,path);
        WideIdChecks.Ranges(root);
        using var limit = new CancellationTokenSource(TimeSpan.FromSeconds(60));
        var token = limit.Token;
        string[] args = [Path.GetFullPath(host), "--scene", path, "--scripts", typeof(LiveProbe).Assembly.Location];
        string replay = Path.Combine(root,"Status Ω.creplay");
        using (var project = new Project(path,typeof(LiveProbe).Assembly))
        {
            // Deliberately wrong end state. Partial inspection must not
            // claim a match. Explicitly seeking to the end must verify it.
            project.Play(project.State.Revision);
            project.Advance(project.State.Revision,86);
            InputReplay.Capture(project.Actions,new TickInput[86],project.WorldDigest(project.State.Revision)^1)
                .SaveNew(replay);
        }
        static void Validate(JsonElement result)
        {
            var fields = result.GetProperty("fields");
            Check(result.GetProperty("id").GetString() == "1" && fields.GetArrayLength() == 6 &&
                  fields[0].GetProperty("value").GetProperty("boolean").GetBoolean() &&
                  fields[1].GetProperty("name").GetString() == "Score" &&
                  fields[1].GetProperty("value").GetProperty("integer").GetInt32() == 143 &&
                  fields[2].GetProperty("value").GetProperty("number").GetSingle() == 0 &&
                  fields[3].GetProperty("value").GetProperty("vector")[0].GetSingle() == 143 &&
                  fields[4].GetProperty("value").GetProperty("target").GetString() == "2" &&
                  fields[5].GetProperty("value").GetProperty("text").GetString() == "Route Ω ✦", "Live values or labels");
        }
        async Task Cli(bool ok, params string[] tail)
        {
            var info = new ProcessStartInfo("dotnet")
            {
                UseShellExecute = false, CreateNoWindow = true,
                RedirectStandardOutput = true, RedirectStandardError = true
            };
            foreach (var item in args.Concat(tail)) info.ArgumentList.Add(item);
            using var child = Process.Start(info) ?? throw new Exception("Could not start live inspector");
            var log = child.StandardError.ReadToEndAsync();
            var output = child.StandardOutput.ReadToEndAsync();
            try { await child.WaitForExitAsync(token); }
            finally
            {
                if (!child.HasExited) { child.Kill(); await child.WaitForExitAsync(); }
            }
            var json = await output;
            string message = await log;
            Check((child.ExitCode == 0) == ok && (ok || json.Length == 0), "Live inspector failed. " + message);
            if (!ok) return;
            var result = JsonSerializer.Deserialize<JsonElement>(json);
            if (tail.Contains("--inspect"))
            {
                Check(result.GetProperty("observations").GetArrayLength()==6 &&
                      result.GetProperty("schema").GetArrayLength()==2, "Inspector mixed saved and live fields");
                return;
            }
            if (tail.Contains("--at-tick"))
                Check(message.Contains("tick 43 of 86") && !message.Contains("matched"), "Partial replay claimed a match");
            Validate(result);
        }
        await Cli(true,"--ticks","43","--observe","1","2160");
        await Cli(false,"--observe","1","2160");
        await Cli(false,"--ticks","43","--observe","3","2160");
        await Cli(true,"--inspect","--object","1","--component","2160");
        await Cli(true,"--replay",replay,"--at-tick","43","--observe","1","2160");
        await Cli(false,"--at-tick","43","--ticks","43","--observe","1","2160");
        await Cli(false,"--replay",replay,"--at-tick","43","--at-tick","43","--observe","1","2160");
        foreach (var invalid in new[]{ "-1", "+1", "86", "87", "65537" })
            await Cli(false,"--replay",replay,"--at-tick",invalid,"--observe","1","2160");
        Console.WriteLine("CLI inspected recorded tick 43 and rejected invalid seeks and a divergent final tick");
        await using var client = await McpClient.CreateAsync(new StdioClientTransport(new()
        {
            Name = "Live", Command = "dotnet", Arguments = [.. args, "--stdio"],
            StandardErrorLines = Console.Error.WriteLine
        }), cancellationToken: token);
        var inventory = await client.ListToolsAsync(cancellationToken: token);
        McpChecks.Inventory(inventory.Select(t => t.Name), scripts: true, observations: true, ui: true);
        async Task<JsonElement> Call(string name, Dictionary<string,object?>? data = null, bool ok = true)
        {
            var result = await client.CallToolAsync(name, data, cancellationToken: token);
            Check((result.IsError != true) == ok && (!ok || result.StructuredContent != null),
                  name + " returned unexpected result " + string.Join(" ",result.Content.OfType<TextContentBlock>().Select(t => t.Text)));
            return ok ? result.StructuredContent!.Value : default;
        }
        static string Stamp(JsonElement state) => state.GetProperty("revision").GetString()!;
        Task<JsonElement> Read(string revision, bool ok) => Call("play_observe",
            new() { ["id"]="1", ["script"]="2160", ["revision"]=revision }, ok);
        var schema = await Call("scene_script_fields",new() { ["id"]="1", ["script"]="2160" });
        Check(schema.GetProperty("observations").GetArrayLength() == 6 &&
              schema.GetProperty("schema").GetArrayLength() == 2, "Mixed live and saved values");
        var edit = Stamp(schema.GetProperty("state"));
        await Read(edit, false);
        await Call("play_ui", new() { ["revision"]=edit }, false);
        await Call("scene_set_script_fields",new() { ["revision"]=edit, ["id"]="1", ["script"]="2160",
            ["values"]=new[] { new { field=4, integer=42 } } },false);
        var play = Stamp(await Call("play_begin",new() { ["revision"]=edit }));
        // The script assembly declares UI types but this level has no UI instances.
        // Refusing a read must leave the current revision usable by play_step.
        await Call("play_ui", new() { ["revision"]=play }, false);
        var stamp = Stamp(await Call("play_step",new() { ["revision"]=play, ["ticks"]=43 }));
        await Read(play,false);
        var current = await Read(stamp,true);
        Validate(current);
        Task<JsonElement> Batch(string token, string[] ids, bool ok, string script="2160") =>
            Call("play_observe_batch",new() { ["revision"]=token, ["ids"]=ids, ["script"]=script },ok);
        var batch = await Batch(stamp,["2","1","2"],true);
        var rows = batch.GetProperty("rows");
        var columns = batch.GetProperty("columns");
        Check(Stamp(batch.GetProperty("state")) == stamp && batch.GetProperty("script").GetString() == "2160" &&
              columns.GetArrayLength()==6 && columns[1].GetProperty("name").GetString()=="Score" &&
              rows.GetArrayLength()==3 && rows[0].GetProperty("id").GetString()=="2" &&
              rows[0].GetProperty("values")[1].GetProperty("integer").GetInt32()==33 &&
              rows[1].GetProperty("values")[4].GetProperty("target").GetString()=="2" &&
              rows[0].GetRawText()==rows[2].GetRawText(), "Observation batch schema, IDs and values");
        for (int i=0;i<6;++i)
            Check(rows[1].GetProperty("values")[i].GetRawText()==
                  current.GetProperty("fields")[i].GetProperty("value").GetRawText(),"Batch disagreed with scalar");
        await Batch(stamp,Enumerable.Repeat("1",21).ToArray(),true);
        await Batch(stamp,Enumerable.Repeat("1",22).ToArray(),false);
        await Batch(stamp,[],false);
        await Batch(stamp,["1","0"],false);
        await Batch(stamp,["2","1","3"],false);
        await Batch(stamp,["01"],false);
        await Batch(stamp,["1"],false,"2102");
        await Batch(play,["1"],false);
        Check(Stamp(current.GetProperty("state")) == stamp && Stamp(await Call("scene_status")) == stamp,
              "Observation mutated play");
        var stop = Stamp(await Call("play_end",new() { ["revision"]=stamp }));
        await Read(stamp,false);
        await Read(stop,false);
        await Batch(stop,["1"],false);
        Console.WriteLine("CLI and MCP read the same six typed values, rejected live edits and stale requests");
    }
}
