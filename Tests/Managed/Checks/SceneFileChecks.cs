using Cosmic;
using System.Text;
using static Checks.Program;

namespace Checks;

internal static class SceneFileChecks
{
    private sealed class Sink(Action useProject) : MemoryStream
    {
        public override void Write(ReadOnlySpan<byte> buffer)
        {
            useProject();
            base.Write(buffer);
        }
    }

    private static void Reject(Action operation,string issue)
    {
        try { operation(); }
        catch (InvalidOperationException failure) when (failure.Message.Contains(issue,StringComparison.OrdinalIgnoreCase))
        { return; }
        throw new Exception($"Scene operation should fail with {issue}");
    }

    private static void Cancel(Action call)
    {
        try { call(); }
        catch (OperationCanceledException) { return; }
        throw new Exception("Cancelled scene operation succeeded");
    }

    private static byte[] Save(Project game)
    {
        using var buffer = new MemoryStream();
        game.WriteAuthored(game.State.Revision,buffer);
        return buffer.ToArray();
    }

    private static void History(string path)
    {
        using var game=new Project(path);
        Revision Now()=>game.State.Revision;
        var start=Save(game);
        Check(game.History==new SceneHistory(0,Project.DefaultHistoryBytes,0,0,Project.DefaultHistoryActions) &&
              game.MeasureAuthored(Now())==start.Length,"History defaults or scene measurement changed");
        var first=Now();
        game.ConfigureHistory(first,300,Project.DefaultHistoryBytes);
        Reject(()=>game.ConfigureHistory(first,3,2000),"Stale");
        for (int i=0;i<325;++i) game.Rename(Now(),1,"Label "+i);
        game.Undo(Now());
        game.Undo(Now());
        var before=game.State;
        var history=game.History;
        var image=Save(game);
        var plan=game.PreviewHistory(before.Revision,3,history.ByteLimit);
        Check(history is {Undo:298,Redo:2} && plan is {Undo:2,Redo:1},"Wrong retained history range");
        Reject(()=>game.ConfigureHistory(before.Revision,3,history.ByteLimit),"discard");
        Check(game.State==before && game.History==history,"A rejected change discarded actions");
        Check(game.ConfigureHistory(before.Revision,3,history.ByteLimit,true)==plan &&
              image.SequenceEqual(Save(game)),"Changing limits changed scene content");
        using var prepared=game.PrepareScene(Now(),start);
        var stale=Now();
        game.CommitScene(prepared);
        Reject(()=>game.Select(stale,1),"Stale");
        Check(game.History is {ActionLimit:3,Undo:0,Redo:0,Bytes:0} && game.State.Selection==0,
            "Replacing the scene lost limits or retained temporary state");
    }


    internal static async Task Run(string path)
    {
        History(path);
        using var game=new Project(path,typeof(Orbit.Turntable).Assembly);
        using var other=new Project(path);
        byte[] source=Save(game);
        var original=game.State;
        using var scene=game.PrepareScene(original.Revision,source);
        Check(scene.ObjectCount==4 && scene.Expected==original.Revision,"Invalid prepared scene");
        Reject(()=>other.CommitScene(scene),"Stale");
        game.Rename(original.Revision,1,"Awaiting edit \u03a9");
        Reject(()=>game.CommitScene(scene),"Stale");
        game.Create(game.State.Revision,"Hold");
        game.Undo(game.State.Revision);
        var editing=game.State;
        var image=Save(game);
        var invalid=Encoding.UTF8.GetBytes(Encoding.UTF8.GetString(source).Replace("\"1001\"","\"17293822569102704641\""));
        Reject(()=>game.PrepareScene(editing.Revision,invalid),"needs script");
        using (var unbound=other.PrepareScene(other.State.Revision,invalid)) other.CommitScene(unbound);
        Reject(()=>other.Play(other.State.Revision),"No trusted");
        var cancelled=new CancellationToken(true);
        Cancel(()=>game.PrepareScene(editing.Revision,image,cancelled));
        Cancel(()=>game.WriteAuthored(editing.Revision,Stream.Null,cancelled));
        Check(game.State==editing && editing.CanUndo && editing.CanRedo && Save(game).SequenceEqual(image),
            "Failed load changed the current file, selection or history");
        game.Play(game.State.Revision);
        Reject(()=>game.PrepareScene(game.State.Revision,source),"playing");
        game.Advance(game.State.Revision,360);
        Check(Save(game).SequenceEqual(image),"Serialized simulation state");
        game.Stop(game.State.Revision);
        // No project lock across stream I/O. Mutating the project from
        // another thread here must neither block nor change the file.
        using (var sink=new Sink(()=>
        {
            var task=Task.Run(()=>game.Create(game.State.Revision,"In flight"));
            Check(task.Wait(TimeSpan.FromSeconds(5)),"Writing a stream held the project lock");
        }))
        {
            game.WriteAuthored(game.State.Revision,sink);
            Check(sink.ToArray().SequenceEqual(image) && game.State.Count==5,"Wrong file at stream handoff");
        }

        for (int i=0;i<64;i++)
        {
            var stamp=game.State.Revision;
            using var loaded=await Task.Run(()=>game.PrepareScene(stamp,source));
            using var start=new ManualResetEventSlim();
            bool Attempt(Action edit)
            {
                start.Wait();
                try { edit(); return true; }
                catch (InvalidOperationException e) when (e.Message.Contains("Stale",StringComparison.Ordinal)) { return false; }
            }
            var loading=Task.Run(()=>Attempt(()=>game.CommitScene(loaded)));
            var changing=Task.Run(()=>Attempt(()=>game.Create(stamp,"Concurrent edit")));
            start.Set();
            bool[] result=await Task.WhenAll(loading,changing);
            Check(result[0]!=result[1],"An edit and open both changed a revision");
            if (result[0])
            {
                var state=game.State;
                Check(!state.CanUndo && !state.CanRedo && state.Selection==0 && state.Count==4 &&
                    state.Revision.Generation!=stamp.Generation && Save(game).SequenceEqual(source),
                    "A new scene retained old history");
                Reject(()=>game.CommitScene(loaded),"pending");
            }
            else Check(game.State.CanUndo && game.Find(game.State.Selection).Name=="Concurrent edit",
                "Lost the winning edit");
        }
        using var final=game.PrepareScene(game.State.Revision,source);
        game.CommitScene(final);
        game.Play(game.State.Revision);
        game.Advance(game.State.Revision,120);
        game.Stop(game.State.Revision);
        Check(Save(game).SequenceEqual(source),"Play failed after opening");
        Console.WriteLine("Authored scene stream, 64 open/edit races, script validation, play isolation and recovery passed");
    }
}
