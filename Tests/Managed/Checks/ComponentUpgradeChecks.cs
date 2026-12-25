using Cosmic;
using System.Diagnostics;
using System.Numerics;
using System.Security.Cryptography;
using System.Text.Json;
using static Checks.Program;

namespace Checks;

// This game requires v3. A detached upgrade is necessary before it will
// accept older saves. The target is a persistent ID, never a play handle.
[Script(2986)]
public sealed class SavedRoute : Behaviour,ISaveState
{
    [Expose(1)] public ObjectReference Target;
    private ulong travelled;
    public uint StateVersion=>3;
    public void ReadState(ref StateReader input,uint version,ulong savedTick)
    {
        if (version!=3 || input.ReadUInt64()!=Target.Id)
            throw new InvalidDataException("Unknown route or destination");
        travelled=input.ReadUInt64();
        if (travelled!=savedTick) throw new InvalidDataException("Invalid route distance");
    }
    public void WriteState(StateWriter writer)
    {
        writer.Write(Target.Id);
        writer.Write(travelled);
    }
    public override void OnStart(ScriptContext item)
    {
        item.Local.M41=travelled;
        item.Local.M42=item.WorldOf(Target).M42;
    }
    public override void FixedUpdate(ScriptContext item) => item.Local.M41=++travelled;
}

internal static class ComponentUpgradeChecks
{
    private static readonly Guid Game=Guid.Parse("6df38c47-cdae-4bb0-8088-11c8689351fb");
    private const ulong Script=2986, Owner=(1UL<<53)+2, Target=Owner+1;
    private static readonly ComponentUpgrade Rule=new(Script,1,3,ConvertRoute);

    private static void ConvertRoute(SaveKey key,uint version,ulong tick,ref StateReader input,StateWriter writer)
    {
        Check(key.Type==Script && key.Owner!=0 && tick==61 && version is 1 or 2,"Invalid conversion inputs");
        writer.Write(input.ReadUInt64());
        writer.Write((ulong)input.ReadUInt32());
    }

    private static void Reject<T>(Action action) where T:Exception
    {
        try { action(); }
        catch (T) { return; }
        throw new Exception($"Expected {typeof(T).Name}");
    }

    private static SaveSnapshot Source(int count=1,uint final=1,bool trailing=false,bool partial=false)
    {
        var builder=new SaveBuilder(Game,61,count);
        void Legacy(StateWriter w)
        {
            w.Write(Target);
            if (!partial) w.Write(61u);
            if (trailing) w.Write((byte)1);
        }
        WriteSaveRecord emit=Legacy;
        for (int i=0;i<count;++i)
            builder.Add(new(Script,Owner+(uint)i),i+1==count ? final : 1,emit);
        return builder.Finish();
    }

    private static void Failure()
    {
        var source=Source();
        var original=source[0].Payload.ToArray();
        Reject<ArgumentException>(()=>source.UpgradeComponents(Guid.NewGuid(),[Rule]));
        Reject<ArgumentException>(()=>source.UpgradeComponents(Game,[Rule,Rule]));
        Reject<ArgumentException>(()=>source.UpgradeComponents(Game,[Rule with { Script=0 }]));
        Reject<ArgumentException>(()=>source.UpgradeComponents(Game,[Rule with { CurrentVersion=1 }]));
        Reject<ArgumentException>(()=>source.UpgradeComponents(Game,[Rule with { MinimumVersion=0 }]));
        Reject<ArgumentException>(()=>source.UpgradeComponents(Game,[Rule with { Convert=null! }]));
        Reject<InvalidDataException>(()=>source.UpgradeComponents(Game,[Rule with { MinimumVersion=2 }]));
        Reject<InvalidDataException>(()=>source.UpgradeComponents(Game,[Rule],new(0,1024)));
        Reject<InvalidDataException>(()=>source.UpgradeComponents(Game,[Rule],new(1,source.StoredBytes)));
        Reject<InvalidDataException>(()=>Source(trailing:true).UpgradeComponents(Game,[Rule]));
        Reject<InvalidDataException>(()=>Source(partial:true).UpgradeComponents(Game,[Rule]));
        Reject<OperationCanceledException>(()=>source.UpgradeComponents(Game,[Rule],cancellation:new(true)));
        using var cancel=new CancellationTokenSource();
        int calls=0;
        void Convert(SaveKey key,uint version,ulong tick,ref StateReader input,StateWriter writer)
        {
            ++calls;
            ConvertRoute(key,version,tick,ref input,writer);
            cancel.Cancel();
        }
        var counted=Rule with { Convert=Convert };
        Reject<InvalidDataException>(()=>Source(4096,4).UpgradeComponents(Game,[counted]));
        Check(calls==0,"A future final record ran earlier converters");
        Reject<OperationCanceledException>(()=>source.UpgradeComponents(Game,[counted],cancellation:cancel.Token));
        Check(calls==1,"Lost cancellation on the final record");
        void Crash(SaveKey key,uint version,ulong tick,ref StateReader input,StateWriter writer)
        {
            writer.Write(ulong.MaxValue);
            throw new IOException("Game converter failed");
        }
        Reject<IOException>(()=>source.UpgradeComponents(Game,[Rule with { Convert=Crash }]));
        Check(source[0].Version==1 && source[0].Payload.SequenceEqual(original),"A rejection mutated its input");
    }

    private static void Scale()
    {
        const int count=65536;
        var builder=new SaveBuilder(Game,61,count);
        // Include reserved owner-zero records and a completely opaque script.
        builder.Add(new(1,0),1,w=> {
            w.Write(0x314C564Cu); w.Write(12u); w.Write(uint.MaxValue); w.Write(uint.MaxValue); w.Write(0u);
        });
        builder.Add(new(Script,0),99,w=>w.Write(ulong.MaxValue));
        WriteSaveRecord emit=w=> { w.Write(Target); w.Write(61u); };
        for (int i=0;i<count-4;++i)
            builder.Add(new(Script,Owner+(uint)i),(uint)(1+(i&1)),emit);
        builder.Add(new(Script,ulong.MaxValue),3,w=> { w.Write(Target); w.Write(61UL); });
        builder.Add(new(ulong.MaxValue,ulong.MaxValue),uint.MaxValue,w=>w.WriteBytes("opaque"u8));
        var legacy=builder.Finish();
        long bytes=GC.GetAllocatedBytesForCurrentThread();
        long start=Stopwatch.GetTimestamp();
        var change=legacy.UpgradeComponents(Game,[Rule]);
        var elapsed=Stopwatch.GetElapsedTime(start);
        bytes=GC.GetAllocatedBytesForCurrentThread()-bytes;
        var current=change.Snapshot;
        Check(change.ChangedRecords==count-4 && current.Count==count && current.GameId==Game &&
              current.LevelId==12 && current.Tick==61,"Wrong migrated directory");
        Check(bytes<2L*current.StoredBytes,"Small per-record upgrade allocated a second full payload buffer");
        for (int i=0;i<count;++i)
        {
            var a=legacy[i];
            var b=current[i];
            Check(a.Key==b.Key,"Lost persistent identity");
            if (i<2 || i>=count-2)
            {
                Check(b.Version==a.Version && b.Payload.SequenceEqual(a.Payload),"Unrelated record changed");
                continue;
            }
            var input=b.Open();
            Check(a.Payload.Length==12 && b.Version==3 && input.ReadUInt64()==Target &&
                  input.ReadUInt64()==61,"Upgrade lost component data");
            input.RequireEnd();
        }
        var same=current.UpgradeComponents(Game,[Rule]);
        Check(same.ChangedRecords==0 && ReferenceEquals(current,same.Snapshot),"Repeated upgrade changed a save");
        Console.WriteLine($"Verified {count} records, {change.ChangedRecords} upgraded in {elapsed.TotalMilliseconds:F3} ms, {bytes} managed bytes, {legacy.StoredBytes} to {current.StoredBytes} stored bytes");
    }

    private static void Reopen(string root)
    {
        var empty=Path.Combine(root,"Empty.scene.json");
        var scene=Path.Combine(root,"Route Ω.scene.json");
        File.WriteAllText(empty,"{\"cosmicScene\":1,\"lastId\":\"9007199254740993\",\"objects\":[]}");
        using (var project=new Project(Game,empty,typeof(SavedRoute).Assembly,true))
        {
            ulong first=project.CreateBatch(project.State.Revision,[
                new("Driver",Scripts:[Script],Fields:[ScriptField.Draft(Script,1,1)]),
                new("Destination",Local:Matrix4x4.CreateTranslation(0,30,0))]);
            Check(first==Owner,"Unexpected authored ID");
            project.SaveNew(project.State.Revision,scene);
        }
        var authored=File.ReadAllBytes(scene);
        var slot=new GameSaveSlot(root,Game,31);
        var receipt=slot.Commit(default,Source());
        var previous=slot.Read();
        Check(previous.Revision==receipt.Revision,"Initial revision changed");
        string path=Path.Combine(root,Game.ToString("N"),"slot-31","save-0000000000000001.csave");
        var hash=SHA256.HashData(File.ReadAllBytes(path));
        var upgraded=previous.Snapshot!.UpgradeComponents(Game,[Rule]);
        Check(upgraded.ChangedRecords==1 && slot.Read().Revision==previous.Revision,
              "Detached migration published early");
        ulong result;
        using (var game=new Project(Game,scene,typeof(SavedRoute).Assembly,true))
        {
            Revision Now()=>game.State.Revision;
            ulong before=game.WorldDigest(Now());
            Reject<InvalidOperationException>(()=>game.Play(Now(),previous.Snapshot));
            Check(!game.State.Playing && game.WorldDigest(Now())==before,"Rejected old save changed document");
            game.Play(Now(),upgraded.Snapshot);
            Check(game.State.GameTick==61 && game.Find(Owner).Local.M42==30,"Stale reference after opening v2 scene");
            game.Advance(Now(),120);
            var saved=game.CaptureState(Now());
            Check(saved.Tick==181 && saved[0].Key==new SaveKey(Script,Owner) &&
                  saved[0].Version==3 && game.Find(Owner).Local.M41==181 && game.ScriptAllocatedBytes==0,
                  "Changed clock, state or owner");
            result=game.WorldDigest(Now());
            game.Stop(Now());
            Check(game.WorldDigest(Now())==before,"Play changed the edit world");
        }
        var committed=slot.Commit(previous.Revision,upgraded.Snapshot);
        Reject<SaveException>(()=>slot.Commit(previous.Revision,upgraded.Snapshot));
        var selected=slot.Read();
        Check(selected.Revision==committed.Revision && selected.Snapshot![0].Version==3 &&
              SHA256.HashData(File.ReadAllBytes(path)).SequenceEqual(hash),"Lost original generation");
        using (var game=new Project(Game,scene,typeof(SavedRoute).Assembly,true))
        {
            game.Play(game.State.Revision,selected.Snapshot!);
            game.Advance(game.State.Revision,120);
            Check(game.WorldDigest(game.State.Revision)==result,"Reopened project diverged");
            game.Stop(game.State.Revision);
        }
        Check(authored.SequenceEqual(File.ReadAllBytes(scene)),"Upgrade modified authored bytes");
    }

    private static void SceneReaders(string root)
    {
        string catalog=Path.Combine(root,"Test.assets.json");
        File.WriteAllText(catalog,"""
            {"cosmicAssets":2,
             "meshes":[{"id":"17","name":"Model","source":"sample/model","slots":1,"bounds":[-1,-1,-1,1,1,1]}],
             "materials":[{"id":"18","name":"Surface","source":"sample/surface"}]}
            """);
        using var game=new Project(Path.Combine(root,"Empty.scene.json"),typeof(SavedRoute).Assembly,
                                   catalogFile:catalog);
        Revision Now()=>game.State.Revision;
        game.CreateBatch(Now(),[new("Retain",Scripts:[2983])]);
        var state=game.State;
        var initial=game.WorldDigest(Now());
        static byte[] Scene(int version=1,string script="2983",string asset="17",string material="18",
                            string parent="0") => JsonSerializer.SerializeToUtf8Bytes(new {
            cosmicScene=version,lastId="9007199254740994",objects=new[]{new {
                id="9007199254740994",parent,name="Candidate",
                local=new[]{1,0,0,0, 0,1,0,0, 0,0,1,0, 0,0,0,1},
                mesh=new { asset,materials=new[]{material} },scripts=new[]{script}
            }}
        });
        using var profile=typeof(ComponentUpgradeChecks).Assembly.GetManifestResourceStream("Cosmic.Tests.EngineVersion.json")
            ?? throw new InvalidDataException("Missing the engine compatibility profile.");
        using var descriptor=JsonDocument.Parse(profile);
        var versions=descriptor.RootElement.GetProperty("sceneFormats").EnumerateArray().Select(v=>v.GetInt32()).ToArray();
        Check(versions.Length>0 && versions.All(v=>v>0) && versions.Distinct().Count()==versions.Length,
            "Expected unique, positive scene format versions");
        foreach (var bytes in new[]{Scene(checked(versions.Max()+1)),Scene(0),Scene(script:"18446744073709551615"),
                                    Scene(asset:"77"),Scene(material:"88"),Scene(parent:"1"),Scene()[..^1]})
        {
            Reject<InvalidOperationException>(()=>game.PrepareScene(Now(),bytes));
            Check(game.State==state && game.WorldDigest(Now())==initial,"Invalid scene damaged current state");
        }
        using var stale=game.PrepareScene(Now(),Scene());
        foreach (int version in versions)
        {
            using var next=game.PrepareScene(Now(),Scene(version));
            game.CommitScene(next);
            Check(game.Find(Owner).Mesh is { Asset:17, Materials:[18] } &&
                  game.Find(Owner).Scripts is [2983],"A supported scene reader changed identities");
            Reject<InvalidOperationException>(()=>game.CommitScene(stale));
            using var copy=new MemoryStream();
            game.WriteAuthored(Now(),copy);
            using var roundTrip=game.PrepareScene(Now(),copy.ToArray());
            Check(roundTrip.ObjectCount==1,"Published scene failed to reload");
        }
        Console.WriteLine($"Read scene formats {string.Join(", ",versions)}. Future formats, missing scripts, assets, parents, stale and damaged input preserved the owner");
    }

    internal static void Run(string directory)
    {
        string root=Directory.CreateDirectory(Path.Combine(directory,"Upgrade Ω "+Guid.NewGuid().ToString("N"))).FullName;
        Failure();
        Scale();
        Reopen(root);
        SceneReaders(root);
        Console.WriteLine("Detached migration, limits, cancellation, cross-session references, stale writes and replay passed");
    }
}
