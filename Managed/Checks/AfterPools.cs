using Cosmic;
using System.Numerics;
using static Checks.Program;

namespace Checks;

// Compare callback identity, order and frozen poses with the fixed phase.
// Inactive branches lie before, between and after active ones. Two
// different handlers on one row need distinct indices in the packed list.
[Script(2858)]
public sealed class Mixer : Behaviour,IPlayReady
{
    [Expose(1)] public ObjectReference Root;
    internal static int Extras;
    internal static long Total;
    internal const int Capacity=257;
    private readonly SpawnHandle[] handles=new SpawnHandle[Capacity];
    private int live,prior;
    internal static readonly (object Handler,ulong Id,Matrix4x4 World)[] Expected=new (object,ulong,Matrix4x4)[3*Capacity+2];
    internal static int Before,After;

    public override void OnStart(ScriptContext item)
    {
        Total=Before=After=0;
        item.Physics.Configure(new PhysicsSettings { Gravity=Vector3.Zero,Workers=1 });
    }

    private void Issue(SpawnContext pool,ulong step)
    {
        prior=live;
        for (int i=0;i<live;++i)
            Check(pool.TryRetire(handles[i]),"Retire missed a cohort");
        // Pairs add to at most Capacity, even without same-tick reuse.
        live=(step%16) switch
        {
            1=>Capacity, 3=>1, 4=>13, 5=>63, 6=>64, 7=>65, 8=>127, 9=>128,
            10=>129, 11=>3, 12=>254, 14=>79, 15=>1, _=>0
        };
        for (int i=0;i<live;++i)
            Check(pool.TrySpawn(Root,new(i,step,0),Quaternion.Identity,out handles[i]),"Missing mixed listener");
    }
    public void OnReady(ScriptContext item) => Issue(item.Spawns,0);
    public override void FixedUpdate(ScriptContext item)
    {
        if (item.Time.Tick>1)
            Check(Before==After && After==prior*3+Extras,"Incomplete handler cohort");
        Before=After=0;
        Issue(item.Spawns,item.Time.Tick);
    }
}

public abstract class Tone : Behaviour,IAfterPhysics
{
    public override void FixedUpdate(ScriptContext item)
    {
        var world=item.World;
        Mixer.Expected[Mixer.Before++]=(this,item.ObjectId,world);
        item.Local.M43+=1;
        Check(item.World==world,"World followed an uncommitted local");
    }
    public void AfterPhysics(ScriptContext item)
    {
        var saved=Mixer.Expected[Mixer.After++];
        Check(Mixer.After<=Mixer.Before && ReferenceEquals(saved.Handler,this) &&
              item.ObjectId==saved.Id && item.World==saved.World,"Misordered physics callback");
        ++Mixer.Total;
    }
}

[Script(2859,PoolSize=Mixer.Capacity)] public sealed class Bass : Tone { }
[Script(2860)] public sealed class Lead : Tone { }
[Script(2861)] public sealed class Pad : Tone { }
[Script(2862)] public sealed class Rest : Behaviour { }

internal static partial class BodyChecks
{
    private static void MixedListeners(string empty)
    {
        long callbacks=0;
        foreach (int padding in new[]{ 0,1,30,61,62,63,64,65,127,129 })
        {
            using var game=new Project(empty,typeof(Mixer).Assembly,true);
            Revision Now()=>game.State.Revision;
            List<NewObject> scene=[
                new("Driver",Scripts:[2858],Fields:[ScriptField.Draft(2858,1,padding+1)])
                    { Body=BodyDefinition.Static(Collider.Sphere(.25f)) }
            ];
            for (int i=0;i<padding;++i) scene.Add(new("Rest",Scripts:[2862]));
            scene.Add(new("Tone",Scripts:[2859,2862,2860]));
            scene.Add(new("Child",ParentIndex:padding+1,Scripts:[2862,2861]));
            Mixer.Extras=padding%3;
            for (int i=0;i<Mixer.Extras;++i) scene.Add(new("Ordinary",Scripts:[2861]));
            game.CreateBatch(Now(),scene.ToArray());
            ulong edit=game.WorldDigest(Now());
            ulong? replay=null;
            foreach (var mode in new[]{ ProfileMode.Off,ProfileMode.Phases,ProfileMode.Scripts })
            {
                game.SetProfile(Now(),game.ReadProfile(0,[]).Version,mode,true);
                game.Play(Now());
                game.Advance(Now(),257);
                var digest=game.WorldDigest(Now());
                Check(Mixer.After==Mixer.Extras && Mixer.Before==Mixer.After &&
                      Mixer.Total>0 && game.ScriptAllocatedBytes==0 && (replay??=digest)==digest,
                      "Incomplete mixed callback loop, unexpected allocation or divergent state");
                callbacks+=Mixer.Total;
                game.Stop(Now());
                Check(game.WorldDigest(Now())==edit,"Mixed callbacks changed the editor");
            }
        }
        Console.WriteLine($"Verified {callbacks} ordered AfterPhysics listeners across 30 mixed layouts and profiler modes");
    }
}
