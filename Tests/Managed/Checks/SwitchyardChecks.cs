using Cosmic;
using System.Globalization;
using System.Numerics;
using System.Reflection;
using System.Runtime.Loader;
using static Checks.Program;

namespace Checks;

// Drive the compiled game as a consumer. This project has no references
// to the game's assembly, track generator or the native module.
internal static partial class SwitchyardChecks
{
    private static readonly int[] Periods = [144,60,61,143,300,121];
    private const string Manifest = "132312132123";

    private static int Target(int pattern, int order)
    {
        int route = Manifest[order]-'1';
        if (pattern >= 3) route = 2-route;
        return (route+pattern)%3+1;
    }

    private static int Choice(int pattern, int order)
    {
        int target = Target(pattern,order);
        return (pattern != 0 && (order+pattern)%3 == 0) ? target%3+1 : target;
    }

    private static TickInput[] Inputs(GameActions actions, int pattern)
    {
        int period = Periods[pattern];
        var inputs = new TickInput[15*period];
        for (int i=0; i<inputs.Length; ++i)
        {
            int order = Math.Clamp(i/period-1,0,11);
            float vertical = 2-Choice(pattern,order);
            // The first game uses the documented route. The others
            // deliberately select the wrong track until the last tick.
            if (pattern != 0 && (i+1)%period != 0) vertical = vertical==0 ? -.75f : -.5f;
            inputs[i] = new(new(0,vertical), i==0 ? actions.Sample(taps:["Dispatch"]) : default);
        }
        return inputs;
    }

    private sealed class Board
    {
        private readonly ulong[] carts = new ulong[12], flags = new ulong[12];
        private readonly ulong indicator, hand;
        private readonly ulong[] drums = new ulong[3];
        internal ulong Drum(int index) => drums[index];
        internal ulong Indicator => indicator;
        internal ulong Cart(int slot) => carts[slot];
        internal Board(Project game)
        {
            for (uint i=0; i<game.State.Count; ++i)
            {
                var obj = game.At(i);
                foreach (var script in obj.Scripts)
                {
                    if (script==5105)
                    {
                        Check(hand==0,"Duplicate clock");
                        hand=obj.Id;
                    }
                    if (script==5107)
                    {
                        int drum=game.GetScriptFields(obj.Id,script).Single().Integer;
                        Check(drums[drum]==0,"Duplicate display drum");
                        drums[drum]=obj.Id;
                    }
                    if (script==5106)
                    {
                        Check(indicator==0,"Duplicate selector");
                        indicator=obj.Id;
                    }
                    if (script is not (5102 or 5104)) continue;
                    int slot = game.GetScriptFields(obj.Id,script).Single().Integer;
                    var dest = script == 5102 ? carts : flags;
                    Check(dest[slot] == 0, "Duplicate game slot");
                    dest[slot] = obj.Id;
                }
            }
            Check(indicator!=0 && hand!=0 && drums.All(id=>id!=0) &&
                  carts.All(id => id!=0) && flags.All(id => id!=0), "Incomplete board");
        }

        // Derive positions from the clock and the manifest. Use an
        // analytic unit tangent rather than the game's angle transform.
        internal void Verify(Project game, int pattern, int elapsed, int gate, ulong controller=1)
        {
            int p = Periods[pattern];
            int mask=0, delivered=0, next=0, left=0, active=0, occupancy=0;
            for (int i=0; i<12; ++i)
            {
                int target = Target(pattern,i);
                int age = elapsed-i*p;
                int route = Choice(pattern,i);
                var flag = game.Find(flags[i]).World;
                if (age >= 4*p)
                {
                    ++delivered;
                    if (target == route) mask |= 1<<i;
                    Check(flag.M43 > .15f && flag.M22 == (target==route ? 1 : -1), "Incorrect delivery flag");
                    continue;
                }
                Check(flag.M43 < 0, "Receipt appeared before arrival");
                if (age < 0) continue;
                ++active;
                int slot = (target-1)*4 + i%4;
                occupancy |= 1<<slot;
                var cart = game.Find(carts[slot]).World;
                double x,y=.08,slope=0;
                if (age < 2*p)
                {
                    x = -2.54+1.1*age/p;
                    if (next == 0) { next = target; left = 2*p-age; }
                }
                else
                {
                    x = -.34+1.125*(age-2*p)/p;
                    double u = Math.Min(1,(x+.34)/2.25);
                    y += .94*(2-route)*(3*u*u-2*u*u*u);
                    slope = .94*(2-route)*6*u*(1-u)/2.25;
                }
                double inv = 1/Math.Sqrt(1+slope*slope);
                Check(Math.Abs(cart.M41-x)<.00001 && Math.Abs(cart.M42-y)<.00001 && cart.M43==.093f &&
                      Math.Abs(cart.M11-inv)<.00001 && Math.Abs(cart.M12-inv*slope)<.00001, "Cart left the rails");
            }
            for (int i=0; i<12; ++i)
                if ((occupancy & 1<<i)==0) Check(game.Find(carts[i]).World.M43 < 0, "Stale cart remained visible");
            Check(Math.Abs(game.Find(indicator).World.M42-(.08+.94*(2-gate)))<.00001,"Wrong position of route indicator");
            int points = BitOperations.PopCount((uint)mask);
            int phase = elapsed==0 ? 0 : delivered<12 ? 1 : points==12 ? 3 : 2;
            for (int i=0; i<3; ++i)
            {
                var wheel=game.Find(drums[i]).World;
                int digit = i==0 ? phase : i==1 ? points/10 : points%10;
                double rotation = -Math.Tau * digit / (i==0 ? 4 : 10);
                Check(Math.Abs(wheel.M22-Math.Cos(rotation))<.00001 && Math.Abs(wheel.M23-Math.Sin(rotation))<.00001,
                      "Score drum disagrees with delivery flags");
            }
            double turn = Math.Tau * left / (elapsed<2*p ? 2*p : p);
            var clock = game.Find(hand).World;
            Check(Math.Abs(clock.M11-Math.Cos(turn))<.00001 && Math.Abs(clock.M12-Math.Sin(turn))<.00001,
                  "Clock disagrees with timetable");
            var live = game.Observe(game.State.Revision,controller,5101);
            Check(live[0].Text == (elapsed==0 ? "Waiting" : delivered==12 ? "Complete" : "Running") &&
                  live[1].Integer==BitOperations.PopCount((uint)mask) && live[2].Integer==delivered &&
                  live[3].Integer==gate && live[4].Integer==next && live[5].Integer==left &&
                  live[6].Integer==active && live[7].Integer==mask && live[8].Integer==elapsed &&
                  live[9].Integer==p && live[10].Integer==pattern,
                  "Scoreboard diverged from the independent timetable");
        }
    }

    private static void Reject(Action action)
    {
        try { action(); }
        catch (Exception ex) when (ex is ArgumentException or InvalidOperationException) { return; }
        throw new Exception("Invalid dispatch operation succeeded");
    }

    private static void Integrity(Project game, Board board)
    {
        ulong original = game.WorldDigest(game.State.Revision);
        void FailStart()
        {
            var revision = game.State.Revision;
            var before = game.ReadDiagnostics(0,[]).Latest;
            Reject(() => game.Play(revision));
            Check(!game.State.Playing, "Invalid dispatch layout entered play");
            Span<DiagnosticEntry> faults = stackalloc DiagnosticEntry[3];
            var page = game.ReadDiagnostics(before,faults);
            Check(page.Count == 1 && faults[0].Failed && faults[0].Tick == 0 &&
                  faults[0].Phase is LogPhase.Start or LogPhase.Ready && faults[0].ObjectId > 0 &&
                  faults[0].Script >= 5101 && faults[0].Message.Contains("Switchyard"), "Lost invalid layout details");
            game.Undo(game.State.Revision);
            Check(game.WorldDigest(game.State.Revision)==original, "Failed start changed the document");
        }
        game.Duplicate(game.State.Revision,1);
        FailStart();
        game.Duplicate(game.State.Revision,board.Drum(2));
        FailStart();
        game.SetScripts(game.State.Revision,board.Indicator,[]);
        FailStart();
        game.SetScripts(game.State.Revision,board.Drum(1),[]);
        FailStart();
        game.Duplicate(game.State.Revision,board.Cart(0));
        FailStart();
        game.SetScripts(game.State.Revision,board.Cart(3),[]);
        FailStart();
        game.SetScripts(game.State.Revision,1,[]);
        // Attach the controller last. The first frame must already show
        // the non-default livery, including before the first fixed tick.
        ulong late = game.CreateBatch(game.State.Revision,[new("Late",Scripts:[5101],Fields:
            [new(5101,1,Periods[2]),new(5101,2,2)])]);
        game.Play(game.State.Revision);
        board.Verify(game,2,0,2,late);
        game.Advance(game.State.Revision,1,default,game.Actions.Sample(taps:["Dispatch"]));
        board.Verify(game,2,1,2,late);
        game.Stop(game.State.Revision);
        game.Undo(game.State.Revision);
        FailStart();
        var edit = game.State.Revision;
        Reject(() => game.SetScriptFields(edit,1,5101,[new(5101,1,59)]));
        Reject(() => game.SetScriptFields(edit,1,5101,[new(5101,2,6)]));
        Reject(() => game.SetScriptFields(edit,1,5101,[new(5101,11,12)]));
        Check(game.State.Revision == edit, "Bad dispatch edits changed the revision");
        Console.WriteLine("Missing and duplicate dispatchers and carts rolled back. Late registration and read-only scores passed.");
    }

    private static InputReplay Round(Project game, Board board, int pattern)
    {
        int p = Periods[pattern];
        var inputs = Inputs(game.Actions,pattern);
        game.SetScriptFields(game.State.Revision,1,5101,[new(5101,1,p),new(5101,2,pattern)]);
        var original = game.WorldDigest(game.State.Revision);
        game.Play(game.State.Revision);
        board.Verify(game,pattern,0,2);
        for (int i=0; i<inputs.Length; ++i)
        {
            var input = inputs[i];
            game.Advance(game.State.Revision,1,input.Move,input.Buttons);
            int gate = input.Move.Y > .5f ? 1 : input.Move.Y < -.5f ? 3 : 2;
            board.Verify(game,pattern,i+1,gate);
        }
        var end = game.State.Revision;
        var world = game.WorldDigest(end);
        long bytes = game.ScriptAllocatedBytes;
        Console.WriteLine($"Switchyard manifest={pattern} period={p} ticks={inputs.Length} world={world:x16} callbackBytes={bytes}");
        Check(bytes==0, "C# dispatch allocated during gameplay");
        var replay = InputReplay.Capture(game.Actions,inputs,world);
        game.Advance(end,1,default,game.Actions.Sample(taps:["Dispatch"]));
        board.Verify(game,pattern,1,2);
        game.Advance(game.State.Revision,10,default,game.Actions.Sample(taps:["Reset","Dispatch"]));
        board.Verify(game,pattern,0,2);
        game.Stop(game.State.Revision);
        Check(game.WorldDigest(game.State.Revision)==original, "Play edited the board");
        game.Play(game.State.Revision);
        Check(game.AdvanceReplay(game.State.Revision,replay)==world && game.ScriptAllocatedBytes==0, "Playback mismatch");
        board.Verify(game,pattern,inputs.Length,inputs[^1].Move.Y>.5f ? 1 : inputs[^1].Move.Y<-.5f ? 3 : 2);
        game.Stop(game.State.Revision);
        game.Undo(game.State.Revision);
        return replay;
    }

    [System.Runtime.CompilerServices.MethodImpl(System.Runtime.CompilerServices.MethodImplOptions.NoInlining)]
    private static WeakReference UnloadCopy(string path)
    {
        var isolated = new AssemblyLoadContext(null, isCollectible:true);
        var reference = new WeakReference(isolated);
        isolated.LoadFromAssemblyPath(path);
        isolated.Unload();
        return reference;
    }

    private static void FirstDispatch(Project game, Board board, string script)
    {
        // Exercise the first real native module call after a separate game
        // assembly has unloaded. Leave the current module alive.
        // This is a correctness test. The runtime never forces these collections.
        var first = Inputs(game.Actions,0)[0];
        game.Play(game.State.Revision);
        var stamp = game.State.Revision;
        var copy = UnloadCopy(script);
        for (int pass=0; pass<4; ++pass)
        {
            GC.Collect(2,GCCollectionMode.Forced,true);
            GC.WaitForPendingFinalizers();
        }
        Check(!copy.IsAlive,"Separate dispatch assembly remained live");
        game.Advance(stamp,1,first.Move,first.Buttons);
        long bytes = game.ScriptAllocatedBytes;
        Console.WriteLine($"First dispatch after unloading a separate assembly callbackBytes={bytes}");
        Check(bytes==0,"First native dispatch allocated during gameplay");
        board.Verify(game,0,1,1);
        game.Stop(game.State.Revision);
    }

    private static InputReplay Local(string folder, Assembly scripts, string output)
    {
        string scene=Path.Combine(folder,"Game.scene.json"), library=Path.Combine(folder,"Game.library.json");
        using var game = new Project(scene,scripts,true,4,libraryFile:library);
        var board = new Board(game);
        FirstDispatch(game,board,scripts.Location);
        Integrity(game,board);
        var trace = Round(game,board,0);
        string file = Path.Combine(output,"Express.creplay");
        trace.SaveNew(file);
        for (int pattern=1; pattern<Periods.Length; ++pattern) Round(game,board,pattern);
        var loaded = InputReplay.Load(file,game.Actions);
        using var second = new Project(scene,scripts,true,1,libraryFile:library);
        game.Play(game.State.Revision);
        second.Play(second.State.Revision);
        var a = Task.Run(() => game.AdvanceReplay(game.State.Revision,loaded));
        var b = Task.Run(() =>
        {
            var start = second.Actions.Sample(held:["Dispatch"]);
            second.Advance(second.State.Revision,65536,default,start);
            Check(second.ScriptAllocatedBytes==0,"Idle input allocated");
            var values = second.Observe(second.State.Revision,1,5101);
            Check(values[0].Text=="Complete" && values[1].Integer==4 && values[2].Integer==12 &&
                  values[6].Integer==0 && values[8].Integer==2160, "Held start retriggered or cross-play state");
        });
        Task.WaitAll(a,b);
        Check(a.Result==trace.ExpectedWorld,"Replaying a second game changed the first");
        board.Verify(game,0,2160,3);
        game.Stop(game.State.Revision);
        // A full-length benchmark can run 30 back-to-back rounds. In
        // particular the first tick of a new dispatch must clear all old
        // delivery indicators, allow a new actor in slot zero and commit
        // its first movement even if the previous play ended perfectly.
        int rounds = 65536/loaded.Ticks;
        var series = new TickInput[rounds*loaded.Ticks];
        for (int i=0; i<rounds; ++i) loaded.Samples.CopyTo(series.AsSpan(i*loaded.Ticks));
        var sequence = InputReplay.Capture(game.Actions,series,trace.ExpectedWorld);
        game.Play(game.State.Revision);
        for (int i=0; i<rounds; ++i)
        {
            game.AdvanceRecorded(game.State.Revision,sequence,1);
            board.Verify(game,0,1,1);
            game.AdvanceRecorded(game.State.Revision,sequence,loaded.Ticks-1);
            board.Verify(game,0,2160,3);
            Check(game.WorldDigest(game.State.Revision)==trace.ExpectedWorld, "Delivery poses drifted across rounds");
        }
        Check(game.State.Revision.Tick==(ulong)series.Length && game.ScriptAllocatedBytes==0,"Dispatch series drift or allocations");
        Console.WriteLine($"Verified {rounds} consecutive dispatches, {series.Length} ticks and every restart pose");
        Console.WriteLine($"Dispatch compared {Periods.Sum()*15} ticks, six replays, parallel games and 65536 held ticks");
        return loaded;
    }

    internal static async Task Run(string folder, string script, string tools, string output, bool preview)
    {
        Directory.CreateDirectory(output);
        var scripts = AssemblyLoadContext.Default.LoadFromAssemblyPath(Path.GetFullPath(script));
        var trace = Local(folder,scripts,output);
        await Agent(folder,script,tools,output,trace,preview);
        File.WriteAllText(Path.Combine(output,"World.txt"), trace.ExpectedWorld.ToString("x16",CultureInfo.InvariantCulture));
    }
}
