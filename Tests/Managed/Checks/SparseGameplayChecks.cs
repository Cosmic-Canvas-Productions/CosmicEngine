using Cosmic;
using System.Numerics;
using static Checks.Program;

namespace Checks;

[Script(2920)]
public sealed class SceneMover : Behaviour
{
    public override void FixedUpdate(ScriptContext item)
    {
        ulong tick=item.Time.Tick;
        var scene=item.Scene;
        var hand=scene.Get(2);
        var tool=scene.Get(3);
        if (tick==1)
        {
            tool.Reparent(hand.Handle,keepWorld:false);
            scene.Get(4).Reparent(tool.Handle,keepWorld:false);
        }
        hand.SetWorld(Matrix4x4.CreateTranslation(tick,0,0));
        hand.SetVisible((tick&1)==0);
        // Keep a second child on a different trajectory while two
        // ancestors and its own requested target move in the same step.
        scene.Get(4).SetWorld(Matrix4x4.CreateTranslation(0,tick,0));
    }
}

[Script(2921)]
public sealed class SceneWatcher : Behaviour
{
    public override void FixedUpdate(ScriptContext item)
    {
        if (item.ObjectId>4) return;
        ulong previous=item.Time.Tick-1;
        Check(item.VisibleInHierarchy==((previous&1)==0) &&
            (item.ObjectId==3 ? item.World.M41==previous :
                item.World.M41==0 && item.World.M42==previous),"An inherited gameplay change missed a sparse input row");
    }
}

internal static partial class GameplayChecks
{
    private static void SparseGameplay(string empty)
    {
        using var game=Open(empty);
        Revision Now()=>game.State.Revision;
        var objects=new NewObject[300];
        objects[0]=new("Controller",Scripts:[2920]);
        objects[1]=new("Plain parent");
        for (int i=2;i<objects.Length;++i) objects[i]=new("Watcher",Scripts:[2921]);
        game.CreateBatch(Now(),objects);
        game.Play(Now());
        game.Advance(Now(),96);
        Check(game.Find(3).World.M41==96 && game.Find(4).World.M42==96 &&
            game.Find(4).Parent==3 && game.Find(4).VisibleInHierarchy,
            "The live hierarchy lost a requested world pose");
        game.Stop(Now());
        Check(game.Find(4).Parent==0,"A live parent survived stop");
    }
}
