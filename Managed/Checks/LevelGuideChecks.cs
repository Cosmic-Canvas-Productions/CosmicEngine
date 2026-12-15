using Cosmic;
using System.Reflection;
using System.Text.Json;
using static Checks.Program;

namespace Checks;

// Compile the C# fence from the installed manual in a stock Desk fan
// project. Author both levels under a new directory so checking an
// example never replaces its original scenes or local saves.
internal static partial class LevelChecks
{
    internal static void Guide(string project,string destination)
    {
        if (Path.Exists(destination)) throw new IOException("Choose a fresh level check directory");
        string root=Directory.CreateDirectory(destination).FullName;
        string asset=Path.Combine(project,"Assets");
        string catalog=Path.Combine(asset,"Game.assets.json");
        var id=JsonSerializer.Deserialize<JsonElement>(File.ReadAllText(Path.Combine(project,"Game.cosmicproject")))
            .GetProperty("id").GetGuid();
        var scripts=Assembly.LoadFrom(Path.Combine(project,"bin","Release","net10.0","Game.dll"));
        string start=Path.Combine(root,"Game.scene.json");
        string night=Path.Combine(Directory.CreateDirectory(Path.Combine(root,"Levels")).FullName,"1.scene.json");
        using (var edit=new Project(Path.Combine(asset,"Game.scene.json"),scripts,catalogFile:catalog))
        {
            Revision Now()=>edit.State.Revision;
            Check(edit.Find(1).Name=="Rotor" && edit.Find(2).Name=="Camera","The starter changed");
            edit.SetScripts(Now(),2,[2]);
            edit.SaveNew(Now(),start);
            edit.SetScriptFields(Now(),1,1,[new(1,1,-90f)]);
            edit.SaveNew(Now(),night);
        }
        File.WriteAllText(Path.Combine(root,"Game.levels.json"),
            """{"cosmicLevels":1,"levels":[{"id":1,"name":"Night"}]}""");
        Project Load()=>new(id,start,scripts,true,catalogFile:catalog);
        static void Verify(Project game,ulong clock,uint level,uint visits,ulong ticks)
        {
            var state=game.State;
            var page=game.ObserveGameState(state.Revision);
            Check(state.GameTick==clock && state.LevelId==level && page.Total==2 && page.Next==0 &&
                page.Fields[0] is {StateId:410,FieldId:1,Name:"Visits"} && page.Fields[0].Value==visits.ToString() &&
                page.Fields[1] is {StateId:410,FieldId:2,Name:"NightTicks"} && page.Fields[1].Value==ticks.ToString(),
                $"Unexpected guide progress at tick {clock}");
        }
        static void ReturnToStart(Project game)
        {
            game.Advance(game.State.Revision,121,default,new(1));
            Verify(game,193,0,3,62);
            Check(game.Find(1).Local.M12>0 && game.ScriptAllocatedBytes==0,"Bad return spin or callback allocation");
        }
        var slot=new GameSaveSlot(root,id,9);
        System.Numerics.Matrix4x4 saved,final;
        using (var first=Load())
        {
            Revision Now()=>first.State.Revision;
            first.Play(Now());
            Verify(first,0,0,1,0);
            first.Advance(Now(),10);
            first.Advance(Now(),61,default,new(1));
            Verify(first,71,1,2,60);
            first.Advance(Now(),1);
            Verify(first,72,1,2,61);
            saved=first.Find(1).Local;
            Check(saved.M12<0,"Night should spin backwards");
            var snapshot=first.CaptureState(Now());
            Check(snapshot is {Count:3,GameStateCount:1,LevelId:1,Tick:72},"Incorrect guide checkpoint");
            slot.Commit(slot.Read().Revision,snapshot);
            ReturnToStart(first);
            final=first.Find(1).Local;
            first.Stop(Now());
        }
        using (var second=Load())
        {
            second.Play(second.State.Revision,slot.Read().Snapshot!);
            Verify(second,72,1,2,61);
            Check(second.Find(1).Local==saved,"The saved rotor angle did not reopen");
            ReturnToStart(second);
            Check(second.Find(1).Local==final,"Restoring changed the final rotor");
            second.Stop(second.State.Revision);
        }
        Console.WriteLine("GameLevels.md passed two rooms, held input, three visits, 62 night ticks, " +
            "checkpoint 9 at tick 72 and identical final poses at tick 193.");
    }
}
