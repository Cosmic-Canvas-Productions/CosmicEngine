using Cosmic.Tools;
using System.IO;
using System.Numerics;
using System.Text.Json;

namespace Cosmic.StudioChecks;

internal static partial class Checks
{
    // Fixtures know the rules of their games. The project opener, catalog
    // conversion, document writer and exported player have no sample switches.
    private sealed record SourceGame(string Scene,string? Catalog,string? Library);
    private sealed record SampleStep(int Tick,ulong World,uint Bodies,uint Suspended);
    private sealed record SampleRun(SampleStep[] Points,InputReplay Replay);

    private static async Task<(GameWorkspace Game,SourceGame? Source)> ImportSample(string repo,string name,string output)
    {
        string sample=Path.Combine(repo,"Samples","Games",name);
        string editable=Path.Combine(output,"Editable & Ω");
        if (name is "Highline" or "Moonwake" or "Balance")
            return (await GameStarter.Find(name.ToLowerInvariant()).Create(editable,name,default),null);

        if (name=="Meridian")
        {
            // Assemble this loose model and its script in the importer’s source
            // layout. FromTemplate verifies every authored slot and original ID.
            string art=Path.Combine(sample,"Assets");
            string stage=Directory.CreateDirectory(Path.Combine(output,"Source")).FullName;
            string[] images=Directory.GetFiles(Path.Combine(art,"Source"),"*.png")
                .Select(p=>Path.GetFileName(p)).ToArray();
            var source=new GameSource(name,["Meridian.cs"],images);
            foreach (string file in source.Files)
            {
                string directory=file.EndsWith(".cs",StringComparison.Ordinal) ? sample :
                    file.EndsWith(".json",StringComparison.Ordinal) ? art : Path.Combine(art,"Source");
                File.Copy(Path.Combine(directory,file),Path.Combine(stage,file));
            }
            var imported=await GameWorkspace.FromTemplate(editable,name,source,Path.Combine(stage,name+".gltf"),default);
            return (imported,new(Path.Combine(art,"Game.scene.json"),null,Path.Combine(art,"Game.library.json")));
        }

        string scene=Path.Combine(sample,name switch
        {
            "Orbit"=>"Observatory.scene.json",
            "Relay"=>Path.Combine("Assets","Game.scene.json"),
            "MarbleRack"=>"Game.scene.json",
            _=>throw new ArgumentException("Unknown sample")
        });
        string catalog=Path.Combine(repo,"Samples","Games","Orbit","Orbit.assets.json");
        string script=name=="MarbleRack" ? "Rack.cs" : name+".cs";
        var legacy=GameWorkspace.Create(Path.Combine(output,"Catalog"),name,ProjectTemplate.Empty);
        File.Copy(scene,legacy.Scene,true);
        File.Copy(catalog,legacy.Assets,true);
        File.Copy(Path.Combine(sample,script),Path.Combine(legacy.Scripts,script));
        var review=CatalogCopy.Plan(legacy.Manifest,editable,default);
        string manifest=await CatalogCopy.Publish(legacy.Manifest,editable,review.Id,default);
        var game=GameWorkspace.OpenForUse(manifest);
        Require(game.Id==legacy.Id && game.EditableLibrary,"Catalog conversion changed project identity");
        return (game,new(scene,catalog,null));
    }

    private static void SaveSample(GameWorkspace game,Project project,string output)
    {
        var scene=SceneStorage.Read(game.Scene).Scene;
        string path=Path.Combine(output,"Edited.scene.json");
        project.SaveNew(project.State.Revision,path);
        var result=SceneStorage.Update(scene,target=>
        {
            using var input=File.OpenRead(path);
            input.CopyTo(target);
        });
        Require(result.Warning==null && result.Scene.Digest==SceneStorage.Read(path).Scene.Digest,
            "The saved project differs from the authored scene");
    }

    private static SampleRun DriveSample(string name,Project project)
    {
        Revision Now()=>project.State.Revision;
        int n=(int)project.State.Count;
        var objects=Enumerable.Range(0,n).Select(i=>project.At((uint)i)).ToArray();
        SceneObject Owner(ulong type)=>objects.First(row=>row.Scripts.Contains(type));
        var authored=project.WorldDigest(Now());
        List<SampleStep> points=[];
        List<TickInput> input=[];
        void Run(int ticks,float x=0,float y=0,string? held=null,string? tap=null)
        {
            var buttons=project.Actions.Sample(held==null ? [] : [held],tap==null ? [] : [tap]);
            var move=new Vector2(x,y);
            project.Advance(Now(),(uint)ticks,move,buttons);
            var steady=project.Actions.Sample(held==null ? [] : [held]);
            for (int i=0;i<ticks;++i) input.Add(new(move,i==0 ? buttons : steady));
            var stats=project.PhysicsStatus(Now());
            Require((int)Now().Tick==input.Count,"Input length disagrees with fixed clock");
            points.Add(new(input.Count,project.WorldDigest(Now()),stats?.Bodies ?? 0,stats?.Suspended ?? 0));
        }

        project.Play(Now());
        switch (name)
        {
            case "Orbit":
            {
                var parent=Owner(1001);
                var light=Owner(1002);
                var post=Owner(1003);
                Run(60,1,1);
                var child=project.Find(light.Id);
                var extension=project.Find(post.Id);
                Require(project.Find(parent.Id).Local!=parent.Local && child.Parent==parent.Id &&
                    MathF.Abs((child.Local.M42-light.Local.M42)-.75f)<.00001f &&
                    MathF.Abs((extension.Local.M22-post.Local.M22)-.75f)<.00001f &&
                    MathF.Abs((extension.Local.M42-post.Local.M42)-.375f)<.00001f &&
                    Vector3.Distance(child.World.Translation,Vector3.Transform(child.Local.Translation,
                        project.Find(parent.Id).World))<.00001f,"Orbit lost the parent motion or telescope stroke");
                Run(120,-1,-1);
                Require(project.Find(light.Id).Local.M42<light.Local.M42,"Orbit failed to reverse");
                break;
            }
            case "Meridian":
            {
                var sun=Owner(4101);
                var moon=Owner(4102);
                var left=Owner(4107);
                var right=Owner(4108);
                var jewel=Owner(4109);
                Run(60,1,1);
                Require(project.Find(sun.Id).Local!=sun.Local && project.Find(moon.Id).Local!=moon.Local,
                    "Meridian did not move both rings");
                Run(60,0,1);
                Run(280);
                Require(project.Find(left.Id).Local!=left.Local && project.Find(right.Id).Local!=right.Local &&
                    Vector3.Distance(jewel.Local.Translation,project.Find(jewel.Id).Local.Translation)>.1f,
                    "Meridian did not raise the jewel");
                Run(4,tap:"Reset");
                foreach (var item in new[]{sun,moon,left,right,jewel})
                    Require(project.Find(item.Id).Local==item.Local,"Meridian reset left a driven part in motion");
                break;
            }
            case "Relay":
            {
                var marble=Owner(5201);
                var pad=Owner(5203);
                var gate=Owner(5205);
                Require(objects.All(row=>row.Body==null) && project.TryReadBody(Now(),marble.Id,out _) &&
                    project.TryReadBody(Now(),pad.Id,out _) && project.TryReadBody(Now(),gate.Id,out _),
                    "Relay must register the marble, sensors and gate in OnStart");
                int Metric(uint key)=>project.Observe(Now(),marble.Id,5201).Single(f=>f.Id==key).Integer;
                Run(112,-1);
                Require(Metric(10)==1 && Metric(11)>1 && Metric(16)==112 &&
                    project.TryReadBody(Now(),marble.Id,out var moving) && moving.Position.X<-1.8f,
                    $"Relay failed to drive through the first sensor. Score {Metric(10)}");
                Run(64,held:"Brake");
                Require(project.TryReadBody(Now(),marble.Id,out var rest) && MathF.Abs(rest.LinearVelocity.X)<.45f,
                    "Relay failed to brake");
                Run(4,tap:"NewLap");
                Require(Metric(10)==0 && Metric(16)==0,"Relay retained the first lap");
                break;
            }
            case "MarbleRack":
            {
                var rack=Owner(7120);
                var marbles=objects.Where(row=>row.Body?.Motion==BodyMotion.Dynamic).ToArray();
                Require(marbles.Length==2 && marbles.All(row=>project.TryReadBody(Now(),row.Id,out var pose) &&
                    pose.Suspended),"Rack must start with two suspended authored bodies");
                int Metric(uint key)=>project.Observe(Now(),rack.Id,7120).Single(f=>f.Id==key).Integer;
                ulong Moving()=>marbles.Single(row=>project.TryReadBody(Now(),row.Id,out var body) && !body.Suspended).Id;
                Run(1);
                ulong first=Moving();
                Require(Metric(10)==1 && Metric(11)==1 && Metric(12)==1,"First marble did not leave its socket");
                Run(179);
                Require(Moving()==first,"Marble swap happened before the next turn");
                Run(1);
                Require(Moving()!=first && Metric(10)==2 && Metric(11)==1 && Metric(12)==2 &&
                    project.TryReadBody(Now(),first,out var parked) && parked.Position==marbles.Single(o=>o.Id==first).World.Translation,
                    "The first marble was not parked as the second launched");
                Run(59);
                break;
            }
            default: throw new ArgumentException("Expected a simulation sample");
        }
        var result=InputReplay.Capture(project.Actions,input.ToArray(),points[^1].World);
        project.Stop(Now());
        Require(project.WorldDigest(Now())==authored,"Play retained simulation state");
        project.Play(Now());
        Require(project.AdvanceReplay(Now(),result)==result.ExpectedWorld,"Second play diverged");
        project.Stop(Now());
        Require(project.WorldDigest(Now())==authored,"Replay changed the document");
        return new(points.ToArray(),result);
    }

    private static void CompareSample(SampleRun reference,SampleRun current,string stage)
    {
        Require(current.Points.SequenceEqual(reference.Points) &&
            current.Replay.Samples.SequenceEqual(reference.Replay.Samples),
            "Sample poses, bodies or input changed after "+stage);
        Console.WriteLine($"Matched {stage}, {current.Points.Length} states and {current.Replay.Ticks} ticks");
    }

    private static async Task<SampleRun> CheckSimulation(string name,GameWorkspace game,SourceGame original,string output)
    {
        var build=await game.BuildForKit(default);
        Require(build.ExitCode==0,build.Output);
        using var scripts=new ScriptSource(game.AssemblyPath);
        SampleRun reference;
        using (var loose=scripts.Open(original.Scene,original.Catalog,original.Library))
            reference=DriveSample(name,loose);
        using (var project=scripts.Open(game.Scene,null,game.Assets,game.Id,game.Cache))
        {
            CompareSample(reference,DriveSample(name,project),"editable import");
            project.Rename(project.State.Revision,project.At(0).Id,"Authored Ω");
            SaveSample(game,project,output);
        }
        var saved=GameWorkspace.OpenForUse(game.Manifest);
        using (var reopened=scripts.Open(saved.Scene,null,saved.Assets,saved.Id,saved.Cache))
        {
            Require(reopened.At(0).Name=="Authored Ω","Reopened the wrong document");
            CompareSample(reference,DriveSample(name,reopened),"save and reopen");
        }
        reference.Replay.SaveNew(Path.Combine(output,"Run.creplay"));
        File.WriteAllText(Path.Combine(output,"States.json"),JsonSerializer.Serialize(reference.Points));
        return reference;
    }

    private static async Task GamePortability(string repo,string name,string output)
    {
        if (Directory.Exists(output)) throw new IOException("Choose a new test directory");
        Directory.CreateDirectory(output);
        var (game,original)=await ImportSample(repo,name,output);
        Require(game.EditableLibrary,"Expected an editable game");
        SampleRun? reference=null;
        RevisedLevel? level=null;
        if (original!=null) reference=await CheckSimulation(name,game,original,output);
        else if (name=="Balance")
        {
            using (var project=Project.OpenEditable(game.Id,game.Scene,game.Assets,game.Cache))
            {
                project.Rename(project.State.Revision,1,"Tilt Ω");
                SaveSample(game,project,output);
            }
            await Pilot(GameWorkspace.OpenForUse(game.Manifest),output);
        }
        else
        {
            level=ReviseSample(game,output);
            game=GameWorkspace.OpenForUse(game.Manifest);
            using (var project=Project.OpenEditable(game.Id,game.Scene,game.Assets,game.Cache))
                level.Check(project);
            if (name=="Highline") await Traverse(game,output);
            else await Sail(game,output);
        }

        string build=Path.Combine(output,"Standalone");
        var receipt=await GameWorkspace.ExportSaved(game.Manifest,build,default);
        Require(receipt.Packed,"Game export did not include a model pack");
        // Exercise the packed data and separately compiled assembly, without
        // the development script source, before launching the built app.
        using var scripts=new ScriptSource(Path.Combine(build,"Scripts","Game.dll"));
        using var packaged=scripts.Open(Path.Combine(build,"Assets","Game.scene.json"),null,
            Path.Combine(build,"Assets","Game.cpack"),game.Id);
        if (reference!=null)
        {
            Require(packaged.At(0).Name=="Authored Ω","Exported an unsaved document");
            CompareSample(reference,DriveSample(name,packaged),"independent export");
        }
        level?.Check(packaged);
        var trace=InputReplay.Load(Path.Combine(output,"Run.creplay"),packaged.Actions);
        Revision Now()=>packaged.State.Revision;
        packaged.Play(Now());
        if (level!=null) CheckNewLayout(name,packaged);
        Require(packaged.AdvanceReplay(Now(),trace)==trace.ExpectedWorld,"Exported gameplay disagrees with authoring");
        uint bodies=packaged.PhysicsStatus(Now())?.Bodies ?? 0;
        if (name=="Balance")
            Require(ReadBalance(packaged) is {Complete:true,Score:3} && bodies==6,"Balance failed to settle");
        if (name=="Highline")
            Require(ReadCourier(packaged) is {Complete:true,Stars:3,Jumps:3,Falls:0} && bodies==19,
                "The courier failed to finish the revised route");
        if (name=="Moonwake")
        {
            var pier=new Pier(packaged);
            Require(pier.Read() is {Complete:true,Score:18,Cleared:3} && bodies==5 &&
                pier.Inspect().Available==4,"The new channel failed to return all eighteen lanterns through the pool");
        }
        var evidence=new {game=name,ticks=trace.Ticks,world=trace.ExpectedWorld.ToString("x16"),bodies,
            objects=packaged.State.Count,manifest=receipt.Manifest};
        packaged.Stop(Now());
        File.WriteAllText(Path.Combine(output,"Expected.json"),JsonSerializer.Serialize(evidence));
        Console.WriteLine(JsonSerializer.Serialize(evidence));
    }
}
