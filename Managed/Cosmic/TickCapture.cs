using System.Globalization;
using System.Text;

namespace Cosmic;

// A bounded, portable trace. No script data, user strings, paths or
// memory addresses are recorded. Reading a file never calls native code.
public sealed class TickCapture
{
    private const int MaxBytes = 2*1024*1024;
    private const string Header =
        "CosmicTickProfile,Sequence,Generation,Tick,Mode,FailedStage,TotalNs,PrepareNs,DispatchNs,CommitNs,"+
        "CheckpointNs,Bindings,Rows,Changes,Sparse,Measured,FixedNs,PhysicsNs,AfterNs,ManagedBytes,"+
        "SlowObject,SlowScript,SlowPhase,SlowNs,HeapObject,HeapScript,HeapPhase,HeapBytes,Simulated,"+
        "Bodies,Active,Suspended,Commands,ContactEvents,MembershipChanges,ScratchPeak";
    private static readonly UTF8Encoding Encoding = new(false,true);
    private static readonly CultureInfo Inv=CultureInfo.InvariantCulture;
    private readonly TickSample[] records;
    public ReadOnlySpan<TickSample> Samples=>records;
    public TickStatistics Statistics { get; }

    public TickCapture(ReadOnlySpan<TickSample> samples)
    {
        if (samples.Length is 0 or > Project.ProfileHistory)
            throw new ArgumentOutOfRangeException(nameof(samples),"Choose from one to 2,048 samples");
        records=samples.ToArray();
        Statistics=Validate(records);
    }

    private TickCapture(TickSample[] data)
    {
        records=data;
        Statistics=Validate(records);
    }

    private static TickStatistics Validate(ReadOnlySpan<TickSample> data)
    {
        static bool Identity(LogPhase phase,ulong id,ulong script,ulong cost)=>
            phase switch
            {
                LogPhase.None=>id==0 && script==0 && cost==0,
                LogPhase.FixedUpdate or LogPhase.AfterPhysics or LogPhase.GameUI=>id!=0 && script!=0,
                _=>false
            };
        ulong previous=0;
        foreach (ref readonly var t in data)
        {
            ref readonly var m=ref t.Callbacks;
            if (t.Sequence==0 || (previous!=0 && t.Sequence-1!=previous) ||
                t.Generation==0 || t.Tick==0 || t.Mode is not (ProfileMode.Phases or ProfileMode.Scripts) ||
                (uint)t.FailedStage>(uint)TickStage.Checkpoint || t.Changes>t.Rows ||
                m.Active>m.Bodies || m.Suspended>m.Bodies-m.Active || m.HeapBytes>m.ManagedBytes ||
                !Identity(m.SlowPhase,m.SlowObject,m.SlowScript,m.SlowNs) ||
                !Identity(m.HeapPhase,m.HeapObject,m.HeapScript,m.HeapBytes) ||
                (m.HeapPhase!=LogPhase.None && m.HeapBytes==0) ||
                (t.Mode!=ProfileMode.Scripts && (m.SlowPhase!=LogPhase.None || m.HeapPhase!=LogPhase.None)) ||
                (!m.Simulated && (m.Bodies!=0 || m.ContactEvents!=0 || m.MembershipChanges!=0 ||
                    m.ScratchPeak!=0 || m.AfterNs!=0 || m.SlowPhase==LogPhase.AfterPhysics ||
                    m.HeapPhase==LogPhase.AfterPhysics)) ||
                (!m.Measured && (m.Simulated || m.FixedNs!=0 || m.PhysicsNs!=0 || m.ManagedBytes!=0 ||
                    m.SlowPhase!=LogPhase.None || m.Commands!=0)))
                throw new InvalidDataException("Inconsistent tick metrics or capture sequence");
            previous=t.Sequence;
        }
        try { return TickStatistics.Calculate(data); }
        catch (OverflowException error) { throw new InvalidDataException("Allocation total is too large",error); }
    }

    // Write everything next to the destination and publish once. Keep an
    // existing trace intact even if two processes choose the same name.
    public void SaveNew(string path)
    {
        path=CheckDestination(path);
        string temporary=Path.Combine(Path.GetDirectoryName(path)!,"Cosmic-ticks-"+Guid.NewGuid().ToString("N")+".tmp");
        bool owned=false;
        try
        {
            using (var stream=new FileStream(temporary,FileMode.CreateNew,FileAccess.Write,FileShare.None))
            {
                owned=true;
                using (var writer=new StreamWriter(stream,Encoding,16384,true))
                {
                    writer.WriteLine(Header);
                    foreach (ref readonly var tick in records.AsSpan()) Write(writer,tick);
                }
                stream.Flush(true);
            }
            File.Move(temporary,path,false);
            owned=false;
        }
        finally { if (owned) File.Delete(temporary); }
    }

    internal static string CheckDestination(string path)
    {
        path=Path.GetFullPath(path);
        if (!string.Equals(Path.GetExtension(path),".csv",StringComparison.OrdinalIgnoreCase) ||
            !Directory.Exists(Path.GetDirectoryName(path)) ||
            Path.GetFileName(path).IndexOfAny(Path.GetInvalidFileNameChars())>=0)
            throw new ArgumentException("Supply a new tick profile CSV in an existing directory");
        if (File.Exists(path) || Directory.Exists(path))
            throw new IOException("Choose a new file for the tick profile");
        return path;
    }

    private static void Write(TextWriter writer,in TickSample t)
    {
        ref readonly var m=ref t.Callbacks;
        static string U(ulong n)=>n.ToString(Inv);
        static string B(bool v)=>v ? "1" : "0";
        writer.WriteLine(string.Join(',',"1",U(t.Sequence),U(t.Generation),U(t.Tick),t.Mode.ToString(),t.FailedStage.ToString(),
            U(t.TotalNs),U(t.PrepareNs),U(t.DispatchNs),U(t.CommitNs),U(t.CheckpointNs),U(t.Bindings),U(t.Rows),
            U(t.Changes),B(t.Sparse),B(m.Measured),U(m.FixedNs),U(m.PhysicsNs),U(m.AfterNs),U(m.ManagedBytes),
            U(m.SlowObject),U(m.SlowScript),m.SlowPhase.ToString(),U(m.SlowNs),U(m.HeapObject),U(m.HeapScript),
            m.HeapPhase.ToString(),U(m.HeapBytes),B(m.Simulated),U(m.Bodies),U(m.Active),U(m.Suspended),U(m.Commands),
            U(m.ContactEvents),U(m.MembershipChanges),U(m.ScratchPeak)));
    }

    public static TickCapture Load(string path)
    {
        using var stream=new FileStream(path,FileMode.Open,FileAccess.Read,FileShare.Read);
        if (stream.Length is <=0 or >MaxBytes) throw new InvalidDataException("Invalid tick profile size");
        using var reader=new StreamReader(stream,Encoding,false,16384,true);
        if (reader.ReadLine()!=Header) throw new InvalidDataException("Expected a Cosmic tick profile CSV");
        var samples=new TickSample[Project.ProfileHistory];
        int count=0;
        while (reader.ReadLine() is { } line)
        {
            if (count==samples.Length || line.Length>1024)
                throw new InvalidDataException("Tick profile exceeds its record limit");
            samples[count++]=Parse(line);
        }
        if (count==0) throw new InvalidDataException("Empty tick profile");
        if (count!=samples.Length) Array.Resize(ref samples,count);
        return new(samples);
    }

    private static TickSample Parse(string line)
    {
        string[] fields=line.Split(',',37);
        if (fields.Length!=36 || fields[0]!="1") throw new InvalidDataException("Invalid tick profile version or record");
        static InvalidDataException Bad(int i)=>new("Invalid tick profile column "+(i+1).ToString(Inv));
        ulong U(int i)
        {
            string s=fields[i];
            if (s.Length is 0 or >20 || (s.Length>1 && s[0]=='0') ||
                s.AsSpan().ContainsAnyExceptInRange('0','9') ||
                !ulong.TryParse(s,NumberStyles.None,Inv,out var value))
                throw Bad(i);
            return value;
        }
        uint Small(int i)
        {
            ulong value=U(i);
            return value<=uint.MaxValue ? (uint)value : throw Bad(i);
        }
        bool Bit(int i)=>fields[i] switch { "0"=>false,"1"=>true,_=>throw Bad(i) };
        LogPhase Phase(int i)=>fields[i] switch
        {
            "None"=>LogPhase.None,"FixedUpdate"=>LogPhase.FixedUpdate,
            "AfterPhysics"=>LogPhase.AfterPhysics,"GameUI"=>LogPhase.GameUI,_=>throw Bad(i)
        };
        var mode=fields[4] switch
        {
            "Phases"=>ProfileMode.Phases,"Scripts"=>ProfileMode.Scripts,_=>throw Bad(4)
        };
        var failed=fields[5] switch
        {
            "Complete"=>TickStage.Complete,"Prepare"=>TickStage.Prepare,"Dispatch"=>TickStage.Dispatch,
            "Commit"=>TickStage.Commit,"Checkpoint"=>TickStage.Checkpoint,_=>throw Bad(5)
        };
        var m=new CallbackMetrics
        {
            flags=(Bit(15) ? 1u : 0u)|(Bit(28) ? 2u : 0u),
            fixedNs=U(16),physicsNs=U(17),afterNs=U(18),managedBytes=U(19),
            slowObject=U(20),slowScript=U(21),slowPhase=Phase(22),slowNs=U(23),
            heapObject=U(24),heapScript=U(25),heapPhase=Phase(26),heapBytes=U(27),
            bodies=Small(29),active=Small(30),suspended=Small(31),commands=Small(32),
            events=Small(33),membership=Small(34),scratch=Small(35)
        };
        var tick=new TickSample(U(1),U(2),U(3),mode,failed,U(7),U(8),U(9),U(10),Small(11),Small(12),Small(13),Bit(14),m);
        try
        {
            ulong total=checked(tick.PrepareNs+tick.DispatchNs+tick.CommitNs+tick.CheckpointNs);
            ulong managed=checked(m.FixedNs+m.PhysicsNs+m.AfterNs);
            // The native and managed timers round their readings separately.
            if (total!=U(6) || (managed>tick.DispatchNs && managed-tick.DispatchNs>4) ||
                (m.SlowNs>managed && m.SlowNs-managed>4))
                throw new InvalidDataException("Inconsistent tick durations");
        }
        catch (OverflowException error) { throw new InvalidDataException("Tick duration is too large",error); }
        return tick;
    }
}
