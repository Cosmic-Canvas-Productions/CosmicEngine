using Cosmic;
using System.Security.Cryptography;
using static Checks.Program;

namespace Checks;

[Script(3975325)]
public sealed class LongAmbience : Behaviour
{
    public override void OnStart(ScriptContext item)
    {
        if (item.GameTick!=0) return;
        Check(item.Sound.Catalog!.TryFind(ulong.MaxValue,out var clip),"Long ambience missing");
        item.Sound.Persistent(87).Play(clip.Id,true,firstFrame:clip.Frames-375);
    }
    public override void FixedUpdate(ScriptContext item)
    {
        if (item.GameTick==1) Check(item.Levels.TryEnter(1),"Ambience travel failed");
        if (item.GameTick==2)
            Check(item.Sound.Persistent(87).TryPosition(out var cursor) && cursor.Frame==25 && cursor.Loop,
                  "Long ambience seam or travel cursor changed");
    }
}

internal static partial class SoundChecks
{
    private static void Mapped(string dir,string? fixture)
    {
        var old=Path.Combine(dir,"Game.caudio");
        var clips=SoundCatalog.Inspect(old);
        var path=Path.Combine(dir,"Mapped.caudio");
        var lead=new WaveSource(2,"Lead Ω",Path.Combine(fixture ?? dir,"Lead.wav")) { Storage=SoundStorage.Auto };
        var bells=new WaveSource(ulong.MaxValue,"Chimes",Path.Combine(fixture ?? dir,"Chimes.wav"));
        var result=SoundCatalog.CookNew(path,[lead,bells],8,19200);
        var actual=SoundCatalog.Inspect(path,19200);
        Check(actual.FileHash==result.FileHash && actual.ContentHash==result.ContentHash &&
              actual.MixerIdentity==clips.MixerIdentity && actual.FileHash!=clips.FileHash &&
              actual.ResidentBytes==19200 && actual.MappedBytes==19200 &&
              actual.Clips[0].Storage==SoundStorage.Mapped && actual.Clips[1].Storage==SoundStorage.Resident,
              "Storage changed the decoded identity or ignored an explicit reservation");
        Reject(()=>SoundCatalog.Inspect(path,19199));
        var scene=Path.Combine(dir,"Score.json");
        using var reference=Open(scene,old);
        using var streamed=Open(scene,path);
        reference.Play(reference.State.Revision);
        reference.Advance(reference.State.Revision,5);
        var start=reference.CaptureState(reference.State.Revision);
        streamed.Play(streamed.State.Revision,start);
        string moved=Path.Combine(dir,"Prior.caudio");
        File.Move(path,moved);
        File.Copy(old,path);
        var a=new float[800];
        var b=new float[800];
        for (int tick=0;tick<36;++tick)
        {
            reference.Advance(reference.State.Revision,1);
            streamed.Advance(streamed.State.Revision,1);
            reference.ReadSoundSamples(reference.State.Revision,a);
            streamed.ReadSoundSamples(streamed.State.Revision,b);
            Check(a.AsSpan().SequenceEqual(b),"Storage or replacement changed playback");
        }
        Equal(reference.CaptureState(reference.State.Revision),streamed.CaptureState(streamed.State.Revision));
        reference.Stop(reference.State.Revision);
        streamed.Stop(streamed.State.Revision);
        var bytes=File.ReadAllBytes(moved);
        void Damaged(int offset,byte replacement)
        {
            var damaged=bytes.ToArray();
            damaged[offset]=replacement;
            SHA256.HashData(damaged.AsSpan(0,damaged.Length-32),damaged.AsSpan(damaged.Length-32));
            string bad=Path.Combine(dir,"MalformedMapped.caudio");
            File.WriteAllBytes(bad,damaged);
            Reject(()=>SoundCatalog.Inspect(bad));
        }
        Damaged(60,2);
        Damaged(71,1);
        Damaged(72,unchecked((byte)~bytes[72]));
        Console.WriteLine("Resident and mapped banks match through restart, rename, travel controls and replacement");
    }

    internal static void Scale(string output)
    {
        var dir=Directory.CreateDirectory(Path.Combine(output,"Long-"+Guid.NewGuid().ToString("N"))).FullName;
        var source=Path.Combine(dir,"Empty.json");
        File.WriteAllText(source,"{\"cosmicScene\":1,\"lastId\":\"0\",\"objects\":[]}");
        string line=Cosmic.TestAssets.SilentWave.Write(Path.Combine(dir,"Dialogue.wav"),16,1);
        string bed=Cosmic.TestAssets.SilentWave.Write(Path.Combine(dir,"Ambience.wav"),37_748_736,2);
        var voices=Enumerable.Range(1,257).Select(i=>new WaveSource((ulong)i,$"Διάλογος {i}",line)
            { Storage=SoundStorage.Auto }).ToList();
        voices.Add(new WaveSource(ulong.MaxValue,"床",bed) { Storage=SoundStorage.Auto });
        var path=Path.Combine(dir,"Game.caudio");
        var catalog=SoundCatalog.CookNew(path,voices,96);
        Check(catalog.Clips.Count==258 && catalog.ResidentBytes==257*16*4 &&
              catalog.MappedBytes==288UL*1024*1024,"Unexpected long-form PCM charges");
        var levels=Directory.CreateDirectory(Path.Combine(dir,"Levels")).FullName;
        var home=Path.Combine(dir,"Game.scene.json");
        using (var edit=Open(source))
        {
            edit.CreateBatch(edit.State.Revision,[new("Camera",Camera:new(1.05f),Scripts:[3975325])]);
            edit.SaveNew(edit.State.Revision,home);
            edit.SaveNew(edit.State.Revision,Path.Combine(levels,"1.scene.json"));
        }
        File.WriteAllText(Path.Combine(dir,"Game.levels.json"),"""
            {"cosmicLevels":1,"levels":[{"id":1,"name":"Freight dock"}]}
            """);
        using var game=Open(home,path);
        game.SetLevelBudget(game.State.Revision,new() { SharedAssetBytes=catalog.ResidentBytes });
        game.Play(game.State.Revision);
        game.Advance(game.State.Revision,1);
        Check(game.State.LevelId==1 && game.LastLevelVisit?.Usage.SharedAssetBytes==catalog.ResidentBytes,
              "Mapped PCM counted as resident level storage");
        var state=game.CaptureState(game.State.Revision);
        game.Advance(game.State.Revision,1);
        var end=game.CaptureState(game.State.Revision);
        game.Stop(game.State.Revision);
        game.Play(game.State.Revision,state);
        game.Advance(game.State.Revision,1);
        Equal(end,game.CaptureState(game.State.Revision));
        game.Stop(game.State.Revision);
        Console.WriteLine($"Passed {catalog.Clips.Count} clips, {catalog.ResidentBytes} resident and {catalog.MappedBytes} mapped bytes through travel and restart");
    }
}
