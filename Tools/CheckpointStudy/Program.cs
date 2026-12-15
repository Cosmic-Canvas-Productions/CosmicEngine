using Cosmic;
using System.Diagnostics;
using System.Globalization;
using System.Numerics;
using System.Reflection;

// Independent application linked to the public engine API. All files are
// private to this experiment. Keep timing, validation and reporting separate.
CultureInfo.CurrentCulture = CultureInfo.InvariantCulture;
if (args.Length != 5)
    throw new ArgumentException("Expected a new folder, instance count, layout, warmup count and repeats");
string output = Path.GetFullPath(args[0]);
int n = int.Parse(args[1]), warm = int.Parse(args[3]), repeats = int.Parse(args[4]);
bool mixed = args[2] == "striped";
if (n < 1 || n > 65536 || (!mixed && args[2] != "ordered") || warm < 2 || warm > 100 ||
    repeats < 1 || repeats > 1000 || Directory.Exists(output) || File.Exists(output))
    throw new ArgumentException("Invalid checkpoint study or existing output");
Directory.CreateDirectory(output);
var id = Guid.Parse("cd13ed6c-dd41-43d8-b7d7-1b3ac79b9f82");
var slot = new GameSaveSlot(output,id,1);
var assembly = Assembly.GetExecutingAssembly();
string empty = Path.Combine(output,"Empty.json");
File.WriteAllText(empty,"""{"cosmicScene":1,"lastId":"0","objects":[]}""");
string source = Path.Combine(output,"Study.scene.json");
using (var created = new Project(id,empty,assembly))
{
    for (int first = 0; first < n; first += 1024)
    {
        var items = new NewObject[Math.Min(1024,n-first)];
        for (int i = 0; i < items.Length; ++i)
        {
            ulong type = mixed ? 1 + ((ulong)(first+i) * 5 + 3) % 8 : 1;
            items[i] = new NewObject($"Item {first+i}",Scripts:[type]);
        }
        created.CreateBatch(created.State.Revision,items);
    }
    created.SaveNew(created.State.Revision,source);
}

using var uninterrupted = new Project(id,source,assembly,true,1);
using var paused = new Project(id,source,assembly,true,4);
using var verifier = new Project(id,source,assembly,true,4);
var samples = new Result[repeats+warm];
var revision = slot.Read().Revision;
uninterrupted.Play(uninterrupted.State.Revision);
paused.Play(paused.State.Revision);
if (paused.SaveParticipants != n || uninterrupted.SaveParticipants != n)
    throw new InvalidDataException("A script was not registered");
for (int i = 0; i < samples.Length; ++i)
{
    // One world keeps advancing without interruption. A second one is
    // stopped and resumed after every write. The verifier measures an
    // ordinary play with the same object and behaviour constructors.
    uninterrupted.Advance(uninterrupted.State.Revision,4);
    paused.Advance(paused.State.Revision,3);
    var play = paused.State.Revision;
    var start = Clock.Start();
    var snapshot = paused.CaptureState(play);
    var capture = start.Stop();
    start = Clock.Start();
    var repeated = paused.CaptureState(play);
    var again = start.Stop();
    if (snapshot.Tick != (ulong)i*4+3 || snapshot.Count != n || snapshot.StoredBytes != 96+56*n)
        throw new InvalidDataException("Unexpected file layout or clock");
    start = Clock.Start();
    var receipt = slot.Commit(revision,snapshot);
    var commit = start.Stop();
    revision = receipt.Revision;
    if (receipt.SyncPending || receipt.CleanupPending || revision.Latest != (ulong)i+1 || revision.Recovered)
        throw new IOException("Slot publication pending");
    start = Clock.Start();
    var read = slot.Read();
    var load = start.Stop();
    if (read.Revision != revision || read.Snapshot is not { } resume || resume.Tick != snapshot.Tick ||
        resume.Count != n || resume.GameId != id || resume.StoredBytes != snapshot.StoredBytes)
        throw new InvalidDataException("Read returned the wrong generation");
    for (int j = 0; j < n; ++j)
    {
        var expected = snapshot[j];
        var actual = resume[j];
        var repeat = repeated[j];
        if (repeat.Key != expected.Key || repeat.Version != expected.Version ||
            !repeat.Payload.SequenceEqual(expected.Payload))
            throw new InvalidDataException("A repeated capture changed the saved state");
        if (actual.Key != expected.Key || actual.Version != expected.Version ||
            !actual.Payload.SequenceEqual(expected.Payload))
            throw new InvalidDataException("Save data did not round-trip");
    }
    ulong before = paused.WorldDigest(play);
    if (paused.ScriptAllocatedBytes != 0) throw new InvalidOperationException("Fixed callback allocated");
    paused.Stop(play);

    var fresh = verifier.State.Revision;
    start = Clock.Start();
    verifier.Play(fresh);
    var ordinary = start.Stop();
    verifier.Stop(verifier.State.Revision);

    var ready = paused.State.Revision;
    start = Clock.Start();
    paused.Play(ready,resume);
    var restore = start.Stop();
    if (paused.State.Revision.Tick != 0 || paused.WorldDigest(paused.State.Revision) != before)
        throw new InvalidDataException("Startup failed to restore poses");
    var replay = paused.State.Revision;
    start = Clock.Start();
    paused.Advance(replay,1);
    var step = start.Stop();
    ulong world = paused.WorldDigest(paused.State.Revision);
    if (paused.ScriptAllocatedBytes != 0 || uninterrupted.ScriptAllocatedBytes != 0 ||
        world != uninterrupted.WorldDigest(uninterrupted.State.Revision))
        throw new InvalidDataException("Continuation diverged or fixed callback allocated");
    samples[i] = new(i,world,revision.Digest,snapshot.StoredBytes,capture,again,commit,load,ordinary,restore,step);
}
paused.Stop(paused.State.Revision);
uninterrupted.Stop(uninterrupted.State.Revision);

using var csv = new StreamWriter(File.Open(Path.Combine(output,"Samples.csv"),FileMode.CreateNew));
csv.WriteLine("InstanceCount,Layout,Iteration,Warm,StoredBytes,World,Digest,Phase,Milliseconds,ThreadBytes,Gen0,Gen1,Gen2");
foreach (var s in samples)
{
    void Line(string phase,Cost cost) =>
        csv.WriteLine($"{n},{args[2]},{s.Iteration},{(s.Iteration<warm?1:0)},{s.StoredBytes},{s.World:x16},"+
                      $"{s.Digest},{phase},{cost.Ms:F6},{cost.Bytes},{cost.Zero},{cost.One},{cost.Two}");
    Line("Capture",s.Capture);
    Line("Repeat",s.Repeat);
    Line("Commit",s.Commit);
    Line("Read",s.Read);
    Line("Play",s.Ordinary);
    Line("Restore",s.Restore);
    Line("ResumeTick",s.Tick);
}
Console.WriteLine($"{n} {args[2]} instances, {samples.Length} saves, {samples[^1].StoredBytes} bytes, " +
    $"world {samples[^1].World:x16}, {uninterrupted.ScriptAllocatedBytes} managed bytes in uninterrupted callbacks");

readonly record struct Clock(int Zero,int One,int Two,long Bytes,long Begin)
{
    public static Clock Start()=>new(GC.CollectionCount(0),GC.CollectionCount(1),GC.CollectionCount(2),
        GC.GetAllocatedBytesForCurrentThread(),Stopwatch.GetTimestamp());
    public Cost Stop()
    {
        long end = Stopwatch.GetTimestamp();
        long bytes = GC.GetAllocatedBytesForCurrentThread()-Bytes;
        return new(Stopwatch.GetElapsedTime(Begin,end).TotalMilliseconds,bytes,
            GC.CollectionCount(0)-Zero,GC.CollectionCount(1)-One,GC.CollectionCount(2)-Two);
    }
}
readonly record struct Cost(double Ms,long Bytes,int Zero,int One,int Two);
readonly record struct Result(int Iteration,ulong World,string Digest,int StoredBytes,
    Cost Capture,Cost Repeat,Cost Commit,Cost Read,Cost Ordinary,Cost Restore,Cost Tick);

// Twenty-four bytes of evolving data. Restore must recover the pose and
// the hidden sequence used for the next update. Clock origin matters.
public abstract class Tracker : Behaviour,ISaveState
{
    private ulong owner, tick, sequence;
    public uint StateVersion => 1;
    public void ReadState(ref StateReader reader,uint version,ulong savedTick)
    {
        owner = reader.ReadUInt64();
        tick = reader.ReadUInt64();
        sequence = reader.ReadUInt64();
        if (version != 1 || tick != savedTick) throw new InvalidDataException("Invalid counter");
    }
    public void WriteState(StateWriter writer)
    {
        writer.Write(owner);
        writer.Write(tick);
        writer.Write(sequence);
    }
    private void Place(ScriptContext item)
    {
        item.Local.M41 = (short)sequence * (1f/1024);
        item.Local.M42 = (short)(sequence>>16) * (1f/1024);
        item.Local.M43 = (short)(sequence>>32) * (1f/1024);
    }
    public override void OnStart(ScriptContext item)
    {
        if (!item.RestoredTick.HasValue)
        {
            owner = item.ObjectId;
            sequence = owner+17;
        }
        if (item.ObjectId != owner || item.GameTick != tick) throw new InvalidDataException("Wrong script owner");
        Place(item);
    }
    public override void FixedUpdate(ScriptContext item)
    {
        if (++tick != item.GameTick) throw new InvalidDataException("Wrong tick");
        sequence = unchecked(BitOperations.RotateLeft(sequence,17)*0x9e3779b97f4a7c15ul + owner + tick);
        Place(item);
    }
}
[Script(1)] public sealed class Tracker1 : Tracker { }
[Script(2)] public sealed class Tracker2 : Tracker { }
[Script(3)] public sealed class Tracker3 : Tracker { }
[Script(4)] public sealed class Tracker4 : Tracker { }
[Script(5)] public sealed class Tracker5 : Tracker { }
[Script(6)] public sealed class Tracker6 : Tracker { }
[Script(7)] public sealed class Tracker7 : Tracker { }
[Script(8)] public sealed class Tracker8 : Tracker { }
