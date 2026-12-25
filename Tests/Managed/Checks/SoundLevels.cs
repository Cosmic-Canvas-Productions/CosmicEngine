using Cosmic;
using static Checks.Program;

namespace Checks;

[Script(8124)]
public sealed class TravelMusic : Behaviour
{
    public override void OnStart(ScriptContext item)
    {
        if (item.GameTick==0) item.Sound.Persistent(1).Play(2,true,.65f,-.2f,SoundBus.Music,240,6157);
        if (item.Levels.Current!=2) return;
        // These commands reach the incoming mixer before publication
        // rejects this pose. Neither may affect the surviving world.
        item.Sound.Persistent(1).Stop(0);
        item.Sound.Master(0,0);
        item.Local.M41=float.NaN;
    }
    public override void FixedUpdate(ScriptContext item)
    {
        if (!item.Levels.Enabled) return;
        switch (item.GameTick)
        {
            case 4: Check(item.Levels.TryEnter(2),"Bad destination request"); break;
            case 6: Check(item.Levels.TryPrepare(1),"Music prefetch request"); break;
            case 9:
                item.TryRequestCheckpoint();
                Check(item.Levels.TryEnter(1),"Music entry request");
                break;
            case 14: Check(item.Levels.TryEnter(0),"Music return request"); break;
            case 22: Check(item.Levels.TryEnter(3),"Music only request"); break;
        }
    }
}

[Script(8125)]
public sealed class TravelEffect : Behaviour
{
    public override void OnStart(ScriptContext item)
    {
        if (item.GameTick==0)
        {
            item.Sound.Play(ulong.MaxValue,true,.2f,.7f);
            item.Sound.OneShot(2,.12f);
        }
    }
    public override void FixedUpdate(ScriptContext item)
    {
        if (!item.Levels.Enabled && item.GameTick==10) item.Sound.Stop(240);
    }
}

internal static partial class SoundChecks
{
    private static void Travel(string dir)
    {
        string music=Path.Combine(dir,"Game.caudio");
        string source=Path.Combine(dir,"Empty.json");
        string standalone=Path.Combine(dir,"Reference.json");
        string root=Directory.CreateDirectory(Path.Combine(dir,"Travel")).FullName;
        string folder=Directory.CreateDirectory(Path.Combine(root,"Levels")).FullName;
        string home=Path.Combine(root,"Game.scene.json");
        string first=Path.Combine(folder,"1.scene.json");
        using (var edit=Open(source))
        {
            edit.CreateBatch(edit.State.Revision,[new("Camera",Camera:new(1.05f),Scripts:[8124]),
                new("Departure",Scripts:[8125])]);
            edit.SaveNew(edit.State.Revision,home);
            edit.SaveNew(edit.State.Revision,standalone);
            edit.SetScripts(edit.State.Revision,2,[]);
            edit.SaveNew(edit.State.Revision,first);
            edit.SaveNew(edit.State.Revision,Path.Combine(folder,"2.scene.json"));
            edit.SetScripts(edit.State.Revision,1,[]);
            edit.SaveNew(edit.State.Revision,Path.Combine(folder,"3.scene.json"));
        }
        File.WriteAllText(Path.Combine(root,"Game.levels.json"),"""
            {"cosmicLevels":1,"levels":[{"id":1,"name":"Arrival"},{"id":2,"name":"Damaged"},{"id":3,"name":"Still"}]}
            """);
        using var control=Open(standalone,music);
        using var game=Open(home,music,4);
        var slot=new GameSaveSlot(dir,Game,1);
        control.Play(control.State.Revision);
        game.SetLevelBudget(game.State.Revision,new() { SharedAssetBytes=38400 });
        game.PlayWithCheckpoints(game.State.Revision,slot);
        var actual=new float[800];
        const int steps=26;
        var samples=new float[steps+1][];
        var saves=new SaveSnapshot[steps+1];
        for (int i=0;i<=steps;++i)
        {
            if (i!=0)
            {
                control.Advance(control.State.Revision,1);
                game.Advance(game.State.Revision,1);
                var expected=samples[i]=new float[800];
                control.ReadSoundSamples(control.State.Revision,expected);
                game.ReadSoundSamples(game.State.Revision,actual);
                Check(expected.AsSpan().SequenceEqual(actual) &&
                      game.ReadSound(game.State.Revision).Hash==control.ReadSound(control.State.Revision).Hash,
                      $"Level transition changed samples at tick {i}");
            }
            uint level=i switch { <9=>0, <14=>1, <22=>0, _=>3 };
            if (game.State.LevelId!=level) throw new Exception($"Level {level} missing at {i}. {game.LastLevelError}");
            if (i==4) Check(game.LastLevelVisit?.Result==LevelResult.StartupFailed,"Damage accepted");
            if (i is 9 or 14 or 22) Check(game.LastLevelVisit?.Usage.SharedAssetBytes==38400,"Missing decoded sound charge");
            saves[i]=game.CaptureState(game.State.Revision);
        }
        Check(game.ScriptAllocatedBytes==0,"Level sound callbacks allocated");
        game.Stop(game.State.Revision);
        var saved=slot.Read().Snapshot ?? throw new Exception("Music checkpoint was not saved");
        Equal(saves[9],saved);
        int blocks=0;
        for (int i=0;i<=steps;++i)
        {
            game.Play(game.State.Revision,i==9 ? saved : saves[i]);
            Equal(saves[i],game.CaptureState(game.State.Revision));
            for (int j=i+1;j<=steps;++j)
            {
                game.Advance(game.State.Revision,1);
                game.ReadSoundSamples(game.State.Revision,actual);
                Check(actual.AsSpan().SequenceEqual(samples[j]),"Resumed level audio diverged");
                Equal(saves[j],game.CaptureState(game.State.Revision));
                ++blocks;
            }
            game.Stop(game.State.Revision);
        }
        game.SetLevelBudget(game.State.Revision,new() { SharedAssetBytes=38399 });
        game.Play(game.State.Revision);
        game.Advance(game.State.Revision,4);
        Check(game.LastLevelVisit?.Result==LevelResult.LoadFailed && game.State.LevelId==0,
              "Under-budget level entered");
        game.ReadSoundSamples(game.State.Revision,actual);
        Check(actual.AsSpan().SequenceEqual(samples[4]),"Budget refusal damaged current sounds");
        game.Stop(game.State.Revision);
        Console.WriteLine($"Level music passed 27 restarts, {blocks} blocks, invalid pose, empty level, memory limit and on-entry checkpoint");
    }
}
