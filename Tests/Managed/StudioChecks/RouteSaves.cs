using System.IO;
using System.Text.Json;

namespace Cosmic.StudioChecks;

internal static partial class Checks
{
    private static async Task<(string Folder, GameSaveSlot Slot, SaveRevision Revision)> RouteSaves(
        string folder,string output,string cache,Func<string,bool,string[],Task<string>> run)
    {
        Guid game=JsonSerializer.Deserialize<JsonElement>(File.ReadAllBytes(Path.Combine(folder,"Game.cosmicbuild")))
            .GetProperty("id").GetGuid();
        string NewFolder(string name)
        {
            string path=Path.Combine(output,name);
            Require(!Path.Exists(path),"Choose a fresh isolated progress directory");
            return Directory.CreateDirectory(path).FullName;
        }

        string progress=NewFolder("Progress"),direct=NewFolder("Uninterrupted");
        string[] Play(string root,int frames,bool verify=true)
        {
            string input=Path.Combine(output,$"SaveInput{frames}.json");
            File.WriteAllText(input,"[{\"ticks\":"+(frames*4)+",\"horizontal\":1}]");
            string[] compare=verify ? ["--verify"] : [];
            return [..compare,"--validation","--diagnostics","--pipeline-cache",cache,
                "--frames",frames.ToString(),"--input",input,"--checkpoint-directory",root,"--use-save-profile"];
        }

        async Task<SaveLoad> Inspect(string name,string root,ulong tick,uint level,ulong generation)
        {
            var slot=new GameSaveSlot(root,game,0);
            var prior=slot.Read();
            string info=await run(name,true,["--checkpoint-directory",root,"--checkpoint-slot","0","--checkpoint-info"]);
            var data=JsonSerializer.Deserialize<JsonElement>(info);
            string Field(string key)=>data.GetProperty(key).GetString()!;
            Require(prior.Revision==slot.Read().Revision && prior.Revision.Latest==generation &&
                !prior.Revision.Recovered && prior.Snapshot is { Count:3,GameStateCount:1 } snapshot &&
                snapshot.Tick==tick && snapshot.LevelId==level && Field("LevelId")==level.ToString() &&
                Field("Game")==game.ToString("D") && Field("Slot")=="0" && Field("Latest")==generation.ToString() &&
                Field("Selected")==Field("Latest") && Field("Tick")==tick.ToString() &&
                data.GetProperty("Records").GetInt32()==3 && data.GetProperty("GameStates").GetInt32()==1 &&
                !data.GetProperty("Writable").GetBoolean(),
                $"Unexpected saved level, slot or counter in {name}. {info}");
            // The input-dependent ledger is part of the save alongside
            // the location and Rotor. Inspect the bytes independently.
            Require(prior.Snapshot!.TryGet(new SaveKey(2,0),out var ledger) && ledger.Version==1,
                "Missing game-wide ledger");
            var reader=ledger.Open();
            Require(reader.ReadUInt64()==ExpectedCredit(tick) && reader.ReadUInt32()==1,
                $"The exported game lost progress at tick {tick}");
            reader.RequireEnd();
            return prior;
        }

        string first=await run("EntrySave",true,Play(progress,15,false));
        Require(first.Contains("Checkpoint published generation 1 at game tick 60") &&
            first.Contains("Game level id=1 tick=60 result=Entered") &&
            first.Contains("Managed fixed callback bytes=0") && first.Contains("Validation errors: 0"),
            "The in-play save did not settle on entry or was duplicated on exit. "+first);
        await Inspect("EntryInfo",progress,60,1,1);

        string continued=await run("Continue",true,Play(progress,12));
        Require(continued.Contains("Headless play matched 3 saved records at game tick 108") &&
            continued.Contains("Headless replay matched all 95 world matrices at tick 48") &&
            continued.Contains("Managed fixed callback bytes=0") && continued.Contains("Validation errors: 0"),
            "Direct resume did not restore the second level and global clock. "+continued);
        var resumed=await Inspect("ContinueInfo",progress,108,1,2);
        await run("Uninterrupted",true,Play(direct,27));
        var uninterrupted=await Inspect("UninterruptedInfo",direct,108,1,1);
        // Compare the level, Rotor's floating-point state and shared credit.
        for (int i=0;i<resumed.Snapshot!.Count;++i)
        {
            var a=resumed.Snapshot![i];
            var b=uninterrupted.Snapshot![i];
            Require(a.Key==b.Key && a.Version==b.Version && a.Payload.SequenceEqual(b.Payload),
                "A fresh player process changed the saved route or spin angle");
        }

        string home=await run("ReturnHome",true,Play(progress,18));
        Require(home.Contains("Game level id=0 tick=72 result=Entered") &&
            home.Contains("Headless play matched 3 saved records at game tick 180") &&
            home.Contains("Headless replay matched all 94 world matrices at tick 72") &&
            home.Contains("Managed fixed callback bytes=0") && home.Contains("Validation errors: 0"),
            "The saved prefetch, return or exit checkpoint was lost. "+home);
        await Inspect("HomeInfo",progress,180,0,3);

        string complete=NewFolder("Continuous");
        string both=await run("Continuous",true,Play(complete,60,false));
        var latest=new GameSaveSlot(complete,game,0).Read();
        Require(latest.Revision.Latest is 2 or 3 && both.Contains("Checkpoint published generation") &&
            both.Contains("Managed fixed callback bytes=0") && both.Contains("Validation errors: 0"),
            "Repeated in-play and exit saves failed. "+both);
        await Inspect("ContinuousInfo",complete,240,0,latest.Revision.Latest);
        Console.WriteLine("Shift saves matched uninterrupted play. Entry, direct resume, shared credit, return and exit verified.");
        return (direct,new GameSaveSlot(direct,game,0),uninterrupted.Revision);
    }
}
