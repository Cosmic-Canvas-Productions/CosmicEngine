using Cosmic;
using System.Numerics;
using System.Reflection;
using System.Text;
using System.Text.Json.Nodes;

namespace Checks;

[Script(3101)]
public sealed class Arm : Behaviour,ISaveState
{
    [Expose(1)] public ObjectReference End;
    [Expose(2)] public ObjectReference Target;
    [Expose(3)] public ObjectReference Again;
    [Expose(4,Minimum=-10,Maximum=10)] public float Gain;
    private ulong elapsed;
    public uint StateVersion=>1;

    public override void OnStart(ScriptContext item)
    {
        if (End.Id!=item.ObjectId+1 || !Target.IsSet || Target.Id!=Again.Id || Gain!=2 || elapsed!=item.GameTick)
            throw new InvalidOperationException("Unresolved prefab fields");
    }

    public override void FixedUpdate(ScriptContext item)
    {
        if (++elapsed!=item.GameTick) throw new InvalidOperationException("Unexpected prefab lifetime");
        item.Local.M42=item.WorldOf(Target).M41*Gain+item.WorldOf(End).M43+elapsed;
    }

    public void ReadState(ref StateReader reader,uint version,ulong savedTick)
    {
        if (version!=1 || (elapsed=reader.ReadUInt64())!=savedTick) throw new InvalidDataException("Invalid arm state");
    }

    public void WriteState(StateWriter writer) => writer.Write(elapsed);
}

internal static class PrefabChecks
{
    private static readonly Guid Game=Guid.Parse("00112233-4455-6677-8899-aabbccddeeff");
    private static readonly Guid Asset=Guid.Parse("9f123456-1111-2222-3333-555577779999");
    private static readonly Assembly Scripts=Assembly.GetExecutingAssembly();
    private const string Name="Rotor Ω";
    private static Matrix4x4 Position(float x,float y=0,float z=0)=>Matrix4x4.CreateTranslation(x,y,z);

    private static void Check(bool ok,string detail)
    {
        if (!ok) throw new Exception(detail);
    }

    private static void Reject(Action operation)
    {
        try {operation();}
        catch (Exception e) when (e is ArgumentException or InvalidOperationException) { return; }
        throw new Exception("Invalid prefab operation succeeded");
    }

    private static Prefab Make(string path)
    {
        using var source=new Project(Game,path,Scripts);
        var first=source.CreateBatch(source.State.Revision,[
            new NewObject("Aim",Local:Position(-7)),
            new NewObject("Arm Ω",Local:Position(2),Scripts:[3101],Fields:[
                ScriptField.Draft(3101,1,2),ScriptField.Draft(3101,2,0),ScriptField.Draft(3101,3,0),new(3101,4,2f)]),
            new NewObject("End",ParentIndex:1,Local:Position(0,0,3),Light:new LightComponent(Vector3.One,8,.1f))]);
        var old=source.State;
        Reject(()=>source.CapturePrefab(old.Revision,first,"\ud800"));
        Reject(()=>source.CapturePrefab(old.Revision,first,"X",Guid.Empty));
        Reject(()=>source.CapturePrefab(old.Revision,first,new string('Ω',129)));
        Reject(()=>source.CapturePrefab(old.Revision,first,"Ω\0A"));
        var result=source.CapturePrefab(old.Revision,first+1,Name,Asset);
        Check(source.State==old && result.Name==Name && result.GameId==Game && result.Id==Asset &&
              result.RootName=="Arm Ω" && result.Local==Position(2) && result.Objects==2 && result.StorageBytes>512 &&
              result.Meshes==0 && result.Scripts==1 && result.Lights==1 && result.Cameras==0 && !result.HasBody &&
              result.Inputs is [{Name:"Aim",Source:"Arm Ω",Object:1,Script:3101,Field:2,Uses:2}],"Capture metadata");
        source.Undo(old.Revision);
        Reject(()=>source.CapturePrefab(old.Revision,first+1,"Stale"));
        return result;
    }

    private static void FailedEdits(string path,Prefab asset,byte[] utf8)
    {
        using var game=new Project(Game,path,Scripts);
        game.CreateBatch(game.State.Revision,[new("A"),new("B")]);
        var prior=game.State;
        var a=new PrefabPlacement(Inputs:[1]);
        var b=new PrefabPlacement(Parent:1,Inputs:[2],Name:"B");
        Reject(()=>game.Instantiate(prior.Revision,asset));
        Reject(()=>game.InstantiateBatch(prior.Revision,asset,[]));
        Reject(()=>game.InstantiateBatch(prior.Revision,asset,[a,b with {Inputs=[1,2]}]));
        Reject(()=>game.InstantiateBatch(prior.Revision,asset,[a,b with {Inputs=[3]}]));
        Reject(()=>game.InstantiateBatch(prior.Revision,asset,[a,b with {Inputs=[0]}]));
        Reject(()=>game.InstantiateBatch(prior.Revision,asset,[a,b with {Name="Bad\0name"}]));
        Reject(()=>game.InstantiateBatch(prior.Revision,asset,[a,b with {Parent=97}]));
        Reject(()=>game.InstantiateBatch(prior.Revision,asset,[a,b with {Local=new Matrix4x4()}]));
        using var foreign=new Project(Guid.NewGuid(),path,Scripts);
        foreign.CreateBatch(foreign.State.Revision,[new("A")]);
        Reject(()=>foreign.Instantiate(foreign.State.Revision,asset,a));
        using var unscoped=new Project(path,Scripts);
        unscoped.CreateBatch(unscoped.State.Revision,[new("A")]);
        Reject(()=>unscoped.CapturePrefab(unscoped.State.Revision,1,Name));
        using var unloaded=new Project(Game,path);
        unloaded.CreateBatch(unloaded.State.Revision,[new("A")]);
        Reject(()=>unloaded.Instantiate(unloaded.State.Revision,asset,a));
        var json=JsonNode.Parse(utf8)!;
        json["objects"]![0]!["scriptFields"]![3]!["value"]=10000;
        using var excessive=Prefab.Decode(Encoding.UTF8.GetBytes(json.ToJsonString()));
        Reject(()=>game.Instantiate(prior.Revision,excessive,a));
        Reject(()=>Prefab.Decode(utf8.AsSpan(1)));
        Reject(()=>Prefab.Decode([]));
        var disposed=Prefab.Decode(utf8);
        disposed.Dispose();
        Reject(()=>disposed.Encode());
        Reject(()=>game.Instantiate(prior.Revision,disposed,a));
        Check(prior==game.State,"Failed edits changed scene revision or history");
        var first=game.Instantiate(prior.Revision,asset,a);
        Check(first.FirstId==3 && first.Count==1 && first.Stride==2 && first.Migration==default,"First ID consumed");
        Reject(()=>first.RootAt(1));
        Reject(()=>game.Instantiate(prior.Revision,asset,a));
        game.Play(game.State.Revision);
        Reject(()=>game.CapturePrefab(game.State.Revision,1,Name));
        Reject(()=>game.Instantiate(game.State.Revision,asset,a));
        game.Stop(game.State.Revision);
    }

    private static void Place(string path,string scene,Prefab asset,int count)
    {
        using var game=new Project(Game,path,Scripts,true);
        Revision Now()=>game.State.Revision;
        game.CreateBatch(Now(),[new("A",Local:Position(20)),new("B",Local:Position(50))]);
        ulong[] odd=[2],even=[1];
        var batch=new PrefabPlacement[count];
        for (int i=0; i<count; ++i)
            batch[i]=new(0,Position(i),i==0?"Ω copy":null,(i&1)==0?even:odd);
        var placed=game.InstantiateBatch(Now(),asset,batch);
        Check(placed.Count==count && placed.FirstId==3 && placed.Stride==2 && game.State.Selection==3 &&
              game.Find(3).Name=="Ω copy" && game.Find(5).Name=="Arm Ω","Root placement");
        odd[0]=0;
        even[0]=0;
        game.Undo(Now());
        Check(game.State.Count==2 && game.State.CanRedo,"Batch undo");
        game.Redo(Now());
        if (count==2) game.SaveNew(Now(),scene);
        game.Play(Now());
        game.Advance(Now(),7);
        var snapshot=game.CaptureState(Now());
        Check(snapshot.Tick==7 && snapshot.Count==count && snapshot[0].Key==new SaveKey(3101,3),"Prefab state capture");
        game.Advance(Now(),5);
        var digest=game.WorldDigest(Now());
        Check(game.ScriptAllocatedBytes==0,"Managed allocation in steady callback");
        game.Stop(Now());
        game.Play(Now(),snapshot);
        game.Advance(Now(),5);
        Check(game.WorldDigest(Now())==digest && game.ScriptAllocatedBytes==0,"Divergent resumed prefab instance");
        for (uint i=0; i<count; i+=count>100 ? 31u : 1u)
        {
            ulong id=placed.RootAt(i);
            Check(game.Find(id).Local==Position(i,(i%2==0?40:100)+15) && game.Find(id+1).Parent==id &&
                  game.Find(id+1).Light is {Range:8},"Wrong simulated branch");
        }
        game.Stop(Now());
        if (count==2)
        {
            using var reopened=new Project(Game,scene,Scripts,true);
            reopened.Play(reopened.State.Revision,snapshot);
            reopened.Advance(reopened.State.Revision,5);
            Check(reopened.WorldDigest(reopened.State.Revision)==digest,"Resuming persisted scene changed simulation");
            reopened.Stop(reopened.State.Revision);
        }
        Console.WriteLine($"{count} prefab instances, {2+count*2} objects, resumed tick 12, world={digest:x16}, zero callback bytes");
    }

    internal static void Run(string root)
    {
        // SaveNew deliberately refuses to replace a file. Each check needs
        // its own inputs and outputs, including repeat builds in one tree.
        string folder=Directory.CreateDirectory(Path.Combine(root,"PrefabChecks-"+Guid.NewGuid().ToString("N"))).FullName;
        string path=Path.Combine(folder,"Blank.scene.json");
        File.WriteAllText(path,"""{"cosmicScene":1,"lastId":"0","objects":[]}""");
        byte[] file;
        using (var original=Make(path))
        {
            file=original.Encode();
            Parallel.For(0,32,new ParallelOptions{MaxDegreeOfParallelism=4},_=>{
                using var independent=Prefab.Decode(original.Encode());
                Check(file.AsSpan().SequenceEqual(independent.Encode()),"Concurrent prefab encodings changed");
            });
        }
        Check(Encoding.UTF8.GetString(file).Contains(Game.ToString("N"),StringComparison.Ordinal),"Incorrect UUID byte order");
        File.WriteAllBytes(Path.Combine(folder,"Rotor.cosmicprefab"),file);
        using var prefab=Prefab.Decode(file);
        FailedEdits(path,prefab,file);
        Place(path,Path.Combine(folder,"Saved.scene.json"),prefab,2);
        Place(path,"",prefab,16384);
        Check(file.AsSpan().SequenceEqual(prefab.Encode()),"Edited instances mutated the prefab");
    }
}
