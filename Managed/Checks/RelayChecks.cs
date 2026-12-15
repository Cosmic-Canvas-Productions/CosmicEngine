using Cosmic;
using System.Numerics;
using System.Runtime.Loader;
using System.Text.Json;
using static Checks.Program;

namespace Checks;

// Drive the actual game assembly through its public fields, with no
// reference to game code and no access to the solver.
internal static partial class RelayChecks
{
    private readonly record struct Frame(int Score, Vector3 Target, Vector3 Position, Vector3 Velocity,
                                         bool Complete, int Ticks, int Hits);

    private static Frame Watch(Project game)
    {
        var fields = game.Observe(game.State.Revision,1,5201);
        Check(fields.Length==8 && fields[1].Integer==6 && fields[3].Vector==game.Find(1).World.Translation,
              "Relay pose was not published with the script's live fields");
        var p = fields[3].Vector;
        Check(MathF.Abs(p.X)<3.54f && MathF.Abs(p.Z)<1.785f && p.Y is >=0.2f and <=0.4f,
              $"Marble left the course at tick {game.State.Revision.Tick}, {p}");
        return new(fields[0].Integer,fields[2].Vector,p,fields[4].Vector,fields[5].Boolean,
                   fields[6].Integer,fields[7].Integer);
    }

    private const int Interval = 12;
    private static Vector2 Steer(Frame frame)
    {
        var goal = frame.Target-frame.Position-frame.Velocity*0.25f;
        Vector2 v = new(goal.X,-goal.Z);
        return new(Math.Clamp(MathF.Round(4*v.X)*0.5f,-1,1),Math.Clamp(MathF.Round(4*v.Y)*0.5f,-1,1));
    }

    private static InputReplay Drive(Project game, string output)
    {
        List<TickInput> samples = [];
        List<object> commands = [];
        game.Play(game.State.Revision);
        var frame = Watch(game);
        while (!frame.Complete && samples.Count<3600)
        {
            var move = Steer(frame);
            var prior = frame;
            game.Advance(game.State.Revision,Interval,move);
            frame = Watch(game);
            if (prior.Score!=frame.Score || samples.Count%240==0)
                Console.WriteLine($"Relay {samples.Count+Interval} {frame.Score}/6 hits={frame.Hits} {frame.Position} target={frame.Target}");
            for (int i=0; i<Interval; ++i) samples.Add(new(move,default));
            commands.Add(new { ticks=Interval, horizontal=move.X, vertical=move.Y });
        }
        Check(frame.Complete && frame.Score==6 && frame.Ticks>0,"Could not finish the physics lap");
        game.Advance(game.State.Revision,120);
        commands.Add(new { ticks=120 });
        for (int i=0; i<120; ++i) samples.Add(default);
        var settled = Watch(game);
        Check(settled.Complete && settled.Ticks==frame.Ticks && settled.Velocity.Length()<0.02f,"Lap did not stop");
        ulong hash = game.WorldDigest(game.State.Revision);
        var replay = InputReplay.Capture(game.Actions,samples.ToArray(),hash);
        var logs = new DiagnosticEntry[16];
        var page = game.ReadDiagnostics(0,logs);
        Check(!page.More && page.Count==8 && logs[0].Phase==LogPhase.Ready && logs[7].Tick==(uint)frame.Ticks,
              "Missing lap diagnostics");
        for (int i=1; i<=6; ++i)
            Check(logs[i] is { Phase:LogPhase.AfterPhysics, Failed:false, ObjectId:1, Script:5201 } &&
                  logs[i].Message.StartsWith($"Pad {i} of 6 at ",StringComparison.Ordinal) && logs[i].Tick>logs[i-1].Tick,
                  "Wrong pad transition");
        Console.WriteLine($"Solved {frame.Score}/6 in {frame.Ticks} ticks, recorded {samples.Count} ticks, world={hash:x16} callbackBytes={game.ScriptAllocatedBytes}");
        Check(game.ScriptAllocatedBytes==0,"Managed allocations during the lap");
        game.Advance(game.State.Revision,1,default,game.Actions.Sample(taps:["NewLap"]));
        Check(Watch(game) is { Complete:false, Score:0, Ticks:0, Hits:0 },"Reset retained a completed lap");
        game.Stop(game.State.Revision);
        string file = Path.Combine(output,"Lap.creplay");
        replay.SaveNew(file);
        File.WriteAllText(Path.Combine(output,"Lap.input.json"),JsonSerializer.Serialize(commands));
        File.WriteAllText(Path.Combine(output,"Lap.json"),JsonSerializer.Serialize(new
        {
            ticks=replay.Ticks, lap=frame.Ticks, world=hash.ToString("x16"), hits=frame.Hits,
            pads=logs[1..7].Select(log=>log.Tick)
        }));
        return InputReplay.Load(file,game.Actions);
    }

    internal static void Test(string scene, string catalog, string script, string output)
    {
        Directory.CreateDirectory(output);
        var assembly = AssemblyLoadContext.Default.LoadFromAssemblyPath(Path.GetFullPath(script));
        using var game = new Project(scene,assembly,measureAllocations:true,catalogFile:catalog);
        ulong authored = game.WorldDigest(game.State.Revision);
        var replay = Drive(game,output);
        foreach (int workers in new[]{1,2,4,8})
        {
            game.SetScriptFields(game.State.Revision,1,5201,[new ScriptField(5201,2,workers)]);
            game.Play(game.State.Revision);
            ulong hash = game.AdvanceReplay(game.State.Revision,replay);
            var last = Watch(game);
            Check(last.Complete && last.Score==6 && game.ScriptAllocatedBytes==0,"Failed physics replay");
            Console.WriteLine($"Relay replay workers={workers} world={hash:x16} callbackBytes={game.ScriptAllocatedBytes}");
            game.Stop(game.State.Revision);
            Check(game.WorldDigest(game.State.Revision)==authored,"Replay wrote to the authored scene");
        }
    }
}
