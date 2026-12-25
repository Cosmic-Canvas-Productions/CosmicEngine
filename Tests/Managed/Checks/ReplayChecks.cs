using Cosmic;
using ModelContextProtocol.Client;
using ModelContextProtocol.Protocol;
using System.Buffers.Binary;
using System.Diagnostics;
using System.Security.Cryptography;
using System.Text.Json;
using System.Runtime.InteropServices;
using static Checks.Program;

namespace Checks;

[Script(2152)]
public sealed class AxisProbe : Behaviour
{
    public override void FixedUpdate(ScriptContext item)
    {
        item.Local.M41 += item.Move.X;
        item.Local.M42 += item.Move.Y;
    }
}

[Script(2154)]
public sealed class ReplayWallet : Behaviour,IReplayState
{
    internal static ulong Bonus;
    private ulong credits;
    public override void OnStart(ScriptContext item)=>credits=item.ReplaySeed;
    public override void FixedUpdate(ScriptContext item)=>credits=unchecked(credits+Bonus);
    public ulong ReplayChecksum=>credits;
}

internal static class ReplayChecks
{
    private static void Reject(Action operation)
    {
        try { operation(); }
        catch (Exception error) when (error is InvalidDataException or IOException or ArgumentException or InvalidOperationException)
        { return; }
        throw new Exception("Invalid recording operation succeeded");
    }

    private static void Files(GameActions actions, string empty, string root)
    {
        TickInput[] samples = new TickInput[65536]; // Largest version-one recording.
        const ulong high = 1UL << 63;
        for (int i = 0; i < samples.Length; ++i)
        {
            float x = MathF.Sin(i * .1234f), y = MathF.Cos(i * .987f);
            samples[i] = new(new(x, y), new(i % 2 == 0 ? high | 1 : 0, i % 31 == 0 ? high : 1));
        }
        samples[0] = new(new(-0f,0f),default);
        samples[1] = samples[2] = default;
        samples[3] = samples[4] = new(default,new(0,high));
        var trace = InputReplay.Capture(actions,samples,ulong.MaxValue);
        Check(trace.Ticks == samples.Length && trace.RunLength(0) == 1 && trace.RunLength(1) == 2 &&
              trace.RunLength(1,1) == 1 && trace.RunLength(3) == 1, "Recording hid a sign or tap");
        string path = Path.Combine(root,"Max Ω.creplay");
        trace.SaveNew(path);
        byte[] file = File.ReadAllBytes(path);
        Reject(() => trace.SaveNew(path));
        Check(!Directory.EnumerateFiles(root,"Replay-*.tmp").Any() && file.AsSpan().SequenceEqual(File.ReadAllBytes(path)),
              "Recording overwrite or temporary file");
        var copy = InputReplay.Load(path,actions);
        Check(copy.ExpectedWorld == ulong.MaxValue &&
              copy.Samples.SequenceEqual(samples) && BitConverter.SingleToUInt32Bits(copy.Samples[0].Move.X)==0x80000000u,
              "Recording lost input bits");
        samples[0] = default;
        Check(BitConverter.SingleToUInt32Bits(trace.Samples[0].Move.X) == 0x80000000, "Recording retained a mutable array");
        Reject(() => copy.RunLength(-1));
        Reject(() => copy.RunLength(copy.Ticks));
        Reject(() => copy.RunLength(0,0));
        Reject(() => InputReplay.Capture(actions,[],1));
        Reject(() => copy.CopyTo(copy.Ticks,new TickInput[1]));
        Reject(() => InputReplay.Capture(actions,[new(new(float.NaN,0),default)],1));
        Reject(() => InputReplay.Capture(actions,[new(default,new(2))],1));
        using var other = new Project(empty);
        Reject(() => InputReplay.Load(path,other.Actions));
        Reject(() => other.AdvanceReplay(other.State.Revision,copy));

        var invalid = Path.Combine(root,"Bad.creplay");
        void Invalid(byte[] data)
        {
            File.WriteAllBytes(invalid,data);
            Reject(() => InputReplay.Load(invalid,actions));
        }
        Invalid([]);
        Invalid(file[..^1]);
        Invalid(new byte[2*1024*1024]);
        byte[] corrupt = (byte[])file.Clone();
        corrupt[245] ^= 128;
        Invalid(corrupt);
        // Recompute the checksum to reach every structural check.
        void Change(int start, int value)
        {
            var bytes = (byte[])file.Clone();
            BinaryPrimitives.WriteInt32LittleEndian(bytes.AsSpan(start),value);
            SHA256.HashData(bytes.AsSpan(0,bytes.Length-32),bytes.AsSpan(bytes.Length-32));
            Invalid(bytes);
        }
        foreach (int start in new[] {0,8,12,24,28,32,34}) Change(start,int.MaxValue);
        int row = 32 + BinaryPrimitives.ReadInt32LittleEndian(file.AsSpan(28));
        Change(row,BitConverter.SingleToInt32Bits(float.NaN));
        Change(row+4,BitConverter.SingleToInt32Bits(-1.01f));
        Change(row+8,2);
        Change(row+16,4);
        Console.WriteLine($"Input recording preserved {samples.Length} ticks and rejected invalid metadata, names, axes, masks and checksums");
    }

    internal static async Task Agent(string scene, string script, string tools, string trace,
                                      string? library, int ticks, string expectedWorld, bool manual = true)
    {
        using var limit = new CancellationTokenSource(TimeSpan.FromMinutes(2));
        var token = limit.Token;
        List<string> args = [Path.GetFullPath(tools), "--scene", Path.GetFullPath(scene),
                             "--scripts", Path.GetFullPath(script), "--replay", Path.GetFullPath(trace)];
        if (library != null) args.AddRange(["--library", Path.GetFullPath(library)]);
        var cli = new ProcessStartInfo("dotnet")
        {
            UseShellExecute = false, CreateNoWindow = true,
            RedirectStandardOutput = true, RedirectStandardError = true
        };
        foreach (var arg in args) cli.ArgumentList.Add(arg);
        using (var process = Process.Start(cli)!)
        {
            var json = process.StandardOutput.ReadToEndAsync(token);
            var errors = process.StandardError.ReadToEndAsync(token);
            try { await process.WaitForExitAsync(token); }
            catch
            {
                if (!process.HasExited) process.Kill();
                await process.WaitForExitAsync();
                throw;
            }
            string message = await errors;
            Check(process.ExitCode == 0 && message.Contains($"tick {ticks} world={expectedWorld}",StringComparison.Ordinal) &&
                  JsonSerializer.Deserialize<JsonElement>(await json).GetProperty("State").GetProperty("Playing").GetBoolean(),
                  "Headless recording diverged. " + message);
        }

        args.Add("--stdio");
        await using var client = await McpClient.CreateAsync(new StdioClientTransport(new()
        {
            Name = "Recording", Command = "dotnet", Arguments = args.ToArray(),
            StandardErrorLines = Console.Error.WriteLine
        }), cancellationToken: token);
        var inventory = await client.ListToolsAsync(cancellationToken: token);
        McpChecks.Inventory(inventory.Select(t => t.Name), scripts: true, library: library != null, replay: true,
                            observations: library == null, ui: library == null);
        async Task<CallToolResult> Send(string tool, Dictionary<string, object?>? data = null) =>
            await client.CallToolAsync(tool, data, cancellationToken: token);
        async Task<JsonElement> Call(string tool, Dictionary<string, object?>? data = null)
        {
            var response = await Send(tool,data);
            if (response.IsError == true) throw new Exception(tool + " failed. " +
                string.Join(" ", response.Content.OfType<TextContentBlock>().Select(t => t.Text)));
            return response.StructuredContent!.Value;
        }
        static string Stamp(JsonElement state) => state.GetProperty("revision").GetString()!;
        string revision = Stamp(await Call("scene_status"));
        foreach (var query in new[] { new { offset = -1, limit = 2 }, new { offset = ticks+1, limit = 2 },
                                      new { offset = 0, limit = 17 }, new { offset = 0, limit = 0 } })
            Check((await Send("play_inputs",new() { ["offset"] = query.offset, ["limit"] = query.limit })).IsError == true,
                  "Playback read outside the trace");
        Check(Stamp(await Call("scene_status")) == revision, "Playback inspection changed play");
        int calls = 0;
        if (manual)
        {
            revision = Stamp(await Call("play_begin", new() { ["revision"] = revision }));
            int offset = 0;
            while (offset < ticks)
            {
                var page = await Call("play_inputs", new() { ["offset"] = offset, ["limit"] = (calls % 3) + 1 });
                var steps = page.GetProperty("steps");
                Check(page.GetProperty("hertz").GetInt32() == 120 && page.GetProperty("offset").GetInt32() == offset &&
                      page.GetProperty("ticks").GetInt32() == ticks && page.GetProperty("expectedWorld").GetString() == expectedWorld &&
                      steps.GetArrayLength() is >= 1 and <= 3, "Incorrect replay page");
                foreach (var step in steps.EnumerateArray())
                {
                    int count = step.GetProperty("ticks").GetInt32();
                    Check(count is >= 1 and <= 1200, "Replay step exceeds the tool limit");
                    var data = step.EnumerateObject().ToDictionary(p => p.Name, p => (object?)p.Value);
                    data.Add("revision",revision);
                    revision = Stamp(await Call("play_step",data));
                    offset += count;
                    ++calls;
                }
                Check(offset == page.GetProperty("next").GetInt32(), "Truncated playback page");
            }
            var end = await Call("play_inputs",new() { ["offset"] = offset });
            Check(end.GetProperty("steps").GetArrayLength() == 0 && offset == ticks, "Replay did not end");
            var manualResult = await Call("scene_list",new() { ["limit"] = 128 });
            Check(MeridianChecks.Digest(manualResult.GetProperty("objects")) == expectedWorld &&
                  Stamp(manualResult.GetProperty("state")) == revision, "Input reproduction changed the final world");
            revision = Stamp(await Call("play_end",new() { ["revision"] = revision }));
        }
        // Use the same MCP session to follow the recording at full fidelity,
        // with no per-tick JSON or independent mutable playback cursor.
        JsonElement result;
        Check((await Send("play_replay",new() { ["revision"] = revision })).IsError == true,
              "Replaying during edit was accepted");
        revision = Stamp(await Call("play_begin",new() { ["revision"] = revision }));
        foreach (int count in new[] { -1, 0, Math.Min(1201, ticks+1) })
            Check((await Send("play_replay", new() { ["revision"] = revision, ["ticks"] = count })).IsError == true,
                  "Playback read outside the trace or the command limit");
        var race = await Task.WhenAll(Enumerable.Range(0,2).Select(_ => Send("play_replay",
            new() { ["revision"] = revision, ["ticks"] = 1 })));
        Check(race.Count(r => r.IsError == true) == 1, "Two commands consumed the same recorded tick");
        var progress = race.Single(r => r.IsError != true).StructuredContent!.Value;
        int cursor = 1, batches = 1;
        var started = Stopwatch.GetTimestamp();
        while (true)
        {
            var state = progress.GetProperty("state");
            revision = Stamp(state);
            Check(state.GetProperty("tick").GetString() == cursor.ToString(System.Globalization.CultureInfo.InvariantCulture) &&
                  progress.GetProperty("remaining").GetInt32() == ticks-cursor &&
                  progress.GetProperty("expectedWorld").GetString() == expectedWorld, "Wrong recorded range");
            if (cursor == ticks) break;
            Check((!progress.TryGetProperty("world", out var w) || w.ValueKind == JsonValueKind.Null) &&
                  (!progress.TryGetProperty("matched", out var m) || m.ValueKind == JsonValueKind.Null),
                  "Premature replay result");
            progress = await Call("play_replay",new() { ["revision"] = revision });
            cursor = Math.Min(ticks,cursor+1200);
            ++batches;
        }
        double elapsed = Stopwatch.GetElapsedTime(started).TotalMilliseconds;
        Check(progress.GetProperty("matched").GetBoolean() && progress.GetProperty("world").GetString() == expectedWorld &&
              (await Send("play_replay",new() { ["revision"] = revision })).IsError == true,
              "Replay failed to stop at the recorded final world");
        result = await Call("scene_list",new() { ["limit"] = 128 });
        Check(MeridianChecks.Digest(result.GetProperty("objects")) == expectedWorld &&
              Stamp(result.GetProperty("state")) == revision, "Recorded ranges changed the final scene");
        revision = Stamp(await Call("play_end",new() { ["revision"] = revision }));
        if (library == null)
        {
            // Skip the first recorded tap. Following the remaining inputs
            // should report the changed world and allow inspection.
            revision = Stamp(await Call("play_begin",new() { ["revision"] = revision }));
            revision = Stamp(await Call("play_step",new() { ["revision"] = revision }));
            do
            {
                progress = await Call("play_replay",new() { ["revision"] = revision });
                revision = Stamp(progress.GetProperty("state"));
            } while (progress.GetProperty("remaining").GetInt32() != 0);
            result = await Call("scene_list",new() { ["limit"] = 128 });
            string different = MeridianChecks.Digest(result.GetProperty("objects"));
            Check(!progress.GetProperty("matched").GetBoolean() && different != expectedWorld &&
                  progress.GetProperty("world").GetString() == different &&
                  Stamp(result.GetProperty("state")) == revision && result.GetProperty("state").GetProperty("playing").GetBoolean(),
                  "A different world did not remain inspectable");
            await Call("play_end",new() { ["revision"] = revision });
        }
        string detail = manual ? $"in {calls} steps or " : "in ";
        Console.WriteLine($"Headless CLI and MCP reproduced {ticks} recorded ticks {detail}{batches} ranges, world={expectedWorld}, {elapsed:F2} ms after the first tick");
    }

    private static void Paged(string empty,string root)
    {
        const int boundary=65536,ticks=boundary+83;
        const ulong seed=0x9a867ab00345dd01;
        using var game=new Project(empty,typeof(ReplayWallet).Assembly,true);
        game.CreateBatch(game.State.Revision,[new("Wallet",Scripts:[2154]),new("Moving",Scripts:[2152])]);
        game.ReplaySeed=seed;
        game.Play(game.State.Revision);
        var recorder=new InputReplay.Recorder(game.Actions);
        recorder.Observe(game);
        Reject(()=>game.ReplaySeed=1);
        TickInput Sample(int i)=>new(new((i%33-16)/16f,i%2==0 ? 1f : -.25f),new(0,i%31==0 ? 1UL : 0));
        var cursor=game.State.Revision;
        for (int i=0;i<ticks;i++)
        {
            var sample=Sample(i);
            game.AdvanceInput(cursor,1,sample);
            recorder.Add(sample);
            recorder.Observe(game);
            cursor=cursor with { Tick=cursor.Tick+1 };
        }
        var original=recorder.Finish(game);
        var path=Path.Combine(root,"Long Ω.replay");
        original.SaveNew(path);
        var loaded=InputReplay.Load(path,game.Actions);
        Check(loaded.Ticks==ticks && loaded.Origin?.Seed==seed &&
              loaded.Checks.Length==ticks/InputReplay.Hertz+2 && loaded.Checks[1].Tick==120 &&
              loaded.Checks[^1].Tick==ticks && loaded.Checks[^1].Contributors==1 &&
              loaded.Checks.SequenceEqual(original.Checks),"Replay marks or identity changed");
        var slice=new TickInput[90];
        loaded.CopyTo(boundary-8,slice);
        for (int i=0;i<slice.Length;i++)
            Check(slice[i].Equals(Sample(boundary-8+i)) && loaded[boundary-8+i].Equals(slice[i]),"Paged replay lost a sample");
        Reject(()=>_=loaded[-1]);
        Reject(()=>_=loaded[ticks]);
        Reject(()=>loaded.CopyTo(ticks-1,slice));
        game.Stop(cursor);
        game.ReplaySeed=0;
        game.PrepareReplay(loaded);
        Check(game.ReplaySeed==seed,"Recording did not set the seed");
        game.Play(game.State.Revision);
        foreach (int count in new[]{1,119,1,3974,2,boundary-4097,83})
            game.AdvanceRecorded(game.State.Revision,loaded,count);
        Check(game.State.RunTick==ticks && game.WorldDigest(game.State.Revision)==original.ExpectedWorld,
              "Arbitrary slices lost input across page and evidence boundaries");
        game.Stop(game.State.Revision);

        // Change just the wallet after the first frame. World matrices never
        // change as a result. The first regular mark must stop playback.
        try
        {
            ReplayWallet.Bonus=7;
            game.Play(game.State.Revision);
            Reject(()=>game.AdvanceReplay(game.State.Revision,loaded));
            Check(game.State.RunTick==120 && game.WorldDigest(game.State.Revision)==loaded.Checks[1].World,
                  "Gameplay-only drift escaped its first comparison");
            game.Stop(game.State.Revision);
        }
        finally { ReplayWallet.Bonus=0; }
        game.ReplaySeed=seed+1;
        game.Play(game.State.Revision);
        Reject(()=>game.AdvanceReplay(game.State.Revision,loaded));
        Check(game.State.RunTick==0,"A different seed advanced the game");
        game.Stop(game.State.Revision);

        string bad=Path.Combine(root,"Broken Ω.creplay");
        byte[] file=File.ReadAllBytes(path);
        void Refuse(byte[] bytes)
        {
            File.WriteAllBytes(bad,bytes);
            Reject(()=>InputReplay.Load(bad,game.Actions));
        }
        Refuse(file[..^1]);
        Refuse([..file,0]);
        file[^100]^=1;
        Refuse(file);
        file[^100]^=1;
        file[16]^=1;
        Refuse(file);
        Check(InputReplay.SupportsPath("Any.CREPLAY") && InputReplay.SupportsPath("Legacy.replay") &&
              !InputReplay.SupportsPath("recording.txt"),"Replay path convention");
        Console.WriteLine($"Paged replay preserved {ticks} ticks, {loaded.Checks.Length} checks and a seeded wallet. Gameplay divergence stopped at tick 120.");
    }

    internal static async Task Run(string empty, string root, string host)
    {
        string scene = Path.Combine(root,"Replay.scene.json");
        string trace = Path.Combine(root,"Probe.creplay");
        string script = typeof(ButtonProbe).Assembly.Location;
        using var game = new Project(empty,typeof(ButtonProbe).Assembly,true);
        Files(game.Actions,empty,root);
        Paged(empty,root);
        game.CreateBatch(game.State.Revision,[new("One", Scripts: [2151]),new("Two", Scripts: [2152])]);
        game.SaveNew(game.State.Revision,scene);
        game.Play(game.State.Revision);
        var first = game.State.Revision;
        const int ticks = 2461;
        var samples = new TickInput[ticks];
        Array.Fill(samples,new TickInput(new(1,1),game.Actions.Sample(["Use"])),0,2401);
        samples[0] = samples[0] with { Buttons = game.Actions.Sample(["Use"],["Jump"]) };
        for (int i = 2401; i < samples.Length; ++i)
            samples[i] = new(new(-.5f,.5f), game.Actions.Sample(i % 2 == 0 ? ["Jump"] : [], i % 3 == 0 ? ["Use"] : []));
        foreach (var sample in samples) game.Advance(game.State.Revision,1,sample.Move,sample.Buttons);
        var end = game.State.Revision;
        ulong world = game.WorldDigest(end);
        Reject(() => game.WorldDigest(first));
        var recording = InputReplay.Capture(game.Actions,samples,world);
        recording.SaveNew(trace);
        Reject(() => game.AdvanceReplay(end,recording));
        game.Stop(end);
        Reject(() => game.AdvanceReplay(game.State.Revision,recording));
        var saved = InputReplay.Load(trace,game.Actions);
        game.Play(game.State.Revision);
        Reject(() => game.AdvanceReplay(first,saved));
        game.AdvanceReplay(game.State.Revision,saved);
        Check(game.State.Revision.Tick == ticks && game.ScriptAllocatedBytes == 0 &&
              game.WorldDigest(game.State.Revision) == world, "A grouped replay changed the world");
        game.Stop(game.State.Revision);
        game.Play(game.State.Revision);
        var divergent = InputReplay.Capture(game.Actions, samples, world ^ 1);
        Reject(() => game.AdvanceReplay(game.State.Revision, divergent));
        Check(game.State.Revision.Tick == ticks && game.WorldDigest(game.State.Revision) == world,
              "The diverging state could not be inspected");
        game.Stop(game.State.Revision);
        await Agent(scene,script,host,trace,null,ticks,world.ToString("x16",System.Globalization.CultureInfo.InvariantCulture));

        // An analog controller can produce a new value on every tick.
        // Compare separate calls, the single native range, arbitrary slice
        // boundaries and a real MCP client using the same recording.
        var analog = new TickInput[65536];
        for (int i = 0; i < analog.Length; ++i)
        {
            float x = ((i*47 % 2048)-1024)/1024f, y = ((i*247 % 2048)-1024)/1024f;
            analog[i] = new(new(x,y),new(i % 2 == 0 ? 1UL<<63 : 1, i % 7 == 0 ? 1UL : 0));
        }
        game.Play(game.State.Revision);
        var cursor = game.State.Revision;
        foreach (var sample in analog)
        {
            game.Advance(cursor,1,sample.Move,sample.Buttons);
            cursor = cursor with { Tick = cursor.Tick + 1 };
        }
        ulong expected = game.WorldDigest(cursor);
        game.Stop(cursor);
        var full = InputReplay.Capture(game.Actions,analog,expected);
        string fullPath = Path.Combine(root,"Continuous Ω.creplay");
        full.SaveNew(fullPath);
        game.Play(game.State.Revision);
        first = game.State.Revision;
        Reject(() => game.AdvanceRecorded(first,full,0));
        Reject(() => game.AdvanceRecorded(first,full,full.Ticks+1));
        Check(game.State.Revision == first, "Invalid recorded slice advanced play");
        game.AdvanceRecorded(first,full,61);
        Reject(() => game.AdvanceRecorded(first,full,1));
        Reject(() => game.AdvanceRecorded(game.State.Revision,full,full.Ticks-60));
        Check(game.State.Revision.Tick == 61, "Invalid recorded range changed the cursor");
        cursor = game.State.Revision;
        long start = GC.GetAllocatedBytesForCurrentThread();
        game.AdvanceRecorded(cursor,full,full.Ticks-61);
        long bytes = GC.GetAllocatedBytesForCurrentThread()-start;
        Check(bytes == 0 && game.ScriptAllocatedBytes == 0 && game.WorldDigest(game.State.Revision) == expected,
              $"Analog input diverged or allocated {bytes} bytes");
        game.Stop(game.State.Revision);
        game.Play(game.State.Revision);
        Check(game.AdvanceReplay(game.State.Revision,full) == expected, "Full recording diverged");
        game.Stop(game.State.Revision);
        await Agent(scene,script,host,fullPath,null,full.Ticks,
                    expected.ToString("x16",System.Globalization.CultureInfo.InvariantCulture),manual:false);
    }
}
