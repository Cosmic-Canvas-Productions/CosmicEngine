using Cosmic;
using Cosmic.TestAssets;
using System.Buffers.Binary;
using System.Diagnostics;
using System.Numerics;
using static Checks.Program;

namespace Checks;

[Script(8084)]
public sealed class Sail : AnimatedBehaviour
{
    public override void OnStart(ScriptContext item)
    {
        var clock=item.Animation;
        var character=clock.Character ?? throw new InvalidOperationException("The rig did not reach gameplay");
        Check(character.Clips[0].Name=="Drift Ω" && character.Clips[2].Index==2,"Clip order in script");
        var before=clock.Current;
        try { clock.Play(3); throw new Exception("Played an unknown clip"); }
        catch (ArgumentOutOfRangeException) { }
        try { clock.TryCrossFade(4,5); throw new Exception("Faded to an unknown clip"); }
        catch (ArgumentOutOfRangeException) { }
        Check(clock.Current==before,"Invalid clips changed the previous sample");
        if (!item.IsRestoring) clock.Play(0);
    }

    public override void FixedUpdate(ScriptContext item)
    {
        var clock=item.Animation;
        if (item.GameTick==1) Check(clock.TryCrossFade(1,24),"Bound fade");
        if (item.GameTick==4) clock.Pause();
        if (item.GameTick==8) clock.Resume();
        if (item.GameTick==30) Check(clock.TryCrossFade(2,12,false),"Bound non-looping fade");
    }
}

internal static partial class AnimationChecks
{
    private static async Task MixedCharacter(string root,ProcessStartInfo launch)
    {
        string input=CharacterFixture.Write(Path.Combine(root,"Stage model"),scenery:true);
        string project=Path.Combine(root,"Sail and frame");
        var args=launch.ArgumentList;
        args[args.IndexOf("--create-project")+1]=project;
        args[args.IndexOf("--character")+1]=input;
        args[args.IndexOf("--pose-slots")+1]="1";
        args.Add("--scenery");
        using (var child=Process.Start(launch)!)
        {
            string log=await child.StandardOutput.ReadToEndAsync();
            await child.WaitForExitAsync();
            Check(child.ExitCode==0,"Mixed project creation failed. "+log);
            Check(System.Text.Json.JsonSerializer.Deserialize<System.Text.Json.JsonElement>(log)
                .GetProperty("sceneryObjects").GetUInt32()==3,"Missing scenery count");
        }
        string model=Path.Combine(project,"Assets","Game.cpack"), motion=Path.Combine(project,"Assets","Game.crig");
        string scene=Path.Combine(project,"Assets","Game.scene.json");
        Check(!File.Exists(Path.Combine(project,"Assets","Scenery.scene.json")),"Unconsumed scenery document");
        Project Load(string file)=>Project.OpenCharacter(Game,file,model,motion,typeof(Sail).Assembly,true,poseSlots:1);
        using var main=Load(scene);
        var rig=main.Character!;
        Check(main.State.Count==5 && main.Find(4).Mesh!.Asset==rig.Mesh && main.Find(4).Name=="Performer" &&
              main.Find(5).Camera!=null && main.Find(5).World.M41==16,"Actor position or camera changed");
        SceneObject Find(string name)=>Enumerable.Range(0,3).Select(i=>main.At((uint)i)).Single(o=>o.Name==name);
        var left=Find("Port");
        var right=Find("Starboard");
        var group=Find("Rigging");
        Check(left.Parent==group.Id && right.Parent==group.Id && left.Mesh!.Asset==right.Mesh!.Asset &&
              left.Mesh.Asset!=rig.Mesh && left.World.M43==-.5f,"Wrong repeated mesh binding");
        var frame=main.Bounds(main.State.Revision,group.Id,true);
        var player=main.Bounds(main.State.Revision,4);
        Check(Vector3.Distance(frame.Minimum,new(14.58f,.5f,-.5f))<.0001f &&
              Vector3.Distance(frame.Maximum,new(17.42f,1.5f,-.35f))<.0001f &&
              Vector3.Distance(player.Minimum,new(15.36f,0,0))<.0001f && main.Bounds(main.State.Revision,group.Id,true)==frame,
              "The rig bounds replaced the rigid scene or vice versa");
        main.SetScripts(main.State.Revision,4,[8084]);
        main.SetScripts(main.State.Revision,left.Id,[8082]);
        string other=Path.Combine(root,"NotACharacter.json");
        main.SaveNew(main.State.Revision,other);
        Reject(()=>main.Play(main.State.Revision),"character mesh");
        main.Undo(main.State.Revision);
        string saved=Path.Combine(root,"CharacterWithProps.json");
        main.SaveNew(main.State.Revision,saved);
        main.Play(main.State.Revision);
        main.Advance(main.State.Revision,17);
        var snapshot=main.CaptureState(main.State.Revision);
        var start=main.State.Revision;
        Reject(()=>main.PrepareLevel(start,File.ReadAllBytes(other)).Dispose(),"character mesh");
        Check(main.State.Revision==start && main.AnimationCount==1 && main.TryReadAnimation(start,4,out var actor) &&
              actor.Animation.Weight==.5f && main.Find(left.Id).World==left.World,"Scenery moved during a fade");
        main.Advance(start,100);
        using var copy=Load(saved);
        copy.Play(copy.State.Revision,snapshot);
        copy.Advance(copy.State.Revision,100);
        Check(main.WorldDigest(main.State.Revision)==copy.WorldDigest(copy.State.Revision) &&
              copy.Find(right.Id).World==right.World && copy.Find(4).Mesh!.Asset==rig.Mesh &&
              main.ScriptAllocatedBytes==0 && copy.ScriptAllocatedBytes==0,"Mixed scene diverged or allocated");
        Match(main.CaptureState(main.State.Revision),copy.CaptureState(copy.State.Revision));
        Console.WriteLine("Mixed scenery passed independent bounds, wrong owner rejection and a 100-step save continuation");
    }

    internal static async Task Character(string output,string tool)
    {
        string root=Directory.CreateDirectory(Path.Combine(output,"Character-"+Guid.NewGuid().ToString("N"))).FullName;
        string input=CharacterFixture.Write(Path.Combine(root,"Model"));
        string project=Path.Combine(root,"New Ω");
        var launch=new ProcessStartInfo("dotnet")
        {
            UseShellExecute=false,CreateNoWindow=true,RedirectStandardOutput=true,
            ArgumentList={tool,"--create-project",project,"--name","Sail","--character",input,"--size","32","--pose-slots","4"}
        };
        using (var child=Process.Start(launch)!)
        {
            string log=await child.StandardOutput.ReadToEndAsync();
            await child.WaitForExitAsync();
            Check(child.ExitCode==0,"Character project creation failed. "+log);
            File.WriteAllText(Path.Combine(root,"Import.json"),log);
        }
        await MixedCharacter(root,launch);
        string model=Path.Combine(project,"Assets","Game.cpack"), motion=Path.Combine(project,"Assets","Game.crig");
        string scene=Path.Combine(project,"Assets","Game.scene.json"), edited=Path.Combine(root,"Edited.json");
        Project Load(string file,uint workers=1,ulong limit=1ul<<20,string? other=null,uint slots=3)=>
            Project.OpenCharacter(Game,file,model,other ?? motion,typeof(Sail).Assembly,true,workers,limit,slots);
        using var main=Load(scene);
        var rig=main.Character ?? throw new InvalidOperationException("Missing character metadata");
        Check(rig.ReservedSlots==3 && rig.Joints==2 && rig.Nodes==3 && rig.Mesh!=0 && rig.MotionBytes>0 && rig.SolverBytes>0 &&
              rig.Clips.Count==3 && rig.Clips[0]==new AnimationClip(0,"Drift Ω",1,1) &&
              rig.Clips[1].Name=="Turn" && rig.Clips[2].Name=="Reach","Clip metadata");
        Check(main.Find(1).Mesh!.Asset==rig.Mesh && main.Find(2).Camera!=null &&
              main.Find(2).World.M41==16 && main.Find(2).World.M42==1,"Camera aimed at raw geometry");
        var rest=main.CharacterBounds();
        Check(Vector3.Distance(rest.Minimum,new(15.36f,0,0))<1e-5f &&
              Vector3.Distance(rest.Maximum,new(16.64f,2,.3f))<1e-5f &&
              main.CharacterBounds(0,.5).Center.X==16.25f &&
              MathF.Abs(main.CharacterBounds(1,.5).Minimum.X-(16-MathF.Sqrt(.75f)))<1e-5f &&
              main.CharacterBounds(2,.5).Maximum.Y==2.375f,"Incorrect rig-space bounds");
        Reject(()=>main.CharacterBounds(-2));
        Reject(()=>main.CharacterBounds(-1,.5));
        Reject(()=>main.CharacterBounds(0,-1));
        Reject(()=>main.CharacterBounds(1,double.NaN));
        Reject(()=>main.CharacterBounds(3));
        var edit=main.State.Revision;
        var world=main.Bounds(edit,1);
        Check(Vector3.Distance(world.Minimum,rest.Minimum)<1e-5f && Vector3.Distance(world.Maximum,rest.Maximum)<1e-5f &&
              main.Bounds(edit,1)==world,"Selection bounds disagree with skinned rest pose");
        Reject(()=>main.ReloadAssets(edit));
        Reject(()=>Load(scene,limit:rig.MotionBytes-1).Dispose());
        using (var exact=Load(scene,limit:rig.MotionBytes)) Check(exact.CharacterBounds()==rest,"Motion limit boundary");
        byte[] bytes=File.ReadAllBytes(motion);
        bytes[bytes.Length/2]^=1;
        string bad=Path.Combine(root,"Bad.crig");
        File.WriteAllBytes(bad,bytes);
        Reject(()=>Load(scene,other:bad).Dispose());
        main.SetScripts(edit,1,[8084]);
        main.CreateBatch(main.State.Revision,[
            new NewObject("Peer",Scripts:[8082],ImportedMesh:rig.Mesh),
            new NewObject("Rest",ImportedMesh:rig.Mesh)]);
        main.SaveNew(main.State.Revision,edited);
        using var copy=Load(edited,4);
        main.Play(main.State.Revision);
        var expected=new AnimatedObject[2];
        var actual=new AnimatedObject[2];
        const int steps=48;
        var saves=new SaveSnapshot[steps+1];
        var states=new AnimatedObject[steps+1][];
        var hashes=new ulong[steps+1];
        for (int tick=0;tick<=steps;++tick)
        {
            if (tick!=0) main.Advance(main.State.Revision,1);
            var stamp=main.State.Revision;
            Check(main.ReadAnimations(stamp,expected)==2 && expected[0].ObjectId==1 && expected[1].ObjectId==3 &&
                  expected[1].Animation.To.Tick==(ulong)tick+21 && !main.TryReadAnimation(stamp,4,out _),
                  "Independent clocks or rest binding changed");
            if (tick==17) Check(expected[0].Animation.Weight==.5f,"Paused fade tick drift");
            saves[tick]=main.CaptureState(stamp);
            states[tick]=expected.ToArray();
            hashes[tick]=main.WorldDigest(stamp);
        }
        Check(main.ScriptAllocatedBytes==0,"Bound script allocated in fixed update");
        main.Stop(main.State.Revision);
        for (int begin=0;begin<=steps;++begin)
        {
            copy.Play(copy.State.Revision,saves[begin]);
            for (int i=begin;i<=steps;++i)
            {
                if (i!=begin) copy.Advance(copy.State.Revision,1);
                var stamp=copy.State.Revision;
                Check(copy.ReadAnimations(stamp,actual)==2 && actual.AsSpan().SequenceEqual(states[i]) &&
                      copy.WorldDigest(stamp)==hashes[i],"Live and restored character state disagree");
                Match(saves[i],copy.CaptureState(stamp));
            }
            Check(copy.ScriptAllocatedBytes==0,"Restored bound script allocated in fixed update");
            copy.Stop(copy.State.Revision);
        }
        // Both slot values are legal without a rig but exceed this asset's clip count.
        var good=saves[5];
        foreach (int offset in new[]{9,20})
        {
            var next=new SaveBuilder(Game,good.Tick,2);
            int index=good[0].Key.Owner==1 ? 0 : 1;
            Check(good[index].Key.Owner==1 && good[1-index].Key.Owner==3,"Unexpected saved actors");
            byte[] data=good[index].Payload.ToArray();
            BinaryPrimitives.WriteUInt16LittleEndian(data.AsSpan(offset),4);
            for (int position=0;position<2;++position)
            {
                var record=good[position];
                var payload=position==index ? data : record.Payload.ToArray();
                next.Add(record.Key,record.Version,w=>w.WriteBytes(payload));
            }
            var invalid=next.Finish();
            Reject(()=>copy.Play(copy.State.Revision,invalid),"unknown clip");
            Check(!copy.State.Playing && copy.AnimationCount==0,"Failed restoration retained a character");
        }
        copy.Play(copy.State.Revision,saves[0]);
        copy.Advance(copy.State.Revision,48);
        Check(copy.WorldDigest(copy.State.Revision)==hashes[^1],"Recovery after a stale saved clip failed");
        copy.Stop(copy.State.Revision);
        var second=File.ReadAllBytes(edited);
        main.Play(main.State.Revision);
        var beforeReject=main.State.Revision;
        ulong shared=main.Library.PayloadBytes+rig.MotionBytes;
        Reject(()=>main.PrepareLevel(beforeReject,second,new() { SharedAssetBytes=shared-1 }).Dispose(),"shared assets");
        using (var exact=main.PrepareLevel(beforeReject,second,new() { SharedAssetBytes=shared }))
            Check(exact.Usage.SharedAssetBytes==shared,"Level preparation lost the motion charge");
        void InvalidDestination(string name,string problem)
        {
            string file=Path.Combine(root,name+".json");
            copy.SaveNew(copy.State.Revision,file);
            Reject(()=>copy.Play(copy.State.Revision),problem);
            Check(!copy.State.Playing && copy.AnimationCount==0,"A rejected start touched the edit scene");
            var data=File.ReadAllBytes(file);
            Reject(()=>main.PrepareLevel(beforeReject,data).Dispose(),problem);
            Check(main.State.Revision==beforeReject && main.WorldDigest(beforeReject)==hashes[0],
                  "Rejecting an invalid character destination changed the active game");
            copy.Undo(copy.State.Revision);
        }
        copy.SetScripts(copy.State.Revision,2,[8082]);
        InvalidDestination("Camera","character mesh");
        copy.SetScripts(copy.State.Revision,1,[8082,8084]);
        InvalidDestination("TwoControllers","single animation controller");
        copy.CreateBatch(copy.State.Revision,[new NewObject("Extra",Scripts:[8082],ImportedMesh:rig.Mesh)]);
        InvalidDestination("Full","reserved character slots");
        Reject(()=>Load(edited,slots:4097).Dispose());
        using (var auto=Load(Path.Combine(root,"Full.json"),slots:0))
        {
            auto.Play(auto.State.Revision);
            Check(auto.AnimationCount==3,"Automatic capacity rejected a legal fourth placement");
            auto.Stop(auto.State.Revision);
        }
        main.Advance(beforeReject,17);
        Check(main.WorldDigest(main.State.Revision)==hashes[17],"The previous game did not survive a bad level");
        for (int visit=0;visit<8;++visit)
        {
            using var next=main.PrepareLevel(main.State.Revision,second);
            main.Advance(main.State.Revision,1);
            main.ActivateLevel(main.State.Revision,next);
            main.Advance(main.State.Revision,17);
            var stamp=main.State.Revision;
            Check(main.ReadAnimations(stamp,actual)==2 && actual.AsSpan().SequenceEqual(states[17]) &&
                  main.WorldDigest(stamp)==hashes[17] && main.ScriptAllocatedBytes==0,
                  "A prepared level lost its rig, clocks or controller types");
        }
        main.Stop(main.State.Revision);
        Console.WriteLine("Character import, rig bounds, three independent placements, 49 restores, 1225 resumed states, "+
                          "two invalid clip saves, three failed destinations and eight switches passed with zero callback bytes");
    }
}
