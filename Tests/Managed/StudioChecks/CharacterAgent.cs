using Cosmic.TestAssets;
using Cosmic.Tools;
using ModelContextProtocol.Client;
using ModelContextProtocol.Protocol;
using System.IO;
using System.Security.Cryptography;
using System.Text.Json;

namespace Cosmic.StudioChecks;

internal static partial class Checks
{
    private static async Task<GameWorkspace> NewCharacter(string root,CancellationToken cancel)
    {
        string file=CharacterFixture.Write(Path.Combine(root,"Model"));
        var request=CharacterImport.Parse(file,["--size","32","--pose-slots","3"]);
        return (await GameWorkspace.FromCharacter(Path.Combine(root,"Sail & Θ"),"Sail",request,cancel)).Workspace;
    }

    private static async Task CharacterAgent(string? entry,string output,string? cache,
                                            string? config=null,string? exportConfig=null)
    {
        using var limit=new CancellationTokenSource(TimeSpan.FromMinutes(5));
        var cancel=limit.Token;
        StudioGame launch;
        if (config==null)
        {
            Require(!Path.Exists(output),"Choose a new test directory");
            var workspace=await NewCharacter(output,cancel);
            launch=new(workspace,[entry!,"--project",workspace.Manifest,"--trust-project","--cache",cache!,"--stdio"],output);
        }
        else launch=await StudioGame.Create("",output,null,null,config);
        var game=launch.Workspace;
        ConfigureStage(game);
        var writer=launch with { Arguments=launch.ExportArguments(exportConfig),
            Folder=Directory.CreateDirectory(Path.Combine(output,"Publisher")).FullName };
        var original=File.ReadAllBytes(game.Scene);
        string digest;
        StageChecks stages;
        await using (var agent=await launch.Start(cancel))
        {
            var names=(await agent.ListToolsAsync(cancellationToken:cancel)).Select(t=>t.Name).ToHashSet();
            Require(!names.Contains("studio_export_info") && !names.Contains("studio_export_game") &&
                !names.Contains("studio_import_model"),"Character inspection granted unrelated rights");
            var play=new GameSession(agent,output,cancel);
            await play.Begin("play_step","studio_animations","studio_frame");
            async Task RejectPage(string revision,string id="1",int offset=0,int page=2,int partOffset=0)
            {
                var response=await agent.CallToolAsync("studio_animations",new Dictionary<string,object?>
                {
                    ["revision"]=revision,["id"]=id,["offset"]=offset,["limit"]=page,["partOffset"]=partOffset
                },cancellationToken:cancel);
                Require(response.IsError==true,"An invalid animation page was accepted");
            }
            Task<JsonElement> Inspect(string id="1",int offset=0,int page=2,int partOffset=0)=>play.Call("studio_animations",new()
            {
                ["revision"]=play.Revision,["id"]=id,["offset"]=offset,["limit"]=page,["partOffset"]=partOffset
            });
            static string Read(JsonElement data,string key)=>data.GetProperty(key).GetString()!;
            var first=await Inspect();
            var tail=await Inspect(offset:2);
            Require(first.GetProperty("totalClips").GetInt32()==3 && first.GetProperty("active").GetInt32()==0 &&
                first.GetProperty("joints").GetInt32()==2 && Read(first.GetProperty("clips")[0],"name")=="Drift Ω" &&
                Read(first.GetProperty("clips")[1],"name")=="Turn" && tail.GetProperty("clips").GetArrayLength()==1 &&
                Read(tail.GetProperty("clips")[0],"name")=="Reach" &&
                (await Inspect(offset:3)).GetProperty("clips").GetArrayLength()==0,"Paged animation metadata changed");
            var part=first.GetProperty("parts")[0];
            Require(first.GetProperty("totalParts").GetInt32()==1 && Read(part,"mesh")==Read(first,"mesh") &&
                    Read(part,"parentMesh")=="0" && part.GetProperty("vertices").GetInt32()>0 &&
                    (await Inspect(partOffset:1)).GetProperty("parts").GetArrayLength()==0,"Paged part bindings changed");
            await RejectPage(play.Revision,partOffset:-1);
            await RejectPage(play.Revision,partOffset:2);
            await RejectPage(play.Revision,"01");
            await RejectPage(play.Revision,"3");
            await RejectPage(play.Revision,offset:-1);
            await RejectPage(play.Revision,offset:4);
            await RejectPage(play.Revision,page:0);
            await RejectPage(play.Revision,page:33);
            string edit=play.Revision;
            await play.Change("play_begin");
            await RejectPage(edit);
            var camera=await Inspect("2");
            Require(!camera.TryGetProperty("playback",out var unbound) || unbound.ValueKind==JsonValueKind.Null,
                "Found an animation on the camera");

            var trace=new List<JsonElement>();
            var input=new List<object>();
            int tick=0;
            async Task<JsonElement> Expect(int from,int fromTick,int to,int toTick,bool paused=false,string id="1")
            {
                var frame=await Inspect(id);
                Require(Read(frame,"revision")==play.Revision && Read(frame,"gameTick")==tick.ToString() &&
                    frame.GetProperty("active").GetInt32()==(tick is >=96 and <132 ? 2 : 1),"Animation snapshot crossed a revision");
                var current=frame.GetProperty("playback");
                bool fade=from>=0;
                double t=fade ? toTick/24.0 : 1;
                void CheckTime(string field,int index,int time)
                {
                    var value=current.GetProperty(field);
                    Require(value.GetProperty("clip").GetInt32()==index && Read(value,"tick")==time.ToString() &&
                        value.GetProperty("loop").GetBoolean()==(index>=0),"Incorrect "+field+" cursor at "+tick);
                }
                CheckTime("from",from,fromTick);
                CheckTime("to",to,toTick);
                Require(Read(current,"objectId")==id && Read(current,"script")==(id=="1" ? "47001" : "47002") &&
                    current.GetProperty("paused").GetBoolean()==paused &&
                    !current.GetProperty("frozenFrom").GetBoolean() &&
                    current.GetProperty("elapsedTicks").GetInt32()==(fade ? toTick : 0) &&
                    current.GetProperty("fadeTicks").GetInt32()==(fade ? 24 : 0) &&
                    Math.Abs(current.GetProperty("weight").GetDouble()-t*t*(3-2*t))<1e-6,
                    "Unexpected transition at "+tick);
                trace.Add(current);
                return current;
            }
            async Task Step(int ticks,params string[] taps)
            {
                var controls=new {ticks,taps};
                input.Add(controls);
                await play.Change("play_step",new(){["ticks"]=ticks,["taps"]=taps});
                tick+=ticks;
            }
            await Expect(-1,0,0,0);
            await Step(12);
            await Expect(-1,0,0,12);
            string drift=await play.Capture("Drift");
            await Step(12,"NextClip");
            await Expect(0,24,1,11);
            await Step(1,"PauseClip");
            var held=await Expect(0,25,1,12,true);
            string half=await play.Capture("Half");
            await Step(19);
            Require(JsonElement.DeepEquals(held,await Expect(0,25,1,12,true)),"A pause advanced the sample");
            await Step(16,"PauseClip");
            await Expect(-1,0,1,27);
            string turn=await play.Capture("Turn");
            await Step(16,"NextClip");
            var last=await Expect(1,43,2,15);
            string reach=await play.Capture("Reach");
            Require(new HashSet<string>{drift,half,turn,reach}.Count==4,"Different clips produced identical captures");
            digest=CharacterDigest(await play.HashWorld(),last);
            File.WriteAllBytes(Path.Combine(output,"Input.json"),JsonSerializer.SerializeToUtf8Bytes(input));
            await Step(1,"RestartClip");
            await Expect(-1,0,2,0);
            await Step(5,"PreviousClip");
            await Expect(2,5,1,4);
            await Step(14);
            Require(play.Count==4,"The ensemble level did not start");
            await Expect(-1,0,0,0);
            await Expect(-1,0,2,30,id:"3");
            var rest=await Inspect("4");
            Require(!rest.TryGetProperty("playback",out var silent) || silent.ValueKind==JsonValueKind.Null,
                "The rest instance inherited a controller");
            await Step(16,"NextClip");
            var lead=await Expect(0,16,1,15);
            var partner=await Expect(-1,0,2,46,id:"3");
            string duet=CharacterDigest(await play.HashWorld(),lead,partner);
            File.WriteAllBytes(Path.Combine(output,"Input112.json"),JsonSerializer.SerializeToUtf8Bytes(input));
            await play.Capture("Duo");
            await Step(8);
            var heldLead=await Expect(0,24,1,23);
            var heldPartner=await Expect(-1,0,2,54,id:"3");
            string resumed=CharacterDigest(await play.HashWorld(),heldLead,heldPartner);
            await Step(24);
            Require(play.Count==2,"The original character scene did not return");
            var returned=await Expect(-1,0,0,12);
            string home=CharacterDigest(await play.HashWorld(),returned);
            stages=new(Travel(duet,0,(1,96)),Travel(resumed,1),Travel(resumed,0,(1,96)),
                Travel(home,1,(0,20)),Travel(home,0,(1,96),(0,132)));
            Require(drift==await play.Capture("Returned"),"The initial character did not return to the same pose");
            File.WriteAllBytes(Path.Combine(output,"Cursors.json"),JsonSerializer.SerializeToUtf8Bytes(trace));
            await play.Change("play_end");
            Require((await Inspect()).GetProperty("active").GetInt32()==0,"A controller outlived play");
            Console.WriteLine($"Character MCP passed {play.Calls} calls, 9 invalid pages, 6 views, worlds {digest} {stages.Duet} {stages.StartAgain}, restored {stages.Held} {stages.Back}");
        }
        var build=await PublishCharacter(writer,cancel);
        Require(File.ReadAllBytes(game.Scene).SequenceEqual(original),"A character test changed the source scene");
        await TestCharacterBuild(build,output,launch.Arguments[5],digest,stages,cancel);
    }

    // Derive expectations from the public MCP rows. A new process starts
    // a new route even if its simulation resumes in the middle of a blend.
    private sealed record StageChecks(string Duet,string Held,string Continuous,string Back,string StartAgain);
    private static string Travel(string pose,uint first,params (uint Level,ulong Tick)[] crossed)
    {
        static ulong Mix(ulong h,ulong v)=>unchecked((h^v)*1099511628211);
        ulong route=first==0 ? 0 : Mix(Mix(0,0x5354415254ul),first);
        foreach (var (level,tick) in crossed) route=Mix(Mix(Mix(route,level),tick),1);
        if (first==0 && crossed.Length==0) return pose;
        return Mix(Mix(Convert.ToUInt64(pose,16),0x4c4556454cul),route).ToString("x16");
    }

    private static string CharacterDigest(string pose,params JsonElement[] actors)
    {
        ulong hash=Convert.ToUInt64(pose,16);
        void Word(ulong value)=>hash=unchecked((hash^value)*1099511628211);
        static ulong Number(JsonElement data,string key)=>ulong.Parse(data.GetProperty(key).GetString()!,
            System.Globalization.CultureInfo.InvariantCulture);
        void Actor(JsonElement sample)
        {
            uint Cursor(string field,uint flag)
            {
                var value=sample.GetProperty(field);
                Word((uint)(value.GetProperty("clip").GetInt32()+1));
                Word(Number(value,"tick"));
                return value.GetProperty("loop").GetBoolean() ? flag : 0;
            }
            Word(Number(sample,"objectId"));
            Word(Number(sample,"script"));
            uint flags=Cursor("from",1)|Cursor("to",2);
            Word(sample.GetProperty("elapsedTicks").GetUInt32());
            Word(sample.GetProperty("fadeTicks").GetUInt32());
            Word(sample.GetProperty("paused").GetBoolean() ? flags|4u : flags);
        }
        Word(0x414e494d0001ul);
        Word((uint)actors.Length);
        foreach (var actor in actors) Actor(actor);
        return hash.ToString("x16");
    }
}
