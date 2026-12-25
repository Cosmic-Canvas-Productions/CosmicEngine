using Cosmic.Tools;
using ModelContextProtocol.Client;
using ModelContextProtocol.Protocol;
using System.IO;
using System.Security.Cryptography;
using System.Text.Json;

namespace Cosmic.StudioChecks;

internal static partial class Checks
{
    private static async Task AudioAgent(string output,string? entry=null,string? project=null,string? cache=null,
                                         string? config=null,string? exportConfig=null)
    {
        using var limit=new CancellationTokenSource(TimeSpan.FromMinutes(5));
        var cancel=limit.Token;
        StudioGame launch;
        if (config==null)
        {
            Require(!Path.Exists(output),"Choose a fresh audio agent test directory");
            Directory.CreateDirectory(output);
            var game=GameWorkspace.Open(project!);
            launch=new(game,[entry!,"--project",game.Manifest,"--trust-project","--cache",cache!,"--stdio",
                "--profile",Path.Combine(output,"Profile"),"--no-user-packages"],output);
        }
        else launch=await StudioGame.Create("",output,null,null,config);
        var source=launch.Workspace;
        Require(source.Name=="Music desk" && source.Root==Path.Combine(Path.GetDirectoryName(output)!,"Music desk"),
                "Only run the audio tests on the generated project");
        var bank=File.ReadAllBytes(source.AudioFile);
        var fingerprint=Convert.ToHexStringLower(SHA256.HashData(bank));
        var timeline=new SortedDictionary<int,string>();
        string world;
        await using (var agent=await launch.Start(cancel))
        {
            var play=new GameSession(agent,output,cancel);
            await play.Begin("play_audio","play_step","studio_frame");
            string edit=play.Revision;
            var page=await play.Call("play_audio",new(){["revision"]=edit,["offset"]=1,["limit"]=1});
            Require(page.GetProperty("fileHash").GetString()==fingerprint && page.GetProperty("total").GetInt32()==2 &&
                    page.GetProperty("clips")[0].GetProperty("id").GetString()=="18446744073709551615",
                    "Incorrect sound bank in Studio");
            await play.Change("play_begin");
            foreach ((int offset,int size,string revision) in new[]{ (0,1,edit),(-1,1,play.Revision),
                (3,1,play.Revision),(0,0,play.Revision),(0,33,play.Revision) })
            {
                var response=await agent.CallToolAsync("play_audio",new Dictionary<string,object?>
                    { ["revision"]=revision,["offset"]=offset,["limit"]=size },cancellationToken:cancel);
                Require(response.IsError==true,"An invalid sound page was accepted");
            }
            int previous=0;
            foreach (int tick in new[]{1,23,27,39,58,68,79,80,81,120,160})
            {
                await play.Change("play_step",new(){["ticks"]=tick-previous});
                var data=await play.Call("play_audio",new(){["revision"]=play.Revision});
                var sound=data.GetProperty("mix");
                string Field(string key)=>sound.GetProperty(key).GetString()!;
                Require(Field("ticks")==tick.ToString(System.Globalization.CultureInfo.InvariantCulture) &&
                    Field("ignored")=="0" && Field("clipped")=="0" && Field("refused")=="0" && Field("stolen")=="0",
                    "Unexpected audio meter in Studio");
                timeline.Add(tick,Field("hash"));
                previous=tick;
            }
            world=await play.HashWorld();
            await play.Capture("Desk");
            await play.Change("play_end");
            File.WriteAllBytes(Path.Combine(output,"Mix.json"),JsonSerializer.SerializeToUtf8Bytes(timeline));
            Console.WriteLine($"Audio MCP passed {play.Calls} calls, 5 invalid requests, 11 sound samples and world {world}");
        }
        var writer=launch with { Arguments=launch.ExportArguments(exportConfig),
            Folder=Directory.CreateDirectory(Path.Combine(output,"Publisher")).FullName };
        var build=await PublishAudio(writer,bank,fingerprint,cancel);
        await AudioPlayer(build,output,launch.Arguments[5],source.Id,world,timeline,fingerprint,cancel);
    }

    private static async Task<string> PublishAudio(StudioGame launch,byte[] original,string fingerprint,CancellationToken cancel)
    {
        var game=launch.Workspace;
        // A starter can also include UI data, lighting inputs and build
        // profiles. Capture the full saved project independently of MCP.
        var saved=game.CaptureExport(new(null,0,fingerprint),cancel);
        string expected=saved.Digest;
        Require(saved.Audio==fingerprint && saved.Digest!=saved.Code,"Audio was omitted from the saved input plan.");
        await using var agent=await launch.Start(cancel);
        async Task<JsonElement> Query(string name,Dictionary<string,object?>? values=null,bool reject=false)
        {
            var result=await agent.CallToolAsync(name,values,cancellationToken:cancel);
            string message=string.Join(" ",result.Content.OfType<TextContentBlock>().Select(block=>block.Text));
            Require((result.IsError==true)==reject,name+" returned the wrong status. "+message);
            Require(!message.Contains(game.Root,StringComparison.OrdinalIgnoreCase),"An export exposed a private path");
            return reject ? default : result.StructuredContent!.Value;
        }
        const string inspect="studio_export_info",publish="studio_export_game";
        static string Read(JsonElement data,string key)=>data.GetProperty(key).GetString()!;
        var plan=await Query(inspect);
        Require(Read(plan,"sources")==expected && Read(plan,"audioHash")==fingerprint,
            "The reviewed source digest did not include the loaded bank");
        var request=new Dictionary<string,object?> { ["revision"]=Read(plan,"revision"),["sources"]=expected };
        var changed=original.ToArray();
        changed[^1]^=1;
        try
        {
            File.WriteAllBytes(game.AudioFile,changed);
            await Query(inspect,reject:true);
            await Query(publish,request,true);
        }
        finally { File.WriteAllBytes(game.AudioFile,original); }
        Require(!Directory.Exists(game.ExportFolder) ||
              !Directory.EnumerateFileSystemEntries(game.ExportFolder).Any(),"Changed sound data reached an export");
        var receipt=await Query(publish,request);
        string relative=Read(receipt,"directory");
        var exported=game.SoundInventory(fingerprint,cancel).LastExport;
        Require(exported!=null && exported.FileHash==fingerprint && exported.Bytes==original.Length &&
            "Builds/"+exported.Build==relative,"A reopened workspace did not report the last exported sound bank.");
        string root=Path.GetFullPath(relative,game.Root);
        Require(relative=="Builds/"+Path.GetFileName(root) && Path.GetDirectoryName(root)==game.ExportFolder &&
            !File.GetAttributes(root).HasFlag(FileAttributes.ReparsePoint) &&
            Read(receipt,"audioHash")==fingerprint && Read(receipt,"sources")==expected &&
            !Directory.EnumerateFiles(root,"*.wav",SearchOption.AllDirectories).Any() &&
            File.ReadAllBytes(Path.Combine(root,"Assets","Game.caudio")).AsSpan().SequenceEqual(original),
            "Wrong audio files in the exported game");
        File.WriteAllText(Path.Combine(launch.Folder,"Build.json"),receipt.GetRawText());
        return root;
    }
}
