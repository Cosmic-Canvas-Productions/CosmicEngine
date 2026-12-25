using System.Diagnostics;
using System.Numerics;
using System.Reflection;
using System.Security.Cryptography;
using System.Text.Json;
using Cosmic.Studio;
using Cosmic.Studio.Motion;

namespace Cosmic.OrbitChecks;

internal static partial class Checks
{
    private const string ReusableTimelineActors="""
        using Cosmic;
        using System.Numerics;
        [Script(410)]
        public sealed class Emitter : Behaviour,IPlayReady
        {
            [Expose(1)] public ObjectReference Target;
            private SpawnHandle handle;
            private void Rent(ScriptContext item)
            {
                if (!item.Spawns.TrySpawn(Target,Vector3.Zero,Quaternion.Identity,out handle))
                    throw new System.Exception("Expected a free slot");
            }
            public void OnReady(ScriptContext item)=>Rent(item);
            public override void FixedUpdate(ScriptContext item)
            {
                if (item.Time.Tick%4==3 && !item.Spawns.TryRetire(handle))
                    throw new System.Exception("Expected an active slot");
                if (item.Time.Tick%4==0) Rent(item);
            }
        }
        [Script(411,PoolSize=1)] public sealed class Bolt : Behaviour { }
        [Script(412,ControlsTransform=true)] public sealed class OtherTrack : Behaviour { }
        """;

    // Compile actual generated components and reopen one checkpoint in several
    // versions of a game. No viewport, GPU session or installed progress is used.
    private static int TimelineSaveChecks(string output)
    {
        if (Path.Exists(output)) throw new IOException("Choose a fresh timeline output directory");
        Directory.CreateDirectory(output);
        string scene=Path.Combine(output,"Empty.json");
        File.WriteAllText(scene,"""{"cosmicScene":1,"lastId":"0","objects":[]}""");
        Guid game=Guid.NewGuid();
        var original=Take.New("Piston",null) with
        {
            Duration=20,Loop=true,
            Roots=[new(0,new(1,0,0),Vector3.Zero,Vector3.One,Ease.Linear)],
            Events=[new(5,"Contact"),new(8,"Lift")]
        };
        static string Hash(Take take)=>Convert.ToHexString(SHA256.HashData(JsonSerializer.SerializeToUtf8Bytes(take,Take.Format)));
        Project Compile(string revision,Take take,bool legacy=false)
        {
            string folder=Directory.CreateDirectory(Path.Combine(output,revision)).FullName;
            string assembly="Timeline"+revision;
            string path=Path.Combine(folder,assembly+".csproj");
            File.Copy(typeof(Project).Assembly.Location,Path.Combine(folder,"Cosmic.dll"));
            File.WriteAllText(path,"""
                <Project Sdk="Microsoft.NET.Sdk">
                  <PropertyGroup>
                    <TargetFramework>net10.0</TargetFramework>
                    <TreatWarningsAsErrors>true</TreatWarningsAsErrors>
                  </PropertyGroup>
                  <ItemGroup><Reference Include="Cosmic"><HintPath>Cosmic.dll</HintPath></Reference></ItemGroup>
                </Project>
                """);
            string hash=Hash(take);
            string source=TakeLibrary.Code(take,hash,legacy);
            Require(TakeLibrary.Matches(take,hash,source) && !TakeLibrary.Matches(take,hash,source+"//edited"),
                "Generated source ownership lost during a timeline upgrade");
            File.WriteAllText(Path.Combine(folder,take.Type+".cs"),source);
            // Compile the alternate base class against the same engine API.
            var skinned=take with { Id=Guid.NewGuid(),States=[new(0,0,0,0,true)] };
            File.WriteAllText(Path.Combine(folder,skinned.Type+".cs"),TakeLibrary.Code(skinned,Hash(skinned),legacy));
            if (revision=="Reusable") File.WriteAllText(Path.Combine(folder,"Actors.cs"),ReusableTimelineActors);
            var request=new ProcessStartInfo("dotnet")
            {
                UseShellExecute=false,CreateNoWindow=true,RedirectStandardOutput=true,
                ArgumentList={"build",path,"-c","Release","--source",folder,"--disable-build-servers",
                    "-p:UseSharedCompilation=false","-p:ImportDirectoryBuildProps=false","-p:ImportDirectoryBuildTargets=false",
                    "-p:NuGetAudit=false","-v:q"}
            };
            using var child=Process.Start(request)!;
            string log=child.StandardOutput.ReadToEnd();
            child.WaitForExit();
            Require(child.ExitCode==0,"Timeline compilation failed. "+log);
            var project=new Project(game,scene,Assembly.LoadFrom(Path.Combine(folder,"bin","Release","net10.0",assembly+".dll")));
            project.CreateBatch(project.State.Revision,[new("Valve",Scripts:[take.Script])]);
            return project;
        }

        using var prior=Compile("Legacy",original,true);
        prior.Play(prior.State.Revision);
        prior.Advance(prior.State.Revision,22);
        var old=prior.CaptureState(prior.State.Revision);
        prior.Stop(prior.State.Revision);
        uint legacyVersion=old[0].Version;
        Require(old[0].Payload.Length==12 && (legacyVersion&1)==1,"Incorrect legacy timeline payload");
        var named=original with { Name="Piston A",LegacyStateVersion=legacyVersion };
        using var renamed=Compile("Named",named);
        renamed.Play(renamed.State.Revision,old);
        var current=renamed.CaptureState(renamed.State.Revision);
        Require(current[0].Version==2 && current[0].Payload.Length==44 && current.Tick==22,
            "The compatible legacy payload failed migration");
        renamed.Stop(renamed.State.Revision);

        var adjusted=named with
        {
            Name="Piston B",
            Roots=[new(0,new(9,0,0),Vector3.Zero,Vector3.One,Ease.Smooth)]
        };
        using var updated=Compile("Updated",adjusted);
        updated.Play(updated.State.Revision,current);
        var resumed=updated.CaptureState(updated.State.Revision);
        Require(resumed[0].Payload.SequenceEqual(current[0].Payload) && updated.Find(1).Local.M41==9,
            "An edited root curve invalidated the marker cursor or retained its old position");
        updated.Advance(updated.State.Revision,3);
        var reached=updated.CaptureState(updated.State.Revision)[0].Open();
        Require(reached.ReadUInt64()==0 && reached.ReadInt32()==1,"The next marker did not run at the expected tick");
        updated.Stop(updated.State.Revision);

        var changed=adjusted with { Duration=23,LegacyStateVersion=0 };
        using var incompatible=Compile("Changed",changed);
        foreach (var snapshot in new[]{old,current})
        {
            try
            {
                incompatible.Play(incompatible.State.Revision,snapshot.ForRestore(RestoreOptions.Compatible));
                throw new Exception("A changed timeline schedule silently accepted an incompatible cursor");
            }
            catch (InvalidOperationException) when (!incompatible.State.Playing) { }
        }
        renamed.Play(renamed.State.Revision,current);
        Require(renamed.CaptureState(renamed.State.Revision)[0].Payload.SequenceEqual(current[0].Payload),
            "An unsuccessful migration changed the original checkpoint");
        renamed.Stop(renamed.State.Revision);
        Console.WriteLine("Timeline checkpoints passed legacy migration, renaming, root edits, loop markers and incompatible schedules.");
        var repeat=original with
        {
            Duration=4,Loop=false,
            Events=[new(0,"Fired"),new(0,"Flash"),new(2,"Impact")],
            Roots=[new(0,new(1,0,0),Vector3.Zero,Vector3.One,Ease.Linear),
                new(2,new(3,0,0),Vector3.Zero,Vector3.One,Ease.Hold)]
        };
        repeat.Validate(null);
        using var reusable=Compile("Reusable",repeat);
        Revision Now()=>reusable.State.Revision;
        reusable.CreateBatch(Now(),[
            new("Emitter",Scripts:[410],Fields:[ScriptField.Draft(410,1,1)]),
            new("Bolt",Scripts:[411]),
            new("Tip",ParentIndex:1,Local:Matrix4x4.CreateTranslation(7,0,0),Scripts:[repeat.Script])]);
        Require(reusable.InspectCheckpointCapacity(Now()).Records==1,"Reserved controllers counted as save owners");
        reusable.Play(Now());
        Require(reusable.Observe(Now(),4,repeat.Script)[1].Integer==0,"Dormant controller fired at startup");
        for (int tick=1;tick<=128;tick++)
        {
            reusable.Advance(Now(),1);
            int phase=tick%4;
            var values=reusable.Observe(Now(),4,repeat.Script);
            Require(values[0].Integer==Math.Max(0,phase-1) && values[1].Integer==(phase==0 ? 0 : phase==3 ? 3 : 2),
                "Pooled timeline did not reset its marker history at tick "+tick);
            if (phase!=0) Require(reusable.Find(4).Local.M41==7+phase,"Pooled rest pose drifted at tick "+tick);
            if (tick==2) Require(reusable.CaptureState(Now()).Count==1,"Transient state leaked into a checkpoint");
        }
        reusable.Stop(Now());
        foreach (ulong[] order in new ulong[][] { [repeat.Script,412], [412,repeat.Script] })
        {
            reusable.SetScripts(Now(),1,order);
            try { reusable.Play(Now()); throw new Exception("Competing root controllers started together"); }
            catch (InvalidOperationException) when (!reusable.State.Playing) { }
        }
        Console.WriteLine("Pooled timeline passed 32 activations, simultaneous events and both conflicting attachment orders.");
        var launch=Take.New("Launch",null) with
        {
            Duration=4,
            Roots=[new(0,Vector3.Zero,Vector3.Zero,Vector3.One,Ease.Linear),
                new(4,new(.2f,0,0),Vector3.Zero,Vector3.One,Ease.Hold)],
            Physics=new(BodyMotion.Dynamic,4),
            Events=[new(4,"Released")]
        };
        launch.Validate(null);
        foreach (var invalid in new[]{launch with {Loop=true},launch with {Physics=new(BodyMotion.Static)},
            launch with {Physics=new(BodyMotion.Dynamic,3)},launch with {Roots=[]},
            launch with {Roots=[launch.Roots[0] with {Scale=new(1,2,1)}]}})
        {
            try { invalid.Validate(null); throw new Exception("Invalid physics track was accepted"); }
            catch (InvalidDataException) { }
        }
        Require(TakeLibrary.Schedule(launch)!=TakeLibrary.Schedule(launch with
            {Roots=[launch.Roots[0],launch.Roots[1] with {Position=Vector3.UnitY}]}),
            "A different drive curve reused an incompatible motion save");
        using var rigid=Compile("Handoff",launch);
        Revision PoseStamp()=>rigid.State.Revision;
        BodyPose Sample()
        {
            Require(rigid.TryReadBody(PoseStamp(),1,out var result),"Missing driven body.");
            return result;
        }
        rigid.SetBody(PoseStamp(),1,BodyDefinition.Kinematic(Collider.Sphere(.25f)));
        try { rigid.Play(PoseStamp()); throw new Exception("A dynamic track drove a kinematic body"); }
        catch (InvalidOperationException) when (!rigid.State.Playing) { }
        rigid.SetBody(PoseStamp(),1,BodyDefinition.Dynamic(Collider.Sphere(.25f)) with {LinearDamping=0});
        var saves=new SaveSnapshot[13];
        rigid.Play(PoseStamp());
        for (int tick=0;tick<saves.Length;tick++)
        {
            if (tick!=0) rigid.Advance(PoseStamp(),1);
            var shot=Sample();
            Require(Math.Abs(shot.Position.X-.05f*tick)<.0001f &&
                (tick<=4 ? shot.Position.Y==0 : shot.Position.Y<0 && shot.LinearVelocity.Y<0),
                "Incorrect drive, release or retained launch velocity at "+tick+" "+shot.Position);
            saves[tick]=rigid.CaptureState(PoseStamp());
        }
        var final=Sample();
        rigid.Stop(PoseStamp());
        for (int split=0;split<12;++split)
        {
            rigid.Play(PoseStamp(),saves[split]);
            Require(rigid.CaptureState(PoseStamp()).ExportArchive().SequenceEqual(saves[split].ExportArchive()),
                "Startup changed a timeline checkpoint at "+split);
            rigid.Advance(PoseStamp(),(uint)(12-split));
            var body=Sample();
            Require(body.Position==final.Position && body.LinearVelocity==final.LinearVelocity &&
                rigid.Observe(PoseStamp(),1,launch.Script)[1].Integer==1,"Resumed launch diverged at "+split);
            rigid.Stop(PoseStamp());
        }
        var lift=launch with {Physics=new(BodyMotion.Kinematic),Loop=true,Events=[]};
        lift.Validate(null);
        using var raised=Compile("Kinematic",lift);
        raised.SetBody(raised.State.Revision,1,BodyDefinition.Kinematic(Collider.Sphere(.25f)));
        raised.Play(raised.State.Revision);
        for (int tick=1;tick<=17;tick++)
        {
            raised.Advance(raised.State.Revision,1);
            Require(raised.TryReadBody(raised.State.Revision,1,out var body) &&
                Math.Abs(body.Position.X-.05f*(tick%4))<.0001f && body.Position.Y==0,
                "Kinematic target drifted at "+tick);
        }
        raised.Stop(raised.State.Revision);
        Console.WriteLine("Timeline physics passed looping kinematic targets and all 12 launch and release boundaries.");
        return 0;
    }
}
