using Cosmic;
using Cosmic.Tools;
using System.IO;
using System.Numerics;
using System.Text.Json;

namespace Cosmic.StudioChecks;

internal static partial class Checks
{
    private readonly record struct Voyage(int Wave,int Caught,int Score,bool Playing,bool Complete,
        int Issued,int Settled,int Cleared,bool Retry,float Position,float NextX,int LitMask,int MissMask);
    private sealed record PaperLamp(ulong Id,ulong Serial,ulong Age,uint Tag,SpawnStatus Status,
        int Drop,int Uses,bool Falling,Vector3 Launch);
    private sealed record Sailing(string Label,int Tick,Voyage State,PaperLamp[] Lamps,string World);
    private sealed record LanternRun(int Ticks,int Finish,string World,Sailing[] Points);

    private sealed class Pier(Project project)
    {
        private readonly ulong[] owner=[1];
        private readonly ScriptField[] ferry=new ScriptField[13];
        private readonly SpawnInstance[] pool=new SpawnInstance[4];
        private readonly ulong[] ids=new ulong[4];
        private readonly ScriptField[] lamps=new ScriptField[16];
        private Revision Now=>project.State.Revision;
        internal Voyage Read()
        {
            Require(project.ReadObservations(Now,7401,owner,ferry)==13,"Ferry observations changed");
            for (int i=0;i<ferry.Length;++i) Require(ferry[i].Id==10+i,"Ferry field order");
            return new(ferry[0].Integer,ferry[1].Integer,ferry[2].Integer,ferry[3].Boolean,ferry[4].Boolean,
                ferry[5].Integer,ferry[6].Integer,ferry[7].Integer,ferry[8].Boolean,ferry[9].Number,
                ferry[10].Number,ferry[11].Integer,ferry[12].Integer);
        }

        internal SpawnStats Inspect()
        {
            Require(project.ReadSpawnInstances(Now,2,0,pool,out var stats)==new SpawnPage(4,4),
                "Expected four lanterns");
            for(int i=0;i<4;i++) ids[i]=pool[i].RootId;
            Require(project.ReadObservations(Now,7402,ids,lamps)==16,"Lantern observations changed");
            for (int i=0;i<4;++i)
            {
                var slot=pool[i];
                bool active=slot.Status is SpawnStatus.Active or SpawnStatus.Retiring;
                Require(slot.Ordinal==i && slot.TemplateId==2 && (slot.Serial==0)==(slot.Status==SpawnStatus.Dormant)
                    && (slot.Tag==0)==(slot.Status==SpawnStatus.Dormant),"Invalid lantern identity");
                if (!project.TryReadBody(Now,slot.RootId,out var p))
                    throw new InvalidOperationException($"Missing lantern body {slot.RootId} at tick {Now.Tick}");
                if (p.Suspended==active || lamps[i*4+2].Boolean!=active ||
                    lamps[i*4].Integer!=(active ? slot.Tag : 0) ||
                    lamps[i*4+3].Vector!=(active ? slot.StartPosition : Vector3.Zero))
                    throw new InvalidOperationException($"Lantern {slot.RootId} at tick {Now.Tick} is {slot.Status} "+
                        $"with tag {slot.Tag}, suspended={p.Suspended}, falling={lamps[i*4+2].Boolean}, "+
                        $"drop={lamps[i*4].Integer}, launch={lamps[i*4+3].Vector}, origin={slot.StartPosition}");
                if (active) Require(p.Position.X==slot.StartPosition.X && p.LinearVelocity.Y<0,"Lantern flight");
            }
            return stats;
        }

        internal PaperLamp[] Snapshot()
        {
            var result=new PaperLamp[pool.Length];
            for (int i=0;i<result.Length;++i)
            {
                var slot=pool[i];
                result[i]=new(slot.RootId,slot.Serial,slot.AgeTicks,slot.Tag,slot.Status,
                    lamps[i*4].Integer,lamps[i*4+1].Integer,lamps[i*4+2].Boolean,lamps[i*4+3].Vector);
                Require(project.Find(slot.RootId).VisibleInHierarchy==result[i].Falling,
                    "Lantern visibility disagrees with active status");
            }
            return result;
        }
    }

    private static void MissAndRecall(Project project,Pier pier)
    {
        Revision Now()=>project.State.Revision;
        project.Play(Now());
        var sail=project.Actions.Sample(taps:["Sail"]);
        project.Advance(Now(),1,-Vector2.UnitX,sail);
        project.Advance(Now(),712,-Vector2.UnitX);
        Require(pier.Read() is { Playing:false,Retry:true,Caught:1,Settled:6,Cleared:0,MissMask:59 } &&
            pier.Inspect().Available==4,"Missed lanterns did not lead to retry");
        var failure=project.CaptureState(Now());
        project.Advance(Now(),1,default,sail);
        project.Advance(Now(),101);
        Require(pier.Read() is { Playing:true,Retry:false,Issued:2,Score:0 } && pier.Inspect().Active==2,
            "The failed score persisted into the next wave");
        project.Advance(Now(),1,default,project.Actions.Sample(taps:["Restart"]));
        Require(pier.Inspect().Retiring==2 && pier.Read() is { Playing:false,Score:0,Cleared:0 },"Recall");
        project.Advance(Now(),1);
        Require(pier.Inspect().Available==4 && project.ScriptAllocatedBytes==0,"Recall left a live member");
        project.Stop(Now());
        project.Play(Now(),failure);
        Require(pier.Read() is { Playing:false,Retry:false,Cleared:0,Score:0 } && pier.Inspect().Available==4,
            "An unfinished wave earned credit on restore");
        project.Stop(Now());
    }

    // Each wave starts in a new Play. Also record the inputs to check a
    // fresh exported player process against the saved and displayed ticks.
    private static void ResumeWaves(Project project,Pier pier,string output)
    {
        Revision Now()=>project.State.Revision;
        string folder=Directory.CreateDirectory(Path.Combine(output,"Progress")).FullName;
        var slot=new GameSaveSlot(folder,project.GameId,0);
        float departure=project.Find(1).World.M41;
        SaveLoad prior=default;
        var history=new List<object>();
        var launch=project.Actions.Sample(taps:["Sail"]);
        for (int wave=1;wave<=3;++wave)
        {
            project.PlayWithCheckpoints(Now(),slot,prior.Revision);
            var state=pier.Read();
            Require(project.RestoredTick==prior.Snapshot?.Tick && project.Checkpoint.Phase==CheckpointPhase.Ready &&
                state.Wave==wave && state.Score==(wave-1)*6 && state.Cleared==wave-1 &&
                state is { Playing:false,Complete:false,Settled:0,Issued:0 } && state.Position==departure &&
                pier.Inspect().Available==4 && pier.Snapshot().All(x=>x.Uses==0),"Incorrect departure");
            List<object> commands=[];
            int goal=0;
            for (int tick=1;tick<=900;++tick)
            {
                bool tap=tick==17;
                int horizontal=Steer(state);
                string[] taps=tap ? ["Sail"] : [];
                commands.Add(new { ticks=1,horizontal,taps });
                project.Advance(Now(),1,new(horizontal,0),tap ? launch : default);
                state=pier.Read();
                if (state.Cleared==wave && goal==0) goal=tick;
                if (goal!=0 && tick%4==0 && tick>=goal+32) break;
            }
            Require(goal>0 && state.Caught==6 && state.Score==wave*6 && state.Complete==(wave==3) &&
                project.ScriptAllocatedBytes==0 && pier.Inspect().Available==4,"Missed a wave");
            ulong session=Now().Tick,game=(prior.Snapshot?.Tick ?? 0)+(ulong)goal;
            string world=project.WorldDigest(Now()).ToString("x16");
            project.Stop(Now());
            Require(project.Checkpoint is { Phase:CheckpointPhase.Saved, Failure:null, CleanupPending:false, SyncPending:false } &&
                project.Checkpoint.SavedTick==game,"Checkpoint was not committed");
            var saved=slot.Read();
            Require(saved.Snapshot is { Count:1,StoredBytes:132 } && saved.Snapshot.Tick==game &&
                saved.Revision.Latest==(uint)wave && !saved.Revision.Recovered,"Invalid saved wave");
            var record=saved.Snapshot![0];
            var reader=record.Open();
            Require(record.Key==new SaveKey(Type:7401,Owner:1) && record.Version==1,
                $"Expected only the ferry record at version 1. Found {record.Key} v{record.Version}");
            int caught=reader.ReadInt32();
            Require(caught==(1<<(6*wave))-1,$"Incorrect catch bits after wave {wave}, found {caught:x}");
            reader.RequireEnd();
            File.WriteAllText(Path.Combine(output,$"Wave{wave}.json"),JsonSerializer.Serialize(commands));
            history.Add(new { wave,session,world,game,hash=saved.Revision.Digest });
            prior=saved;
        }

        project.PlayWithCheckpoints(Now(),slot,prior.Revision);
        Require(pier.Read() is { Complete:true,Score:18,Cleared:3 } && pier.Inspect().Available==4,
            "The completed bank was lost");
        project.Advance(Now(),120);
        project.Stop(Now());
        Require(slot.Read().Revision==prior.Revision,"Opening the completed game wrote another checkpoint");
        project.PlayWithCheckpoints(Now(),slot,prior.Revision);
        project.Advance(Now(),1,default,project.Actions.Sample(taps:["Restart"]));
        ulong resetFirst=project.WorldDigest(Now());
        project.Stop(Now());
        var reset=slot.Read();
        Require(reset.Revision.Latest==4 && reset.Snapshot!.Tick==prior.Snapshot!.Tick+1,"Restart was not saved");
        project.PlayWithCheckpoints(Now(),slot,reset.Revision);
        Require(pier.Read() is { Complete:false,Playing:false,Score:0,Cleared:0,Wave:1 } &&
            pier.Inspect().Available==4,"Restart restored the wrong bank");
        project.Advance(Now(),1);
        Require(project.WorldDigest(Now())==resetFirst,"Restart retained the completed scoreboard on its first tick");
        project.Stop(Now());
        project.Play(Now());
        project.Advance(Now(),1);
        Require(project.WorldDigest(Now())==resetFirst,"The first tick after restart differs from a fresh game");
        project.Stop(Now());
        File.WriteAllText(Path.Combine(output,"Waves.json"),JsonSerializer.Serialize(history));
        Console.WriteLine("All three wave checkpoints and restart restored with fresh lanterns");
    }

    private static int Steer(Voyage state)=>state.Playing && Math.Abs(state.NextX-state.Position)>.04f ?
        Math.Sign(state.NextX-state.Position) : 0;

    private static async Task<(LanternRun Run,InputReplay Replay)> Sail(GameWorkspace game,string output)
    {
        using var source=new ScriptSource(game.AssemblyPath,deferred:true);
        using var project=Project.OpenEditable(game.Id,game.Scene,game.Assets,game.Cache,measureAllocations:true);
        var tools=new SceneTools(project,game.Saves,null,project.Actions,null,source);
        var build=await game.Start(tools);
        if (!build.Succeeded) throw new InvalidOperationException(build.Issue+Environment.NewLine+build.Output);
        Require(game.Imported && project.ScriptTypes.Single(t=>t.Id==7402).PoolSize==4,"Missing lantern template");
        Revision Now()=>project.State.Revision;
        var authored=project.WorldDigest(Now());
        uint rows=project.State.Count;
        var sail=project.Actions.Sample(taps:["Sail"]);
        var profile=project.ReadProfile(0,[]);
        project.SetProfile(Now(),profile.Version,ProfileMode.Scripts,true);
        project.Play(Now());
        var pier=new Pier(project);
        Require(project.State.Count==rows+9 && project.SaveParticipants==1 && pier.Inspect().Available==4,
            "Each additional lantern needs a root, a light and a silk shade");
        List<TickInput> inputs=[];
        List<Sailing> points=[];
        List<(SaveSnapshot State,int Cleared,int Score,ulong At)> saves=[];
        var state=pier.Read();
        int launch=33,finish=0,events=0;
        for (int tick=1;tick<=Project.ProfileHistory;++tick)
        {
            bool tap=!state.Playing && !state.Complete && tick>=launch;
            int direction=Steer(state);
            var input=new TickInput(new(direction,0),tap ? sail : default);
            inputs.Add(input);
            project.Advance(Now(),1,input.Move,input.Buttons);
            var next=pier.Read();
            var reserve=pier.Inspect();
            var physics=project.PhysicsStatus(Now()) ?? throw new InvalidOperationException("No solver");
            Require(physics is { Bodies:5, ScratchFallbacks:0, BufferFallbacks:0 } &&
                physics.Suspended==reserve.Available+reserve.Queued,"Lantern population");
            events+=checked((int)physics.ContactEvents);
            Require(!next.Retry && next.MissMask==0 && next.Caught==next.Settled &&
                next.Caught==BitOperations.PopCount((uint)next.LitMask) && next.Issued>=next.Settled &&
                project.TryReadBody(Now(),1,out var vessel) && vessel.Position.X==next.Position,
                "Ferry score or position disagrees with the solver");
            string? label=tick switch {33=>"Queued",34=>"Flight",138=>"Pair",_=>null};
            if (next.Wave==1 && next.Playing)
            {
                if (next.Caught==1 && state.Caught==0) label="Catch";
                if (next.Issued==5 && state.Issued==4) label="Return";
            }
            if (next.Playing && next.Issued==2 && state.Issued==1)
                saves.Add((project.CaptureState(Now()),next.Cleared,next.Cleared*6,Now().Tick));
            if (state.Playing && !next.Playing)
            {
                Require(next.Caught==6 && next.Cleared==next.Wave && next.Score==next.Wave*6,
                    "Incorrect wave completion");
                label=next.Wave switch {1=>"First",2=>"Second",_=>"Third"};
                launch=tick+64;
                saves.Add((project.CaptureState(Now()),next.Cleared,next.Score,Now().Tick));
                if (next.Complete) finish=tick;
            }
            state=next;
            if (state.Complete && tick%4==0 && tick>=finish+96) label="Finish";
            if (label==null) continue;
            var slots=pier.Snapshot();
            if (label=="Return") Require(slots[0] is { Id:2,Serial:2,Tag:5,Status:SpawnStatus.Queued },
                "The first lantern did not return in FIFO order");
            points.Add(new(label,tick,state,slots,project.WorldDigest(Now()).ToString("x16")));
            if (label=="Finish") break;
        }
        Require(points.Count==9 && saves.Count==6 && state is { Complete:true,Score:18,Cleared:3 } &&
            events==36 && pier.Inspect().Available==4 && pier.Snapshot().Sum(s=>s.Uses)==18,
            $"Incomplete Moonwake trace with {events} contact transitions");
        ulong digest=project.WorldDigest(Now());
        var run=new LanternRun(inputs.Count,finish,digest.ToString("x16"),points.ToArray());
        var replay=InputReplay.Capture(project.Actions,inputs.ToArray(),digest);
        string file=Path.Combine(output,"Run.creplay");
        replay.SaveNew(file);
        Require(project.ScriptAllocatedBytes==0,"Moonwake callbacks allocated");
        project.Stop(Now());
        Require(project.WorldDigest(Now())==authored && project.State.Count==rows,"Stop changed the harbor");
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
        Require(project.AdvanceReplay(Now(),InputReplay.Load(file,project.Actions))==digest && pier.Read()==state &&
            pier.Inspect().Available==4 && project.ScriptAllocatedBytes==0,"Moonwake replay diverged");
        project.Stop(Now());
        foreach (var save in saves)
        {
            project.Play(Now(),save.State);
            var restored=pier.Read();
            Require(project.RestoredTick==save.At && Now().Tick==0 && restored is { Playing:false,Retry:false } &&
                restored.Cleared==save.Cleared && restored.Score==save.Score && restored.Complete==(save.Cleared==3) &&
                pier.Inspect().Available==4 && pier.Snapshot().All(x=>x.Uses==0),"Checkpoint retained a flight");
            project.Advance(Now(),1,default,sail);
            project.Advance(Now(),1);
            Require((pier.Read().Playing || restored.Complete) && project.ScriptAllocatedBytes==0,"Resume");
            var again=project.CaptureState(Now());
            project.Stop(Now());
            project.Play(Now(),again);
            Require(project.RestoredTick==save.At+2 && Now().Tick==0 && pier.Read()==restored &&
                pier.Inspect().Available==4 && pier.Snapshot().All(x=>x.Uses==0),"Repeated restore changed the bank");
            project.Stop(Now());
        }
        MissAndRecall(project,pier);
        ResumeWaves(project,pier,output);
        Require(project.WorldDigest(Now())==authored && project.State.Count==rows,"A retry changed the authored scene");
        Console.WriteLine($"Moonwake 18 catches in {finish} ticks, recorded {inputs.Count}, world={run.World}, callback bytes=0");
        return (run,replay);
    }
}
