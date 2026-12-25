using System.Runtime.Loader;
using System.Text.Json;

namespace Cosmic.TestAssets;

// Pilots supply logical inputs and the expected world. Player recordings
// also carry provenance and intermediate state, so their bytes can differ.
internal static class SampleRecording
{
    internal static void Exported(string build,string pilotPath,string capturedPath)
    {
        using var manifest=JsonDocument.Parse(File.ReadAllBytes(Path.Combine(build,"Game.cosmicbuild")));
        var id=manifest.RootElement.GetProperty("id").GetGuid();
        if (id==Guid.Empty) throw new InvalidDataException("An exported game must have an identity");
        Compare(Path.Combine(build,"Assets","Game.scene.json"),Path.Combine(build,"Scripts","Game.dll"),
            null,Path.Combine(build,"Assets","Game.cpack"),pilotPath,capturedPath,id);
    }

    internal static void Compare(string scene,string scripts,string? catalog,string? library,
                                 string pilotPath,string capturedPath,Guid gameId=default,string? statesPath=null)
    {
        var assembly=AssemblyLoadContext.Default.LoadFromAssemblyPath(Path.GetFullPath(scripts));
        using var project=new Project(gameId,scene,assembly,catalogFile:catalog,libraryFile:library);
        var pilot=InputReplay.Load(pilotPath,project.Actions);
        var player=InputReplay.Load(capturedPath,project.Actions);
        if (player.Ticks!=pilot.Ticks || player.ExpectedWorld!=pilot.ExpectedWorld)
            throw new InvalidDataException("Player and pilot disagree on duration or final world");
        if (player.Origin is not {} start || start.Game!=gameId ||
            start.ScriptModule!=assembly.ManifestModule.ModuleVersionId || start.Seed!=project.ReplaySeed ||
            start.RestoredTick!=null || start.Checkpoint!=null || (start.Build!=null)!=(gameId!=Guid.Empty))
            throw new InvalidDataException("Player recording has the wrong game, assembly, seed or starting state");
        if (player.Checks.Length<2 || player.Checks[0].Tick!=0 || player.Checks[^1].Tick!=player.Ticks ||
            (player.Ticks>InputReplay.Hertz && player.Checks.Length<3))
            throw new InvalidDataException("Player recording lacks verification points");
        for (int tick=0;tick<pilot.Ticks;++tick)
        {
            var x=pilot[tick];
            var y=player[tick];
            if (x!=y || BitConverter.SingleToUInt32Bits(x.Move.X)!=BitConverter.SingleToUInt32Bits(y.Move.X) ||
                BitConverter.SingleToUInt32Bits(x.Move.Y)!=BitConverter.SingleToUInt32Bits(y.Move.Y))
                throw new InvalidDataException($"Player input disagrees with pilot at tick {tick+1}");
        }

        // The exported Play.exe verifies its own manifest fingerprint and each
        // state when replaying the capture. Loose games have no such launcher.
        if (gameId==Guid.Empty)
        {
            project.PrepareReplay(player);
            project.Play(project.State.Revision);
            project.AdvanceReplay(project.State.Revision,player);
            project.Stop(project.State.Revision);
        }
        if (statesPath!=null)
        {
            // A rebuild can legitimately have another module ID. It was
            // verified against the actual assembly above. Compare all other
            // provenance and every observed state across the two executions.
            using var output=new FileStream(statesPath,FileMode.CreateNew,FileAccess.Write);
            JsonSerializer.Serialize(output,new
            {
                start.Game,start.Build,start.Seed,start.RestoredTick,start.Checkpoint,
                player.Ticks,player.ExpectedWorld,Checks=player.Checks.ToArray()
            });
        }
        Console.WriteLine($"Matched {pilot.Ticks} authored input ticks with {player.Checks.Length} verification points");
    }
}
