using Cosmic.Tools;
using System.IO;
using System.Numerics;
using System.Text.Json;

namespace Cosmic.StudioChecks;

internal static partial class Checks
{
    private readonly record struct BalanceState(int Score,float Target,float Position,float Speed,float Angle,
                                                 float Progress,bool Complete,int Ticks);
    private readonly record struct BalanceStep(int Side,bool Brake);
    private sealed record BalanceResult(int Ticks, int Finish, int[] Scores, string World, BalanceState Settled);

    // Drive only the keys available on the keyboard. Estimate where the
    // brake will stop the ball from the same fields exposed to an agent.
    private static BalanceStep InputFor(BalanceState state)
    {
        float gap=state.Target-state.Position;
        if (state.Complete || MathF.Abs(gap-state.Speed*.11f)<.24f ||
            MathF.Sign(gap)*state.Speed<-.35f) return new(0,true);
        return new(Math.Sign(gap),false);
    }

    private static BalanceState ReadBalance(Project project)
    {
        var stamp=project.State.Revision;
        var fields=project.Observe(stamp,1,1);
        Require(fields.Length==8 && fields[0].Id==10 && fields[7].Id==17,"Unexpected beam observations");
        var state=new BalanceState(fields[0].Integer,fields[1].Number,fields[2].Number,fields[3].Number,
            fields[4].Number,fields[5].Number,fields[6].Boolean,fields[7].Integer);
        var transform=project.Find(1).World;
        var p=project.Find(2).World.Translation;
        Require(Matrix4x4.Invert(transform,out var inverse),"The beam became singular");
        var local=Vector3.Transform(p,inverse);
        Require(MathF.Abs(local.X-state.Position)<.00001f && MathF.Abs(local.X)<3.05f &&
            local.Y is >.39f and <.56f && MathF.Abs(local.Z)<.15f && MathF.Abs(state.Angle)<15.01f &&
            state.Score is >=0 and <=3 && state.Progress is >=0 and <=1 && state.Complete==(state.Score==3),
            $"Ball escaped its guides at tick {stamp.Tick}, relative pose {local}, observed {state}");
        Require(project.TryReadBody(stamp,2,out var ball) && Vector3.Distance(ball.Position,p)<.00001f,
            "The rendered marble did not follow its body");
        for (ulong id=3;id<=4;id++)
        {
            var rail=project.Find(id).World;
            var expected=new Vector3(0,.204f,id==3 ? .421f : -.421f);
            Require(Vector3.Distance(Vector3.Transform(rail.Translation,inverse),expected)<.0001f &&
                MathF.Abs(rail.M12-transform.M12)<.0001f,"A kinematic rail drifted away from the beam");
        }
        return state;
    }

    // Repeatable abusive input. Include the copy made by the kit, both
    // exposed tilt extremes, full-speed end stops, braking on a slope and
    // reversals down to alternate ticks. Check containment every step.
    private static void ExerciseTravel(Project project,float limit)
    {
        Revision Now()=>project.State.Revision;
        project.SetScriptFields(Now(),1,1,[ScriptField.Reference(1,1,2),ScriptField.Reference(1,2,3),
            ScriptField.Reference(1,3,4),new ScriptField(1,4,limit),new ScriptField(1,5,3f)]);
        project.Play(Now());
        float lowest=10,highest=0,furthest=0,peak=0,maxTravel=0;
        var brake=project.Actions.Sample(held:["Brake"]);
        var restart=project.Actions.Sample(taps:["Restart"]);
        void Use(int length,int direction,bool stopping=false)
        {
            for (int i=0;i<length;++i)
            {
                project.Advance(Now(),1,new Vector2(direction,0),stopping ? brake : default);
                var state=ReadBalance(project);
                var stamp=Now();
                if (!project.TryReadBody(stamp,1,out var beam) || !project.TryReadBody(stamp,2,out var ball))
                    throw new InvalidOperationException("The board or ball lost its body");
                var local=Vector3.Transform(ball.Position-beam.Position,Quaternion.Conjugate(beam.Rotation));
                lowest=Math.Min(lowest,local.Y);
                highest=Math.Max(highest,local.Y);
                furthest=Math.Max(furthest,MathF.Abs(local.Z));
                maxTravel=Math.Max(maxTravel,MathF.Abs(local.X));
                peak=Math.Max(peak,MathF.Abs(state.Angle));
                if (state.Complete) project.Advance(Now(),1,default,restart);
            }
        }
        foreach (int side in new[]{1,-1,1}) Use(720,side);
        foreach (int ticks in new[]{1,3,9,24,36,72,90,120,240})
            for (int i=0;i<4;i++) { Use(ticks,-1); Use(ticks,1); }
        var random=new Random(745);
        for (int i=0;i<48;i++) Use(random.Next(1,121),random.Next(-1,2),i%4==0);
        Use(384,0,true);
        var settled=ReadBalance(project);
        Console.WriteLine($"Balance stress {limit} deg, {Now().Tick} ticks, peak {peak}, x {maxTravel}, y [{lowest},{highest}], lateral {furthest}, callback bytes={project.ScriptAllocatedBytes}");
        Require(maxTravel>2.65f && peak>limit-.12f && peak<limit+.01f &&
            Math.Abs(settled.Angle)<.05f && Math.Abs(settled.Speed)<.02f &&
            project.ScriptAllocatedBytes==0,"Tilt limits, stops, braking or allocation budget failed");
        project.Stop(Now());
        project.Undo(Now());
    }

    private const int BalanceInterval=12;
    // Each run visits just one more station. Stop destroys the solver,
    // handles, script instances and transient aiming state. The next play
    // must rebuild the course and continue at the saved objective.
    private static void ResumeBalance(Project project,string output,InputReplay replay,BalanceState initial)
    {
        Revision Now()=>project.State.Revision;
        var authored=project.WorldDigest(Now());
        var root=Directory.CreateDirectory(Path.Combine(output,"Progress")).FullName;
        var slot=new GameSaveSlot(root,project.GameId,0);
        SaveLoad prior=default;
        int elapsed=0;
        var history=new List<object>();
        for (int station=0;station<3;++station)
        {
            project.PlayWithCheckpoints(Now(),slot,prior.Revision);
            var state=ReadBalance(project);
            Require(state.Score==station && state.Ticks==elapsed && state.Progress==0 && !state.Complete &&
                state.Position==initial.Position && state.Speed==initial.Speed && state.Angle==initial.Angle &&
                project.RestoredTick==prior.Snapshot?.Tick && project.Checkpoint.Phase==CheckpointPhase.Ready,
                "A saved station did not restore a clean playing surface");
            if (station==0)
            {
                bool blocked=false;
                try { project.AdvanceRecorded(Now(),replay,12); }
                catch (InvalidOperationException failure) { blocked=failure.Message.Contains("checkpoint requests"); }
                Require(blocked && Now().Tick==0,"A replay affected a writable play session");
            }
            float target=state.Target;
            List<object> commands=[];
            while (state.Score==station && Now().Tick<3600)
            {
                var move=InputFor(state);
                string[] held=move.Brake ? ["Brake"] : [];
                project.Advance(Now(),BalanceInterval,new(move.Side,0),project.Actions.Sample(held));
                commands.Add(new { ticks=BalanceInterval,horizontal=move.Side,held });
                state=ReadBalance(project);
            }
            Require(state.Score==station+1 && project.ScriptAllocatedBytes==0,"A station failed or callbacks allocated");
            ulong session=Now().Tick;
            string world=project.WorldDigest(Now()).ToString("x16");
            var marked=project.Checkpoint.RequestTick;
            project.Stop(Now());
            Require(project.Checkpoint is { Phase:CheckpointPhase.Saved, Failure:null, CleanupPending:false, SyncPending:false } &&
                project.WorldDigest(Now())==authored,"Progress leaked into editing or missed a write");
            var saved=slot.Read();
            Require(saved.Snapshot is { Count:1,StoredBytes:156 } && saved.Revision.Latest==(uint)station+1 &&
                saved.Snapshot.Tick==marked && saved.Snapshot.Tick==project.Checkpoint.SavedTick &&
                saved.Snapshot.Tick>(prior.Snapshot?.Tick??0) && !saved.Revision.Recovered,"Lost the confirmed checkpoint tick");
            var record=saved.Snapshot![0];
            var reader=record.Open();
            Require(record.Key==new SaveKey(1,1) && record.Version==1 && reader.ReadInt32()==state.Score,
                "Saved score or identity mismatch");
            int ticks=reader.ReadInt32();
            Require(ticks>elapsed && ticks<=state.Ticks && state.Ticks-ticks<BalanceInterval &&
                reader.ReadSingle()==11 && reader.ReadSingle()==.65f,"Saved timer or course tuning mismatch");
            var route=reader.ReadVector3();
            reader.RequireEnd();
            Require(route[station]==target,"Wrong station geometry in save");
            elapsed=ticks;
            File.WriteAllText(Path.Combine(output,$"Station{state.Score}.json"),JsonSerializer.Serialize(commands));
            history.Add(new { station=state.Score,target,elapsed,session,world,game=saved.Snapshot.Tick,
                version=saved.Revision.Selected,hash=saved.Revision.Digest });
            prior=saved;
        }
        // Keep completion, but do not carry it to a retuned course.
        project.SetScriptFields(Now(),1,1,[ScriptField.Reference(1,1,2),ScriptField.Reference(1,2,3),
            ScriptField.Reference(1,3,4),new ScriptField(1,4,10f)]);
        project.Play(Now(),prior.Snapshot!);
        Require(ReadBalance(project)==initial,"A different course inherited completed progress");
        project.Stop(Now());
        project.Undo(Now());
        project.PlayWithCheckpoints(Now(),slot,prior.Revision);
        Require(ReadBalance(project) is { Complete:true,Score:3,Progress:1 },"Completion was forgotten");
        project.Advance(Now(),120);
        Require(ReadBalance(project).Ticks==elapsed,"Restored completion gained time");
        project.Advance(Now(),1,default,project.Actions.Sample(taps:["Restart"]));
        project.Stop(Now());
        var reset=slot.Read();
        Require(reset.Revision.Latest==4 && reset.Snapshot!.Tick==prior.Snapshot!.Tick+121,
            "Restart did not publish a new checkpoint");
        project.PlayWithCheckpoints(Now(),slot,reset.Revision);
        Require(ReadBalance(project)==initial,"The reset checkpoint inherited course progress");
        project.Stop(Now());
        Require(project.WorldDigest(Now())==authored && slot.Read().Revision==reset.Revision,
            "Reading a checkpoint changed saved or authored data");
        File.WriteAllText(Path.Combine(output,"Stations.json"),JsonSerializer.Serialize(history));
        Console.WriteLine($"Balance resumed at all three stations in {elapsed} ticks. Four saved checkpoints including restart, zero callback bytes.");
    }

    private static async Task<BalanceResult> Pilot(GameWorkspace game,string output)
    {
        using var source=new ScriptSource(game.AssemblyPath,deferred:true);
        using var project=game.EditableLibrary ?
            Project.OpenEditable(game.Id,game.Scene,game.Assets,game.Cache,measureAllocations:true) :
            new Project(game.Id,game.Scene,measureAllocations:true,catalogFile:game.Assets);
        var tools=new SceneTools(project,game.Saves,null,project.Actions,null,source);
        var build=await game.Start(tools);
        if (!build.Succeeded) throw new InvalidOperationException(build.Issue+Environment.NewLine+build.Output);
        Require(project.ScriptTypes.Count==3 && project.Find(1).Body is { Motion: BodyMotion.Kinematic } &&
            project.Find(2).Body is { Motion: BodyMotion.Dynamic },"Expected three scripts and authored physics");
        Revision Now()=>project.State.Revision;
        var authored=project.WorldDigest(Now());
        project.Play(Now());
        var expectedSettings=new PhysicsSettings { Substeps=2 };
        Require(project.GetScenePhysics(Now())==expectedSettings && project.ActivePhysicsSettings(Now())==expectedSettings,
            "Balance failed to own its two solver substeps");
        var first=ReadBalance(project);
        Require(first is { Score:0,Ticks:0,Complete:false } && first.Position<0 && first.Target>0,
            "Unexpected balance start");
        List<TickInput> samples=[];
        List<object> commands=[];
        List<int> scores=[];
        var current=first;
        string[] brake=["Brake"];
        while (!current.Complete && samples.Count<3600)
        {
            var input=InputFor(current);
            var held=input.Brake ? brake : Array.Empty<string>();
            var sample=new TickInput(new(input.Side,0),project.Actions.Sample(held));
            project.Advance(Now(),BalanceInterval,sample.Move,sample.Buttons);
            var next=ReadBalance(project);
            if (next.Score!=current.Score) scores.Add(checked((int)Now().Tick));
            if (next.Score!=current.Score || samples.Count%120==0) Console.WriteLine(next);
            for (int i=0;i<BalanceInterval;++i) samples.Add(sample);
            commands.Add(new { ticks=BalanceInterval,horizontal=input.Side,held });
            current=next;
        }
        Require(current.Complete && scores.Count==3 && current.Ticks<=scores[2] && current.Ticks>scores[2]-BalanceInterval,
            "Could not balance the ball at all three stations");
        project.Advance(Now(),120);
        var settled=ReadBalance(project);
        Require(settled.Complete && settled.Ticks==current.Ticks && Math.Abs(settled.Speed)<.03f,
            "Finish time advanced or the brake failed");
        for (int i=0;i<120;++i) samples.Add(default);
        commands.Add(new { ticks=120 });
        var digest=project.WorldDigest(Now());
        long allocated=project.ScriptAllocatedBytes;
        var result=new BalanceResult(samples.Count,settled.Ticks,scores.ToArray(),digest.ToString("x16"),settled);
        var trace=InputReplay.Capture(project.Actions,samples.ToArray(),digest);
        var path=Path.Combine(output,"Run.creplay");
        trace.SaveNew(path);
        File.WriteAllText(Path.Combine(output,"Input.json"),JsonSerializer.Serialize(commands));
        File.WriteAllText(Path.Combine(output,"Run.json"),JsonSerializer.Serialize(result));
        Console.WriteLine($"Balance 3/3 in {result.Finish} ticks, recorded {result.Ticks}, world={result.World}, callback bytes={allocated}");
        Require(allocated==0,"Managed allocations during the run");
        project.Advance(Now(),1,default,project.Actions.Sample(taps:["Restart"]));
        Require(ReadBalance(project) is { Score:0,Ticks:0,Complete:false,Progress:0 },"Restart retained the score");
        project.Stop(Now());
        Require(project.WorldDigest(Now())==authored,"Physics changed the source scene");
        trace=InputReplay.Load(path,project.Actions);
        project.Play(Now());
        Require(project.AdvanceReplay(Now(),trace)==digest && ReadBalance(project)==settled && project.ScriptAllocatedBytes==0,
            "A replay diverged or allocated in a script callback");
        project.Stop(Now());
        Require(project.WorldDigest(Now())==authored,"Replay changed the source scene");
        ResumeBalance(project,output,trace,first);

        // Invalid authoring must fail at Play. Restore the exact previous
        // revision's content with one undo each time, then play again.
        void CheckInvalid(string expected)
        {
            bool reported=false;
            try { project.Play(Now()); }
            catch (InvalidOperationException failure) when (failure.ToString().Contains(expected))
            {
                reported=true;
            }
            Require(reported && !project.State.Playing,"A damaged game started. Expected "+expected);
            project.Undo(Now());
            Require(project.WorldDigest(Now())==authored,"Repair moved an object");
        }
        project.SetScenePhysics(Now(),null);
        project.Play(Now());
        Require(project.GetScenePhysics(Now())==null && project.ActivePhysicsSettings(Now())==expectedSettings &&
                project.AdvanceReplay(Now(),trace)==digest,"Legacy project lost its script configuration");
        project.Stop(Now());
        project.Undo(Now());
        project.SetScenePhysics(Now(),new PhysicsSettings());
        CheckInvalid("two physics substeps");
        var front=project.Find(3).Body!.Value;
        var marble=project.Find(2).Body!.Value;
        project.SetBody(Now(),3,null);
        CheckInvalid("four distinct");
        project.SetBody(Now(),3,front with { Flags=BodyFlags.Sensor });
        CheckInvalid("front guide needs a solid kinematic box");
        project.SetBody(Now(),4,BodyDefinition.Static(front.Shape));
        CheckInvalid("rear guide needs a solid kinematic box");
        project.SetBody(Now(),2,marble with { Mask=0 });
        CheckInvalid("layer masks");
        project.SetBody(Now(),2,BodyDefinition.Dynamic(Collider.Capsule(.23f,.2f)));
        CheckInvalid("dynamic sphere");
        project.SetBody(Now(),2,marble with { GravityFactor=0 });
        CheckInvalid("dynamic sphere");
        var markers=Enumerable.Range(0,(int)project.State.Count)
            .Select(i=>project.At((uint)i)).Where(o=>o.Scripts.Contains(2ul)).ToArray();
        Require(markers.Length==3,"Missing station markers");
        var marker=markers[2];
        var station=project.Find(marker.Parent);
        project.Transform(Now(),station.Id,station.Parent,project.Find(markers[1].Parent).Local);
        CheckInvalid("Separate the markers");
        var beyond=station.Local;
        beyond.M41=3;
        project.Transform(Now(),station.Id,station.Parent,beyond);
        CheckInvalid("Keep the three stations");
        project.SetScriptFields(Now(),marker.Id,2,[new ScriptField(2,1,1)]);
        CheckInvalid("unique order");
        project.SetScripts(Now(),marker.Id,[]);
        CheckInvalid("one marker for each station");
        project.Play(Now());
        Require(ReadBalance(project)==first,"Startup did not recover after repairs");
        project.Stop(Now());
        Require(project.WorldDigest(Now())==authored,"Recovery changed the authoring world");
        Console.WriteLine("Recovered from 11 invalid game configurations");
        var firstStation=project.Find(markers[0].Parent);
        var adjusted=firstStation.Local;
        adjusted.M41=2.3f;
        project.Transform(Now(),firstStation.Id,firstStation.Parent,adjusted);
        project.Play(Now());
        Require(ReadBalance(project).Target==2.3f,"Moving the first station left its objective behind");
        project.Stop(Now());
        project.Undo(Now());
        foreach (float limit in new[]{4f,11f,15f}) ExerciseTravel(project,limit);
        Require(project.WorldDigest(Now())==authored,"Travel tests changed the project");
        return result;
    }

    private static async Task BalancePilot(string output)
    {
        if (Directory.Exists(output)) throw new IOException("Choose a new test directory");
        Directory.CreateDirectory(output);
        var game=GameWorkspace.Create(Path.Combine(output,"Balance & Θ"),"Balance",ProjectTemplate.Balance);
        await Pilot(game,output);
    }
}
