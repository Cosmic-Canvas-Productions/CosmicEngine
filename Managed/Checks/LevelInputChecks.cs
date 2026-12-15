using Cosmic;
using static Checks.Program;

namespace Checks;

// Check the raw input stream against independently computed edges.
// Include a real release at entry, a held action, a pulse while held,
// and a fresh press on the first update after a change of scene.
[Script(8047)]
public sealed class BoundaryInput : Behaviour
{
    internal const ulong High=1UL<<63,All=High|1;
    internal static int Starts,Stops,Steps;
    internal static bool RejectArrival,RejectStop,Constant;
    private uint room;

    internal static ButtonInput At(ulong tick)
    {
        if (tick==0) return default;
        if (Constant) return new(All);
        return (tick%12) switch
        {
            1 or 2=>new(All),
            3=>new(All,High),
            4=>new(1),
            5=>new(High),
            6=>new(High,1),
            7=>new(High,High),
            8=>default,
            9=>new(1),
            10=>new(High),
            11=>new(High,1),
            _=>new(All)
        };
    }

    public override void OnStart(ScriptContext item)
    {
        room=item.Levels.Current;
        if (item.Buttons.Sample!=default || item.Buttons.Pressed(1) || item.Buttons.Released(64))
            throw new InvalidOperationException("Startup consumed a gameplay sample");
        if (room==1 && RejectArrival && item.GameTick==3)
            throw new InvalidOperationException("Failed provisional startup");
        ++Starts;
    }

    public override void FixedUpdate(ScriptContext item)
    {
        ++Steps;
        ulong tick=item.GameTick;
        var sample=At(tick);
        var previous=At(tick-1);
        Check(item.Buttons.Sample==sample,"Action sample changed on a level boundary");
        CheckAction(item,1,1,sample,previous);
        CheckAction(item,64,High,sample,previous);
        if (tick%3==0 && tick<36)
        {
            if (!item.Levels.TryEnter(room==0 ? 1u : 0u)) throw new InvalidOperationException("Missed entry");
        }
        else if (tick%3==1 && tick<34 && tick!=1)
        {
            if (!item.Levels.TryPrepare(room==0 ? 1u : 0u)) throw new InvalidOperationException("Missed prefetch");
        }
        item.Local.M41+=(item.Buttons.Pressed(1) ? 1 : 0)+(item.Buttons.Pressed(64) ? 2 : 0);
        item.Local.M42+=(item.Buttons.Released(1) ? 1 : 0)+(item.Buttons.Released(64) ? 2 : 0);
        item.Local.M43+=(item.Buttons.Down(1) ? 1 : 0)+(item.Buttons.Down(64) ? 2 : 0);
    }

    private static void CheckAction(ScriptContext item,int id,ulong bit,ButtonInput sample,ButtonInput previous)
    {
        bool held=(sample.Held&bit)!=0, prior=(previous.Held&bit)!=0, pulse=(sample.Pulses&bit)!=0;
        if (item.Buttons.Down(id)!=held || item.Buttons.Pressed(id)!=(pulse || held && !prior) ||
            item.Buttons.Released(id)!=(pulse || !held && prior))
            throw new InvalidOperationException($"Action {id} diverged at game tick {item.GameTick}, local {item.Time.Tick} " +
                $"(was held={prior}, held={held}, pulse={pulse}, pressed={item.Buttons.Pressed(id)}, released={item.Buttons.Released(id)})");
    }

    public override void OnStop()
    {
        ++Stops;
        if (room==0 && RejectStop)
        {
            RejectStop=false;
            throw new InvalidOperationException("Failed previous cleanup");
        }
    }
}

internal static partial class LevelChecks
{
    internal static void BoundaryButtons(string directory)
    {
        string root=Directory.CreateDirectory(Path.Combine(directory,"Inputs-"+Guid.NewGuid().ToString("N"))).FullName;
        var empty=Path.Combine(root,"Empty.scene.json");
        var home=Path.Combine(root,"Game.scene.json");
        var file=Path.Combine(Directory.CreateDirectory(Path.Combine(root,"Levels")).FullName,"1.scene.json");
        File.WriteAllText(empty,"""{"cosmicScene":1,"lastId":"0","objects":[]}""");
        using (var edit=new Project(empty,Scripts))
        {
            edit.CreateBatch(edit.State.Revision,[new("A",Camera:new(1.05f),Scripts:[8047])]);
            edit.SaveNew(edit.State.Revision,home);
            edit.Rename(edit.State.Revision,1,"B");
            edit.SaveNew(edit.State.Revision,file);
        }
        File.WriteAllText(Path.Combine(root,"Game.levels.json"),
            """{"cosmicLevels":1,"levels":[{"id":1,"name":"Arrival"}]}""");
        using var game=new Project(home,Scripts,true);
        Revision Now()=>game.State.Revision;
        var input=Enumerable.Range(1,36).Select(i=>new TickInput(default,BoundaryInput.At((ulong)i))).ToArray();
        void Run(int from,int to)
        {
            for (int i=from;i<to;++i)
                game.Advance(Now(),1,input[i].Move,input[i].Buttons);
        }
        game.Play(Now());
        Run(0,input.Length);
        Check(game.State is { GameTick:36,LevelId:1 } && BoundaryInput.Starts==12 &&
            game.ScriptAllocatedBytes==0,"Bad scene or allocation on input transitions");
        var hash=game.WorldDigest(Now());
        var replay=InputReplay.Capture(game.Actions,input,hash);
        game.Stop(Now());
        for (int split=0;split<=36;++split)
        {
            game.Play(Now());
            if (split==0) game.AdvanceReplay(Now(),replay);
            else
            {
                game.AdvanceRecorded(Now(),replay,split);
                if (split<36) game.AdvanceRecorded(Now(),replay,36-split);
            }
            Check(game.WorldDigest(Now())==hash && game.State.GameTick==36,"A recorded edge changed");
            game.Stop(Now());
        }

        // Failed startup keeps the old input history. Failed cleanup
        // belongs to the old scene after the destination has committed.
        foreach (bool startup in new[]{true,false})
        {
            BoundaryInput.RejectArrival=startup;
            BoundaryInput.RejectStop=!startup;
            game.Play(Now());
            Run(0,3);
            Check(game.LastLevelVisit?.Result==(startup ? LevelResult.StartupFailed : LevelResult.CleanupFailed),
                "Failure injection missed the transition");
            Run(3,36);
            game.Stop(Now());
        }
        BoundaryInput.RejectArrival=false;
        BoundaryInput.Constant=true;
        game.Play(Now());
        game.Advance(Now(),36,default,new ButtonInput(BoundaryInput.All));
        ulong constant=game.WorldDigest(Now());
        game.Stop(Now());
        for (int size=1;size<=36;++size)
        {
            game.Play(Now());
            long start=System.Diagnostics.Stopwatch.GetTimestamp();
            TickInput held=new(default,new(BoundaryInput.All));
            while (game.State.GameTick<36 || game.State.EnteringLevel.HasValue)
            {
                var state=game.State;
                uint ticks=state.EnteringLevel.HasValue ? 0u : (uint)Math.Min((ulong)size,36-state.GameTick);
                var done=game.AdvanceLive(state.Revision,ticks,held);
                Check(done.Ticks<=ticks && game.State.GameTick==state.GameTick+done.Ticks,
                    "Polling consumed an extra button sample");
                if (System.Diagnostics.Stopwatch.GetElapsedTime(start).TotalSeconds>30)
                    throw new TimeoutException("Timed out receiving a held action");
                if (done.Waiting) Thread.Yield();
            }
            Check(game.WorldDigest(Now())==constant && game.ScriptAllocatedBytes==0,"Held action replay diverged");
            game.Stop(Now());
        }
        BoundaryInput.Constant=false;
        Check(BoundaryInput.Starts==BoundaryInput.Stops && BoundaryInput.Steps==77*36,"Missing action or script lifetime");
        Console.WriteLine($"Level input passed 37 replay splits, 36 live batch sizes, two failed entries, " +
            $"{BoundaryInput.Steps} steps and {BoundaryInput.Stops} stops, hash={hash:x16}.");
    }
}
