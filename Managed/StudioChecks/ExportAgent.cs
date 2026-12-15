using Cosmic.Tools;
using ModelContextProtocol.Client;
using ModelContextProtocol.Protocol;
using System.IO;
using System.Security.Cryptography;
using System.Text.Json;

namespace Cosmic.StudioChecks;

internal static partial class Checks
{
    private static async Task ExportAgent(string output,string? entry,string? cache,string? config)
    {
        if (Directory.Exists(output)) throw new IOException("Choose a new export test directory");
        Directory.CreateDirectory(output);
        GameWorkspace game;
        string[] args;
        if (config==null)
        {
            game=GameWorkspace.Create(Path.Combine(output,"Studio game & Θ"),"Workshop",ProjectTemplate.DeskFan);
            args=[entry!,"--project",game.Manifest,"--trust-project","--cache",cache!,"--stdio","--allow-project-export"];
        }
        else
        {
            var profile=JsonSerializer.Deserialize<JsonElement>(File.ReadAllText(config))
                .GetProperty("mcpServers").GetProperty("cosmic");
            args=profile.GetProperty("args").Deserialize<string[]>()!;
            Require(profile.GetProperty("command").GetString()=="dotnet" && args.Length==8 &&
                Path.IsPathFullyQualified(args[0]) && Path.GetFileName(args[0])=="Cosmic.Studio.dll" &&
                args[1]=="--project" && args[3]=="--trust-project" && args[4]=="--cache" &&
                Path.IsPathFullyQualified(args[5]) && args[6]=="--stdio" && args[7]=="--allow-project-export",
                "Unexpected export launch flags");
            game=GameWorkspace.Open(args[2]);
            Require(Path.GetFullPath(game.Root).StartsWith(Path.GetDirectoryName(output)!+Path.DirectorySeparatorChar,
                StringComparison.OrdinalIgnoreCase),"Only run a generated game in the test folder");
        }
        var original=File.ReadAllBytes(game.Scene);
        string digest=game.Capture().Digest;
        using var limit=new CancellationTokenSource(TimeSpan.FromMinutes(4));
        var token=limit.Token;
        int diagnostics=0,compilerErrors=0;
        void Observe(string message)
        {
            if (message.Contains("SECRET_TEST_LINE")) Interlocked.Increment(ref diagnostics);
            else if (message.StartsWith("Export check failed during Scripts (0x",StringComparison.Ordinal) &&
                !message.Contains(game.Root,StringComparison.OrdinalIgnoreCase)) Interlocked.Increment(ref compilerErrors);
            else Console.Error.WriteLine(message);
        }
        await using var agent=await McpClient.CreateAsync(new StdioClientTransport(new()
        {
            Name="Game export", Command="dotnet", Arguments=[..args,"--validation","--check",Path.Combine(output,"Review")],
            StandardErrorLines=Observe
        }),cancellationToken:token);
        var names=(await agent.ListToolsAsync(cancellationToken:token)).Select(t=>t.Name).ToHashSet();
        Require(names.Contains("studio_export_info") && names.Contains("studio_export_game") &&
            names.Contains("studio_frame") && !names.Contains("studio_script_source") &&
            !names.Contains("studio_project_status") && !names.Contains("studio_build_scripts") &&
            !names.Contains("studio_write_script") && !names.Contains("studio_create_script") &&
            !names.Contains("play_load_level") && !names.Contains("scene_save_copy") && !names.Contains("studio_open_copy"),
            "Game export unexpectedly granted other permissions");

        int calls=0;
        async Task<JsonElement> Call(string name,Dictionary<string,object?>? values=null,bool reject=false)
        {
            ++calls;
            var result=await agent.CallToolAsync(name,values,cancellationToken:token);
            string detail=string.Join(" ",result.Content.OfType<TextContentBlock>().Select(block=>block.Text));
            Require((result.IsError==true)==reject,name+" returned the wrong status. "+detail);
            if (reject)
            {
                Require(!detail.Contains("SECRET_TEST_LINE") && !detail.Contains(game.Root,StringComparison.OrdinalIgnoreCase),
                    "A failed export returned a private build diagnostic");
                return default;
            }
            return result.StructuredContent!.Value;
        }
        static string Read(JsonElement json,string key)=>json.GetProperty(key).GetString()!;
        static Dictionary<string,object?> Request(JsonElement plan)=>new()
        {
            ["revision"]=Read(plan,"revision"),["sources"]=Read(plan,"sources")
        };
        var first=await Call("studio_export_info");
        Require(Read(first,"sources")==digest && !first.GetProperty("modified").GetBoolean() &&
            !first.TryGetProperty("files",out _) && Read(first,"name")==game.Name,"Bad export plan");
        var playing=await Call("play_begin",new(){["revision"]=Read(first,"revision")});
        await Call("studio_export_info",reject:true);
        await Call("studio_export_game",Request(first),true);
        var stopped=await Call("play_end",new(){["revision"]=Read(playing,"revision")});
        await Call("scene_rename",new(){["revision"]=Read(stopped,"revision"),["id"]="1",["name"]="Saved only in export Ω"});
        var live=await Call("studio_export_info");
        Require(live.GetProperty("modified").GetBoolean(),"Studio did not identify unsaved edits");
        await Call("studio_export_game",Request(first),true);
        var stale=Request(live);
        stale["sources"]="changed";
        await Call("studio_export_game",stale,true);
        Require(!Directory.Exists(game.ExportFolder),"Stale export created a folder");

        var file=game.ReadScript("Scripts/Rotor.cs");
        var bad=game.WriteScript(file.Path,file.Digest,file.Text+"\n#error SECRET_TEST_LINE\n");
        var broken=await Call("studio_export_info");
        await Call("studio_export_game",Request(broken),true);
        game.WriteScript(file.Path,bad.Digest,file.Text);
        Require(!Directory.EnumerateFileSystemEntries(game.ExportFolder).Any() &&
            game.Capture().Digest==digest,"Failed compiler output reached the build folder");

        string? last=null,prior=null;
        for (int i=0;i<2;++i)
        {
            var receipt=await Call("studio_export_game",Request(live));
            File.WriteAllText(Path.Combine(output,$"Export{i}.json"),receipt.GetRawText());
            string relative=Read(receipt,"directory");
            string folder=Path.GetFullPath(Path.Combine(game.Root,relative));
            string checksum=Convert.ToHexStringLower(SHA256.HashData(File.ReadAllBytes(Path.Combine(folder,"Game.cosmicbuild"))));
            Require(!Path.IsPathFullyQualified(relative) && folder!=last && Path.GetDirectoryName(folder)==game.ExportFolder &&
                File.Exists(Path.Combine(folder,"Play.exe")) && Read(receipt,"sources")==digest &&
                Read(receipt,"revision")==Read(live,"revision") && Read(receipt,"manifest")==checksum &&
                (prior==null || prior==checksum) && !receipt.TryGetProperty("verification",out _),
                "A game export overwrote a build or changed the bundle");
            using var published=new Project(Path.Combine(folder,"Assets/Game.scene.json"),catalogFile:Path.Combine(folder,"Assets/Game.assets.json"));
            Require(published.Find(1).Name=="Saved only in export Ω","MCP exported another scene");
            prior=checksum;
            last=folder;
        }
        await Call("scene_undo",new(){["revision"]=Read(live,"revision")});
        var result=await Call("studio_export_info");
        Require(!result.GetProperty("modified").GetBoolean() && File.ReadAllBytes(game.Scene).SequenceEqual(original) &&
            Directory.EnumerateDirectories(game.ExportFolder).Count()==2 && game.Capture().Digest==digest,
            "Export changed project contents or undo history");
        Require(Volatile.Read(ref diagnostics)==0,"A compiler diagnostic escaped over standard error");
        Require(Volatile.Read(ref compilerErrors)==1,"The check transcript missed the failed compiler phase");
        Console.WriteLine($"Game export permissions, compiler failure, live scene and two matching builds passed in {calls} calls");
    }
}
