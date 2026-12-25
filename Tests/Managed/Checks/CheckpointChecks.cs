using Cosmic;
using System.Numerics;
using static Checks.Program;

namespace Checks;

[Script(2901)]
public sealed class Mileage : Behaviour, ISaveState
{
    internal static int Starts, Reads, Stops;
    internal static bool ThrowOnWrite, InvalidVersion;
    internal static Action? Call;
    [Expose(1)] public int Speed = 3;
    private ulong travelled;
    private bool loaded;
    private ulong stamp;

    public uint StateVersion => InvalidVersion ? 0u : 2u;

    public void ReadState(ref StateReader reader, uint version, ulong savedTick)
    {
        ++Reads;
        travelled = version switch
        {
            1 => reader.ReadUInt32(),
            2 => reader.ReadUInt64(),
            _ => throw new InvalidDataException("Unsupported mileage")
        };
        stamp = savedTick;
        if (Speed <= 0 || travelled != savedTick * (uint)Speed)
            throw new InvalidDataException("Mileage belongs to another route");
        loaded = true;
    }

    public void WriteState(StateWriter writer)
    {
        writer.Write(travelled);
        Call?.Invoke();
        if (ThrowOnWrite) throw new InvalidOperationException("Failed mileage capture");
    }

    public override void OnStart(ScriptContext item)
    {
        Check(loaded == item.RestoredTick.HasValue && item.Time.Tick == 0 && item.GameTick == stamp,
              "Old restore data crossed a session");
        item.Local.M41 = travelled;
        ++Starts;
    }

    public override void FixedUpdate(ScriptContext item)
    {
        travelled += (uint)Speed;
        if (travelled != item.GameTick * (uint)Speed || item.Time.Tick == 0)
            throw new InvalidOperationException("Discontinuous gameplay time");
        item.Local.M41 = travelled;
    }
    public override void OnStop() => ++Stops;
}

[Script(2902)]
public sealed class Shipping : Behaviour, ISaveState
{
    private int delivered;
    public uint StateVersion => 1;
    public void WriteState(StateWriter writer) => writer.Write(delivered);
    public void ReadState(ref StateReader reader, uint version, ulong savedTick)
    {
        delivered = reader.ReadInt32();
        if (delivered != (int)(savedTick / 13)) throw new InvalidDataException("Delivery mismatch");
    }
    public override void OnStart(ScriptContext item) => item.Local.M42 = delivered;
    public override void FixedUpdate(ScriptContext item)
    {
        if (item.GameTick % 13 == 0) ++delivered;
        item.Local.M42 = delivered;
    }
}

// This behaviour deliberately never queries GameTick. Protection must
// come from the engine even if a script never looks at its own clock.
[Script(2903)]
public sealed class Counter : Behaviour,ISaveState
{
    private byte value;
    public uint StateVersion => 1;
    public void ReadState(ref StateReader reader,uint version,ulong savedTick) => value=reader.ReadByte();
    public void WriteState(StateWriter writer) => writer.Write(value);
    public override void FixedUpdate(ScriptContext item) => ++value;
}

internal static class Checkpoints
{
    private static readonly Guid Game = Guid.Parse("164cc56a-3b97-4447-8fa0-e61d08d5fe34");
    private static Project Open(string scene, uint workers = 1, bool scoped = true) =>
        new(scoped ? Game : default,scene,typeof(Mileage).Assembly,true,workers);

    private static void Reject(Action operation, string? text = null)
    {
        try { operation(); }
        catch (Exception e) when (e is ArgumentException or InvalidOperationException)
        {
            if (text != null && !e.ToString().Contains(text,StringComparison.OrdinalIgnoreCase)) throw;
            return;
        }
        throw new InvalidOperationException("Invalid checkpoint operation succeeded");
    }

    private static ulong Digest(Project project) => project.WorldDigest(project.State.Revision);

    private static void Compare(SaveSnapshot a, SaveSnapshot b)
    {
        Check(a.Count == b.Count && a.GameId == b.GameId && a.Tick == b.Tick && a.StoredBytes == b.StoredBytes,
              "Different checkpoint headers");
        for (int i = 0; i < a.Count; ++i)
            Check(a[i].Key == b[i].Key && a[i].Version == b[i].Version &&
                  a[i].Payload.SequenceEqual(b[i].Payload),"Different checkpoint values");
    }

    private static SaveSnapshot Fixture(int bad = 0)
    {
        var builder = new SaveBuilder(bad == 1 ? Guid.NewGuid() : Game,bad == 2 ? ulong.MaxValue : 130,
                                      bad == 3 ? 2 : 3);
        builder.Add(new(2901,1),1,w => w.Write(910u));
        builder.Add(new(2901,bad == 4 ? 3u : 2u),1,w =>
        {
            if (bad == 5) w.Write((byte)1);
            else w.Write(bad == 6 ? 65u : 390u);
            if (bad == 7) w.Write((byte)0);
        });
        if (bad != 3)
            builder.Add(new(2902,1),bad == 8 ? 2u : 1u,w => w.Write(bad == 9 ? -1 : 10));
        return builder.Finish();
    }

    private static void Invalid(string scene, Project game)
    {
        using var unscoped = Open(scene,scoped:false);
        Reject(() => unscoped.Play(unscoped.State.Revision,Fixture()));
        unscoped.Play(unscoped.State.Revision);
        Reject(() => unscoped.CaptureState(unscoped.State.Revision));
        unscoped.Stop(unscoped.State.Revision);
        ulong authored = Digest(game);
        int starts = Mileage.Starts, stops = Mileage.Stops;
        Reject(() => game.CaptureState(game.State.Revision));
        for (int test = 1; test <= 9; ++test)
        {
            int before = Mileage.Reads;
            Reject(() => game.Play(game.State.Revision,Fixture(test)));
            Check(!game.State.Playing && game.SaveParticipants == 0 && authored == Digest(game) &&
                  Mileage.Starts == starts && Mileage.Stops == stops,"Partial restoration escaped into play");
            if (test is 1 or 2 or 3 or 4 or 8) Check(before == Mileage.Reads,"Read before preflight");
        }
        var entries = new DiagnosticEntry[Project.MaxDiagnosticPage];
        game.ReadDiagnostics(0,entries);
        Check(entries.Any(entry => entry.Phase == LogPhase.Bind && entry.ObjectId == 2 && entry.Script == 2901) &&
              entries.Any(entry => entry.Phase == LogPhase.Bind && entry.ObjectId == 1 && entry.Script == 2902),
              "Missing restore diagnostics");
        Mileage.InvalidVersion = true;
        try { Reject(() => game.Play(game.State.Revision),"StateVersion"); }
        finally { Mileage.InvalidVersion = false; }
        var old = game.State.Revision;
        game.Rename(old,1,"Route B");
        Reject(() => game.Play(old,Fixture()));
        game.Undo(game.State.Revision);
        game.Play(game.State.Revision);
        Check(game.Find(1).Local.M41 == 0 && game.Find(1).Local.M42 == 0,"Failed play kept restored data");
        Reject(() => game.Play(game.State.Revision,Fixture()));
        game.Advance(game.State.Revision,7);
        var running = game.State.Revision;
        Reject(() => game.CaptureState(running with { Tick = 6 }));
        Reject(() => game.CaptureState(running,new(2,8192)));
        Reject(() => game.CaptureState(running,new(3,192)));
        var saved = game.CaptureState(running);
        Mileage.ThrowOnWrite = true;
        try { Reject(() => game.CaptureState(running),"script 2901 on object 1"); }
        finally { Mileage.ThrowOnWrite = false; }
        Mileage.Call = () => game.Stop(running);
        try { Reject(() => game.CaptureState(running),"Recursive"); }
        finally { Mileage.Call = null; }
        Check(game.State.Revision == running && game.State.Playing,"Capture error stopped the game");
        Compare(saved,game.CaptureState(running));
        game.Stop(running);
        Check(Digest(game) == authored,"Capture changed the edit world");
        using var empty = Open(scene);
        empty.SetScripts(empty.State.Revision,1,[]);
        empty.SetScripts(empty.State.Revision,2,[]);
        Reject(() => empty.Play(empty.State.Revision,saved));
        empty.Play(empty.State.Revision);
        Reject(() => empty.CaptureState(empty.State.Revision));
    }
    private static void Continuation(string scene, string root, Project reference)
    {
        reference.Play(reference.State.Revision);
        reference.Advance(reference.State.Revision,130);
        var expected = reference.CaptureState(reference.State.Revision);
        ulong point = Digest(reference);
        using var upgraded = Open(scene,4);
        upgraded.Play(upgraded.State.Revision,Fixture());
        Check(Digest(upgraded) == point && upgraded.SaveParticipants == 3 &&
              upgraded.State.Revision.Tick == 0,"Version 1 restore mismatch");
        Compare(expected,upgraded.CaptureState(upgraded.State.Revision));

        var slot = new GameSaveSlot(root,Game,1);
        var writing = slot.CommitAsync(default,expected);
        reference.Advance(reference.State.Revision,218);
        var middle = reference.CaptureState(reference.State.Revision);
        upgraded.Advance(upgraded.State.Revision,218);
        Compare(middle,upgraded.CaptureState(upgraded.State.Revision));
        upgraded.Stop(upgraded.State.Revision);
        var first = writing.GetAwaiter().GetResult();
        var disk = slot.Read();
        Check(first.Revision == disk.Revision,"Checkpoint receipt");
        Compare(expected,disk.Snapshot!);
        Task<SaveReceipt> detached;
        using (var restored = Open(scene,2))
        {
            restored.Play(restored.State.Revision,disk.Snapshot!);
            Check(Digest(restored) == point,"Reopened game lost start poses");
            restored.Advance(restored.State.Revision,218);
            Check(Digest(restored) == Digest(reference),"Simulation diverged after restore");
            var snapshot = restored.CaptureState(restored.State.Revision);
            Compare(middle,snapshot);
            detached = slot.CommitAsync(first.Revision,snapshot);
        }
        var second = detached.GetAwaiter().GetResult();
        var next = slot.Read();
        Check(second.Revision == next.Revision && next.Snapshot!.Tick == 348,"Checkpoint did not survive close");
        using var game = Open(scene,4);
        game.Play(game.State.Revision,next.Snapshot!);
        reference.Advance(reference.State.Revision,10000);
        for (int i = 0; i < 10; ++i) game.Advance(game.State.Revision,1000);
        Compare(reference.CaptureState(reference.State.Revision),game.CaptureState(game.State.Revision));
        var world = Digest(reference);
        Check(world == Digest(game) && game.ScriptAllocatedBytes == 0 && reference.ScriptAllocatedBytes == 0,
              "Resumed gameplay changed state or allocated on the steady path");
        game.Stop(game.State.Revision);
        reference.Stop(reference.State.Revision);
        Check(game.SaveParticipants == 0 && reference.SaveParticipants == 0 && Digest(game) == Digest(reference),
              "Stop retained saved gameplay");
        Console.WriteLine($"Two saved continuations and a v1 upgrade matched 10348 ticks, world={world:x16}, " +
                          "zero allocation in fixed script callbacks");
    }

    private static void Horizon(string empty)
    {
        using var game=Open(empty);
        game.CreateBatch(game.State.Revision,[new NewObject("Clock",Scripts:[2903])]);
        var edit=Digest(game);
        var source=new SaveBuilder(Game,ulong.MaxValue-3,1);
        source.Add(new(2903,1),1,w=>w.Write((byte)6));
        game.Play(game.State.Revision,source.Finish());
        game.Advance(game.State.Revision,2);
        var last=game.CaptureState(game.State.Revision);
        Check(game.RestoredTick==ulong.MaxValue-3 && last.Tick==ulong.MaxValue-1 &&
            last[0].Payload[0]==8,"Incorrect high clock");
        Reject(()=>game.Advance(game.State.Revision,1),"clock is exhausted");
        Check(!game.State.Playing && game.RestoredTick==null && edit==Digest(game),
            "An exhausted game clock leaked into edit mode");
        game.Play(game.State.Revision);
        game.Advance(game.State.Revision,2);
        Check(game.RestoredTick==null && game.CaptureState(game.State.Revision).Tick==2,
            "The exhausted origin survived a new game");
        game.Stop(game.State.Revision);
    }

    private static void MixedOrder(string root)
    {
        // Exercise the full 64-bit owner range, repeated type runs, empty
        // rows and deliberately different script order on each object.
        const int count=521;
        var random=new Random(1776);
        var local=new int[] {1,0,0,0,0,1,0,0,0,0,1,0,0,0,0,1};
        var rows=Enumerable.Range(0,count).Select(i =>
        {
            var id=(i==0 ? 1UL : ulong.MaxValue-(ulong)(i-1)*200003).ToString();
            var scripts=new[] {"2901","2902","2903"};
            random.Shuffle(scripts);
            return new { id, parent="0", name="Test", local, scripts=scripts[..(i%4)] };
        }).ToArray();
        string Write(string file)
        {
            string path=Path.Combine(root,file);
            File.WriteAllText(path,System.Text.Json.JsonSerializer.Serialize(new
            {
                cosmicScene=1, lastId=ulong.MaxValue.ToString(), objects=rows
            }));
            return path;
        }
        using var first=Open(Write("Before.scene.json"));
        first.Play(first.State.Revision);
        first.Advance(first.State.Revision,80);
        var saved=first.CaptureState(first.State.Revision);
        var keys=rows.SelectMany(r=>r.scripts.Select(t=>new SaveKey(ulong.Parse(t),ulong.Parse(r.id)))).Order().ToArray();
        Check(saved.Count==keys.Length,"Missing mixed registrations");
        for (int i=0;i<keys.Length;++i)
            Check(saved[i].Key==keys[i],"Incorrect save owner order");
        random.Shuffle(rows);
        using var second=Open(Write("After.scene.json"));
        second.Play(second.State.Revision,saved);
        Compare(saved,second.CaptureState(second.State.Revision));
        first.Advance(first.State.Revision,20);
        second.Advance(second.State.Revision,20);
        Compare(first.CaptureState(first.State.Revision),second.CaptureState(second.State.Revision));
        Console.WriteLine($"Matched {keys.Length} mixed state bindings after reordering {count} objects");
    }

    private static void Many(string empty, string root)
    {
        using var game = Open(empty,4);
        var chunk = new NewObject[1024];
        for (int i = 0; i < chunk.Length; ++i)
            chunk[i] = new NewObject($"Cart {i}",Scripts:i % 3 == 0 ? [2902,2901] : [2901]);
        for (int i = 0; i < 8; ++i) game.CreateBatch(game.State.Revision,chunk);
        var scene = Path.Combine(root,"Many.scene.json");
        game.SaveNew(game.State.Revision,scene);
        game.Play(game.State.Revision);
        game.Advance(game.State.Revision,120);
        var snapshot = game.CaptureState(game.State.Revision);
        Check(snapshot.Count == 10928,"Missing save participants");
        for (int i = 1; i < snapshot.Count; ++i)
            Check(snapshot[i-1].Key.CompareTo(snapshot[i].Key) < 0,"Checkpoint lost canonical key order");
        using var copy = Open(scene,1);
        copy.Play(copy.State.Revision,snapshot);
        Check(Digest(game) == Digest(copy),"Large initial restore mismatch");
        game.Advance(game.State.Revision,120);
        copy.Advance(copy.State.Revision,120);
        Compare(game.CaptureState(game.State.Revision),copy.CaptureState(copy.State.Revision));
        Check(Digest(game) == Digest(copy) && copy.ScriptAllocatedBytes == 0 && game.ScriptAllocatedBytes == 0,
              "Large continuation mismatch");
        Console.WriteLine($"Restored {snapshot.Count} scripts across 8192 actors and matched all world matrices at tick 240");
    }

    internal static void Run(string directory)
    {
        var root = Directory.CreateDirectory(Path.Combine(directory,"Checkpoints " + Guid.NewGuid().ToString("N"))).FullName;
        var empty = Path.Combine(root,"Empty.scene.json");
        File.WriteAllText(empty,"{\"cosmicScene\":1,\"lastId\":\"0\",\"objects\":[]}");
        SaveMigrationChecks.Run(root,empty);
        var scene = Path.Combine(root,"Delivery.scene.json");
        using (var author = Open(empty))
        {
            author.CreateBatch(author.State.Revision,[
                new NewObject("Route",Scripts:[2902,2901],Fields:[new(2901,1,7)]),
                new NewObject("Cart",ParentIndex:0,Scripts:[2901]),
                new NewObject("Parcel",ParentIndex:1,Local:Matrix4x4.CreateTranslation(0,0,9))]);
            author.SaveNew(author.State.Revision,scene);
        }
        using var game = Open(scene);
        Invalid(scene,game);
        Continuation(scene,root,game);
        Horizon(empty);
        MixedOrder(root);
        Many(empty,root);
        Check(Mileage.Starts == Mileage.Stops,"Unbalanced script lifetime");
        Console.WriteLine("Script restore preflight, 9 invalid saves, clock exhaustion, reentrancy, failures, detached I/O and lifetime checks passed");
    }
}
