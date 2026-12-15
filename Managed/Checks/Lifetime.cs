using Cosmic;
using System.Reflection;
using System.Runtime.CompilerServices;
using static Checks.Program;

namespace Checks;

[Script(2006)]
public sealed class RetainsProject : Behaviour
{
    internal static Project? Owner;
    internal static int Stops;
    private readonly Project project = Owner ?? throw new InvalidOperationException("Missing test owner");

    public override void FixedUpdate(ScriptContext item)
    {
        try { project.Dispose(); }
        catch (InvalidOperationException) { return; }
        throw new Exception("A callback was allowed to dispose its own project");
    }

    public override void OnStop() => ++Stops;
}

[Script(2007)]
public sealed class SharedCounter : Behaviour, IPlayReady
{
    internal static readonly List<int> Stops = [];
    internal static readonly List<int> Ready = [];
    internal static int FailAt;
    private sealed class Counter : IDisposable
    {
        internal int Value;
        public void Dispose() => Stops.Add(-1);
    }
    private sealed class Resource : IDisposable
    {
        public void Dispose() => Stops.Add(-2);
    }
    private Counter counter = null!;
    private int index;
    public override void OnStart(ScriptContext item)
    {
        counter = item.Shared<Counter>();
        _ = item.Shared<Resource>();
        item.Local.M41 = index = ++counter.Value;
    }
    public void OnReady(ScriptContext item)
    {
        Check(item.Time.Tick == 0 && item.Buttons.Sample == default &&
              counter.Value == 2 && ReferenceEquals(counter,item.Shared<Counter>()) &&
              item.Local.M41 == index && item.World.M41 == (index==1 ? 0 : 2),
              "OnReady did not see both starts, its local edit and the pre-start world");
        Ready.Add(index);
        item.Local.M43 = 7;
        if (index == FailAt) throw new InvalidOperationException("Ready failure");
    }
    public override void FixedUpdate(ScriptContext item) => item.Local.M41 = ++counter.Value;
    public override void OnStop() => Stops.Add(index);
}

internal static class Lifetime
{
    private static Project Start(string path)
    {
        var game = new Project(path, Assembly.GetExecutingAssembly());
        game.SetScripts(game.State.Revision, 1, [2006]);
        game.SetScripts(game.State.Revision, 2, []);
        RetainsProject.Owner = game;
        try { game.Play(game.State.Revision); }
        finally { RetainsProject.Owner = null; }
        return game;
    }

    // Drop a cyclic graph without Dispose. The safe handle must be
    // reclaimable and finalization must never invoke user code.
    [MethodImpl(MethodImplOptions.NoInlining)]
    private static WeakReference Abandon(string path) => new(Start(path));

    private static void Collect()
    {
        GC.Collect();
        GC.WaitForPendingFinalizers();
        GC.Collect();
    }

    internal static void Run(string path)
    {
        RetainsProject.Stops = 0;
        var stale = Abandon(path);
        Collect();
        Check(!stale.IsAlive && RetainsProject.Stops == 0, "A script retained a dead project or ran during finalization");
        using (var game = Start(path))
        {
            Collect();
            game.Advance(game.State.Revision, 2);
            Check(game.State.Playing && game.State.Revision.Tick == 2, "Reentrant disposal closed the play session");
            game.Dispose();
        }
        Check(RetainsProject.Stops == 1, "Explicit disposal did not stop the component exactly once");
        Console.WriteLine("Cyclic script references, callback lifetime and recursive disposal passed");
        Shared(path);
    }

    private static void Shared(string path)
    {
        using var a = new Project(path, Assembly.GetExecutingAssembly(), measureAllocations: true);
        using var b = new Project(path, Assembly.GetExecutingAssembly(), measureAllocations: true);
        foreach (var project in new[] { a, b })
        {
            project.SetScripts(project.State.Revision, 1, [2007]);
            project.SetScripts(project.State.Revision, 2, [2007]);
            project.Play(project.State.Revision);
            Check(project.Find(1).Local.M41 == 1 && project.Find(2).Local.M41 == 2 &&
                  project.Find(2).World.M43 == 14, "Incorrect play scope or lost ready edit");
        }
        a.Advance(a.State.Revision, 50);
        b.Advance(b.State.Revision, 1);
        Check(a.Find(2).Local.M41 == 102 && b.Find(2).Local.M41 == 4 &&
              a.ScriptAllocatedBytes == 0 && b.ScriptAllocatedBytes == 0, "Shared state crossed projects or allocated");
        var stops = SharedCounter.Stops;
        a.Stop(a.State.Revision);
        Check(stops.SequenceEqual([2,1,-2,-1]), "Shared objects outlived their generation or stopped early");
        a.Play(a.State.Revision);
        Check(a.Find(1).Local.M41 == 1, "Restart retained shared state");
        a.Stop(a.State.Revision);
        b.Advance(b.State.Revision, 3);
        Check(b.Find(2).Local.M41 == 10, "Other project's restart disturbed this scope");
        b.Stop(b.State.Revision);
        stops.Clear();
        a.SetScripts(a.State.Revision, 2, [2002]);
        try { a.Play(a.State.Revision); }
        catch (InvalidOperationException error) when (error.Message.Contains("startup exception")) { }
        Check(!a.State.Playing && stops.SequenceEqual([1,-2,-1]), "Incomplete startup leaked shared state");
        var ready = SharedCounter.Ready;
        Check(ready.SequenceEqual([1,2,1,2,1,2]), "OnReady ran early, repeatedly or after a failed start");
        a.Undo(a.State.Revision);
        for (int fail=1; fail<=2; ++fail)
        {
            ready.Clear();
            stops.Clear();
            SharedCounter.FailAt = fail;
            try { a.Play(a.State.Revision); }
            catch (InvalidOperationException error) when (error.Message.Contains("Ready failure")) { }
            Check(!a.State.Playing && ready.SequenceEqual(Enumerable.Range(1,fail)) &&
                  a.Find(1).Local.M43 == 0 && a.Find(2).World.M43 == 0 && stops.SequenceEqual([2,1,-2,-1]),
                  "Failed readiness did not restore the world and stop all participants");
        }
        SharedCounter.FailAt = 0;
        a.Play(a.State.Revision);
        a.Stop(a.State.Revision);
        Console.WriteLine("Ready callbacks saw all starts, committed at tick zero and rolled back cleanly on either failure");
        Console.WriteLine("Per-play shared data, two concurrent projects and reverse cleanup passed");
    }
}
