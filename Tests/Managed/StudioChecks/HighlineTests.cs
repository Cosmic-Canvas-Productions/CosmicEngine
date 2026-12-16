using Cosmic;
using Cosmic.Tools;
using System.IO;
using System.Numerics;
using System.Text.Json;

namespace Cosmic.StudioChecks;

internal static partial class Checks
{
    private readonly record struct CourierState(Vector3 Position,Vector3 Velocity,Vector3 Normal,
        bool Grounded,int Stars,int Jumps,int Falls,bool Complete,int Ticks);
    private sealed record Crossing(string Label,int Tick,int Press,CourierState State,string Digest);
    private sealed record HighlineRun(int Ticks,int Finish,string World,Crossing[] Points,
        int Peak,int Landing,Vector3[] Flight,float Error);

    private static CourierState ReadCourier(Project project)
    {
        var fields=project.Observe(project.State.Revision,1,7301);
        ScriptField Read(uint id)=>fields.Single(field=>field.Id==id);
        return new(Read(10).Vector,Read(18).Vector,Read(16).Vector,Read(11).Boolean,
            Read(12).Integer,Read(14).Integer,Read(15).Integer,Read(13).Boolean,Read(17).Integer);
    }

    private static void TryAgain(Project project,ulong authored)
    {
        Revision Now()=>project.State.Revision;
        var jump=project.Actions.Sample(taps:["Jump"]);
        var restart=project.Actions.Sample(taps:["Restart"]);
        project.Play(Now());
        // Walking off the first gap must return to the last signal.
        var start=ReadCourier(project);
        bool crossed=false;
        for (int tick=1;tick<=460;++tick)
        {
            project.Advance(Now(),1,Vector2.UnitX);
            var state=ReadCourier(project);
            if (state.Falls==0) continue;
            Require(state is { Stars:1, Jumps:0, Falls:1, Complete:false } &&
                project.TryReadBody(Now(),1,out var parked) && parked.Suspended,
                "Falling skipped a signal or failed to park the courier");
            project.Advance(Now(),12);
            var landed=ReadCourier(project);
            Require(landed is { Stars:1, Grounded:true, Falls:1 } &&
                MathF.Abs(landed.Position.X-4.76f)<.01f && MathF.Abs(landed.Position.Y-1.34f)<.01f,
                "The courier did not return to solid ground");
            crossed=true;
            break;
        }
        Require(crossed,"Running without a jump cleared the gap");
        project.Advance(Now(),1,default,restart);
        project.Advance(Now(),12);
        var reset=ReadCourier(project);
        Require(reset is { Stars:0, Jumps:0, Falls:0, Complete:false, Grounded:true, Ticks:0 } &&
            Vector3.Distance(reset.Position,start.Position)<.01f,"Restart left run state behind");
        // A held button cannot add a second impulse in mid-air.
        project.Advance(Now(),152,default,project.Actions.Sample(held:["Jump"]));
        Require(ReadCourier(project) is { Jumps:1, Grounded:true },"A held jump repeated on landing");
        project.Advance(Now(),1);
        // Buffer a fresh press just before touchdown. Gravity is fixed at
        // 18 m/s² and the default launch speed is 6.4 m/s.
        project.Advance(Now(),1,default,jump);
        project.Advance(Now(),78);
        Require(!ReadCourier(project).Grounded,"Landed before the buffer test");
        project.Advance(Now(),1,default,jump);
        project.Advance(Now(),14);
        Require(ReadCourier(project) is { Jumps:3, Grounded:false, Velocity.Y:>0 },
            "A tap just before landing was lost");
        project.Stop(Now());
        Require(project.WorldDigest(Now())==authored,"Retry changed the authored scene");

        // Test a late jump after both feet have left the launch deck.
        project.Play(Now());
        bool walkedOff=false;
        for (int i=0;i<320;++i)
        {
            project.Advance(Now(),1,Vector2.UnitX);
            var state=ReadCourier(project);
            if (state.Position.X<=6.3f || state.Grounded) continue;
            project.Advance(Now(),4,Vector2.UnitX);
            project.Advance(Now(),1,Vector2.UnitX,jump);
            Require(ReadCourier(project) is { Grounded:false, Jumps:1, Velocity.Y:>0 },
                "Lost the short grace period at the edge");
            walkedOff=true;
            break;
        }
        Require(walkedOff && project.ScriptAllocatedBytes==0,"Missed ledge or allocated on retry");
        project.Stop(Now());
        Require(project.WorldDigest(Now())==authored,"A late jump changed the authored scene");
    }

    private static async Task<(HighlineRun Run,InputReplay Replay)> Traverse(GameWorkspace game,string output)
    {
        using var source=new ScriptSource(game.AssemblyPath,deferred:true);
        using var project=Project.OpenEditable(game.Id,game.Scene,game.Assets,game.Cache,measureAllocations:true);
        var tools=new SceneTools(project,game.Saves,null,project.Actions,null,source);
        var build=await game.Start(tools);
        if (!build.Succeeded) throw new InvalidOperationException(build.Issue+Environment.NewLine+build.Output);
        Require(game.Imported && project.Find(1).Body is { Motion: BodyMotion.Kinematic } &&
            project.ScriptTypes.Count>=12,"Missing template scripts or physics");
        Revision Now()=>project.State.Revision;
        var authored=project.WorldDigest(Now());
        var jump=project.Actions.Sample(taps:["Jump"]);
        var profile=project.ReadProfile(0,[]);
        project.SetProfile(Now(),profile.Version,ProfileMode.Scripts,true);
        project.Play(Now());
        var start=ReadCourier(project);
        List<TickInput> inputs=[];
        List<Crossing> crossings=[];
        string Digest()=>project.WorldDigest(Now()).ToString("x16");
        float[] ledges=[5.76f,15.45f,19.62f];
        int pressed=0,last=0;
        var state=start;
        bool climbed=false, incline=false, descended=false, ride=false;
        int completion=0;
        // Predict the first crossing without running scripts or moving any
        // obstacle. The lift moves well outside this section of the course.
        CapsuleResult[] flight=new CapsuleResult[96];
        CapsuleTrace preview=default;
        int takeoff=0;
        float discrepancy=0;
        while (inputs.Count<1200)
        {
            bool tap=pressed<ledges.Length && state.Position.X>=ledges[pressed];
            bool go=!state.Complete;
            if (tap && pressed==0)
            {
                takeoff=inputs.Count;
                crossings.Add(new("Launch",takeoff,pressed,state,Digest()));
                var first=new CapsuleMove(state.Position,new(3.8f,6.25f,0),.26f,.32f,
                    ignore:1,mask:1,slopeDegrees:44,stepUp:.28f,snapDown:.28f);
                preview=project.TraceCapsule(Now(),in first,-18,flight);
                Require(preview is { PeakStep:>=41 and <=43, LandingStep:>=82 and <=87 } &&
                    flight[preview.LandingStep-1].Grounded && ReadCourier(project)==state &&
                    Digest()==crossings[^1].Digest,"Preview changed the scene or missed the landing");
            }
            if (tap) ++pressed;
            int tick=inputs.Count+1;
            var input=new TickInput(go ? Vector2.UnitX : default,tap ? jump : default);
            inputs.Add(input);
            project.Advance(Now(),1,input.Move,input.Buttons);
            var next=ReadCourier(project);
            Require(project.TryReadBody(Now(),1,out var body) && body.Position==next.Position &&
                Vector3.Distance(next.Position,project.Find(1).World.Translation)<.0001f &&
                !body.Suspended && next.Falls==0,"The observed courier, body and root diverged");
            if (takeoff!=0 && tick<=takeoff+flight.Length)
            {
                var predicted=flight[tick-takeoff-1];
                discrepancy=MathF.Max(discrepancy,Vector3.Distance(predicted.Position,next.Position));
                Require(discrepancy<.0005f && predicted.Grounded==next.Grounded,
                    $"Frozen path differed at step {tick-takeoff} by {discrepancy} metres");
            }
            string? label=null;
            float x=next.Position.X;
            if (x is >2.8f and <3.99f && next.Grounded && next.Position.Y>.93f && !climbed)
            {
                label="Stairs";
                climbed=true;
            }
            if (x is >11.4f and <13.4f && next.Grounded && next.Normal.X<-.29f && !incline)
            {
                label="Incline";
                incline=true;
            }
            if (x is >18 and <19.56f && next.Grounded && !ride)
            {
                label="Carriage";
                ride=true;
            }
            if (x is >23 and <24.16f && next.Grounded && !descended)
            {
                label="Descent";
                descended=true;
            }
            if (tap)
            {
                Require(next.Jumps==pressed,"Missed a launch");
                last=tick;
            }
            if (pressed==1 && tick==last+40)
            {
                Require(!next.Grounded && next.Position.Y>2.3f,"A jump missed its expected height");
                label="Jump";
            }
            if (next.Stars!=state.Stars)
            {
                Require(next.Stars==state.Stars+1,"Signals changed out of order");
                label="Star"+next.Stars;
                if (next.Complete) completion=tick;
            }
            state=next;
            if (label!=null) crossings.Add(new(label,tick,pressed,state,Digest()));
            if (state.Complete && tick%4==0 && tick>=completion+90) break;
        }
        Require(completion>0 && state is { Complete:true, Stars:3, Jumps:3, Falls:0 } &&
            state.Ticks==completion && climbed && incline && ride && descended,"Incomplete Highline route");
        var digest=project.WorldDigest(Now());
        crossings.Add(new("Finish",inputs.Count,pressed,state,Digest()));
        var run=new HighlineRun(inputs.Count,completion,Digest(),crossings.ToArray(),
            preview.PeakStep,preview.LandingStep,flight.Select(p=>p.Position).ToArray(),discrepancy);
        var replay=InputReplay.Capture(project.Actions,inputs.ToArray(),digest);
        string file=Path.Combine(output,"Run.creplay");
        replay.SaveNew(file);
        Require(project.ScriptAllocatedBytes==0,"Courier callbacks allocated");
        project.Stop(Now());
        Require(project.WorldDigest(Now())==authored,"Stop changed the authored course");
        var samples=new TickSample[Project.ProfileHistory];
        var window=project.ReadRecentProfile(samples);
        var capture=new TickCapture(samples.AsSpan(0,window.Count));
        Require(capture.Statistics.ManagedBytes==0 && window.Count==inputs.Count && capture.Statistics.Failed==0,
            "The script timing history missed part of the trip");
        capture.SaveNew(Path.Combine(output,"Profile.csv"));
        var options=new JsonSerializerOptions{WriteIndented=true,IncludeFields=true};
        File.WriteAllText(Path.Combine(output,"Run.json"),JsonSerializer.Serialize(run,options));
        project.SetProfile(Now(),window.Status.Version,ProfileMode.Off,true);
        project.Play(Now());
        Require(project.AdvanceReplay(Now(),InputReplay.Load(file,project.Actions))==digest &&
            ReadCourier(project)==state && project.ScriptAllocatedBytes==0,"Highline replay diverged");
        project.Stop(Now());
        TryAgain(project,authored);
        Console.WriteLine($"Highline 3/3 in {completion} ticks, recorded {inputs.Count}, world={run.World}, callback bytes=0");
        return (run,replay);
    }
}
