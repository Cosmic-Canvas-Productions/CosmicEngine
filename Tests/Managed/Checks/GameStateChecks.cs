using Cosmic;
using Cosmic.StateChecks;
using System.Diagnostics;
using static Checks.Program;

namespace Checks;

internal static partial class LevelChecks
{
    internal static void GameStates(string directory)
    {
        Guid gameId=Guid.NewGuid();
        var scripts=typeof(Travel).Assembly;
        string root=Directory.CreateDirectory(Path.Combine(directory,"GameState-"+Guid.NewGuid().ToString("N"))).FullName;
        string folder=Directory.CreateDirectory(Path.Combine(root,"Levels")).FullName;
        string scene=Path.Combine(root,"Game.scene.json");
        string seed=Path.Combine(root,"Seed.scene.json");
        string single=Path.Combine(Directory.CreateDirectory(Path.Combine(root,"Solo")).FullName,"Game.scene.json");
        File.WriteAllText(seed,"""{"cosmicScene":1,"lastId":"0","objects":[]}""");
        ulong[][] links=[[1,2,ulong.MaxValue],[1,2],[1],[]];
        for (int id=0;id<links.Length;++id)
        {
            using var edit=new Project(seed,scripts);
            if (links[id].Length!=0)
                edit.CreateBatch(edit.State.Revision,[new("Traveller",Scripts:links[id])]);
            edit.CreateBatch(edit.State.Revision,[new("Camera",Camera:new(1.05f))]);
            edit.SaveNew(edit.State.Revision,id==0 ? scene : Path.Combine(folder,id+".scene.json"));
        }
        CheckSchemas(seed);
        File.Copy(scene,single);
        File.WriteAllText(Path.Combine(root,"Game.levels.json"),"""
            {"cosmicLevels":1,"levels":[{"id":1,"name":"Dawn"},{"id":2,"name":"Dusk"},{"id":3,"name":"Night"}]}
            """);
        using var game=new Project(gameId,scene,scripts,true);
        Revision Now()=>game.State.Revision;
        Journey Data()=>game.ReadGameState<Journey>(Now());
        Inventory Bag()=>game.ReadGameState<Inventory>(Now());
        Journey.Owner=Environment.CurrentManagedThreadId;
        Check(Journey.Constructions==0 && game.GameStates.Select(x=>x.Id).SequenceEqual([1u,uint.MaxValue]) &&
            game.GameStates.Sum(x=>x.Bytes)==32,"The schema constructed a game or the declared storage changed");
        Reject<InvalidOperationException>(()=>Data());
        Check(game.GameObservationCount==4,"Wrong observed game schema");
        Reject<InvalidOperationException>(()=>game.ObserveGameState(Now()));
        var baseline=new SaveSnapshot[29];
        int compared=0;

        void Inspect(int tick)
        {
            var state=game.State;
            int first=Math.Min(tick,5),second=Math.Clamp(tick-5,0,9),third=Math.Clamp(tick-14,0,7),
                fourth=Math.Clamp(tick-21,0,4);
            uint level=tick switch { <5=>0, <14=>1, <21=>2, <25=>0, _=>3 };
            int points=9+first+2*second+3*third+fourth+(tick<5 ? 0 : tick<14 ? 100 : 300);
            ulong coins=(ulong)(2*first+3*second+4*third+2*fourth);
            uint visits=tick switch { <5=>1, <14=>2, <21=>3, _=>4 };
            var value=Data();
            Check(state.LevelId==level && state.GameTick==(ulong)tick && value.Steps==(ulong)Math.Min(tick,25) &&
                value.Points==points && value.Last==(level==3 ? 0 : level) &&
                Bag().Coins==coins && Bag().Entries==visits,"Wrong cross-level data at "+tick);
            if (level!=3) Check(game.Find(1).Local.M41==points,"Game state and active component disagree");
            var all=game.ObserveGameState(Now());
            var begin=game.ObserveGameState(Now(),0,1);
            var rest=game.ObserveGameState(Now(),begin.Next,3);
            Check(all.Total==4 && all.Next==0 && begin.Next==1 && rest.Next==0 &&
                all.Fields.SequenceEqual(begin.Fields.Concat(rest.Fields)) &&
                all.Fields[0] is { StateId:1, FieldId:2, Name:"Points", Kind:"int" } &&
                all.Fields[0].Value==points.ToString(System.Globalization.CultureInfo.InvariantCulture) &&
                all.Fields[1] is { StateId:1, FieldId:uint.MaxValue, Name:"Steps", Kind:"ulong" } &&
                all.Fields[1].Value==value.Steps.ToString(System.Globalization.CultureInfo.InvariantCulture) &&
                all.Fields[2] is { StateId:uint.MaxValue, FieldId:1, Name:"Entries", Kind:"uint" } &&
                all.Fields[2].Value==visits.ToString(System.Globalization.CultureInfo.InvariantCulture) &&
                all.Fields[3] is { StateId:uint.MaxValue, FieldId:3, Name:"Coins", Kind:"ulong" } &&
                all.Fields[3].Value==coins.ToString(System.Globalization.CultureInfo.InvariantCulture) &&
                all.Fields.All(f=>f.Name!="Last"),"Game data observation leaked or reordered fields");
            value.Points=-1;
            Check(Data().Points==points,"Inspection leaked a writable game reference");
        }

        game.Play(Now());
        Reject<ArgumentOutOfRangeException>(()=>game.ObserveGameState(Now(),-1));
        Reject<ArgumentOutOfRangeException>(()=>game.ObserveGameState(Now(),5));
        Reject<ArgumentOutOfRangeException>(()=>game.ObserveGameState(Now(),0,257));
        Reject<ArgumentOutOfRangeException>(()=>game.ObserveGameState(Now(),0,0));
        Check(game.ObserveGameState(Now(),4,256).Fields.Length==0,"An exhausted page wrapped");
        for (int tick=0;tick<baseline.Length;++tick)
        {
            if (tick!=0) game.Advance(Now(),1);
            Inspect(tick);
            var image=game.CaptureState(Now());
            baseline[tick]=image;
            var expected=links[game.State.LevelId!.Value].Select(x=>new SaveKey(x,1))
                .Concat([new SaveKey(1,0),new SaveKey(2,0),new SaveKey((ulong)uint.MaxValue+1,0),
                    GameSaveKeys.LevelMemory]).Order().ToArray();
            Check(image.Count==expected.Length && image.GameStateCount==2 && Enumerable.Range(0,image.Count).All(i=>image[i].Key==expected[i]),
                "Unstable game and component record order");
            Inspect(tick);
        }
        game.Stop(Now());
        Check(Journey.Constructions==1 && Travel.Starts==4 && Travel.Departures==4 && Travel.Restored==0,
            "A level change reconstructed persistent data or leaked an instance");

        var slot=new GameSaveSlot(root,gameId,7);
        SaveRevision revision=slot.Read().Revision;
        for (int tick=0;tick<baseline.Length;++tick)
        {
            revision=slot.Commit(revision,baseline[tick]).Revision;
            var prior=slot.Read().Snapshot!;
            var start=Now();
            int reads=Journey.Reads;
            int births=Journey.Constructions;
            using var staged=game.PrepareRestoreAsync(start,prior).GetAwaiter().GetResult();
            Check(reads==Journey.Reads && births==Journey.Constructions,"Preparation invoked game code");
            game.Restore(start,staged);
            Reject<InvalidOperationException>(()=>game.ReadGameState<Journey>(start));
            Reject<InvalidOperationException>(()=>game.ObserveGameState(start));
            Check(Journey.Reads==reads+1 && Journey.Constructions==births+1,"The restored run built more than one game");
            for (int i=tick;i<baseline.Length;++i)
            {
                if (i!=tick) game.Advance(Now(),1);
                Inspect(i);
                CompareBoundary(baseline[i],game.CaptureState(Now()));
                ++compared;
            }
            game.Stop(Now());
            Reject<InvalidOperationException>(()=>Data());
            Check(Journey.Constructions==births+1 && slot.Read().Revision==revision,"Restoration replaced game data");
        }
        Check(compared==435 && Travel.Restored==25,"RestoredTick was confused with entering a subsequent level");
        CheckRetainedLevelMigration(game,baseline[8]);

        // A provisional OnStart can mutate both values and then fail.
        // Neither the failed changes nor a stale prefetch may escape.
        Travel.Reject=true;
        game.Play(Now());
        game.Advance(Now(),5);
        Check(game.LastLevelVisit?.Result==LevelResult.StartupFailed && game.State.LevelId==0 &&
            Data().Points==14 && Data().Last==0 && Bag().Coins==10 && Bag().Entries==1,
            "The failed candidate changed live game values");
        Travel.Reject=false;
        game.Advance(Now(),1);
        Check(game.LastLevelVisit?.Result==LevelResult.Entered && game.State.LevelId==1 &&
            Data().Points==115 && Data().Steps==6 && Bag().Coins==12 && Bag().Entries==2,
            "Retry copied stale state from the prefetch step");
        game.Stop(Now());

        Travel.FailStop=true;
        game.Play(Now());
        game.Advance(Now(),5);
        Check(game.LastLevelVisit?.Result==LevelResult.CleanupFailed,"Previous cleanup failure disappeared");
        Inspect(5);
        game.Stop(Now());
        Travel.FailStop=false;

        // Budget rejection is checked before an incoming world can borrow
        // or modify the game values. A direct load uses the same limit.
        game.SetLevelBudget(Now(),new(){ GameStateBytes=31 });
        Reject<InvalidOperationException>(()=>game.Play(Now(),baseline[8]));
        game.Play(Now());
        game.Advance(Now(),5);
        Check(game.LastLevelVisit?.Result==LevelResult.LoadFailed && game.State.LevelId==0 &&
            Data().Points==14 && Bag().Entries==1,"A refused destination changed game values");
        game.Stop(Now());
        game.SetLevelBudget(Now(),new(){ GameStateBytes=32 });

        // A game serializer may have a non-readonly implementation. Save
        // failures are isolated from the live version of a value.
        game.Play(Now(),baseline[8]);
        Journey.DenyWrite=true;
        Reject<InvalidOperationException>(()=>game.CaptureState(Now()),"game state 1");
        Journey.DenyWrite=false;
        CompareBoundary(baseline[8],game.CaptureState(Now()));
        game.Stop(Now());

        SaveSnapshot Rewrite(uint version,bool missing=false,bool trailing=false,bool wrong=false)
        {
            var original=baseline[8];
            var builder=new SaveBuilder(gameId,original.Tick,original.Count-(missing ? 1 : 0));
            for (int i=0;i<original.Count;++i)
            {
                var old=original[i];
                byte[] bytes=old.Payload.ToArray();
                if (old.Key!=new SaveKey(2,0))
                {
                    var key=wrong && i==original.Count-1 ? old.Key with { Type=old.Key.Type+1 } : old.Key;
                    builder.Add(key,old.Version,w=>w.WriteBytes(bytes));
                }
                else if (!missing)
                {
                    if (version==1) bytes=bytes[..^4];
                    builder.Add(old.Key,version,w=>
                    {
                        w.WriteBytes(bytes);
                        if (trailing) w.Write(0u);
                    });
                }
            }
            return builder.Finish();
        }

        int originalReads=Journey.Reads;
        int originalStarts=Travel.Starts;
        var originalState=game.State;
        void Refuse(SaveSnapshot snapshot)
        {
            try { game.Play(Now(),snapshot); }
            catch (Exception problem) when (problem is InvalidDataException or InvalidOperationException or ArgumentException)
            {
                Check(game.State==originalState && Travel.Starts==originalStarts && slot.Read().Revision==revision,
                    "Rejected data invoked OnStart or changed the edited scene or checkpoint");
                return;
            }
            throw new InvalidOperationException("Bad game state was restored");
        }
        Refuse(Rewrite(2,missing:true));
        Refuse(Rewrite(3));
        Refuse(Rewrite(40973));
        Refuse(Rewrite(2,wrong:true));
        Check(Journey.Reads==originalReads,"The full directory was not validated before ReadState");
        Refuse(Rewrite(2,trailing:true));
        Journey.DenyRead=true;
        Refuse(Rewrite(2));
        Journey.DenyRead=false;
        game.Play(Now(),Rewrite(1));
        CompareBoundary(baseline[8],game.CaptureState(Now()));
        game.Stop(Now());
        game.Play(Now(),Rewrite(40972));
        CompareBoundary(baseline[8],game.CaptureState(Now()));
        game.Stop(Now());
        Check(Journey.Reads==originalReads+4,"Incorrect number of data migrations");

        var automatic=new GameSaveSlot(root,gameId,9);
        Travel.InPlaySave=true;
        game.PlayWithCheckpoints(Now(),automatic);
        game.Advance(Now(),8);
        game.Stop(Now());
        Check(Travel.Requests==1 && game.Checkpoint is { Phase:CheckpointPhase.Saved,SavedTick:5 } &&
            automatic.Read().Revision.Latest==1,"The entering world did not publish the requested game values");
        CompareBoundary(baseline[5],automatic.Read().Snapshot!);
        Travel.InPlaySave=false;
        game.PlayWithCheckpoints(Now(),automatic);
        game.Advance(Now(),3);
        CompareBoundary(baseline[8],game.CaptureState(Now()));
        game.Stop(Now());

        // Shared<T> still resets each level. Game state must not leak
        // between projects, even if they share the assembly and game GUID.
        using (var other=new Project(gameId,scene,scripts,true))
        {
            game.Play(Now());
            game.Advance(Now(),15);
            other.Play(other.State.Revision);
            other.Advance(other.State.Revision,2);
            Check(other.ReadGameState<Journey>(other.State.Revision).Points==11 &&
                other.ReadGameState<Inventory>(other.State.Revision).Coins==4,"Projects shared progress");
            Inspect(15);
            game.Stop(Now());
            other.Stop(other.State.Revision);
        }

        // Without a level list, the first game record can be interleaved
        // with ordinary script IDs. A fresh Play starts from defaults.
        using (var solo=new Project(gameId,single,scripts,true))
        {
            Revision Here()=>solo.State.Revision;
            Check(solo.InspectCheckpointCapacity(Here()) is { Records:5,FitsDirectory:true },
                "Game values were missing during save preflight");
            solo.Play(Here());
            solo.Advance(Here(),64);
            var partial=solo.CaptureState(Here());
            Check(partial.Count==5 && partial.GameStateCount==2 && partial.LevelId==null && partial[0].Key==new SaveKey(1,1) &&
                partial[1].Key==new SaveKey(2,0),"Game data changed the single-level format");
            solo.Advance(Here(),4);
            var final=solo.CaptureState(Here());
            solo.Stop(Here());
            solo.Play(Here(),partial);
            solo.Advance(Here(),4);
            CompareBoundary(final,solo.CaptureState(Here()));
            solo.Stop(Here());
            solo.Play(Here());
            Check(solo.ReadGameState<Journey>(Here()).Points==9,"A fresh play inherited progress");
            solo.Stop(Here());
            var original=baseline[0];
            var key=GameSaveKeys.Value(1);
            var moved=GameSaveKeys.Value(7);
            var shifted=original.ChangeRecords(gameId,[new(key,2,moved)]).Snapshot;
            CompareBoundary(original,shifted.ChangeRecords(gameId,[new(moved,2,key)]).Snapshot);
            var additive=original.ChangeRecords(gameId,[new(key,2,null)]).Snapshot;
            Reject<InvalidOperationException>(()=>game.Play(Now(),additive));
            game.Play(Now(),additive.ForRestore(RestoreOptions.InitializeNewValues));
            Check(game.Restoration is { NewValues:1 } && Data().Points==9 && Bag().Entries==1,
                "An additive game value missed its constructor or altered the saved inventory");
            CompareBoundary(original,game.CaptureState(Now()));
            game.Stop(Now());
        }

        Travel.Quiet=true;
        game.Play(Now());
        game.Advance(Now(),512);
        var priorBytes=game.ScriptAllocatedBytes;
        var stamp=Now();
        var startTime=Stopwatch.GetTimestamp();
        long bytes=GC.GetAllocatedBytesForCurrentThread();
        game.Advance(stamp,65536);
        bytes=GC.GetAllocatedBytesForCurrentThread()-bytes;
        double elapsed=Stopwatch.GetElapsedTime(startTime).TotalMilliseconds;
        long allocated=game.ScriptAllocatedBytes-priorBytes;
        Check(bytes==0 && allocated==0 && Data().Steps==66048 && Data().Points==66057 &&
            Bag().Coins==132096 && Bag().Entries==1,
            $"Steady game state allocated {bytes} owner and {allocated} callback bytes or diverged");
        game.Stop(Now());
        Travel.Quiet=false;
        Check(Travel.Starts==Travel.Departures,"A game component survived a rejected or stopped world");
        Console.WriteLine($"Game-wide state passed {compared} continuations, failed arrival, cleanup, budgets, " +
            "migration, current-tick writes, isolated projects, a single scene and 2 typed values.");
        Console.WriteLine($"65536 steady ticks took {elapsed:F3} ms with {bytes} managed owner and {allocated} callback bytes.");
    }

    private static void CheckRetainedLevelMigration(Project game,SaveSnapshot original)
    {
        Revision Now()=>game.State.Revision;
        // The game left the starting room at tick 5. Replace the retained
        // component with an obsolete script ID in a version-one checkpoint.
        SaveSnapshot Historic(ulong type,uint schema=1,uint level=0)
        {
            var builder=new SaveBuilder(original.GameId,original.Tick,original.Count);
            for (int i=0;i<original.Count;++i)
            {
                var record=original[i];
                byte[] bytes=record.Payload.ToArray();
                if (record.Key!=GameSaveKeys.LevelMemory)
                    builder.Add(record.Key,record.Version,w=>w.WriteBytes(bytes));
                else builder.Add(record.Key,schema,w=>
                {
                    w.Write(1); w.Write(level); w.Write(5UL);
                    w.Write(type==0 ? 0 : 1); w.Write(type==0 ? 0 : 4);
                    if (type==0) return;
                    w.Write(type); w.Write(1UL); w.Write(1u); w.Write(4);
                    w.Write(0x71u);
                });
            }
            return builder.Finish();
        }

        foreach (var invalid in new[]{ Historic(0),Historic(731,3),Historic(732,1,7),Historic(0,2,uint.MaxValue) })
            Reject<InvalidOperationException>(()=>game.Play(Now(),invalid.ForRestore(RestoreOptions.Compatible)));
        var removed=Historic(731,1,7);
        Reject<InvalidOperationException>(()=>game.Play(Now(),removed));
        game.Play(Now(),removed.ForRestore(RestoreOptions.ApplyDeclaredChanges));
        Check(game.Restoration?.ChangedRecords==1 && game.CaptureState(Now()).TryGet(GameSaveKeys.LevelMemory,out var pruned)
            && pruned.Open().ReadInt32()==0,"An explicitly retired level retained its directory");
        game.Stop(Now());
        var retired=Historic(731);
        game.Play(Now(),retired.ForRestore(RestoreOptions.Compatible));
        var migrated=game.CaptureState(Now());
        Check(game.Restoration?.ChangedRecords==1 && migrated.TryGet(GameSaveKeys.LevelMemory,out var empty)
            && empty.Version==2 && empty.Payload.Length==24,"An empty visit needs one header and one departure");
        game.Stop(Now());
        foreach (var snapshot in new[]{ retired,migrated })
        {
            Sentinel.Arrival=default;
            game.Play(Now(),snapshot.ForRestore(RestoreOptions.Compatible));
            game.Advance(Now(),13);
            Check(game.State.LevelId==0 && Sentinel.Arrival==(5UL,null,false),
                "Retiring the last dormant record lost the departure tick or marked the new component restored");
            game.Stop(Now());
            game.Play(Now(),snapshot.ForRestore(RestoreOptions.ApplyDeclaredChanges));
            game.Advance(Now(),13);
            Check(game.State.LevelId==2 && game.LastLevelVisit?.Result==LevelResult.StartupFailed,
                "A dormant retirement silently initialized a replacement without permission");
            game.Stop(Now());
        }
        game.Play(Now(),Historic(732).ForRestore(RestoreOptions.ApplyDeclaredChanges));
        game.Advance(Now(),13);
        Check(game.State.LevelId==0 && Sentinel.Arrival==(null,5UL,true),"Moving a dormant record changed its owner or tick");
        Check(game.CaptureState(Now()).TryGet(GameSaveKeys.LevelMemory,out var visits) && visits.Payload.Length==44 &&
            visits.Open().ReadInt32()==2 && game.InspectCheckpointCapacity(Now()).MandatoryPayloadBytes==GameSaveKeys.LevelBytes+44,
            "The two empty departures are missing from the capture or capacity estimate");
        game.Stop(Now());
        Console.WriteLine("Retained checkpoints covered version-one moves, retirements, replacement and re-save before return.");
    }
}
