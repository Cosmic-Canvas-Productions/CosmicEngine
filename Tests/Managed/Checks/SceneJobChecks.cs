using Cosmic;
using System.Diagnostics;
using static Checks.Program;

namespace Checks;

public interface ISceneJobTag { }

[Script(35921)]
public sealed class SceneJobOwner : Behaviour,ISceneJobTag,IFixedBatch
{
    internal static int Started,Updated,Groups;
    internal int Index { get; private set; }

    public override void OnStart(ScriptContext item) => Index=Started++;

    public void FixedUpdateBatch(FixedBatch batch)
    {
        ++Groups;
        for (int i=0;i<batch.Count;i++)
        {
            var owner=batch.Component<SceneJobOwner>(i);
            Check(owner.Index==Updated++%SceneJobChecks.Size,"Fragmented callback order");
            Check(batch.Context(i).Local.M41==(ulong)(owner.Index+1)*batch.Time.Tick,
                "Ordered callback missed the computed input");
            batch.Local(i).M42+=1;
        }
    }

    public override void OnStop() => Check(Index==--Started,"Out-of-order cleanup");
}

[Script(35922)] public sealed class SceneJobSpacer : Behaviour { }
[Script(35923)] public sealed class FirstSceneTag : Behaviour,ISceneJobTag { }
[Script(35924)] public sealed class SecondSceneTag : Behaviour,ISceneJobTag { }

[Script(35925)]
public sealed class SceneJobDriver : Behaviour
{
    private readonly record struct Input(int Index,float X);

    private readonly struct Move(bool fail=false) : ISceneJob<Input,float>
    {
        public bool TryRead(SceneItem item,out Input result)
        {
            if (item.TryGetComponent<SceneJobOwner>(out var tag))
            {
                result=new(tag.Index,item.Local.M41);
                return true;
            }
            result=default;
            return false;
        }

        public float Compute(in Input sample)
        {
            if (fail && sample.Index is 16 or 217) throw new InvalidOperationException("Arithmetic failure");
            return sample.X+sample.Index+1;
        }

        public void Apply(SceneItem item,in float x)
        {
            Check(item.TryGetComponent<SceneJobOwner>(out var tag) && tag.Index==Applied++%SceneJobChecks.Size &&
                scriptThread==Environment.CurrentManagedThreadId,"Unordered or off-thread result commit");
            var pose=item.Local;
            pose.M41=x;
            item.SetLocal(pose);
        }
    }

    private readonly SceneBatch<Move,Input,float> batch=new(SceneJobChecks.Size,8);
    private static readonly ulong[] required=[35923], any=[35921,35924], banned=[35922];
    private static int scriptThread;
    internal static int Applied,Lanes;

    public override void FixedUpdate(ScriptContext item)
    {
        scriptThread=Environment.CurrentManagedThreadId;
        var scene=item.Scene;
        if (item.Time.Tick==1)
        {
            var filter=new SceneFilter(SceneParts.Scripts,SceneParts.Camera|SceneParts.Visible,
                SceneParts.Camera|SceneParts.Pooled,required,any,banned);
            int found=0;
            foreach (var tag in scene.Query(filter).Components<ISceneJobTag>())
            {
                Check(tag.Index==found && tag.Script==35923UL+(uint)found &&
                      ReferenceEquals(tag.Owner.ComponentAt(tag.Index),tag.Value),"Filtered attachment order");
                ++found;
            }
            Check(found==2,"Filter did not combine all criteria");
            Check(batch.Run(scene.Query(filter),new()).Count==0,"Skipped rows reported");
            var small=new SceneBatch<Move,Input,float>(47);
            try { small.Run(scene.Query(default),new()); throw new Exception("Partial job accepted"); }
            catch (InvalidOperationException failure) when (failure.Message.Contains("47")) { }
            try { batch.Run(scene.Query(),new(true)); throw new Exception("Failed job accepted"); }
            catch (InvalidOperationException failure) when (failure.Message.Contains("row 16,") &&
                failure.InnerException?.Message=="Arithmetic failure") { }
            Check(Applied==0,"Partial result applied after failure");
        }

        var selection=scene.Query(new SceneFilter(anyScripts:any,excludeScripts:banned));
        int count=0;
        foreach (var actor in selection.Components<SceneJobOwner>())
            Check(actor.Value.Index==count++,"Query order");
        var result=batch.Run(selection,new());
        Check(count==SceneJobChecks.Size && result.Count==count,"Missed actors after a query");
        Lanes=result.Lanes;
    }
}

internal static class SceneJobChecks
{
    internal const int Size=256;
    private const int Ticks=64;

    internal static void Run(string empty)
    {
        foreach (var fragmented in new[] {false,true})
        {
            ulong? reference=null;
            foreach (var workers in new uint[] {1,2,8})
            {
                using var game=new Project(empty,typeof(RowGroup).Assembly,true,workers);
                Revision Now()=>game.State.Revision;
                var definitions=new List<NewObject> {
                    new("Driver",Scripts:[35925]),
                    new("Pair",Scripts:[35923,35924]),
                    new("Banned",Scripts:[35923,35922,35924]),
                    new("Camera",Camera:new(1),Scripts:[35923,35924]),
                    new("Single",Scripts:[35923])
                };
                for (int i=0;i<Size;++i)
                {
                    definitions.Add(new("Actor",Scripts:[35921]));
                    if (fragmented) definitions.Add(new("Spacer",Scripts:[35922]));
                }
                if (!fragmented)
                    for (int i=0;i<Size;++i) definitions.Add(new("Spacer",Scripts:[35922]));
                game.CreateBatch(Now(),definitions.ToArray());
                ulong before=game.WorldDigest(Now());
                SceneJobOwner.Updated=SceneJobOwner.Groups=SceneJobDriver.Applied=0;
                game.Play(Now());
                game.Advance(Now(),1);
                var paused=Now();
                long baseline=game.ScriptAllocatedBytes; // Includes deliberate exceptions during the first tick.
                ulong digest=game.WorldDigest(paused);
                Check(game.WorldDigest(paused)==digest && SceneJobDriver.Applied==Size,"Work advanced while paused");

                long begin=Stopwatch.GetTimestamp();
                game.Advance(paused,Ticks-1);
                var elapsed=Stopwatch.GetElapsedTime(begin);
                ulong final=game.WorldDigest(Now());
                Check((reference??=final)==final && SceneJobDriver.Applied==Size*Ticks &&
                    SceneJobOwner.Updated==Size*Ticks && SceneJobOwner.Groups==(fragmented?Size:1)*Ticks &&
                    SceneJobDriver.Lanes>=1 && SceneJobDriver.Lanes<=workers && game.ScriptAllocatedBytes==baseline,
                    $"Query divergence at {workers} workers with {SceneJobOwner.Groups} groups, " +
                    $"{SceneJobDriver.Lanes} lanes and {game.ScriptAllocatedBytes-baseline} steady-state bytes");
                for (int i=0;i<Size;++i)
                {
                    var pose=game.Find(6UL+(uint)(i*(fragmented?2:1))).Local;
                    Check(pose.M41==(i+1)*Ticks && pose.M42==Ticks,"Final pose diverged");
                }
                game.Stop(Now());
                Check(SceneJobOwner.Started==0 && game.WorldDigest(Now())==before,"Job leaked after Stop");
                Console.WriteLine($"{(fragmented?"Fragmented":"Contiguous")} jobs, {workers} worker limit, "+
                    $"{SceneJobDriver.Lanes} lanes, {Ticks-1} ticks in {elapsed.TotalMilliseconds:F3} ms");
            }
        }
    }
}
