using Cosmic;
using static Checks.Program;

[assembly: SaveRecordMigration(0,8298,77,2,8316,1)]
[assembly: SaveRecordMigration(0,8299,77,1)]

namespace Checks;

[Script(8316)]
public sealed class HarvestLedger : Behaviour,ISaveState,INewSaveState
{
    [Expose(1)] public int Initial=17;
    private int count;
    private bool read,initialized;
    public static bool RefuseDefault;
    public static int Reads;
    public uint StateVersion=>2;
    public void ReadState(ref StateReader reader,uint version,ulong savedTick)
    {
        ++Reads;
        count=version==1 ? reader.ReadByte() : reader.ReadInt32();
        read=true;
    }
    public void InitializeState(ulong savedTick)
    {
        if (RefuseDefault) throw new InvalidDataException("This season needs explicit migration");
        initialized=true;
        count=checked(Initial+(int)savedTick);
    }
    public override void OnStart(ScriptContext item)
    {
        Check(item.IsRestoring==read && initialized==(!read && item.RestoredTick.HasValue),
            "An added script and a restored script shared initialization");
        if (!read && !initialized) count=Initial;
        item.Local.M41=count;
    }
    public void WriteState(StateWriter writer)=>writer.Write(count);
    public override void FixedUpdate(ScriptContext item)=>item.Local.M41=++count;
}

internal static class SaveMigrationChecks
{
    private static void Reject(Action operation)
    {
        try { operation(); }
        catch (Exception error) when (error is InvalidDataException or InvalidOperationException or
            ArgumentException or SaveException or OperationCanceledException) { return; }
        throw new Exception("Invalid save migration was accepted");
    }

    internal static void Run(string root,string empty)
    {
        var id=Guid.NewGuid();
        using var game=new Project(id,empty,typeof(HarvestLedger).Assembly,true);
        Revision Now()=>game.State.Revision;
        Check(game.InspectCheckpointCapacity(Now()) is { Records:0,FitsDirectory:false },
            "An empty single world advertised save support");
        game.CreateBatch(Now(),[new("Orchard",Scripts:[8316]),new("Market",Scripts:[2903])]);
        var before=game.InspectCheckpointCapacity(Now());
        Check(before is { Records:2,FitsDirectory:true,DirectoryBytes:160 } &&
            !game.InspectCheckpointCapacity(Now(),new(1,1024)).FitsDirectory &&
            !game.InspectCheckpointCapacity(Now(),new(2,159)).FitsDirectory,"Incorrect directory preflight");
        game.Play(Now());
        Check(game.InspectCheckpointCapacity(Now())==before,"Played and authored save directories differ");
        game.Advance(Now(),13);
        var original=game.CaptureState(Now());
        game.Stop(Now());
        var slot=GameSaveSlot.OpenProfile(root,"season-one",id,7);
        var other=GameSaveSlot.OpenProfile(root,"season-two",id,7);
        var first=slot.Commit(default,original);
        Check(other.Read()==default && new GameSaveSlot(root,id,7).Read()==default,"A profile leaked progress");
        foreach (string invalid in new[]{"","UPPER","..","a/b","a\\b","a.",new string('x',49)})
            Reject(()=>GameSaveSlot.OpenProfile(root,invalid,id,7));

        game.CreateBatch(Now(),[new("Greenhouse",Scripts:[8316],Fields:[new(8316,1,71)])]);
        Reject(()=>game.Play(Now(),original));
        var candidate=original.ForRestore(RestoreOptions.Compatible);
        Reject(()=>original.ForRestore((RestoreOptions)0x4000));
        Check(original.Options==RestoreOptions.Exact && candidate.Options==RestoreOptions.Compatible,
            "Restore options mutated the source");
        HarvestLedger.RefuseDefault=true;
        try { Reject(()=>game.PlayWithCheckpoints(Now(),slot,RestoreOptions.Compatible,first.Revision)); }
        finally { HarvestLedger.RefuseDefault=false; }
        Check(!game.State.Playing && slot.Read().Revision==first.Revision,"Failed migration wrote a checkpoint");
        game.PlayWithCheckpoints(Now(),slot,RestoreOptions.Compatible,first.Revision);
        Check(game.Restoration is { RecordsRead:2,NewComponents:1,ChangedRecords:0 } &&
            game.Find(1).Local.M41==30 && game.Find(3).Local.M41==84 && game.State.GameTick==13,
            "Existing progress or authored initialization changed");
        game.Advance(Now(),2);
        var upgraded=game.CaptureState(Now());
        game.Stop(Now());
        Check(upgraded.Count==3 && upgraded.Options==RestoreOptions.Exact && slot.Read().Revision==first.Revision &&
            game.Restoration==null,"A detached candidate changed the slot or survived Stop");
        game.Play(Now(),upgraded);
        Check(game.Find(3).Local.M41==86 && game.Restoration is { NewComponents:0 },"Fresh value failed exact reload");
        game.Stop(Now());

        var current=new SaveKey(8316,1);
        var moved=new SaveKey(8298,77);
        var retired=new SaveKey(8299,77);
        var counter=new SaveKey(2903,2);
        var historic=original.ChangeRecords(id,[new(current,2,moved),new(counter,1,retired)]).Snapshot;
        Check(historic[0].Key==moved && historic[1].Key==retired && historic[0].Payload.SequenceEqual(original[1].Payload),
            "Move changed record contents or canonical ordering");
        int reads=HarvestLedger.Reads;
        Reject(()=>game.Play(Now(),historic.ForRestore(RestoreOptions.InitializeNewComponents)));
        Reject(()=>game.Play(Now(),historic.ForRestore(RestoreOptions.ApplyDeclaredChanges)));
        Check(HarvestLedger.Reads==reads,"Read a component before validating all identities");
        game.Play(Now(),historic.ForRestore(RestoreOptions.Compatible));
        Check(game.Restoration is { ChangedRecords:2,RecordsRead:1,NewComponents:2 } &&
            game.Find(1).Local.M41==30 && game.Find(3).Local.M41==84,"Declared move or retirement failed");
        game.Stop(Now());
        var manual=historic.ChangeRecords(id,[new(moved,2,current),new(retired,1,null)]);
        Check(manual.ChangedRecords==2 && manual.Snapshot.Count==1 && manual.Snapshot[0].Key==current,
            "Explicit retirement failed");
        Reject(()=>original.ChangeRecords(Guid.NewGuid(),[new(current,2,null)]));
        Reject(()=>original.ChangeRecords(id,[new(moved,2,current)]));
        Reject(()=>original.ChangeRecords(id,[new(current,1,moved)]));
        Reject(()=>original.ChangeRecords(id,[new(current,2,counter)]));
        Reject(()=>original.ChangeRecords(id,[new(current,2,null),new(current,2,moved)]));
        Reject(()=>original.ChangeRecords(id,[new(current,2,GameSaveKeys.Level)]));
        Reject(()=>original.ChangeRecords(id,[new(current,2,GameSaveKeys.Value(1))]));
        Reject(()=>original.ChangeRecords(id,[new(current,2,moved)],new(1,1024)));
        Reject(()=>original.ChangeRecords(id,[new(current,2,moved)],cancellation:new(true)));
        var unknown=new SaveBuilder(id,13,1);
        unknown.Add(new SaveKey(ulong.MaxValue,0),1,w=>w.Write(42));
        Reject(()=>game.Play(Now(),unknown.Finish().ForRestore(RestoreOptions.Compatible)));
        var committed=slot.Commit(first.Revision,upgraded);
        Reject(()=>slot.Commit(first.Revision,original));
        Check(committed.Revision.Latest==2 && slot.Read().Snapshot!.Count==3 && other.Read()==default,
            "Stale publication or cross-profile write");
        var archive=upgraded.ExportArchive();
        var detached=SaveSnapshot.ImportArchive(id,archive);
        Check(archive.Length==upgraded.StoredBytes && detached.Tick==upgraded.Tick &&
            detached.ExportArchive().SequenceEqual(archive),"Portable archive changed during transfer");
        Reject(()=>SaveSnapshot.ImportArchive(Guid.NewGuid(),archive));
        Reject(()=>SaveSnapshot.ImportArchive(id,archive,new(1,archive.Length)));
        Reject(()=>SaveSnapshot.ImportArchive(id,archive,new(3,archive.Length-1)));
        Reject(()=>SaveSnapshot.ImportArchive(id,archive.AsSpan(1)));
        archive[^1]^=1;
        Reject(()=>SaveSnapshot.ImportArchive(id,archive));
        Check(other.Read()==default,"An invalid cloud candidate wrote a generation");
        game.Play(Now(),detached);
        var validated=game.CaptureState(Now());
        game.Stop(Now());
        var imported=other.Commit(default,validated);
        Reject(()=>other.Commit(default,detached));
        Check(imported.Revision.Latest==1 && other.Read().Snapshot!.ExportArchive().SequenceEqual(upgraded.ExportArchive()) &&
            slot.Read().Revision==committed.Revision,"Archive import leaked a revision or changed another profile");
        Console.WriteLine("Save migration passed additive defaults, explicit moves and retirements, rollback, profile isolation and preflight.");
    }
}
