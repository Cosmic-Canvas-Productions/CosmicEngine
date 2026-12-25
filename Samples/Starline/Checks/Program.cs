using Cosmic;
using System.Diagnostics;
using System.Numerics;
using System.Reflection;
using System.Runtime.InteropServices;
using System.Security.Cryptography;
using System.Text.Json;

if(args.Length!=3) throw new ArgumentException("Expected a project, new results directory and mode");
var test=new Trial(args[0],args[1]);
test.Run(args[2]);

sealed partial class Trial
{
    internal sealed record Status(int Phase,int Run,int Stars,int Hits,int Score,int Chain,int Best,
        int Lane,bool Won,bool Muted,Vector3 Position,int Jumps,int Crossed);

    private readonly string assets,results,sounds;
    private readonly Assembly game;
    private readonly Guid id;
    private readonly int objects;
    private readonly List<TickInput> input=[];
    private readonly SortedSet<int> marks=[];
    private readonly List<string> trace=["tick,phase,course,stars,hits,score,chain,record,lane,won,muted,x,y,z,jumps,crossed,clip,blend,world,ui,audio,peak,callbackBytes,stepUs,tap"];
    private readonly List<Mark> captures=[];
    private readonly List<double> timings=[];
    private readonly float[] samples=new float[800];
    private long allocated;
    private Project world=null!;
    private FileStream? audio;
    private BinaryWriter motion=null!;
    private Status status=null!;
    private static void Require(bool good,string message)
    {
        if(!good) throw new InvalidDataException(message);
    }

    public Trial(string root,string path)
    {
        if(Path.Exists(path)) throw new IOException("Choose a fresh output directory");
        results=Directory.CreateDirectory(path).FullName;
        root=Path.GetFullPath(root);
        assets=Path.Combine(root,"Assets");
        var exported=File.Exists(Path.Combine(root,"Game.cosmicbuild"));
        // A local API from another kit may still compile. Check the actual
        // assembly loaded by this harness before executing trusted game code.
        using var local=File.OpenRead(Path.Combine(root,exported ? "Cosmic.dll" : "API/Cosmic.dll"));
        using var runtime=File.OpenRead(typeof(Behaviour).Assembly.Location);
        Require(SHA256.HashData(local).AsSpan().SequenceEqual(SHA256.HashData(runtime)),
                "The project and harness need the same Cosmic.dll");
        sounds=exported ? Path.Combine(assets,"Game.caudio") : Path.Combine(assets,"Audio","Game.caudio");
        var assembly=exported ? Path.Combine(root,"Scripts","Game.dll") : Path.Combine(root,"bin","Release","net10.0","Game.dll");
        var manifest=Path.Combine(root,exported ? "Game.cosmicbuild" : "Game.cosmicproject");
        game=Assembly.LoadFrom(assembly);
        id=JsonSerializer.Deserialize<JsonElement>(File.ReadAllText(manifest)).GetProperty("id").GetGuid();
        objects=LoadTrack(Path.Combine(assets,"Game.scene.json"));
    }

    private Project Open(uint workers=4,bool silent=false)
    {
        string source=Path.Combine(assets,"Game.library.json");
        bool editable=File.Exists(source);
        var w=Project.OpenCharacter(id,Path.Combine(assets,"Game.scene.json"),
                        editable ? source : Path.Combine(assets,"Game.cpack"),
                        editable ? null : Path.Combine(assets,"Game.crig"),game,true,workers,poseSlots:1);
        try
        {
            if(!silent)
            {
                w.LoadSounds(sounds);
                Require(w.Sounds!.Clips.Count==16,"Shipped Starline sound catalog changed");
            }
            Require(w.Character!.Clips.Count==5 && w.State.Count==objects,"Missing shipped assets");
            return w;
        }
        catch { w.Dispose(); throw; }
    }

    private static Status Read(Project w)
    {
        var s=w.Observe(w.State.Revision,1,47001);
        Require(s.Length==13 && s[0].Id==1 && s[^1].Id==13,"Unexpected Inspector contract");
        return new(s[0].Integer,s[1].Integer,s[2].Integer,s[3].Integer,s[4].Integer,s[5].Integer,
            s[6].Integer,s[7].Integer,s[8].Boolean,s[9].Boolean,s[10].Vector,s[11].Integer,s[12].Integer);
    }

    private void Step(string? tap=null,Vector2 move=default)
    {
        var buttons=tap==null?default:world.Actions.Sample(null,[tap]);
        input.Add(new(move,buttons));
        long before=world.ScriptAllocatedBytes;
        var rev=world.State.Revision;
        long start=Stopwatch.GetTimestamp();
        world.Advance(rev,1,move,buttons);
        double us=Stopwatch.GetElapsedTime(start).TotalMicroseconds;
        timings.Add(us);
        long delta=world.ScriptAllocatedBytes-before;
        allocated+=delta;
        status=Read(world);
        var s=world.State;
        var ui=world.ReadUI(s.Revision)!.Value;
        Require(world.TryReadAnimation(s.Revision,1,out var actor),"No live performer");
        var pose=actor.Animation;
        Motion(motion,world,status,pose);
        if(audio==null)
        {
            Require(s.GameTick==(ulong)input.Count && ui.Tick==s.GameTick && ui.Commands>0,"Silent frame failed");
            return;
        }
        var meter=world.ReadSound(s.Revision);
        world.ReadSoundSamples(s.Revision,samples);
        audio.Write(MemoryMarshal.AsBytes(samples.AsSpan()));
        Require(s.GameTick==(ulong)input.Count && meter.Ticks==s.GameTick && ui.Tick==s.GameTick &&
                meter.Clipped==0 && meter.Ignored==0 && meter.Last.Stolen==0 && meter.Last.Refused==0 &&
                meter.Last.Submitted==0 && ui.Commands>0 && ui.Buttons>=1,$"Bad frame {input.Count} tick={s.GameTick} {meter} {ui}");
        if(status.Phase==3) Require(pose.Paused,"Held animation advanced");
        var f=status;
        ulong digest=world.WorldDigest(s.Revision);
        trace.Add($"{input.Count},{f.Phase},{f.Run},{f.Stars},{f.Hits},{f.Score},{f.Chain},{f.Best},{f.Lane},"+
            $"{f.Won},{f.Muted},{f.Position.X:R},{f.Position.Y:R},{f.Position.Z:R},{f.Jumps},{f.Crossed},"+
            $"{pose.To.Clip},{pose.Weight:R},{digest:x16},{ui.Hash:x16},{meter.Hash:x16},{meter.Peak:R},{delta},{us:F2},{tap}");
        if(marks.Contains(input.Count)) captures.Add(Inspect(world));
    }

    private void SaveRoute()
    {
        File.WriteAllLines(Path.Combine(results,"Trace.csv"),trace);
        List<object> commands=[];
        for(int i=0;i<input.Count;)
        {
            var step=input[i];
            int j=i+1;
            while(j<input.Count && input[j].Move==step.Move && input[j].Buttons==new ButtonInput(step.Buttons.Held)) ++j;
            string[] Names(ulong mask)=>world.Actions.Buttons.Where(key=>(mask&(1ul<<(key.Id-1)))!=0).Select(key=>key.Name).ToArray();
            commands.Add(new{ticks=j-i,horizontal=step.Move.X,vertical=step.Move.Y,
                held=Names(step.Buttons.Held),taps=Names(step.Buttons.Pulses)});
            i=j;
        }
        File.WriteAllText(Path.Combine(results,"Input.json"),JsonSerializer.Serialize(commands)+"\n");
    }

    internal void Run(string mode)
    {
        CultureInfoSetup();
        if(mode=="silent")
        {
            // Validate the authored route and sample contacts without a bank.
            using var track=new BinaryWriter(File.Open(Path.Combine(results,"Motion.bin"),FileMode.CreateNew));
            motion=track;
            using var test=Open(silent:true);
            world=test;
            test.Play(test.State.Revision);
            Trip("clean");
            Require(allocated==0,$"Silent callbacks allocated {allocated} bytes");
            ulong digest=test.WorldDigest(test.State.Revision);
            InputReplay.Capture(test.Actions,input.ToArray(),digest).SaveNew(Path.Combine(results,"Starline.creplay"));
            Console.WriteLine($"Silent route {input.Count} ticks, {status} world {digest:x16} and {allocated} script bytes");
            return;
        }
        using var pcm=File.Open(Path.Combine(results,"Run.f32"),FileMode.CreateNew);
        using var keys=new BinaryWriter(File.Open(Path.Combine(results,"Motion.bin"),FileMode.CreateNew));
        motion=keys;
        using var trial=Open();
        audio=pcm;
        world=trial;
        trial.Play(trial.State.Revision);
        try
        {
            status=Read(world);
            Require(status is { Phase:0,Run:0,Stars:0,Hits:0 } && world.AnimationCount==1,"Unexpected menu");
            Require(world.HitTestUI(world.State.Revision,1280,720,251,535)==1,"Wrong start control");
            captures.Add(Inspect(world));
            if(mode is "clean" or "resume" or "pause" or "miss" or "late" or "arrival")
                Trip(mode);
            else if(mode=="practice") Practice();
            else if(mode=="controls") Controls();
            else throw new ArgumentException(mode);
            var replay=InputReplay.Capture(world.Actions,input.ToArray(),world.WorldDigest(world.State.Revision));
            replay.SaveNew(Path.Combine(results,"Starline.creplay"));
            timings.Sort();
            double At(double q)=>timings[(int)Math.Round(q*(timings.Count-1))];
            Console.WriteLine($"{mode} {input.Count} ticks, {status} world {replay.ExpectedWorld:x16}, {allocated} script bytes");
            Console.WriteLine($"Advance p50 {At(.5)} us, p95 {At(.95)} us, p99 {At(.99)} us, worst {timings[^1]} us");
            Require(allocated==0,"Managed allocations in fixed updates");
            pcm.Flush();
            if(mode is "resume" or "pause" or "practice" or "controls") RoundTrips(replay);
            if(mode=="arrival") Arrivals();
        }
        finally
        {
            SaveRoute();
            if(trial.State.Playing) trial.Stop(trial.State.Revision);
        }
    }

    private static void CultureInfoSetup() =>
        System.Globalization.CultureInfo.CurrentCulture=System.Globalization.CultureInfo.InvariantCulture;
}
