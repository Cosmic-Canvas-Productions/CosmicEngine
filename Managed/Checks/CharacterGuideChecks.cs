using Cosmic;
using System.Reflection;
using System.Text.Json;
using static Checks.Program;

namespace Checks;

internal static partial class AnimationChecks
{
    // Test the assembly built from the C# block in CharacterGames.md.
    // Two different skins exercise the same clock, including after a
    // fresh instance loads a saved game inside each crossfade.
    internal static void Guide(string project,string destination)
    {
        if (Path.Exists(destination)) throw new IOException("Choose a fresh guide output folder");
        string root=Directory.CreateDirectory(destination).FullName;
        var id=JsonSerializer.Deserialize<JsonElement>(File.ReadAllText(Path.Combine(project,"Game.cosmicproject")))
            .GetProperty("id").GetGuid();
        var scripts=Assembly.LoadFrom(Path.Combine(project,"bin","Release","net10.0","Game.dll"));
        string Asset(string name)=>Path.Combine(project,"Assets","Game."+name);
        Project Load()=>Project.OpenCharacter(id,Asset("scene.json"),Asset("cpack"),Asset("crig"),
                                               scripts,measureAllocations:true,poseSlots:3);
        static AnimationSample State(Project game)
        {
            if (game.AnimationCount!=1 || !game.TryReadAnimation(game.State.Revision,1,out var actor))
                throw new InvalidOperationException("The courier is missing");
            return actor.Animation;
        }
        static void AtBlend(Project game,int from,int to,ulong origin)
        {
            var clock=State(game);
            Check(clock is {Fading:true,Paused:false,FadeTicks:24,ElapsedTicks:12,Weight:.5f} &&
                  clock.From.Clip==from && clock.To.Clip==to &&
                  clock.From.Tick==origin && clock.To.Tick==12 && clock.To.Loop==(to==0),
                  $"The documented blend diverged at {game.State.GameTick}");
        }
        static void AtIdle(Project game,ulong expected)
        {
            Check(State(game) is {Fading:false,To:{Clip:0,Loop:true} idle} && idle.Tick==expected,
                  "Wrong idle clip at the end of the guide");
        }
        var first=new GameSaveSlot(root,id,1);
        var second=new GameSaveSlot(root,id,2);
        SaveSnapshot before,after,final;
        ulong digest;
        using (var game=Load())
        {
            Revision Now()=>game.State.Revision;
            game.Play(Now());
            AtIdle(game,0);
            game.Advance(Now(),29);
            game.Advance(Now(),1,default,new(1));
            game.Advance(Now(),12);
            AtBlend(game,0,2,42);
            before=game.CaptureState(Now());
            first.Commit(first.Read().Revision,before);
            game.Advance(Now(),12);
            Check(State(game) is {Fading:false,To:{Clip:2,Loop:false,Tick:24}},"Wave failed to take over");
            game.Advance(Now(),204);
            AtBlend(game,2,0,228);
            after=game.CaptureState(Now());
            second.Commit(second.Read().Revision,after);
            game.Advance(Now(),42);
            AtIdle(game,54);
            final=game.CaptureState(Now());
            digest=game.WorldDigest(Now());
            Check(game.ScriptAllocatedBytes==0,"Guide component allocated in fixed update");
        }
        foreach (var slot in new[]{first,second})
        {
            using var game=Load();
            Revision Now()=>game.State.Revision;
            game.Play(Now(),slot.Read().Snapshot ?? throw new InvalidDataException("Missing guide checkpoint"));
            if (slot==first)
            {
                AtBlend(game,0,2,42);
                Match(before,game.CaptureState(Now()));
                game.Advance(Now(),216);
            }
            AtBlend(game,2,0,228);
            Match(after,game.CaptureState(Now()));
            game.Advance(Now(),42);
            AtIdle(game,54);
            Match(final,game.CaptureState(Now()));
            Check(game.WorldDigest(Now())==digest && game.ScriptAllocatedBytes==0,
                  "Guide restore drifted or allocated in a fixed update");
        }
        Console.WriteLine($"Character guide reproduced 300 ticks from both half-blends. World {digest:x16}");
    }
}
