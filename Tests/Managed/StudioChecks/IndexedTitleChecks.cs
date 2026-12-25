using Cosmic.Tools;
using System.IO;
using System.Numerics;

namespace Cosmic.StudioChecks;

internal static partial class Checks
{
    private static async Task IndexedTitle(string root)
    {
        if (Path.Exists(root)) throw new IOException("Choose a fresh game export check location");
        Directory.CreateDirectory(root);
        using var limit=new CancellationTokenSource(TimeSpan.FromMinutes(6));
        var cancel=limit.Token;
        // Two independent colour pages. The two districts cannot coexist
        // within the test budget. Their only allowed route is via a menu.
        string model=Path.Combine(root,"Cards.gltf");
        using (var buffer=new BinaryWriter(File.Create(Path.Combine(root,"Cards.bin"))))
        {
            foreach (float n in new float[] { -1,-1,0, 1,-1,0, 0,1,0, 0,0,1, 0,0,1, 0,0,1, 0,0,1,0,.5f,1 })
                buffer.Write(n);
            foreach (ushort vertex in new ushort[] { 0,1,2 }) buffer.Write(vertex);
        }
        File.WriteAllText(model,"""
            {"asset":{"version":"2.0"},"scene":0,"scenes":[{"nodes":[0,1]}],
              "nodes":[{"mesh":0},{"mesh":1}],
              "buffers":[{"uri":"Cards.bin","byteLength":102}],
              "bufferViews":[{"buffer":0,"byteLength":36},{"buffer":0,"byteOffset":36,"byteLength":36},
                  {"buffer":0,"byteOffset":72,"byteLength":24},{"buffer":0,"byteOffset":96,"byteLength":6}],
              "accessors":[{"bufferView":0,"componentType":5126,"type":"VEC3","count":3,"min":[-1,-1,0],"max":[1,1,0]},
                  {"bufferView":1,"componentType":5126,"type":"VEC3","count":3},
                  {"bufferView":2,"componentType":5126,"type":"VEC2","count":3},
                  {"bufferView":3,"componentType":5123,"type":"SCALAR","count":3}],
              "materials":[{"name":"Sun","pbrMetallicRoughness":{"baseColorFactor":[1,0,0,1]}},
                  {"name":"Sea","pbrMetallicRoughness":{"baseColorFactor":[0,0,1,1]}}],
              "meshes":[{"name":"A","primitives":[{"attributes":{"POSITION":0,"NORMAL":1,"TEXCOORD_0":2},"indices":3,"material":0}]},
                  {"name":"B","primitives":[{"attributes":{"POSITION":0,"NORMAL":1,"TEXCOORD_0":2},"indices":3,"material":1}]}]}
            """);
        var game=(await GameWorkspace.FromModel(Path.Combine(root,"World"),"Cards",new(model,512,0),cancel)).Workspace;
        File.WriteAllText(Path.Combine(game.Root,"Move.cs"),"""
            using Cosmic;
            using System.IO;
            using System.Numerics;
            [assembly: SaveOnExit(0)]
            [Script(777)]
            public sealed class Guide : Behaviour,ILevelState
            {
                private int local;
                public uint StateVersion=>1;
                public void WriteState(StateWriter writer)=>writer.Write(local);
                public void ReadState(ref StateReader reader,uint version,ulong tick)
                {
                    if (version!=1) throw new InvalidOperationException("Bad version");
                    local=reader.ReadInt32();
                }
                public override void OnStart(ScriptContext item)
                {
                    if (item.Levels.Current!=0 || !item.Levels.Enabled) return;
                    if (item.GameTick==16 && (local!=8 || item.LevelDepartureTick!=8 || !item.IsRestoring) ||
                        item.GameTick==32 && (local!=16 || item.LevelDepartureTick!=24 || !item.IsRestoring))
                        throw new InvalidOperationException("Lost the hub's door state");
                }
                public override void FixedUpdate(ScriptContext item)
                {
                    ++local;
                    var levels=item.Levels;
                    if (!levels.Enabled) return;
                    if (levels.Current!=0 && (levels.TryPrepare(1) || levels.TryPrepare(2)))
                        throw new InvalidOperationException("Travel bypassed the hub");
                    uint? next=item.GameTick switch { 8=>1,16=>0,24=>2,32=>0,_=>(uint?)null };
                    if (next.HasValue && !levels.TryEnter(next.Value))
                        throw new InvalidOperationException("An authorized route was refused");
                }
            }
            [Script(778)]
            public sealed class Convoy : Behaviour,ILevelState,IPlayReady,IAfterPhysics
            {
                [Expose(1)] public ObjectReference Payload;
                private BodyHandle truck;
                private SpawnHandle drone;
                private BodyContinuation motion;
                private SpawnContinuation follower;
                private int fuel=100;
                private bool loaded;
                public uint StateVersion=>1;
                public void WriteState(StateWriter writer)
                {
                    writer.Write(fuel);
                    motion.Write(writer);
                    follower.Write(writer);
                }
                public void ReadState(ref StateReader reader,uint version,ulong tick)
                {
                    if (version!=1) throw new InvalidDataException("Unknown convoy state");
                    fuel=reader.ReadInt32();
                    motion=BodyContinuation.Read(ref reader);
                    follower=SpawnContinuation.Read(ref reader);
                    if (fuel<0 || follower.NextAgeTicks!=(ulong)(100-fuel) || follower.NextAgeTicks>tick)
                        throw new InvalidDataException("Invalid convoy state");
                    loaded=true;
                }
                public override void OnStart(ScriptContext item)
                {
                    if (loaded) item.RestoreBody(motion);
                }
                public void OnReady(ScriptContext item)
                {
                    if (!item.Physics.TryGetBody(item.ObjectId,out truck) ||
                        !(loaded ? item.Spawns.TryResume(Payload,follower,out drone) :
                            item.Spawns.TrySpawn(Payload,new(5,0,0),Quaternion.Identity,out drone,37)))
                        throw new InvalidOperationException("Failed to load the convoy");
                    Sample(item);
                }
                public override void FixedUpdate(ScriptContext item)=>--fuel;
                public void AfterPhysics(ScriptContext item)=>Sample(item);
                private void Sample(ScriptContext item)
                {
                    motion=item.Physics.CaptureBody(truck);
                    if (!item.Spawns.TryCapture(drone,out follower) || follower.Tag!=37 ||
                        follower.NextAgeTicks!=(ulong)(100-fuel) || motion.LinearVelocity.X!=2 ||
                        (follower.NextAgeTicks>0 && follower.LinearVelocity.Z!=3))
                        throw new InvalidOperationException("Lost motion, age or inventory");
                }
            }
            [Script(779,PoolSize=3)]
            public sealed class Follower : Behaviour,ISpawnListener
            {
                public void OnSpawn(ScriptContext item)
                {
                    if (item.Spawns.IsResuming) return;
                    if (!item.Physics.TryGetBody(item.ObjectId,out var body)) throw new InvalidOperationException();
                    item.Physics.SetLinearVelocity(body,Vector3.UnitZ*3);
                }
                public void OnDespawn(ScriptContext item) { }
            }
            [Script(780)]
            public sealed class Gate : Behaviour,ILevelState,INewSaveState
            {
                private ulong initialized;
                public uint StateVersion=>1;
                public void WriteState(StateWriter writer)=>writer.Write(initialized);
                public void ReadState(ref StateReader reader,uint version,ulong tick)=>initialized=reader.ReadUInt64();
                public void InitializeState(ulong tick)=>initialized=tick;
                public override void OnStart(ScriptContext item)
                {
                    if (item.IsRestoring || item.LevelDepartureTick!=null || initialized!=8)
                        throw new InvalidDataException("A fresh gate read old state or lost the departure tick");
                }
            }
            """);
        string assets=Path.GetDirectoryName(game.Scene)!;
        string levels=Directory.CreateDirectory(Path.Combine(assets,"Levels")).FullName;
        string compiler=Directory.CreateDirectory(Path.Combine(root,"Authoring")).FullName;
        var scripts=await ProjectCompiler.Run(game,Path.GetRelativePath(game.Root,compiler),cancel);
        Require(scripts.ExitCode==0,scripts.Output);
        var assembly=System.Reflection.Assembly.LoadFrom(Path.Combine(compiler,"Game.dll"));
        using (var edit=Project.OpenEditable(game.Id,game.Scene,game.Assets,game.Cache,assembly))
        {
            Revision Now()=>edit.State.Revision;
            for (int i=0;i<3;++i)
            {
                using var blank=edit.PrepareScene(Now(),"""{"cosmicScene":1,"lastId":"0","objects":[]}"""u8);
                edit.CommitScene(blank);
                edit.CreateBatch(Now(),[new("Camera",Camera:new(1.05f),Scripts:[777])]);
                if (i!=0) edit.CreateBatch(Now(),[new("District",Mesh:new((ulong)i,[(ulong)i]))]);
                else
                {
                    var body=BodyDefinition.Dynamic(Collider.Sphere(.25f)) with
                        { GravityFactor=0,LinearDamping=0,AngularDamping=0 };
                    edit.CreateBatch(Now(),[
                        new("Truck",Scripts:[778],Fields:[ScriptField.Draft(778,1,1)])
                            { Body=body with {LinearVelocity=Vector3.UnitX*2} },
                        new("Follower",Scripts:[779]){ Body=body with { Flags=BodyFlags.StartSuspended } }
                    ]);
                }
                using var stream=File.Create(i==0 ? game.Scene : Path.Combine(levels,i+".scene.json"));
                edit.WriteAuthored(Now(),stream);
            }
        }
        Directory.CreateDirectory(Path.Combine(game.Root,"ProjectSettings"));
        File.WriteAllText(Path.Combine(game.Root,GameWorkspace.WindowsFile),"""
            {"format":1,"default":"Routed","profiles":[{"name":"Routed","requireSaved":false,
             "requireAudio":false,"minimumLevels":0,"maximumMiB":0,
             "streaming":{"assetMiB":3,"uploadMiB":3,"gpuMiB":1024,"preloadMiB":0}}]}
            """);
        string[] controls=["--verify","--diagnostics","--validation","--size","320x180",
            "--raster","--pipeline-cache",Path.Combine(root,"Pipeline")];
        var solo=await GameWorkspace.ExportSaved(game.Manifest,Path.Combine(root,"Solo"),cancel);
        Require(solo.Verification.Contains("Verified indexed assets levels=1 largest=0 maxUpload=0 overlap=0"),
            "The single-level menu was charged for models");
        await RunCourse(solo.Directory,root,cancel,"Menu",true,[..controls,"--frames","1","--no-checkpoints"]);
        // Bake the same two districts together. Unlike a routed visit, both
        // triangles and both persistent controllers are now active together.
        string profile=Path.Combine(game.Root,GameWorkspace.WindowsFile);
        string policy=File.ReadAllText(profile);
        byte[] home=File.ReadAllBytes(game.Scene);
        try
        {
            File.WriteAllBytes(game.Scene,Project.ComposeLevel([
                new(File.ReadAllBytes(Path.Combine(levels,"1.scene.json"))),
                new(File.ReadAllBytes(Path.Combine(levels,"2.scene.json")),100,Matrix4x4.CreateTranslation(2,0,0))
            ]));
            File.WriteAllText(profile,policy.Replace("MiB\":3","MiB\":6",StringComparison.Ordinal));
            var combined=await GameWorkspace.ExportSaved(game.Manifest,Path.Combine(root,"Combined"),cancel);
            string saves=Directory.CreateDirectory(Path.Combine(root,"Joined")).FullName;
            foreach (string stage in new[]{"Together","TogetherAgain"})
                await RunCourse(combined.Directory,root,cancel,stage,true,[..controls,"--frames","1",
                    "--checkpoint-directory",saves,"--use-save-profile"]);
            var image=new GameSaveSlot(saves,game.Id,0).Read().Snapshot!;
            Require(image.Tick==8 && image.Count==2 && image.TryGet(new(777,1),out var a) &&
                image.TryGet(new(777,101),out var b) && a.Open().ReadInt32()==8 && b.Open().ReadInt32()==8,
                "The exported districts did not run and resume together");
        }
        finally
        {
            File.WriteAllBytes(game.Scene,home);
            File.WriteAllText(profile,policy);
        }
        string index=Path.Combine(assets,"Game.levels.json");
        File.WriteAllText(index,"""
            {"cosmicLevels":1,"levels":[{"id":1,"name":"West"},{"id":2,"name":"East"}]}
            """);
        bool rejected=false;
        try { await GameWorkspace.ExportSaved(game.Manifest,Path.Combine(root,"Unrestricted"),cancel); }
        catch (InvalidDataException error) when (error.Message.Contains("CPU assets")) { rejected=true; }
        Require(rejected,"Unrestricted travel must charge simultaneous residency of both districts");
        File.WriteAllText(index,"""
            {"cosmicLevels":2,"levels":[{"id":1,"name":"West"},{"id":2,"name":"East"}],
             "routes":[{"from":0,"to":[1,2]},{"from":1,"to":[0]},{"from":2,"to":[0]}]}
            """);
        var routed=await GameWorkspace.ExportSaved(game.Manifest,Path.Combine(root,"Districts"),cancel);
        Require(routed.Verification.Contains("Verified indexed assets levels=3"),"Route graph missing in the player");
        async Task<string> Play(string stage,string slot,string frames)
        {
            string saves=Directory.CreateDirectory(Path.Combine(root,slot)).FullName;
            return await RunCourse(routed.Directory,root,cancel,stage,true,[..controls,"--frames",frames,
                "--checkpoint-directory",saves,"--use-save-profile"]);
        }
        SaveSnapshot Read(string slot)=>new GameSaveSlot(Path.Combine(root,slot),game.Id,0).Read().Snapshot!;
        var log=await Play("Tour","Whole","10");
        var visits=log.Split('\n').Where(x=>x.StartsWith("Level assets ",StringComparison.Ordinal)).ToArray();
        Require(visits.Length==5 && visits.Select(line=>line.Contains(" selected=0 resident=0 "))
            .SequenceEqual([true,false,true,false,true]) && log.Contains("Validation errors: 0") &&
            log.Contains("Managed fixed callback bytes=0"),"The menu retained a departed level. "+log);
        await Play("Entry","Split","3");
        var entry=Read("Split");
        Require(entry.Tick==12 && entry.LevelId==1 && entry.Count==3 &&
            entry.TryGet(GameSaveKeys.LevelMemory,out var memory) && memory.Open().ReadInt32()==1,
            "The departing hub state was not retained");
        string transfer=Path.Combine(root,"Transfer.save");
        string[] backup=["--checkpoint-directory",Path.Combine(root,"Split"),"--checkpoint-slot","0",
            "--checkpoint-info","--checkpoint-export",transfer];
        await RunCourse(routed.Directory,root,cancel,"Backup",true,backup);
        await RunCourse(routed.Directory,root,cancel,"NoOverwrite",false,backup);
        Require(SaveSnapshot.ReadArchive(game.Id,transfer).ExportArchive().SequenceEqual(entry.ExportArchive()),
            "The exported checkpoint was damaged or replaced");
        string profiles=Directory.CreateDirectory(Path.Combine(root,"Profiles")).FullName;
        string[] import=[..controls,"--frames","7","--checkpoint-directory",profiles,
            "--checkpoint-profile","second","--checkpoint-slot","5","--checkpoint-import",transfer,
            "--write-checkpoint","empty"];
        await RunCourse(routed.Directory,root,cancel,"Transfer",true,import);
        var target=GameSaveSlot.OpenProfile(profiles,"second",game.Id,5);
        var imported=target.Read();
        await RunCourse(routed.Directory,root,cancel,"Stale",false,import);
        Require(target.Read().Revision==imported.Revision && new GameSaveSlot(profiles,game.Id,5).Read()==default &&
            Read("Split").Tick==12,"Stale write or progress leaked across profiles");
        await Play("Resume","Split","7");
        var whole=Read("Whole");
        var split=Read("Split");
        Require(imported.Snapshot!.ExportArchive().SequenceEqual(whole.ExportArchive()),
            "The imported profile differs from uninterrupted play");
        Require(whole.Tick==40 && split.Tick==40 && split.LevelId==0 && whole.Count==4 && split.Count==whole.Count &&
            split.TryGet(new(778,2),out var convoy) && convoy.Open().ReadInt32()==76 &&
            split.TryGet(new(777,1),out var active) && active.Open().ReadInt32()==24,
            "The saved district or local hub state changed after resume");
        for (int i=0;i<whole.Count;i++)
            Require(whole[i].Key==split[i].Key && whole[i].Payload.SequenceEqual(split[i].Payload),
                "The resumed level state differs from uninterrupted play");
        // Add a new participant to the inactive hub. A strict restore must
        // leave us in West on failed arrival. Compatible restore may safely
        // initialize the new participant without resetting existing ones.
        using (var updated=Project.OpenEditable(game.Id,game.Scene,game.Assets,game.Cache,assembly))
        {
            Revision Now()=>updated.State.Revision;
            updated.CreateBatch(Now(),[new("Gate",Scripts:[780])]);
            updated.Play(Now(),entry);
            updated.Advance(Now(),4);
            Require(updated.State.LevelId==1 && updated.LastLevelVisit?.Result==LevelResult.StartupFailed,
                "A strict return silently dropped a missing retained component");
            updated.Stop(Now());
            updated.Play(Now(),entry.ForRestore(RestoreOptions.Compatible));
            updated.Advance(Now(),4);
            Require(updated.State.LevelId==0 && updated.LastLevelVisit?.Result==LevelResult.Entered &&
                updated.CaptureState(Now()).TryGet(new(780,4),out var gate) && gate.Open().ReadUInt64()==8,
                "A new retained participant did not receive its departure tick. "+updated.LastLevelVisit);
            updated.Stop(Now());
        }
        Console.WriteLine("Verified an indexed single empty menu and four routed transitions under a 3 MiB CPU budget.");
    }
}
