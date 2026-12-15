using Cosmic.Tools;
using System.IO;
using System.Reflection;

namespace Cosmic.StudioChecks;

internal static partial class Checks
{
    // Use the scripts from a verified standalone build on the original project.
    // The test only loads the fixture project it creates here.
    private static async Task StageRoute(string output)
    {
        Require(!Path.Exists(output),"Choose a fresh route folder");
        using var limit=new CancellationTokenSource(TimeSpan.FromMinutes(3));
        var cancel=limit.Token;
        var game=await NewCharacter(output,cancel);
        ConfigureStage(game);
        var standalone=await GameWorkspace.ExportSaved(game.Root,Path.Combine(output,"Player"),cancel);
        var scripts=Assembly.LoadFrom(Path.Combine(standalone.Directory,"Scripts","Game.dll"));
        Project Open(int workers=1)=>Project.OpenCharacter(game.Id,game.Scene,game.Assets,game.Motion,scripts,true,
                                                          (uint)workers,poseSlots:3);
        using var a=Open();
        using var b=Open(4);
        const int end=144;
        var controls=new ButtonInput[end+1];
        foreach ((int tick,string action) in new (int,string)[]{(13,"NextClip"),(25,"PauseClip"),
                 (45,"PauseClip"),(61,"NextClip"),(77,"RestartClip"),(78,"PreviousClip"),(97,"NextClip")})
            controls[tick]=a.Actions.Sample(taps:[action]);
        void Step(Project project,int i)=>project.Advance(project.State.Revision,1,default,controls[i]);
        var snapshots=new SaveSnapshot[end+1];
        var samples=new AnimatedObject[end+1][];
        a.Play(a.State.Revision);
        for (int i=0;i<=end;++i)
        {
            cancel.ThrowIfCancellationRequested();
            if (i!=0) Step(a,i);
            var state=a.State;
            int actors=i is >=96 and <132 ? 2 : 1;
            var rows=samples[i]=new AnimatedObject[actors];
            Require(state.GameTick==(uint)i && state.LevelId==actors-1 && a.ReadAnimations(state.Revision,rows)==actors &&
                rows[0].ObjectId==1 && (actors==1 || rows[1].ObjectId==3 && rows[1].Animation.To.Tick==(uint)(i-66)),
                "Character activation failed at "+i+" "+a.LastLevelError);
            if (i==76 || i==112 || i==144)
                Console.WriteLine($"Character stage tick={i} level={state.LevelId} actor={rows[0].Animation} world={a.WorldDigest(state.Revision):x16}");
            snapshots[i]=a.CaptureState(state.Revision);
        }
        Require(a.ScriptAllocatedBytes==0,"Animation stage allocated inside fixed update");
        a.Stop(a.State.Revision);
        for (int start=0;start<=end;++start)
        {
            cancel.ThrowIfCancellationRequested();
            b.Play(b.State.Revision,snapshots[start]);
            var actual=new AnimatedObject[2];
            for (int i=start;i<=end;++i)
            {
                if (i!=start) Step(b,i);
                var state=b.State;
                int count=b.ReadAnimations(state.Revision,actual);
                Require(state.GameTick==(uint)i && state.LevelId==snapshots[i].LevelId &&
                    actual.AsSpan(0,count).SequenceEqual(samples[i]),$"Cursor changed at {i} after resume from {start}");
                var save=b.CaptureState(state.Revision);
                Require(save.Tick==snapshots[i].Tick && save.Count==snapshots[i].Count,"Save header changed on resume");
                for (int n=0;n<save.Count;++n)
                {
                    var before=snapshots[i][n];
                    var after=save[n];
                    Require(before.Key==after.Key && before.Version==after.Version && before.Payload.SequenceEqual(after.Payload),
                        $"Record {n} changed at {i} after resume from {start}");
                }
            }
            Require(b.ScriptAllocatedBytes==0,"A restored clock allocated during a fixed tick");
            b.Stop(b.State.Revision);
        }
        Console.WriteLine("Registered stages passed 145 fresh starts and 10585 state comparisons including pending entry, "+
                          "pause, overlapping clip times, partner and rest bindings");
    }
}
