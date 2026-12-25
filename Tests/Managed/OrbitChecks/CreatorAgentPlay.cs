using Cosmic.Tools;
using System.Security.Cryptography;
using System.Text;
using System.Text.Json;

namespace Cosmic.OrbitChecks;

internal static partial class Checks
{
    // An external client recreates a .creplay from the public input and action
    // pages alone. The real Player validates the format, checksum and outcome.
    private static async Task<string> RecordProtocolInputs(AgentDriver a,Crossing file)
    {
        var actions=(await a.Call("play_actions")).Deserialize<InputActions>(Json)!;
        var samples=new List<InputStep>();
        var pages=new List<InputsPage>();
        int offset=0;
        var buttons=actions.Buttons;
        ulong Mask(string[] names)=>names.Aggregate(0UL,(bits,name)=>bits|(1UL<<(buttons.Single(b=>b.Name==name).Id-1)));
        for (;;)
        {
            var batch=(await a.Call("play_inputs",new{offset,limit=3})).Deserialize<InputsPage>(Json)!;
            Require(batch.Hertz==InputReplay.Hertz && batch.Ticks==1200 && batch.Offset==offset &&
                batch.Next>offset && batch.Next==offset+batch.Steps.Sum(x=>x.Ticks),"Invalid or discontinuous recording page.");
            samples.AddRange(batch.Steps);
            pages.Add(batch);
            offset=batch.Next;
            if (offset==batch.Ticks) break;
        }
        Require(pages.All(p=>p.ExpectedWorld==pages[0].ExpectedWorld),"Recording changed between pages.");
        file.Save("Recording",new{actions,pages});
        using var buffer=new MemoryStream();
        using var w=new BinaryWriter(buffer,Encoding.ASCII,true);
        w.Write("COSMICR1"u8);w.Write(pages[0].Hertz);w.Write(offset);
        w.Write(Convert.ToUInt64(pages[0].ExpectedWorld,16));
        w.Write(buttons.Count);w.Write(buttons.Sum(b=>2+b.Name.Length));
        foreach (var b in buttons)
        {
            w.Write(checked((byte)b.Id));w.Write(checked((byte)b.Name.Length));w.Write(Encoding.ASCII.GetBytes(b.Name));
        }
        var route=new List<TickInput>();
        foreach (var sample in samples)
        {
            Require(sample.Extra==null,"The simple crossing has extended input that its legacy tape cannot represent.");
            ulong held=Mask(sample.Held),tap=Mask(sample.Taps);
            for (int i=0;i<sample.Ticks;i++)
            {
                route.Add(new(new(sample.Horizontal,sample.Vertical),new(held,i==0 ? tap : 0UL)));
                w.Write(sample.Horizontal);w.Write(sample.Vertical);w.Write(held);w.Write(i==0 ? tap : 0UL);
            }
        }
        file.Route(route,Convert.ToUInt64(pages[0].ExpectedWorld,16));
        w.Write(SHA256.HashData(buffer.ToArray()));
        w.Flush();
        string path=file.At("Crossing.creplay");
        using var stream=File.Open(path,FileMode.CreateNew);
        buffer.WriteTo(stream);
        return path;
    }

    private static async Task<int> ReopenViaMcp(Crossing file)
    {
        using var limit=new CancellationTokenSource(TimeSpan.FromMinutes(5));
        try
        {
            file.CheckPin();
            var saved=JsonDocument.Parse(File.ReadAllText(Path.Combine(file.Root,"../Create/Saved.json"))).RootElement;
            string original=StringOf(saved,"hash");
            Require(ProjectProof(file.Root,true)==original,"Stale authored files.");
            await using var a=await ConnectCreator(file,false,limit.Token);
            var project=await a.State();
            Require(project.GetProperty("objectCount").GetInt32()==saved.GetProperty("count").GetInt32(),"Incorrect object count.");
            var view=await a.Call("studio_workspace",new{action="begin",width=1280,height=720,game=true});
            string token=StringOf(view,"token");
            async Task Frame(string name)
            {
                file.Save(name,await a.Call("studio_workspace_frame",new{revision=await a.Revision(),token},image:name+"Frame"));
            }
            file.Pass("Reopened with authoring revoked",new{project,view});
            await a.Call("studio_replay",new{action="record",revision=await a.Revision()});
            var hud=await a.Call("play_ui",new{revision=await a.Revision(),x=961,y=662});
            Require(StringOf(hud,"hit")=="Launch" && hud.GetProperty("buttons").GetInt32()==1,"Cannot hit Launch.");
            await Frame("Start");
            var taps=new[]{StringOf(hud,"hit")};
            async Task<JsonElement> Observe()=>await a.Call("play_observe",new{revision=await a.Revision(),id="4",script="26841"});
            static JsonElement Read(JsonElement data,string name)=>data.GetProperty("fields").EnumerateArray()
                .Single(x=>StringOf(x,"name")==name).GetProperty("value");
            for (int i=0;i<file.Lanes.Length;i++)
            {
                await a.Call("play_step",new{revision=await a.Revision(),ticks=i==0 ? 160 : 180,horizontal=file.Lanes[i],taps=i==0 ? taps : Array.Empty<string>()});
                var data=await Observe();
                Require(Read(data,"Bells").GetProperty("integer").GetInt32()==i+1 &&
                    Math.Abs(Read(data,"Position").GetProperty("vector")[1].GetDouble()-.5)<.025,"Bad physical crossing.");
                file.Pass("Bell "+(i+1),data);
                if (i==1) await Frame("Racing");
            }
            await a.Call("play_step",new{revision=await a.Revision(),ticks=140});
            var win=await Observe();
            Require(Read(win,"Arrived").GetProperty("boolean").GetBoolean() &&
                Read(win,"Bells").GetProperty("integer").GetInt32()==6,"Did not arrive with every pickup.");
            var finalHud=await a.Call("play_ui",new{revision=await a.Revision(),limit=32});
            var audio=await a.Call("play_audio",new{revision=await a.Revision()});
            var mix=audio.GetProperty("mix");
            Require(StringOf(mix,"ticks")=="1200" && StringOf(mix,"clipped")=="0" && StringOf(mix,"started")=="8","Audio mismatch.");
            await Frame("Win");
            await a.Call("studio_replay",new{action="finish",revision=await a.Revision()});
            var recording=await RecordProtocolInputs(a,file);
            await a.Call("play_end",new{revision=await a.Revision()});
            await a.Call("studio_replay",new{action="replay",revision=await a.Revision()});
            var replay=await a.Call("play_replay",new{revision=await a.Revision()});
            var secondHud=await a.Call("play_ui",new{revision=await a.Revision()});
            var secondSound=await a.Call("play_audio",new{revision=await a.Revision()});
            Require(replay.GetProperty("matched").GetBoolean() && StringOf(secondHud,"hash")==StringOf(finalHud,"hash") &&
                StringOf(secondSound.GetProperty("mix"),"hash")==StringOf(mix,"hash"),"Replay diverged.");
            await Frame("Replay");
            await a.Call("play_end",new{revision=await a.Revision()});
            await a.Call("studio_workspace",new{action="close",token});
            Require(ProjectProof(file.Root,true)==original,"Play modified shared files.");
            file.Pass("Six bells, audio, HUD, input pages and replay",new{win,finalHud,mix,replay});
            var profiles=await a.Call("studio_build_profiles");
            var settings=profiles.GetProperty("settings").Deserialize<WindowsSettings>(Json)!;
            var windows=settings.Select("Windows") with {RequireAudio=true,RequireSaved=true};
            var next=settings with {Profiles=[..settings.Profiles.Where(p=>p.Name!=windows.Name),windows]};
            var applied=await a.Call("studio_write_profiles",new{settings=next,digest=StringOf(profiles,"digest"),revision=await a.Revision()});
            var plan=await a.Call("studio_export_info",new{profile="Windows"});
            file.Save("Plan",plan);
            Require(StringOf(plan,"settingsDigest")==StringOf(applied,"digest") && StringOf(plan,"audioHash")==StringOf(audio,"fileHash"),
                "Profile or sound digest mismatch.");
            var built=await a.Call("studio_export_game",new{revision=StringOf(plan,"revision"),sources=StringOf(plan,"sources"),profile="Windows"});
            var player=Path.Combine(file.Root,StringOf(built,"directory"),"Play.exe");
            Require(File.Exists(player) && StringOf(built,"settings")==StringOf(applied,"digest"),"No player or unexpected settings.");
            file.Save("Export",new{player,built,world=StringOf(replay,"world"),hud=StringOf(finalHud,"hash"),mix,recording});
            var review=await a.Call("studio_activity",new{limit=64});
            file.Save("Audit",review);
            Require(review.GetProperty("pending").GetInt32()==0 && review.GetProperty("issues").GetInt32()==0,"Incomplete MCP activity.");
            file.Pass("Standalone Windows player checked and published",built);
            return 0;
        }
        catch(Exception e)
        {
            File.WriteAllText(file.At("Failure.txt"),e.ToString());
            throw;
        }
    }
}
