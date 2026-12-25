using Cosmic.Studio;
using Cosmic.Tools;

namespace Cosmic.OrbitChecks;

[Script(19995)]
public sealed class ConveyorProbe : Behaviour
{
    private readonly SceneBatch<Move,float,float> work=new(128,8);
    private static readonly ulong[] parcels=[19996];

    public override void FixedUpdate(ScriptContext item)
    {
        var selection=item.Scene.Query(new SceneFilter(scripts:parcels));
        if (work.Run(selection,new()).Count!=128) throw new Exception("Incomplete conveyor");
    }

    private readonly struct Move : ISceneJob<float,float>
    {
        public bool TryRead(SceneItem item,out float value)
        {
            value=item.Local.M41;
            return true;
        }

        public float Compute(in float value)=>value+1;

        public void Apply(SceneItem item,in float result)
        {
            var pose=item.Local;
            pose.M41=result;
            item.SetLocal(pose);
        }
    }
}

[Script(19996)]
public sealed class ParcelProbe : Behaviour
{
    private int index;
    internal static int Depth;
    public override void OnStart(ScriptContext item)=>index=Depth++;

    public override void FixedUpdate(ScriptContext item)
    {
        if (item.Local.M41!=item.Time.Tick) throw new Exception("Phase order changed");
        item.Local.M42+=1;
    }

    public override void OnStop()
    {
        if (index!=--Depth) throw new Exception("Reverse cleanup lost");
    }
}

internal static partial class Checks
{
    private static int PausedJobs(string folder)
    {
        Directory.CreateDirectory(folder);
        var path=Path.Combine(folder,Guid.NewGuid().ToString("N")+".scene.json");
        File.WriteAllText(path,"""{"cosmicScene":1,"lastId":"0","objects":[]}""");
        foreach (bool fragmented in new[] {false,true})
        {
            ulong? reference=null;
            foreach (uint workers in new uint[] {1,2,8})
            {
                using var project=new Project(path,typeof(ParcelProbe).Assembly,workerLimit:workers);
                var definitions=new List<NewObject>{new("Conveyor",Scripts:[19995])};
                for (int i=0;i<128;i++)
                {
                    if (fragmented) definitions.Add(new("Spacer"));
                    definitions.Add(new("Parcel",Scripts:[19996]));
                }
                project.CreateBatch(project.State.Revision,definitions.ToArray());
                var tools=new SceneTools(project,null,null,project.Actions,null);
                string Now()=>tools.Status().Revision;
                tools.Play(Now());
                using var stream=new PlayStream(project,tools);
                stream.Resume(Now());
                for (int i=0;i<6;i++) Require(stream.Advance(8_333_334).Count==1,"Lost tick");
                stream.Pause();
                var paused=project.State;
                Require(stream.Advance(1_000_000_000).Count==0 && paused==project.State,"Clock moved while paused");
                tools.Step(Now(),1);
                Require(project.State.RunTick==7 && !stream.Running,"Single step resumed a paused clock");
                stream.Resume(Now());
                for (int i=0;i<6;i++) Require(stream.Advance(8_333_334).Count==1,"Lost resumed tick");
                stream.Pause();
                ulong digest=project.WorldDigest(project.State.Revision);
                Require((reference??=digest)==digest && project.State.RunTick==13,"Worker-dependent pause result");
                for (int i=0;i<128;i++)
                {
                    var item=project.Find((ulong)(fragmented?3+2*i:2+i));
                    Require(item.Local.M41==13 && item.Local.M42==13,"Dropped or duplicated job");
                }
                tools.Stop(Now());
                Require(ParcelProbe.Depth==0 && !project.State.Playing,"Stop left live jobs");
            }
        }
        Console.WriteLine("Studio scene jobs retained contiguous and fragmented results through pause, step and resume");
        return 0;
    }
}
