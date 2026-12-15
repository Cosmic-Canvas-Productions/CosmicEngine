using Cosmic;
using System.Numerics;
using static Checks.Program;

namespace Checks;

[Script(2823)]
public sealed class SolverSetup : Behaviour, IPlayReady
{
    internal static bool Conflict;
    private PhysicsSettings expected;

    public override void OnStart(ScriptContext item)
    {
        if (!item.Physics.TryGetAuthoredSettings(out expected) || Conflict)
        {
            expected=new PhysicsSettings { Gravity=Vector3.UnitX, Workers=2, Substeps=2 };
            item.Physics.Configure(expected);
        }
        item.Physics.AddBody(BodyChecks.Ball);
    }

    public void OnReady(ScriptContext item)
    {
        Check(item.Physics.Settings==expected && item.Physics.Stats.Bodies==1,"Script solver settings were lost");
    }

    public override void FixedUpdate(ScriptContext item)
    {
        if (item.Physics.Settings!=expected) throw new InvalidOperationException("Solver settings changed in play");
    }
}

internal static partial class BodyChecks
{
    private static void Configure(string empty)
    {
        var defaults=new PhysicsSettings();
        var saved=defaults with
        {
            Gravity=new(0,-2,0), Workers=2, Substeps=3, MaxPairs=2048, MaxConstraints=1024,
            MaxContactEvents=1025, ScratchBytes=8<<20, MaxCommands=128
        };
        using (var game=new Project(empty,measureAllocations:true))
        {
            Revision Now()=>game.State.Revision;
            var stamp=Now();
            Check(game.GetScenePhysics(stamp)==null,"Unexpected solver owner");
            Reject(()=>game.ActivePhysicsSettings(stamp));
            game.SetScenePhysics(stamp,null);
            foreach (var invalid in new PhysicsSettings[] { default, saved with { Gravity=new(0,float.NaN,0) },
                saved with { Workers=17 }, saved with { Substeps=0 }, saved with { MaxPairs=uint.MaxValue },
                saved with { MaxConstraints=0 }, saved with { MaxContactEvents=0 }, saved with { ScratchBytes=1 },
                saved with { MaxCommands=-1 }, saved with { MaxCommands=524289 } })
                Reject(()=>game.SetScenePhysics(stamp,invalid));
            Check(stamp==Now() && !game.State.CanUndo,"Bad settings affected history");
            game.SetScenePhysics(stamp,defaults);
            Reject(()=>game.GetScenePhysics(stamp),"Stale");
            Reject(()=>game.SetScenePhysics(stamp,null),"Stale");
            Check(game.GetScenePhysics(Now())==defaults,"Explicit defaults disappeared");
            game.SetScenePhysics(Now(),saved);
            var active=Now();
            game.SetScenePhysics(active,saved);
            Check(Now()==active && game.GetScenePhysics(active)==saved,"Settings failed to round trip");
            game.Play(active);
            Check(game.ActivePhysicsSettings(Now())==null && game.GetScenePhysics(Now())==saved &&
                game.PhysicsStatus(Now())==null,"An empty scene created a solver");
            game.Stop(Now());
            game.Undo(Now());
            Check(game.GetScenePhysics(Now())==defaults,"Undo lost explicit defaults");
            game.Redo(Now());
            game.CreateBatch(Now(),[new("Moon",Local:At(0,5)) { Body=Ball }]);
            var before=game.WorldDigest(Now());
            game.Play(Now());
            var start=Now();
            Check(game.ActivePhysicsSettings(start)==saved && game.GetScenePhysics(start)==saved,
                "The saved settings were absent during play");
            Reject(()=>game.SetScenePhysics(start,null),"playing");
            game.Advance(start,120);
            Reject(()=>game.ActivePhysicsSettings(start),"current");
            Check(game.TryReadBody(Now(),1,out var moon) && MathF.Abs(moon.LinearVelocity.Y+2)<.0001f &&
                MathF.Abs(moon.Position.Y-4)<.005f && game.ScriptAllocatedBytes==0,"Gravity or solver timing changed");
            using var memory=new MemoryStream();
            game.WriteAuthored(Now(),memory);
            game.Stop(Now());
            Check(game.WorldDigest(Now())==before,"Stopping changed authored poses");
            game.SetScenePhysics(Now(),null);
            using var restored=game.PrepareScene(Now(),memory.ToArray());
            game.CommitScene(restored);
            Check(game.GetScenePhysics(Now())==saved && game.WorldDigest(Now())==before,
                "Restore lost saved options or adopted simulation poses");
        }

        using (var scripts=new Project(empty,typeof(SolverSetup).Assembly,true))
        {
            Revision Now()=>scripts.State.Revision;
            scripts.CreateBatch(Now(),[new("Controller",Scripts:[2823])]);
            scripts.SetScenePhysics(Now(),saved);
            SolverSetup.Conflict=true;
            try { Reject(()=>scripts.Play(Now()),"scene supplies physics settings"); }
            finally { SolverSetup.Conflict=false; }
            var logs=new DiagnosticEntry[2];
            Check(!scripts.State.Playing && scripts.ReadDiagnostics(0,logs).Count==1 &&
                logs[0] is { ObjectId:1, Script:2823, Failed:true, Phase:LogPhase.Start },
                "Double configuration was not attributed to the controller");
            for (int i=0;i<4;i++)
            {
                bool configured=i%2==0;
                scripts.SetScenePhysics(Now(),configured ? saved : null);
                scripts.Play(Now());
                scripts.Advance(Now(),120);
                var actual=scripts.ActivePhysicsSettings(Now());
                var velocity=configured ? saved.Gravity : Vector3.UnitX;
                Check(actual.HasValue && actual.Value.Gravity==velocity &&
                    actual.Value.Substeps==(configured ? 3u : 2u) && scripts.GetScenePhysics(Now()).HasValue==configured &&
                    scripts.TryReadBody(Now(),1,out var pose) && Vector3.Distance(pose.LinearVelocity,velocity)<.0001f &&
                    scripts.ScriptAllocatedBytes==0,"Play leaked configuration or allocated in callbacks");
                scripts.Stop(Now());
            }
        }
        Console.WriteLine("Saved settings, empty worlds, gravity, script ownership, startup diagnostics and recovery passed");
    }
}
