using Cosmic;
using static Checks.Program;

namespace Checks;

// Each generation changes the length and contents of every record. The
// last participant can fail after all preceding records have been written.
[Script(2906)]
public sealed class TravelRecord:Behaviour,ISaveState
{
    internal const int Records=17;
    private static readonly byte[] Contents=Enumerable.Range(0,17000)
        .Select(i=>(byte)(i*151+(i>>6))).ToArray();
    private ulong owner,tick;

    internal static bool Fault(ulong step)=>step%31==13;
    private static ReadOnlySpan<byte> Payload(ulong step,ulong id)
    {
        ReadOnlySpan<int> sizes=[0,5,8191,23,16384,1,63,511];
        return Contents.AsSpan((int)((step+id)%509),sizes[(int)(step%8)]+(int)(id%5));
    }
    public uint StateVersion=>2;
    public void ReadState(ref StateReader reader,uint version,ulong savedTick)
    {
        Check(version==2,"Reused an old record version");
        owner=reader.ReadUInt64();
        tick=reader.ReadUInt64();
        Check(tick==savedTick && reader.ReadBytes(reader.Remaining).SequenceEqual(Payload(tick,owner)),
              "Saved data changed before play");
    }
    public void WriteState(StateWriter writer)
    {
        writer.Write(owner);
        writer.Write(tick);
        writer.WriteBytes(Payload(tick,owner));
        if (owner==Records && Fault(tick)) throw new InvalidDataException("Final record rejected");
    }
    public override void OnStart(ScriptContext item)
    {
        Check(item.GameTick==tick && (owner==0 || owner==item.ObjectId),"Incorrect resume binding");
        owner=item.ObjectId;
        GC.KeepAlive(Contents);
    }
    public override void FixedUpdate(ScriptContext item)
    {
        tick=item.GameTick;
        if (owner==1 && !item.TryRequestCheckpoint()) throw new InvalidOperationException("Request refused");
    }

    internal static void Verify(SaveSnapshot snapshot,ulong step)
    {
        Check(snapshot.Tick==step && snapshot.Count==Records,"Wrong checkpoint");
        int payload=0;
        for (int i=0;i<Records;++i)
        {
            ulong id=(ulong)i+1;
            var input=snapshot[i];
            var expected=Payload(step,id);
            var reader=input.Open();
            Check(input.Key==new SaveKey(2906,id) && input.Version==2 &&
                reader.ReadUInt64()==id && reader.ReadUInt64()==step && reader.ReadBytes(reader.Remaining).SequenceEqual(expected),
                "Reused an earlier record or its trailing bytes");
            payload+=16+expected.Length;
        }
        Check(snapshot.StoredBytes==96+32*Records+payload,"Retained a previous envelope size");
    }
}

internal static class CheckpointReuseChecks
{
    private static void Exhaust(Project game,GameSaveSlot slot)
    {
        if (!game.InspectCheckpointCapacity(game.State.Revision,slot.Limits).FitsMinimum)
        {
            try { game.PlayWithCheckpoints(game.State.Revision,slot); }
            catch (InvalidOperationException error) when (error.Message.Contains("Checkpoint requires"))
            {
                Check(!game.State.Playing && slot.Read()==default,"An impossible save directory entered play");
                return;
            }
            throw new Exception("An impossible save directory reached gameplay");
        }
        game.PlayWithCheckpoints(game.State.Revision,slot);
        game.Advance(game.State.Revision,1);
        Check(game.Checkpoint is {Phase:CheckpointPhase.Failed,Failure:SaveFailure.Invalid} &&
              game.State.Playing && slot.Read()==default,"An undersized slot wrote a partial checkpoint");
        game.Stop(game.State.Revision);
    }

    private static void Series(string directory,Guid gameId,uint index)
    {
        var root=Directory.CreateDirectory(Path.Combine(directory,"Series-"+index)).FullName;
        var scene=Path.Combine(root,"Empty.scene.json");
        File.WriteAllText(scene,"{\"cosmicScene\":1,\"lastId\":\"0\",\"objects\":[]}");
        using var game=new Project(gameId,scene,typeof(TravelRecord).Assembly,true,1);
        var batch=Enumerable.Range(1,TravelRecord.Records).Select(i=>new NewObject($"Travel {i}",Scripts:[2906])).ToArray();
        game.CreateBatch(game.State.Revision,batch);
        if (index==0)
        {
            Exhaust(game,new GameSaveSlot(root,gameId,11,new SaveLimits(0,96)));
            Exhaust(game,new GameSaveSlot(root,gameId,12,new SaveLimits(TravelRecord.Records,96)));
            Exhaust(game,new GameSaveSlot(root,gameId,13,
                new SaveLimits(TravelRecord.Records,96+32*TravelRecord.Records+10)));
        }
        // Shared root, independent slots. Each play reopens a prior result
        // and the last request in each play joins only during shutdown.
        var slot=new GameSaveSlot(directory,gameId,100+index);
        SaveSnapshot? kept=null;
        ulong committed=0,generation=0;
        for (int session=0;session<2;++session)
        {
            game.PlayWithCheckpoints(game.State.Revision,slot);
            Check((game.RestoredTick ?? 0)==committed,"Incorrect checkpoint origin");
            for (int step=1;step<=32;++step)
            {
                ulong tick=checked((ulong)(session*32+step));
                game.Advance(game.State.Revision,1);
                if (step==32) game.Stop(game.State.Revision);
                else Check(SpinWait.SpinUntil(()=>game.Checkpoint.Phase!=CheckpointPhase.Writing,
                               TimeSpan.FromSeconds(30)),"Checkpoint worker stalled");
                if (TravelRecord.Fault(tick))
                {
                    Check(game.Checkpoint.Failure==SaveFailure.Invalid &&
                          game.CheckpointError?.Contains("Final record rejected")==true,
                          "Serialization failure was lost");
                }
                else
                {
                    ++generation;
                    committed=tick;
                    Check(game.Checkpoint is {Phase:CheckpointPhase.Saved, Failure:null} &&
                          game.Checkpoint.SavedTick==tick,"Lost checkpoint receipt");
                }
                var saved=slot.Read();
                Check(saved.Revision.Latest==generation && saved.Revision.Selected==generation &&
                      saved.Snapshot!=null,"Partial checkpoint became visible");
                TravelRecord.Verify(saved.Snapshot!,committed);
                if (tick==4) kept=game.CaptureState(game.State.Revision);
                if (kept!=null) TravelRecord.Verify(kept,4);
            }
        }
        Check(generation==62 && committed==64,"Missing checkpoint generation");
        // Even a later public commit must still see the detached snapshot.
        var privateSlot=new GameSaveSlot(root,gameId,50);
        privateSlot.Commit(default,kept!);
        TravelRecord.Verify(privateSlot.Read().Snapshot!,4);
    }

    internal static void Run(string root,Guid id)
    {
        var games=Enumerable.Range(0,4).Select(n=>Task.Factory.StartNew(
            ()=>Series(root,id,(uint)n),CancellationToken.None,TaskCreationOptions.LongRunning,TaskScheduler.Default)).ToArray();
        Task.WaitAll(games);
        Console.WriteLine("Reused checkpoint storage in 4 games, 248 saves, 8 rejected final records, 3 limits, 4 untouched public snapshots");
    }
}
