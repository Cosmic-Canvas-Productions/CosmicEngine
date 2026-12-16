using Cosmic;
using System.Diagnostics;
using static Checks.Program;

namespace Checks;

[Script(8046)]
public sealed class Passenger : Behaviour
{
    internal static int Started,Stopped,Updates,Taps,Owner;
    public override void OnStart(ScriptContext item)
    {
        Check(Owner==Environment.CurrentManagedThreadId,"Level started on the loading worker");
        Check(item.Buttons.Sample==default,"A held action arrived during startup");
        ++Started;
        // No prefetch. Exercise the first real lookup on the entry tick.
    }

    public override void FixedUpdate(ScriptContext item)
    {
        ++Updates;
        if (item.GameTick==3) Check(item.Levels.TryEnter(1),"Could not enter");
        bool arrived=item.GameTick>3;
        Check(item.Levels.Current==(arrived ? 1u : 0u) && item.Move.X==(arrived ? 1 : -1),
            "Wrong destination or input");
        Check(item.Buttons.Down(1) && item.Buttons.Pressed(1)==(item.GameTick==1) &&
            !item.Buttons.Released(1),"A held action was lost or repeated after loading");
        if (item.Buttons.Pressed(64))
        {
            ++Taps;
            Check(item.GameTick==4 && item.Time.Tick==1 && item.Buttons.Released(64),
                "A tap crossed the wrong tick");
        }
        item.Local.M41+=item.Move.X;
    }

    public override void OnStop() => ++Stopped;
}

internal static partial class LevelChecks
{
    // Run this entry point on the main thread of its own process. Take
    // the only worker out of service before Play. An independent timeout
    // releases it even if a future regression blocks a live call.
    private static void WithBlockedWorker(Action test)
    {
        Check(!Thread.CurrentThread.IsThreadPoolThread,"Use a separate application thread");
        ThreadPool.GetMinThreads(out int minimum,out int minIo);
        ThreadPool.GetMaxThreads(out int maximum,out int maxIo);
        using var busy=new ManualResetEventSlim();
        using var release=new ManualResetEventSlim();
        using var done=new ManualResetEventSlim();
        bool timedOut=false;
        try
        {
            Check(ThreadPool.SetMinThreads(1,minIo) && ThreadPool.SetMaxThreads(1,maxIo),
                "Could not isolate the level worker");
            Check(ThreadPool.QueueUserWorkItem(_=>
            {
                busy.Set();
                timedOut=!release.Wait(30000);
                done.Set();
            }),"Could not occupy the level worker");
            if (!busy.Wait(30000)) throw new TimeoutException("Level worker never started");
            test();
        }
        finally
        {
            release.Set();
            if (busy.IsSet) done.Wait();
            ThreadPool.SetMaxThreads(maximum,maxIo);
            ThreadPool.SetMinThreads(minimum,minIo);
        }
        Check(!timedOut,"A live call blocked on a worker");
    }

    internal static void Live(string directory)
    {
        string root=Directory.CreateDirectory(Path.Combine(directory,"Held-"+Guid.NewGuid().ToString("N"))).FullName;
        var empty=Path.Combine(root,"Empty.scene.json");
        var home=Path.Combine(root,"Game.scene.json");
        var file=Path.Combine(Directory.CreateDirectory(Path.Combine(root,"Levels")).FullName,"1.scene.json");
        File.WriteAllText(empty,"""{"cosmicScene":1,"lastId":"0","objects":[]}""");
        using (var edit=new Project(empty,Scripts))
        {
            edit.CreateBatch(edit.State.Revision,[new("Home",Camera:new(1.05f),Scripts:[8046])]);
            edit.SaveNew(edit.State.Revision,home);
            edit.Rename(edit.State.Revision,1,"Arrival");
            edit.SaveNew(edit.State.Revision,file);
        }
        File.WriteAllText(Path.Combine(root,"Game.levels.json"),
            """{"cosmicLevels":1,"levels":[{"id":1,"name":"Arrival"}]}""");
        using var game=new Project(home,Scripts,true);
        Revision Now()=>game.State.Revision;
        game.SetProfile(Now(),game.ReadProfile(0,[]).Version,ProfileMode.Scripts,true);
        Passenger.Owner=Environment.CurrentManagedThreadId;
        TickInput prior=new(new(-1,0),new(1)),after=new(new(1,0),new(1,1UL<<63));
        Revision Begin()
        {
            game.Play(Now());
            var before=Now();
            var prefix=game.AdvanceLive(before,12,prior);
            var held=game.State;
            Check(prefix is { Ticks:3, Waiting:true } && prefix.Revision==held.Revision &&
                held is { LevelId:0,EnteringLevel:1,RunTick:3 } && held.Revision.Tick==3 &&
                game.LastLevelVisit==null && game.Find(1).World.M41==-3,"A live batch ran through a hold");
            Reject<InvalidOperationException>(()=>game.AdvanceLive(before,0),"Stale");
            Reject<InvalidOperationException>(()=>game.PrepareLevel(held.Revision,"{}"u8),"already entering");
            return prefix.Revision;
        }
        const int probes=65536;
        long bytes=0;
        double milliseconds=0;
        WithBlockedWorker(()=>
        {
            var stamp=Begin();
            var frozen=game.State;
            ulong hash=game.WorldDigest(stamp);
            long start=Stopwatch.GetTimestamp();
            bytes=GC.GetAllocatedBytesForCurrentThread();
            for (int i=0;i<probes;++i)
            {
                var poll=game.AdvanceLive(stamp,(uint)(i&7),after);
                Check(poll.Ticks==0 && poll.Waiting && poll.Revision==stamp,"A waiting call advanced time or accepted input");
            }
            bytes=GC.GetAllocatedBytesForCurrentThread()-bytes;
            milliseconds=Stopwatch.GetElapsedTime(start).TotalMilliseconds;
            Check(game.State==frozen && game.WorldDigest(stamp)==hash && game.ReadProfile(0,[]).Latest==3 &&
                Passenger.Updates==3 && Passenger.Taps==0 && Passenger.Started==1 && Passenger.Stopped==0,
                "The pending read changed the current world or clock");
        });
        Check(bytes==0,"Polling allocated "+bytes);
        var heldStamp=Now();
        long started=Stopwatch.GetTimestamp();
        while (game.AdvanceLive(heldStamp,0).Waiting)
        {
            if (Stopwatch.GetElapsedTime(started).TotalSeconds>10) throw new TimeoutException("Level did not resume");
            Thread.Yield();
        }
        Check(game.State is { LevelId:1,EnteringLevel:null,RunTick:3 } && Now().Tick==0 &&
            Now().Generation!=heldStamp.Generation && game.Find(1).Name=="Arrival" &&
            game.ReadProfile(0,[]).Latest==3 && game.LastLevelVisit?.Result==LevelResult.Entered,
            "The activation consumed a tick");
        var arrival=game.LastLevelVisit!.Value;
        VerifyTimes(arrival);
        Check(arrival.Timing is { LeadMilliseconds:0, WorkerRan:true, WorkerMilliseconds:>0 },
            "The blocked entry did not measure a direct worker request");
        Reject<InvalidOperationException>(()=>game.AdvanceLive(heldStamp,1,after),"Stale");
        var resumed=game.AdvanceLive(Now(),9,after);
        Check(resumed.Ticks==9 && !resumed.Waiting && game.State.RunTick==12 &&
            game.Find(1).World.M41==9 && Passenger.Taps==1 && Passenger.Updates==12 &&
            game.ReadProfile(0,[]).Latest==12 && game.ScriptAllocatedBytes==0,"Bad input after loading");
        ulong final=game.WorldDigest(Now());
        game.Stop(Now());
        Check(Passenger.Started==2 && Passenger.Stopped==2 && game.Find(1).Name=="Home","Leaked an active world");

        // A paused host may step synchronously at the same revision or
        // close the game before polling. Both paths own worker teardown.
        WithBlockedWorker(()=>Begin());
        game.Advance(Now(),9,after.Move,after.Buttons);
        Check(game.WorldDigest(Now())==final && Passenger.Taps==2,"A synchronous step diverged");
        game.Stop(Now());
        WithBlockedWorker(()=>Begin());
        game.Stop(Now());
        Check(game.State is { Playing:false,EnteringLevel:null } && Passenger.Started==5 &&
            Passenger.Stopped==5 && game.LastLevelVisit==null,"Stop entered an unwanted destination");
        game.Play(Now());
        var inputs=new TickInput[12];
        Array.Fill(inputs,prior,0,3);
        Array.Fill(inputs,new TickInput(after.Move,new(1)),3,9);
        inputs[3]=after;
        Check(game.AdvanceReplay(Now(),InputReplay.Capture(game.Actions,inputs,final))==final &&
            Passenger.Taps==3,"The live recording did not replay");
        game.Stop(Now());
        Console.WriteLine($"Held level passed {probes} polls in {milliseconds:F3} ms, {bytes} owner bytes, " +
            $"three tap deliveries, {Passenger.Started} starts, {Passenger.Stopped} stops, route={final:x16}");
    }
}
