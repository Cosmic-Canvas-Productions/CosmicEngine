using Cosmic;
using System.Diagnostics;
using static Checks.Program;

namespace Checks;

[Script(8121)]
public sealed class AudioConductor : Behaviour
{
    public override void OnStart(ScriptContext item)
    {
        Check(item.Sound is { Available:true, Catalog.Voices:8 },"Missing audio bank in script");
        var sound=item.Sound;
        sound.Play(2,true,.7f,-.5f,SoundBus.Music,230,1677,317);
        sound.Volume(SoundBus.Effects,.9f);
        sound.OneShot(ulong.MaxValue,.4f);
    }

    public override void FixedUpdate(ScriptContext item)
    {
        var sound=item.Sound;
        switch (item.GameTick%36)
        {
            case 2: sound.Adjust(.8f,.3f,2901); break;
            case 6: sound.Pause(); break;
            case 8: sound.Resume(); break;
            case 11: sound.Master(.65f,1200); break;
            case 15: sound.OneShot(ulong.MaxValue,.7f,-.4f,SoundBus.Interface,200,7,9); break;
            case 16: sound.Adjust(.3f,1,421); break;
            case 20: sound.Stop(917); break;
            case 23: sound.Play(ulong.MaxValue,true,.75f,1,SoundBus.Music,200,2177); break;
            case 26: sound.Play(2,true,.8f,-.7f,SoundBus.Music,210,1200); break;
            case 32: sound.Volume(SoundBus.Music,.4f,930); break;
            case 33: sound.Master(1); break;
        }
    }
}

// Exercise a script key with the exact same type as the mixer record.
[Script(4294967297)]
public sealed class SoundWitness : Behaviour,ISaveState
{
    private ulong ticks;
    public uint StateVersion=>1;
    public void WriteState(StateWriter writer)=>writer.Write(ticks);
    public void ReadState(ref StateReader reader,uint version,ulong savedTick)
    {
        ticks=reader.ReadUInt64();
        Check(ticks==savedTick,"Sound script clock");
    }
    public override void FixedUpdate(ScriptContext item)
    {
        ++ticks;
        if (ticks%7==5) item.Sound.OneShot(2,.1f,.3f);
    }
}

[Script(8122)]
public sealed class BrokenSound : Behaviour
{
    public override void FixedUpdate(ScriptContext item)
    {
        item.Sound.OneShot(2);
        if (item.GameTick==2) item.Sound.Play(77);
    }
}

[Script(8123)]
public sealed class SoundBurst : Behaviour
{
    public override void FixedUpdate(ScriptContext item)
    {
        for (int i=0;i<1024;++i) item.Sound.OneShot(2);
        if (item.GameTick==2) item.Sound.Master(0);
    }
}

internal static partial class SoundChecks
{
    private static readonly Guid Game=Guid.Parse("60fc19a7-71a7-4e51-9de8-176ed584552d");
    private static Project Open(string scene,string? bank=null,uint workers=1)
    {
        var project=new Project(Game,scene,typeof(AudioConductor).Assembly,true,workers);
        try
        {
            if (bank!=null) project.LoadSounds(bank);
            return project;
        }
        catch { project.Dispose(); throw; }
    }

    private static void Equal(SaveSnapshot a,SaveSnapshot b)
    {
        Check(a.GameId==b.GameId && a.Tick==b.Tick && a.Count==b.Count,"Audio checkpoint header mismatch");
        for (int i=0;i<a.Count;++i)
            Check(a[i].Key==b[i].Key && a[i].Version==b[i].Version && a[i].Payload.SequenceEqual(b[i].Payload),
                  "Audio save changed after a restart");
    }

    private static ulong Hash(ReadOnlySpan<float> samples)
    {
        ulong result=14695981039346656037UL;
        foreach (float sample in samples)
        {
            Check(float.IsFinite(sample) && Math.Abs(sample)<=1,"Bad output sample");
            result=unchecked((result^BitConverter.SingleToUInt32Bits(sample))*1099511628211UL);
        }
        return result;
    }

    private static void Session(string dir)
    {
        string empty=Path.Combine(dir,"Empty.json"), scene=Path.Combine(dir,"Score.json");
        string bank=Path.Combine(dir,"Game.caudio");
        File.WriteAllText(empty,"{\"cosmicScene\":1,\"lastId\":\"0\",\"objects\":[]}");
        using var main=Open(empty);
        Reject(()=>main.StartSoundOutput());
        Reject(()=>main.LoadSounds(Path.Combine(dir,"Bad.caudio")));
        Check(main.Sounds==null,"Damaged bank changed the project");
        main.LoadSounds(bank);
        Reject(()=>main.StartSoundOutput(),"offline");
        Reject(()=>main.LoadSounds(bank));
        Check(main.SoundOutput==null,"Opened a physical device during offline checks");
        main.CreateBatch(main.State.Revision,[new NewObject("Music",Scripts:[8121]),
            new NewObject("Percussion",Scripts:[4294967297])]);
        main.SaveNew(main.State.Revision,scene);
        main.ReloadScripts(main.State.Revision,typeof(AudioConductor).Assembly);
        Reject(()=>main.ReadSound(main.State.Revision));
        main.Play(main.State.Revision);
        var start=main.State.Revision;
        Reject(()=>main.ReadSoundSamples(start,new float[800]));
        const int steps=48;
        var saves=new SaveSnapshot[steps+1];
        var reports=new SoundReport[steps+1];
        var samples=new float[steps+1][];
        ulong hash=14695981039346656037UL;
        for (int i=0;i<=steps;++i)
        {
            if (i!=0) main.Advance(main.State.Revision,1);
            var stamp=main.State.Revision;
            var report=reports[i]=main.ReadSound(stamp);
            if (i!=0)
            {
                var block=samples[i]=new float[800];
                main.ReadSoundSamples(stamp,block);
                Check(report.Last.BlockHash==Hash(block),"A rendered audio block changed before publication");
                hash=unchecked((hash^report.Last.BlockHash)*1099511628211UL);
            }
            Check(report.Hash==hash && report.Ticks==(ulong)i && report.Last.Submitted==0 &&
                  report.Ignored==0 && report.Last.Refused==0,"Audio report mismatch");
            var snapshot=saves[i]=main.CaptureState(stamp);
            Check(snapshot.Count==2 && snapshot.GameStateCount==0 && snapshot[0].Key==new SaveKey(4294967297,0) &&
                  snapshot[1].Key==new SaveKey(4294967297,2),"Audio record order");
        }
        Reject(()=>main.ReadSound(start));
        Reject(()=>main.ReadSoundSamples(main.State.Revision,new float[799]));
        Check(main.ScriptAllocatedBytes==0 && reports[^1].Peak>.3f && reports[^1].Last.Started>5,
              "Sound callbacks allocated or failed to start");
        using var copy=Open(scene,bank,4);
        var buffer=new float[800];
        int pairs=0;
        for (int i=0;i<=steps;++i)
        {
            copy.Play(copy.State.Revision,saves[i]);
            Equal(saves[i],copy.CaptureState(copy.State.Revision));
            Reject(()=>copy.ReadSoundSamples(copy.State.Revision,buffer));
            for (int t=i+1;t<=steps;++t)
            {
                copy.Advance(copy.State.Revision,1);
                var stamp=copy.State.Revision;
                copy.ReadSoundSamples(stamp,buffer);
                Check(buffer.AsSpan().SequenceEqual(samples[t]) && copy.ReadSound(stamp)==reports[t],
                      "A resumed audio block differs from uninterrupted playback");
                Equal(saves[t],copy.CaptureState(stamp));
                ++pairs;
            }
            Check(copy.ScriptAllocatedBytes==0,"Restored callbacks allocated");
            copy.Stop(copy.State.Revision);
        }
        copy.Play(copy.State.Revision);
        copy.Advance(copy.State.Revision,steps);
        Check(copy.ReadSound(copy.State.Revision)==reports[^1],"Batched audio changed the sequence");
        Equal(saves[^1],copy.CaptureState(copy.State.Revision));
        copy.Stop(copy.State.Revision);
        var good=saves[5];
        using (var extended=Open(scene,Path.Combine(dir,"Extended.caudio")))
        {
            Check(extended.InspectCheckpointCapacity(extended.State.Revision).Records==2,"Mixer missing from save preflight");
            Reject(()=>extended.Play(extended.State.Revision,good.ForRestore(RestoreOptions.Compatible)));
            extended.Play(extended.State.Revision,good.ForRestore(RestoreOptions.ResetSound));
            Check(extended.Restoration is { SavedSoundDiscarded:true,SoundInitialized:true,RecordsRead:1 } &&
                extended.ReadSound(extended.State.Revision).Ticks==5,"Mixer reset discarded gameplay or lost the clock");
            extended.Advance(extended.State.Revision,1);
            var resumed=extended.CaptureState(extended.State.Revision);
            Check(resumed[1].Open().ReadUInt64()==6 && extended.ReadSound(extended.State.Revision).Last.Active>0,
                "The replacement mixer missed startup commands or stopped the simulation");
            extended.Stop(extended.State.Revision);
            extended.Play(extended.State.Revision,resumed);
            Equal(resumed,extended.CaptureState(extended.State.Revision));
            extended.Stop(extended.State.Revision);
        }
        var noBank=new SaveBuilder(Game,good.Tick,1);
        noBank.Add(good[1].Key,good[1].Version,w=>w.WriteBytes(good[1].Payload));
        var silent=noBank.Finish();
        Reject(()=>copy.Play(copy.State.Revision,silent));
        copy.Play(copy.State.Revision,silent.ForRestore(RestoreOptions.Compatible));
        Check(copy.Restoration is { SoundInitialized:true,SavedSoundDiscarded:false } &&
            copy.ReadSound(copy.State.Revision).Ticks==good.Tick,"Adding a bank changed the clock");
        copy.Advance(copy.State.Revision,1);
        copy.Stop(copy.State.Revision);
        foreach (int offset in new[]{0,32,36,40,52,good[0].Payload.Length-1})
        {
            var damaged=good[0].Payload.ToArray();
            if (offset==32) System.Buffers.Binary.BinaryPrimitives.WriteUInt32LittleEndian(damaged.AsSpan(32),uint.MaxValue);
            else damaged[offset]^=1;
            var builder=new SaveBuilder(Game,good.Tick,2);
            builder.Add(good[0].Key,1,w=>w.WriteBytes(damaged));
            builder.Add(good[1].Key,1,w=>w.WriteBytes(good[1].Payload));
            var invalid=builder.Finish();
            Reject(()=>copy.Play(copy.State.Revision,invalid));
            Check(!copy.State.Playing,"Damaged audio checkpoint entered play");
        }
        copy.Play(copy.State.Revision,saves[15]);
        copy.Advance(copy.State.Revision,steps-15);
        Equal(saves[^1],copy.CaptureState(copy.State.Revision));
        copy.Stop(copy.State.Revision);
        main.Stop(main.State.Revision);
        Console.WriteLine($"Audio session passed {steps+1} restarts, {pairs} blocks, {pairs*800} samples, hash {hash:x16}");

        using var bare=new Project(Game,empty);
        bare.LoadSounds(bank);
        bare.Play(bare.State.Revision);
        bare.Advance(bare.State.Revision,15);
        Check(bare.ReadSound(bare.State.Revision).Ticks==15 && bare.CaptureState(bare.State.Revision).Count==1,
              "A silent game lost the audio clock");
        var full=bare.CaptureState(bare.State.Revision);
        bare.Stop(bare.State.Revision);
        using (var smaller=Open(empty,Path.Combine(dir,"Smaller.caudio")))
        {
            Reject(()=>smaller.Play(smaller.State.Revision,full.ForRestore(RestoreOptions.Compatible)));
            smaller.Play(smaller.State.Revision,full.ForRestore(RestoreOptions.ResetSound));
            smaller.Advance(smaller.State.Revision,1);
            Check(smaller.ReadSound(smaller.State.Revision).Ticks==16,"Voice pool reset desynchronized the mixer");
            smaller.Stop(smaller.State.Revision);
        }
        using (var removed=Open(empty))
        {
            removed.CreateBatch(removed.State.Revision,[new("Marker"),new("Witness",Scripts:[4294967297])]);
            Reject(()=>removed.Play(removed.State.Revision,good.ForRestore(RestoreOptions.Compatible)));
            removed.Play(removed.State.Revision,good.ForRestore(RestoreOptions.ResetSound));
            Equal(silent,removed.CaptureState(removed.State.Revision));
            removed.Stop(removed.State.Revision);
        }
        Failures(copy);
        Timed(main);
    }

    private static void Failures(Project game)
    {
        game.SetScripts(game.State.Revision,2,[]);
        foreach (ulong script in new ulong[]{8122,8123})
        {
            game.SetScripts(game.State.Revision,1,[script]);
            game.Play(game.State.Revision);
            game.Advance(game.State.Revision,1);
            var before=game.ReadSound(game.State.Revision);
            if (script==8123)
                Check(before.Last.Started==1024 && before.Last.Stolen==1016 && before.Last.Active==8,
                      "Voice capacity was not enforced");
            Reject(()=>game.Advance(game.State.Revision,1),script==8122 ? "sound" : "command limit");
            Check(!game.State.Playing && game.LastSound==before,"Invalid script update reached the mixer");
        }
        game.SetScripts(game.State.Revision,1,[8121]);
        game.SetScripts(game.State.Revision,2,[2004]);
        var old=game.LastSound;
        game.Play(game.State.Revision);
        Reject(()=>game.Advance(game.State.Revision,1),"Nonfinite");
        Check(!game.State.Playing && game.LastSound==old,"Invalid transform published an audio block");
        game.SetScripts(game.State.Revision,2,[]);
        game.Play(game.State.Revision);
        game.Advance(game.State.Revision,3);
        Check(game.LastSound?.Ticks==3,"Post-failure audio did not recover");
        game.Stop(game.State.Revision);
        Console.WriteLine("Failed script, 1024 command boundary, invalid transform and recovery passed");
    }

    private static void Timed(Project game)
    {
        game.Play(game.State.Revision);
        game.Advance(game.State.Revision,4096);
        long started=Stopwatch.GetTimestamp();
        long bytes=GC.GetAllocatedBytesForCurrentThread();
        var stamp=game.State.Revision;
        for (int i=0;i<16384;++i)
        {
            game.Advance(stamp,1);
            stamp=game.State.Revision;
            if (game.ReadSound(stamp).Ticks!=stamp.Tick) throw new Exception("Clock drift");
        }
        bytes=GC.GetAllocatedBytesForCurrentThread()-bytes;
        var time=Stopwatch.GetElapsedTime(started);
        Console.WriteLine($"16384 committed sound steps took {time.TotalMilliseconds:F3} ms, {bytes} managed bytes");
        Check(game.ScriptAllocatedBytes==0 && bytes==0,"Steady audio steps allocated");
        game.Stop(game.State.Revision);
    }
}
