using Cosmic;
using System.Buffers.Binary;
using System.Runtime.CompilerServices;
using static Checks.Program;

namespace Checks;

[Script(8081)]
public sealed class Choreographer : AnimatedBehaviour
{
    private ulong count;
    protected override uint StateVersion=>2;
    protected override void WriteState(StateWriter writer) => writer.Write(count);
    protected override void ReadState(ref StateReader reader,uint version,ulong savedTick)
    {
        if (version!=2 || (count=reader.ReadUInt64())!=savedTick)
            throw new InvalidDataException("Animation component lost its fields");
    }

    public override void OnStart(ScriptContext item)
    {
        if (item.IsRestoring) return;
        var a=item.Animation;
        Check(a.Current.Stopped && a.TryFadeOut(1),"Invalid initial state");
        try { a.Seek(100); throw new Exception("Seek on rest pose"); }
        catch (InvalidOperationException) { }
        try { a.Play(-1); throw new Exception("Negative clip"); }
        catch (ArgumentOutOfRangeException) { }
        try { a.Play(4096); throw new Exception("Invalid slot"); }
        catch (ArgumentOutOfRangeException) { }
        try { a.TryCrossFade(0,0); throw new Exception("Zero duration"); }
        catch (ArgumentOutOfRangeException) { }
        Check(a.Current.Stopped,"Failed command changed playback");
        a.Play(0);
    }

    public override void FixedUpdate(ScriptContext item)
    {
        Check(++count==item.GameTick,"Animation game clock");
        var a=item.Animation;
        switch (count)
        {
            case 3: Check(a.TryCrossFade(1,8,false,2),"Start crossfade"); break;
            case 4:
                var initial=a.Current;
                Check(!a.TryCrossFade(2,9) && !a.TryFadeOut(4) && initial==a.Current,"Interrupted two-way blend");
                break;
            case 5: a.Pause(); break;
            case 7: a.Pause(); break;
            case 8: a.Seek(500); break;
            case 11: a.Resume(); break;
            case 17: a.Resume(); break;
            case 21: Check(a.TryFadeOut(3),"Start fade out"); break;
            case 25: a.Play(4095,true,(1ul<<54)+3); break;
            case 26: a.Pause(); a.Seek(ulong.MaxValue-1); break;
            case 27: a.Resume(); break;
            case 30: a.Stop(); a.Pause(); break;
            case 32: Check(a.TryCrossFade(2,4),"Start fade in"); break;
            case 34: a.Play(3); break;
            case 38: a.Pause(); break;
            case 39: Check(a.TryCrossFade(0,4),"Fade while paused"); break;
            case 41: a.Resume(); break;
        }
    }
}

[Script(8082)]
public sealed class Dancer : AnimatedBehaviour
{
    public override void OnStart(ScriptContext item)
    {
        if (!item.IsRestoring) item.Animation.Play((int)(item.ObjectId%3),true,item.ObjectId*7);
    }

    public override void FixedUpdate(ScriptContext item)
    {
        var a=item.Animation;
        var time=a.Current.To;
        if (time.Tick!=item.GameTick+item.ObjectId*7 || time.Clip!=(int)(item.ObjectId%3))
            throw new InvalidOperationException("Animation state crossed owners");
    }
}

[Script(8083)]
public sealed class Unrelated : Behaviour
{
    public override void OnStart(ScriptContext item)
    {
        try { item.Animation.Play(0); }
        catch (InvalidOperationException) { return; }
        throw new InvalidOperationException("An unrelated component changed a neighbouring clock");
    }
}

internal static partial class AnimationChecks
{
    private static readonly Guid Game=Guid.Parse("388985b9-430c-4d04-bcba-9e2dddf3858b");
    private static Project Open(string scene,uint workers=1) => new(Game,scene,typeof(Dancer).Assembly,true,workers);
    private static void Reject(Action operation,string? detail=null)
    {
        try { operation(); }
        catch (Exception e) when (e is ArgumentException or InvalidOperationException or InvalidDataException)
        {
            if (detail!=null && !e.ToString().Contains(detail,StringComparison.OrdinalIgnoreCase)) throw;
            return;
        }
        throw new InvalidOperationException("Accepted an invalid animation operation");
    }

    private static void Verify(in AnimationSample a,int from,ulong first,int to,ulong second,
                               uint elapsed=0,uint ticks=0,bool paused=false,bool loop=true)
    {
        Check(a.From.Clip==from && a.From.Tick==first && a.To.Clip==to && a.To.Tick==second &&
              a.ElapsedTicks==elapsed && a.FadeTicks==ticks && a.Paused==paused && a.Fading==(ticks!=0) &&
              a.Stopped==(ticks==0 && to<0) && a.To.Loop==(loop && to>=0),"Unexpected animation sample");
        double t=ticks==0 ? 1 : (double)elapsed/ticks;
        Check(Math.Abs(a.Weight-(3*t*t-2*t*t*t))<1e-7,"Wrong blend weight");
    }

    private static void Expected(in AnimationSample a,uint tick)
    {
        switch (tick)
        {
            case <3: Verify(a,-1,0,0,tick); break;
            case <8: Verify(a,0,Math.Min(5u,tick),1,Math.Min(4u,tick-1),Math.Min(2u,tick-3),8,tick>=5,false); break;
            case <17:
                uint more=Math.Max(11u,tick)-11;
                Verify(a,0,5+more,1,500+more,2+more,8,tick<11,false);
                break;
            case <21: Verify(a,-1,0,1,506+tick-17,loop:false); break;
            case <24: Verify(a,1,510+tick-21,-1,0,tick-21,3); break;
            case 25: Verify(a,-1,0,4095,(1ul<<54)+3); break;
            case 26 or 27: Verify(a,-1,0,4095,ulong.MaxValue-1,paused:tick==26); break;
            case 28 or 29: Verify(a,-1,0,4095,ulong.MaxValue); break;
            case 24 or 30 or 31: Verify(a,-1,0,-1,0); break;
            case <34: Verify(a,-1,0,2,tick-32,tick-32,4); break;
            case <39: Verify(a,-1,0,3,tick-34,paused:tick==38); break;
            case <45:
                uint elapsed=Math.Max(41u,tick)-41;
                Verify(a,3,4+elapsed,0,elapsed,elapsed,4,tick<41);
                break;
            default: Verify(a,-1,0,0,tick-41); break;
        }
    }

    private static void Read(Project game,uint tick)
    {
        var state=game.State;
        Span<AnimatedObject> row=stackalloc AnimatedObject[3];
        row.Clear();
        Check(state.GameTick==tick && game.AnimationCount==2 &&
              game.ReadAnimations(state.Revision,row)==2 && row[2]==default,"Unexpected animation batch");
        Check(row[0].ObjectId==1 && row[0].ScriptId==8081 && row[1].ObjectId==3 && row[1].ScriptId==8082,
              "Animation binding order");
        Check(!game.TryReadAnimation(state.Revision,2,out _),"Missing animation lookup");
        Check(game.TryReadAnimation(state.Revision,1,out var one) && one==row[0],"First animation lookup");
        Check(game.TryReadAnimation(state.Revision,3,out var other) && other==row[1],"Last animation lookup");
        Expected(one.Animation,tick);
        Verify(other.Animation,-1,0,0,tick+21);
    }

    private static void Match(SaveSnapshot a,SaveSnapshot b)
    {
        Check(a.Tick==b.Tick && a.Count==b.Count && a.GameId==b.GameId,"Save headers differ");
        for (int i=0;i<a.Count;++i)
            Check(a[i].Key==b[i].Key && a[i].Version==b[i].Version && a[i].Payload.SequenceEqual(b[i].Payload),
                  "Reading or restoring changed saved bytes");
    }

    private static void Restores(string scene)
    {
        using var main=Open(scene);
        using var copy=Open(scene,4);
        var edit=main.State.Revision;
        Reject(()=>main.ReadAnimations(edit,[]));
        Check(main.ScriptTypes.Single(t=>t.Id==8081).Animated && !main.ScriptTypes.Single(t=>t.Id==8083).Animated,
              "Script metadata");
        main.Play(edit);
        var start=main.State.Revision;
        var small=new AnimatedObject[1];
        Reject(()=>main.ReadAnimations(start,small));
        Check(small[0]==default,"Partial animation output");
        const int steps=54;
        var saves=new SaveSnapshot[steps+1];
        var digests=new ulong[steps+1];
        for (uint tick=0;tick<=steps;++tick)
        {
            if (tick!=0) main.Advance(main.State.Revision,1);
            Read(main,tick);
            saves[tick]=main.CaptureState(main.State.Revision);
            digests[tick]=main.WorldDigest(main.State.Revision);
        }
        Check(digests.Distinct().Count()==steps+1,"Moving only a clip failed to change the replay digest");
        Reject(()=>main.TryReadAnimation(start,1,out _));
        Check(main.ScriptAllocatedBytes==0,"Fixed animation commands allocated");
        main.Stop(main.State.Revision);
        Check(main.AnimationCount==0,"Animation survived stop");
        for (uint begin=0;begin<=steps;++begin)
        {
            copy.Play(copy.State.Revision,saves[begin]);
            for (uint t=begin;t<=steps;++t)
            {
                if (begin!=t) copy.Advance(copy.State.Revision,1);
                Read(copy,t);
                Match(saves[t],copy.CaptureState(copy.State.Revision));
                Check(digests[t]==copy.WorldDigest(copy.State.Revision),"Restored animation changed the replay digest");
            }
            Check(copy.ScriptAllocatedBytes==0,"Resumed animation allocated");
            copy.Stop(copy.State.Revision);
        }
        Corrupt(copy,saves[6]);
        copy.Play(copy.State.Revision);
        Read(copy,0);
        copy.Stop(copy.State.Revision);
    }

    private static void Corrupt(Project game,SaveSnapshot good)
    {
        void Invalid(byte[] first)
        {
            var next=new SaveBuilder(Game,good.Tick,2);
            next.Add(good[0].Key,2,w=>w.WriteBytes(first));
            next.Add(good[1].Key,1,w=>w.WriteBytes(good[1].Payload));
            var broken=next.Finish();
            Reject(()=>game.Play(game.State.Revision,broken));
            Check(!game.State.Playing && game.AnimationCount==0,"Failed restore retained animation data");
        }
        byte[] source=good[0].Payload.ToArray();
        Check(source.Length==48 && good[1].Payload.Length==40,"Unexpected save layout");
        for (int n=0;n<source.Length;++n) Invalid(source[..n]);
        Invalid([..source,0]);
        foreach ((int offset,byte value) in new (int,byte)[]{(0,2),(1,7),(9,0),(10,255),(11,2),
                 (20,0),(21,255),(22,255),(31,8),(35,0),(39,2),(40,0)})
        {
            var broken=source.ToArray();
            broken[offset]=value;
            Invalid(broken);
        }
    }

    private static void Wide(string empty)
    {
        using var game=Open(empty);
        game.CreateBatch(game.State.Revision,[new NewObject("Clock",Scripts:[8082])]);
        game.Play(game.State.Revision);
        var bytes=game.CaptureState(game.State.Revision)[0].Payload.ToArray();
        game.Stop(game.State.Revision);
        const ulong tick=(1ul<<60)+855;
        var builder=new SaveBuilder(Game,tick,1);
        builder.Add(new(8082,1),1,w=>w.WriteBytes(bytes));
        game.Play(game.State.Revision,builder.Finish());
        game.Advance(game.State.Revision,513);
        Check(game.TryReadAnimation(game.State.Revision,1,out var item) &&
            item.Animation.To.Tick==tick+520,"64-bit local clip time");
        game.Stop(game.State.Revision);
        BinaryPrimitives.WriteUInt64LittleEndian(bytes.AsSpan(1),tick+1);
        var future=new SaveBuilder(Game,tick,1);
        future.Add(new(8082,1),1,w=>w.WriteBytes(bytes));
        Reject(()=>game.Play(game.State.Revision,future.Finish()));
    }

    [MethodImpl(MethodImplOptions.AggressiveOptimization)]
    private static void Measure(Project game,Revision stamp,AnimatedObject[] target)
    {
        long before=GC.GetAllocatedBytesForCurrentThread();
        ulong seen=0;
        for (int i=0;i<256;++i)
        {
            int n=game.ReadAnimations(stamp,target);
            seen+=target[n-1].Animation.To.Tick;
        }
        long bytes=GC.GetAllocatedBytesForCurrentThread()-before;
        Check(seen==256ul*(128+4096*7) && bytes==0,"Animation sampling allocated or returned stale data");
    }

    private static void Many(string empty)
    {
        using var game=Open(empty,4);
        var chunk=new NewObject[1024];
        for (int i=0;i<chunk.Length;++i) chunk[i]=new NewObject($"Dancer {i}",Scripts:[8082]);
        for (int i=0;i<4;++i) game.CreateBatch(game.State.Revision,chunk);
        var buffer=new AnimatedObject[4096];
        foreach (var mode in new[]{ProfileMode.Off,ProfileMode.Phases,ProfileMode.Scripts})
        {
            game.SetProfile(game.State.Revision,game.ReadProfile(0,[]).Version,mode,true);
            game.Play(game.State.Revision);
            game.Advance(game.State.Revision,128);
            Check(game.ScriptAllocatedBytes==0,"Crowd callbacks allocated");
            var stamp=game.State.Revision;
            Check(game.ReadAnimations(stamp,buffer)==buffer.Length,"Missing actors");
            Measure(game,stamp,buffer);
            for (int i=0;i<buffer.Length;++i)
                Check(buffer[i].ObjectId==(uint)i+1 && buffer[i].Animation.To.Tick==128+7ul*((uint)i+1),"Crowd lookup");
            game.Stop(stamp);
        }
    }

    internal static void Run(string output)
    {
        string folder=Directory.CreateDirectory(Path.Combine(output,"Animation-"+Guid.NewGuid().ToString("N"))).FullName;
        string empty=Path.Combine(folder,"Empty.json"), scene=Path.Combine(folder,"Stage.json");
        File.WriteAllText(empty,"{\"cosmicScene\":1,\"lastId\":\"0\",\"objects\":[]}");
        using (var game=Open(empty))
        {
            game.CreateBatch(game.State.Revision,[new NewObject("Leader",Scripts:[8083,8081]),
                new NewObject("Lights",Scripts:[8083]), new NewObject("Dancer",Scripts:[8082])]);
            game.SaveNew(game.State.Revision,scene);
            game.SetScripts(game.State.Revision,1,[8081,8083,8082]);
            Reject(()=>game.Play(game.State.Revision),"single animation controller");
            Check(!game.State.Playing && game.AnimationCount==0,"Ambiguous binding leaked");
        }
        Restores(scene);
        Wide(empty);
        Many(empty);
        Console.WriteLine("Animation commands, all 55 restore boundaries, 1540 resumed samples, corrupt saves, "+
            "4096 actors and 3145728 allocation-free reads across three profile modes passed");
    }
}
