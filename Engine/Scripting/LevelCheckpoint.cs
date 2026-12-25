namespace Cosmic;

// Script owners are nonzero scene IDs. This reserved leading record lets
// the host identify the destination before it constructs any scripts.
// It contains no paths, handles, live worker state or machine timings.
internal readonly record struct LevelPosition(uint Id,uint? Preparing,uint? LastTarget,LevelResult Result)
{
    internal static SaveKey Key=>GameSaveKeys.Level;
    private const uint Magic=GameSaveKeys.LevelMagic; // LVL1
    private const uint Absent=GameSaveKeys.AbsentLevel;

    internal static bool Present(SaveSnapshot snapshot)=>
        snapshot.Count!=0 && snapshot[0].Key==Key;

    internal static LevelPosition? Read(SaveSnapshot? snapshot)
    {
        if (snapshot==null || !Present(snapshot)) return null;
        var header=snapshot[0];
        if (header.Version!=GameSaveKeys.LevelVersion || header.Payload.Length!=GameSaveKeys.LevelBytes)
            throw new InvalidDataException("Unsupported level checkpoint record");
        var data=header.Open();
        if (data.ReadUInt32()!=Magic) throw new InvalidDataException("Invalid level checkpoint");
        uint id=data.ReadUInt32(),pending=data.ReadUInt32(),prior=data.ReadUInt32();
        var result=(LevelResult)data.ReadUInt32();
        data.RequireEnd();
        if (id==Absent || (uint)result>(uint)LevelResult.CleanupFailed ||
            (prior==Absent)!=(result==LevelResult.None) ||
            ((result is LevelResult.Entered or LevelResult.CleanupFailed) && prior!=id))
            throw new InvalidDataException("Inconsistent level checkpoint");
        return new(id,pending==Absent ? null : pending,prior==Absent ? null : prior,result);
    }

    internal LevelActions Begin(LevelLibrary levels,RestoreOptions options)
    {
        if (!levels.Contains(Id)) throw new InvalidDataException("Saved level is missing from this game");
        var actions=new LevelActions(levels,Id,0) { LastTarget=LastTarget,Result=Result };
        if (Preparing is { } id && !actions.Queue(id,false) &&
            (options&RestoreOptions.CancelMissingPrefetch)==0)
            throw new InvalidDataException("The level being prepared is no longer registered or reachable");
        return actions;
    }

    internal static void Write(StateWriter writer,LevelActions level)
    {
        if (level.Current==Absent || level.Intent==LevelIntent.Enter)
            throw new InvalidOperationException("Settle the game in a registered level before saving");
        writer.Write(Magic);
        writer.Write(level.Current);
        writer.Write(level.Pending ?? Absent);
        writer.Write(level.LastTarget ?? Absent);
        writer.Write((uint)level.Result);
    }
}
