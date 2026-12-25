using Cosmic;

[assembly: SaveRecordMigration(0,731,1,1)]
[assembly: SaveRecordMigration(0,732,1,1,ulong.MaxValue,1)]
[assembly: SaveRecordMigration(7,731,1,1)]

namespace Cosmic.StateChecks;

// These declarations deliberately overlap component IDs in the save
// directory. The scope of each record must remain unambiguous.
[GameState(uint.MaxValue)]
public struct Inventory : ISaveState
{
    [Observe(3)] public ulong Coins;
    [Observe(1)] public uint Entries;
    public readonly uint StateVersion=>1;
    public readonly void WriteState(StateWriter writer)
    {
        writer.Write(Coins);
        writer.Write(Entries);
    }
    public void ReadState(ref StateReader reader,uint version,ulong savedTick)
    {
        Coins=reader.ReadUInt64();
        Entries=reader.ReadUInt32();
        if (version!=1 || Entries==0 || Entries>savedTick+1) throw new InvalidDataException("Invalid entry count");
    }
}

[GameState(1)]
public struct Journey : ISaveState,ISaveVersionReader
{
    public static int Constructions,Reads,Owner;
    public static bool DenyWrite,DenyRead;
    [Observe(uint.MaxValue)] public ulong Steps;
    [Observe(2)] public int Points;
    public uint Last;
    public Journey()
    {
        if (Owner!=0 && Environment.CurrentManagedThreadId!=Owner) throw new InvalidOperationException("Constructed off owner");
        ++Constructions;
        Points=9;
    }
    public uint StateVersion
    {
        get
        {
            // A mutating serializer must never change live game state.
            Last=uint.MaxValue;
            return 2;
        }
    }
    public void WriteState(StateWriter writer)
    {
        writer.Write(Steps);
        writer.Write(Points);
        writer.Write(Last);
        Points=int.MinValue;
        if (DenyWrite) throw new InvalidOperationException("Rejected journey write");
    }
    // The historical authoring tool wrote a build identifier here.
    public readonly bool SupportsStateVersion(uint version)=>version is 1 or 2 or 40972;
    public void ReadState(ref StateReader reader,uint version,ulong savedTick)
    {
        ++Reads;
        Steps=reader.ReadUInt64();
        Points=reader.ReadInt32();
        Last=version==1 ? 1u : reader.ReadUInt32();
        if (DenyRead || !SupportsStateVersion(version) || Steps>savedTick || Points<0 || Last>2)
            throw new InvalidDataException("Rejected journey read");
    }
}

public sealed class RoomScratch
{
    public int Age;
}

[Script(1)]
public sealed class Travel : Behaviour,ISaveState
{
    public static bool Reject,FailStop,InPlaySave,Quiet;
    public static int Starts,Restored,Departures,Requests;
    private uint room;
    private int age;
    private RoomScratch scratch=null!;
    private bool fail;
    public uint StateVersion=>1;
    public void WriteState(StateWriter writer)=>writer.Write(age);
    public void ReadState(ref StateReader reader,uint version,ulong savedTick)=>age=reader.ReadInt32();

    public override void OnStart(ScriptContext item)
    {
        scratch=item.Shared<RoomScratch>();
        if ((Journey.Owner!=0 && Environment.CurrentManagedThreadId!=Journey.Owner) || scratch.Age!=0)
            throw new InvalidOperationException("Wrong local or owner state");
        room=item.Levels.Current;
        ref var state=ref item.GameState<Journey>();
        ref var items=ref item.GameState<Inventory>();
        if (item.IsRestoring)
        {
            ++Restored;
            if (state.Last!=room || items.Entries==0) throw new InvalidOperationException("Wrong restored game values");
        }
        else
        {
            ++items.Entries;
            state.Last=room;
            state.Points+=100*(int)room;
        }
        if (room==1 && Reject)
        {
            items.Coins=ulong.MaxValue;
            state.Points=-200;
            throw new InvalidOperationException("Rejected arrival");
        }
        ++Starts;
        item.Local.M41=state.Points;
    }
    public override void FixedUpdate(ScriptContext item)
    {
        ref var state=ref item.GameState<Journey>();
        ref var items=ref item.GameState<Inventory>();
        if (item.IsRestoring || item.Time.Tick!=(ulong)++scratch.Age ||
            item.GameTick!=++state.Steps || state.Last!=room)
            throw new InvalidOperationException("Game and local state diverged");
        ++age;
        state.Points+=(int)(room+1);
        items.Coins+=room+2;
        item.Local.M41=state.Points;
        if (Quiet || !item.Levels.Enabled) return;
        var levels=item.Levels;
        bool accepted=item.GameTick switch
        {
            2=>levels.TryPrepare(1),
            5=>levels.TryEnter(1),
            6 when room==0=>levels.TryEnter(1),
            9=>levels.TryPrepare(2),
            14=>levels.TryEnter(2),
            16=>levels.TryPrepare(0),
            21=>levels.TryEnter(0),
            25=>levels.TryEnter(3),
            _=>true
        };
        if (!accepted) throw new InvalidOperationException("Unexpected entry rejection");
        if (InPlaySave && item.GameTick==5 && item.TryRequestCheckpoint()) ++Requests;
        fail=FailStop && item.GameTick==5;
    }
    public override void OnStop()
    {
        ++Departures;
        if (fail) throw new InvalidOperationException("Rejected departure");
    }
}

[Script(2)]
public sealed class Witness : Behaviour,ISaveState
{
    private int observed;
    public uint StateVersion=>1;
    public void WriteState(StateWriter writer)=>writer.Write(observed);
    public void ReadState(ref StateReader reader,uint version,ulong savedTick)=>observed=reader.ReadInt32();
    public override void FixedUpdate(ScriptContext item)
    {
        ref var value=ref item.GameState<Journey>();
        if (value.Steps!=item.GameTick || value.Points!=item.Local.M41)
            throw new InvalidOperationException("Components did not share the game value");
        observed=value.Points;
    }
}

[Script(ulong.MaxValue)]
public sealed class Sentinel : Behaviour,ILevelState,INewSaveState
{
    public static (ulong? Initialized,ulong? Departed,bool Restored) Arrival;
    private ulong? initialized;
    public void InitializeState(ulong savedTick)=>initialized=savedTick;
    public override void OnStart(ScriptContext item)=>
        Arrival=(initialized,item.LevelDepartureTick,item.IsRestoring);
    public uint StateVersion=>1;
    public void WriteState(StateWriter writer)=>writer.Write(0x71u);
    public void ReadState(ref StateReader reader,uint version,ulong savedTick)
    {
        if (reader.ReadUInt32()!=0x71u) throw new InvalidDataException("Damaged sentinel");
    }
}
