using Cosmic;
using static Checks.Program;

namespace Checks;

// One persistent script on each of three levels. A second participant
// appears only on level 1. Level 3 contains a camera and no scripts.
[Script(8060)]
public sealed class CrossingCounter : Behaviour,ISaveState
{
    [Expose(1)] public int Zone;
    public uint StateVersion=>1;
    private ulong score;
    private ulong? resumed;
    private int visited;
    internal static readonly int[] Starts=new int[4];
    internal static int Owner,Stops;
    internal static bool RejectStart,RejectRead;
    internal static int Destination=-1;
    internal static int Requests,RequestAt;
    internal static ulong LastAccepted;

    public void ReadState(ref StateReader reader,uint version,ulong savedTick)
    {
        if (RejectRead || version!=1 || reader.ReadInt32()!=Zone) throw new InvalidDataException("Rejected counter");
        score=reader.ReadUInt64();
        visited=reader.ReadInt32();
        resumed=savedTick;
    }

    public void WriteState(StateWriter writer)
    {
        writer.Write(Zone);
        writer.Write(score);
        writer.Write(visited);
    }

    public override void OnStart(ScriptContext item)
    {
        ++Starts[Zone];
        Check(Environment.CurrentManagedThreadId==Owner && item.Time.Tick==0 && item.Levels.Current==Zone &&
              (!resumed.HasValue || item.GameTick==resumed && item.RestoredTick==resumed),"Wrong saved clock or level");
        if (RejectStart) throw new InvalidOperationException("Rejected begin");
        item.Local.M41=score;
    }

    public override void FixedUpdate(ScriptContext item)
    {
        int now=checked((int)item.GameTick);
        score=checked(score+(ulong)(17+Zone*3+now));
        if (item.Levels.Result==LevelResult.Entered) ++visited;
        item.Local.M41=score;
        var levels=item.Levels;
        if (!levels.Enabled) return;
        if (Destination>=0)
        {
            Check(levels.TryEnter((uint)Destination),"Explicit destination refused");
            Destination=-1;
        }
        else switch (now)
        {
            case 2: Check(levels.TryPrepare(1),"Prepare 1 failed"); break;
            case 5: Check(levels.Pending==1 && levels.TryEnter(1),"Entry 1 lost"); break;
            case 9: Check(levels.TryPrepare(2),"Prepare 2 failed"); break;
            case 13: Check(levels.Pending==2 && levels.TryEnter(2),"Entry 2 lost"); break;
            case 16: Check(levels.TryPrepare(0),"Prepare 0 failed"); break;
            case 22: Check(levels.Pending==0 && levels.TryEnter(0),"Return lost"); break;
            case 27: Check(levels.TryEnter(3),"Entry 3 lost"); break;
        }
        if ((RequestAt==0 || RequestAt==now) && item.TryRequestCheckpoint())
        {
            ++Requests;
            LastAccepted=item.GameTick;
            Check(item.TryRequestCheckpoint(),"A second request did not share this tick");
        }
    }

    public override void OnStop()=>++Stops;
}

[Script(8061)]
public sealed class CrossingSecond : Behaviour,ISaveState
{
    private uint ticks;
    public uint StateVersion=>1;
    public void ReadState(ref StateReader reader,uint version,ulong savedTick)=>ticks=reader.ReadUInt32();
    public void WriteState(StateWriter writer)=>writer.Write(ticks);
    public override void FixedUpdate(ScriptContext item)=>++ticks;
}

internal static partial class LevelChecks
{
    private sealed record CrossFiles(Guid Id,string Root,string Scene,string Legacy,string Index,string[] Paths);

    private static CrossFiles CreateCrossing(string directory)
    {
        string root=Directory.CreateDirectory(Path.Combine(directory,"Positions-"+Guid.NewGuid().ToString("N"))).FullName;
        string folder=Directory.CreateDirectory(Path.Combine(root,"Levels")).FullName;
        string scene=Path.Combine(root,"Game.scene.json");
        string old=Path.Combine(Directory.CreateDirectory(Path.Combine(root,"Previous")).FullName,"Game.scene.json");
        string index=Path.Combine(root,"Game.levels.json");
        string empty=Path.Combine(root,"Seed.scene.json");
        File.WriteAllText(empty,"""{"cosmicScene":1,"lastId":"0","objects":[]}""");
        string[] paths=[scene,..Enumerable.Range(1,3).Select(i=>Path.Combine(folder,i+".scene.json"))];
        for (int id=0;id<4;++id)
        {
            using var edit=new Project(empty,Scripts);
            if (id!=3)
                edit.CreateBatch(edit.State.Revision,[new("Shift "+id,Scripts:[8060],Fields:[new(8060,1,id)])]);
            if (id==1) edit.CreateBatch(edit.State.Revision,[new("Second",Scripts:[8061])]);
            edit.CreateBatch(edit.State.Revision,[new("Camera",Camera:new(1.05f))]);
            edit.SaveNew(edit.State.Revision,paths[id]);
        }
        File.Copy(scene,old);
        File.WriteAllText(index,"""
            {"cosmicLevels":1,"levels":[{"id":1,"name":"Dawn"},{"id":2,"name":"Dusk"},{"id":3,"name":"Night"}]}
            """);
        Array.Clear(CrossingCounter.Starts);
        CrossingCounter.Stops=CrossingCounter.Requests=CrossingCounter.RequestAt=0;
        CrossingCounter.LastAccepted=0;
        CrossingCounter.Destination=-1;
        CrossingCounter.RejectRead=CrossingCounter.RejectStart=false;
        CrossingCounter.Owner=Environment.CurrentManagedThreadId;
        return new(Guid.NewGuid(),root,scene,old,index,paths);
    }

    private static void CompareBoundary(SaveSnapshot a,SaveSnapshot b)
    {
        Check(a.GameId==b.GameId && a.LevelId==b.LevelId && a.Count==b.Count && a.Tick==b.Tick &&
            a.StoredBytes==b.StoredBytes,"Wrong saved level or clock at "+a.Tick);
        for (int i=0;i<a.Count;++i)
            Check(a[i].Key==b[i].Key && a[i].Version==b[i].Version && a[i].Payload.SequenceEqual(b[i].Payload),
                $"Different record {i} on level {a.LevelId} at tick {a.Tick}");
    }

    private static SaveSnapshot[] Boundaries(CrossFiles files)
    {
        using var game=new Project(files.Id,files.Scene,Scripts,true);
        Check(game.InspectCheckpointCapacity(game.State.Revision) is { Records:2,FitsDirectory:true,MinimumBytes:180 } &&
            game.InspectCheckpointCapacity(game.State.Revision,new(2,179)) is { FitsDirectory:true,FitsMinimum:false } &&
            game.InspectCheckpointCapacity(game.State.Revision,new(2,180)).FitsMinimum,
            "The registered start omitted its level marker during preflight");
        game.Play(game.State.Revision);
        var snapshots=new SaveSnapshot[29];
        for (int i=0;i<snapshots.Length;++i)
        {
            if (i!=0) game.Advance(game.State.Revision,1);
            var view=game.State;
            uint level=i switch { <5=>0, <13=>1, <22=>2, <27=>0, _=>3 };
            var image=snapshots[i]=game.CaptureState(view.Revision);
            Check(view.LevelId==level && view.RunTick==(ulong)i && image.Tick==(ulong)i &&
                image.LevelId==level && image.Count==(level==1 ? 3 : level==3 ? 1 : 2) &&
                game.SaveParticipants==image.Count-1,"Unexpected capture at "+i);
        }
        game.Stop(game.State.Revision);
        return snapshots;
    }

    internal static void Positions(string directory)
    {
        var files=CreateCrossing(directory);
        var snapshots=Boundaries(files);
        using var game=new Project(files.Id,files.Scene,Scripts,true);
        Revision Now()=>game.State.Revision;
        CheckRetiredMemory(game,snapshots[8]);
        game.Rename(Now(),1,"Unsaved origin");
        game.Select(Now(),1);
        ulong world=game.WorldDigest(Now());
        var slot=new GameSaveSlot(files.Root,files.Id,5);
        var version=slot.Read().Revision;
        int checkedStates=0;
        for (int first=0;first<snapshots.Length;++first)
        {
            var image=snapshots[first];
            version=slot.Commit(version,image).Revision;
            var stored=slot.Read();
            Check(stored.Revision==version && stored.Snapshot!=null,"Missing saved version");
            CompareBoundary(image,stored.Snapshot!);
            var prior=game.State;
            int[] starts=[..CrossingCounter.Starts];
            game.Play(Now(),stored.Snapshot!);
            var state=game.State;
            Check(game.RestoredTick==image.Tick && state.RunTick==0 && state.LevelId==image.LevelId &&
                state.InLevel==(image.LevelId!=0) && state.Revision.Tick==0,"Resumed in the wrong generation");
            for (int id=0;id<starts.Length;++id)
                Check(CrossingCounter.Starts[id]==starts[id]+(id==image.LevelId && id!=3 ? 1 : 0),
                    "A different level ran during restoration");
            for (int i=first;i<snapshots.Length;++i)
            {
                if (i!=first) game.Advance(Now(),1);
                var current=game.State;
                Check(current.RestoredTick==image.Tick && current.RunTick==(ulong)(i-first) &&
                    current.GameTick==(ulong)i,"The restored origin changed");
                CompareBoundary(snapshots[i],game.CaptureState(Now()));
                ++checkedStates;
            }
            game.Stop(Now());
            Check(!game.State.Playing && game.State.CanUndo && game.State.Selection==1 &&
                game.RestoredTick==null && Now().Generation==prior.Revision.Generation &&
                Now()!=prior.Revision && game.WorldDigest(Now())==world && game.Find(1).Name=="Unsaved origin",
                "Resumed play lost edit history or reused a revision");
            Reject<InvalidOperationException>(()=>game.Rename(prior.Revision,1,"Stale"));
        }

        // Old saves always address home. A registry-based save can never
        // silently bind to an unrelated project with the same script IDs.
        using (var old=new Project(files.Id,files.Legacy,Scripts))
        {
            old.Play(old.State.Revision);
            old.Advance(old.State.Revision,1);
            var single=old.CaptureState(old.State.Revision);
            Check(single.Count==1 && single.LevelId==null,"Single-level save layout changed");
            old.Stop(old.State.Revision);
            Reject<InvalidDataException>(()=>old.Play(old.State.Revision,snapshots[0]),"registered");
            game.Play(Now(),single);
            CompareBoundary(snapshots[1],game.CaptureState(Now()));
            game.Stop(Now());
        }
        // Hold the only worker and edit the authoring world while a
        // destination is queued. Neither a late completion nor cancellation
        // may start scripts, erase the edit or change the slot.
        int[] before=[..CrossingCounter.Starts];
        var edit=Now();
        Task<PreparedRestore>? late=null,abandoned=null;
        using var cancel=new CancellationTokenSource();
        WithBlockedWorker(()=>
        {
            late=game.PrepareRestoreAsync(edit,snapshots[8]);
            abandoned=game.PrepareRestoreAsync(edit,snapshots[8],cancel.Token);
            Check(!late.IsCompleted && !abandoned.IsCompleted,"A restore ran on the owner");
            cancel.Cancel();
            game.Rename(edit,1,"Changed during restore");
            Check(!game.State.Playing && game.Find(1).Name=="Changed during restore","Blocked edit while restoring");
        });
        Reject<OperationCanceledException>(()=>abandoned!.GetAwaiter().GetResult());
        using (var stale=late!.GetAwaiter().GetResult())
        {
            Reject<InvalidOperationException>(()=>game.Restore(Now(),stale));
            Reject<InvalidOperationException>(()=>game.Restore(edit,stale));
        }
        Check(game.Find(1).Name=="Changed during restore","A stale checkpoint replaced the latest edit");
        game.Undo(Now());
        PreparedRestore Prepare()=>game.PrepareRestoreAsync(Now(),snapshots[8]).GetAwaiter().GetResult();
        using (var stale=Prepare())
        {
            game.SetLevelBudget(Now(),new(){Objects=1});
            Reject<InvalidOperationException>(()=>game.Restore(Now(),stale));
            game.SetLevelBudget(Now(),new());
        }
        using (var drop=Prepare())
        {
            drop.DisposeAsync().AsTask().GetAwaiter().GetResult();
            Reject<InvalidOperationException>(()=>game.Restore(Now(),drop));
        }
        using (var stopped=Prepare())
            Reject<OperationCanceledException>(()=>game.Restore(Now(),stopped,new(true)));
        using (var ready=Prepare())
        {
            using var other=new Project(files.Id,files.Scene,Scripts);
            Reject<InvalidOperationException>(()=>other.Restore(ready.Origin,ready));
            Check(ready.LevelId==1 && ready.Usage.HasValue && before.SequenceEqual(CrossingCounter.Starts) &&
                game.Find(1).Name=="Unsaved origin" && slot.Read().Revision==version,"Detached startup mutated its owner");
            game.Restore(Now(),ready);
            CompareBoundary(snapshots[8],game.CaptureState(Now()));
            game.Stop(Now());
            Reject<InvalidOperationException>(()=>game.Restore(ready.Origin,ready));
        }
        Check(game.WorldDigest(Now())==world && game.Find(1).Name=="Unsaved origin" &&
            game.State.CanUndo && slot.Read().Revision==version,"Completion changed edit history or the slot");
        Console.WriteLine("Detached checkpoint preparation passed a blocked worker, two cancellations, edit and budget changes, " +
            "disposal, foreign project, single use and exact destination state.");
        int refused=0;
        var unmodified=game.State;
        void Refuse(Action action)
        {
            try { action(); }
            catch (Exception error) when (error is InvalidDataException or InvalidOperationException or
                IOException or ArgumentException)
            {
                Check(game.State==unmodified && game.RestoredTick==null && game.WorldDigest(Now())==world &&
                    slot.Read().Revision==version,"Rejected restore changed the edit scene or slot");
                ++refused;
                return;
            }
            throw new InvalidOperationException("Bad restore was accepted");
        }
        SaveSnapshot Rewrite(Action<byte[]> change,uint schema=1,ulong? clock=null,bool drop=false)
        {
            var original=snapshots[8];
            var builder=new SaveBuilder(files.Id,clock ?? original.Tick,original.Count-(drop ? 1 : 0));
            for (int i=0;i<original.Count-(drop ? 1 : 0);++i)
            {
                var record=original[i];
                byte[] payload=record.Payload.ToArray();
                if (i==0) change(payload);
                builder.Add(record.Key,i==0 ? schema : record.Version,w=>w.WriteBytes(payload));
            }
            return builder.Finish();
        }
        foreach (var broken in new[]{
            Rewrite(a=>a[0]^=1), Rewrite(a=>a[4]=99), Rewrite(a=>a[8]=77),
            Rewrite(a=>a[12]=2),Rewrite(a=>a[16]=100),Rewrite(a=>a[16]=0),
            Rewrite(_=>{},schema:2), Rewrite(_=>{},drop:true), Rewrite(_=>{},clock:ulong.MaxValue)})
            Refuse(()=>game.Play(Now(),broken));
        CrossingCounter.RejectRead=true;
        Refuse(()=>game.Play(Now(),snapshots[8]));
        CrossingCounter.RejectRead=false;
        CrossingCounter.RejectStart=true;
        Refuse(()=>game.Play(Now(),snapshots[8]));
        CrossingCounter.RejectStart=false;
        string file=files.Paths[1];
        byte[] intact=File.ReadAllBytes(file);
        File.WriteAllText(file,"{}");
        try { Refuse(()=>game.Play(Now(),snapshots[8])); }
        finally { File.WriteAllBytes(file,intact); }
        game.SetLevelBudget(Now(),new(){Objects=1});
        Refuse(()=>game.Play(Now(),snapshots[8]));
        game.SetLevelBudget(Now(),new());
        var obsolete=Rewrite(a=>System.Buffers.Binary.BinaryPrimitives.WriteUInt32LittleEndian(a.AsSpan(8),77))
            .ForRestore(RestoreOptions.Compatible);
        Reject<InvalidDataException>(()=>game.PrepareRestoreAsync(Now(),Rewrite(a=>a[4]=99)
            .ForRestore(RestoreOptions.Compatible)).GetAwaiter().GetResult());
        using (var pending=game.PrepareRestoreAsync(Now(),obsolete).GetAwaiter().GetResult())
        {
            game.Restore(Now(),pending);
            Check(game.Restoration is { CancelledPrefetch:77 } && game.State.LevelId==1,
                "A cancelled prefetch changed the active level");
            CompareBoundary(snapshots[8],game.CaptureState(Now()));
            game.Stop(Now());
        }
        game.Play(Now(),snapshots[8]);
        var normal=game.CaptureState(Now());
        CompareBoundary(snapshots[8],normal);
        Reject<InvalidOperationException>(()=>game.CaptureState(Now(),new(normal.Count-1,normal.StoredBytes)));
        Reject<InvalidOperationException>(()=>game.CaptureState(Now(),new(normal.Count,normal.StoredBytes-1)));
        CompareBoundary(normal,game.CaptureState(Now(),new(normal.Count,normal.StoredBytes)));
        game.Stop(Now());
        game.Undo(Now());
        Check(game.Find(1).Name=="Shift 0","Resuming or rejecting a save damaged undo");
        Check(checkedStates==435 && refused==13 && CrossingCounter.Requests==0,
            "Incomplete checkpoint matrix or unauthorized save");
        Console.WriteLine($"Level checkpoints verified 29 files, {checkedStates} continuation points and {refused} " +
            "rejected starts across four levels, pending loads, different script sets, empty scene, legacy home, edit history and budgets.");
    }

    private static void CheckRetiredMemory(Project game,SaveSnapshot current)
    {
        // This revision no longer declares any ILevelState scripts. The old
        // directory may go away only when all its contents were retired.
        SaveSnapshot Previous(ulong type,uint version)
        {
            var builder=new SaveBuilder(current.GameId,current.Tick,current.Count+1);
            for (int i=0;i<current.Count;++i)
            {
                var record=current[i];
                byte[] bytes=record.Payload.ToArray();
                builder.Add(record.Key,record.Version,w=>w.WriteBytes(bytes));
            }
            builder.Add(GameSaveKeys.LevelMemory,1,w=>
            {
                w.Write(1); w.Write(0u); w.Write(5UL); w.Write(1); w.Write(1);
                w.Write(type); w.Write(77UL); w.Write(version); w.Write(1); w.Write((byte)9);
            });
            return builder.Finish();
        }
        Revision Now()=>game.State.Revision;
        var retired=Previous(8299,1);
        Reject<InvalidOperationException>(()=>game.Play(Now(),retired));
        Reject<InvalidOperationException>(()=>game.Play(Now(),Previous(8299,2).ForRestore(RestoreOptions.Compatible)));
        Reject<InvalidOperationException>(()=>game.Play(Now(),Previous(8298,2).ForRestore(RestoreOptions.Compatible)));
        game.Play(Now(),retired.ForRestore(RestoreOptions.ApplyDeclaredChanges));
        CompareBoundary(current,game.CaptureState(Now()));
        Check(game.Restoration?.ChangedRecords==1,"Removing an obsolete directory went unreported");
        game.Stop(Now());
    }
}
