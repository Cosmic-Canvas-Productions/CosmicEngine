using Cosmic;
using System.Numerics;

#if OTHER_INPUT
[assembly: GameAction(2,"Turbo","Key.F")]
#elif REVISED
[assembly: GameAction(1,"Boost","Key.G")]
#else
[assembly: GameAction(1,"Boost","Key.E")]
#endif

namespace Reloadable;

[Script(6101)]
public sealed class Driver : Behaviour
#if BATCH || CONFLICT
    ,IFixedBatch
#endif
{
    // All versions use the same persistent IDs. The new name must bind
    // old values, even where an old value is reachable only through redo.
#if NARROW
    [Expose(1,Minimum=0,Maximum=8)] public int Speed = 4;
#elif REVISED
    [Expose(1,Minimum=0,Maximum=100)] public int Velocity = 6;
#else
    [Expose(1,Minimum=0,Maximum=100)] public int Speed = 4;
#endif
    [Expose(2,Minimum=-0.1,Maximum=0.1)] public float Gain;
    [Expose(3)] public bool Enabled;
    [Expose(4)] public Vector3 Offset;
    [Expose(5)] public string Name = "Default";
    [Expose(6)] public ObjectReference Target;

    [Observe(10)] public int Version;
    [Observe(11)] public float Distance;
    [Observe(12)] public string Label = "";
    [Observe(13)] public int Instances;
    private static int count;

    // The test introduces a new adjacent library with this name. The
    // host must demand a restart even if the import is still unused.
    [System.Runtime.InteropServices.DllImport("ValidationMotor")]
    private static extern int ReadMotor();

    public Driver()
    {
        ++count;
        if (Environment.GetEnvironmentVariable("COSMIC_RELOAD_CONSTRUCTOR_PROBE") is { } path)
            File.AppendAllText(path,"called\n");
    }

    public override void OnStart(ScriptContext item)
    {
#if FAULT
        System.Runtime.Loader.AssemblyLoadContext.GetLoadContext(typeof(Driver).Assembly)!.Unloading +=
            _ =>
            {
                if (Environment.GetEnvironmentVariable("COSMIC_RELOAD_CONSTRUCTOR_PROBE") is { } path)
                {
                    File.WriteAllText(path+".unloading","retiring");
                    if (!SpinWait.SpinUntil(() => File.Exists(path+".continue"),TimeSpan.FromSeconds(10)))
                        File.WriteAllText(path+".timeout","blocked");
                }
                throw new InvalidOperationException("Intentional game unload error");
            };
#endif
        Instances = count;
        Label = Name;
#if REVISED
        Version = 2;
#else
        Version = 1;
#endif
        item.Log($"Started version={Version}");
        if (Target.IsSet) item.Local.M42 = item.WorldOf(Target).M42;
    }

#if BATCH || CONFLICT
    public void FixedUpdateBatch(FixedBatch batch)
    {
        for (int i=0;i<batch.Count;++i)
        {
            var member=batch.Component<Driver>(i);
            var item=batch.Context(i);
            int step=member.Speed;
            if (item.Buttons.Down(1)) step*=2;
            if (member.Enabled && member.Gain==0.1f && member.Offset.X==3)
                item.Local.M41+=Gearbox.Drive.Apply(step);
            member.Distance=item.Local.M41;
        }
    }
#endif
#if !BATCH
    public override void FixedUpdate(ScriptContext item)
    {
#if REVISED
        int step = Velocity * 2;
#else
        int step = Speed;
#endif
#if OTHER_INPUT
        if (item.Buttons.Down(2)) step *= 2;
#else
        if (item.Buttons.Down(1)) step *= 2;
#endif
        if (Enabled && Gain == 0.1f && Offset.X == 3)
            item.Local.M41 += Gearbox.Drive.Apply(step);
        Distance = item.Local.M41;
    }
#endif
}

#if DUPLICATE
[Script(6101)]
public sealed class Duplicate : Behaviour { }
#endif

#if REVISED
[Script(6102)]
public sealed class Signal : Behaviour { }
#endif
