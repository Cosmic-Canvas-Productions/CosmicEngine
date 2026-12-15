using ModelContextProtocol.Client;
using Cosmic.Tools;
using ModelContextProtocol.Protocol;
using System.IO;
using System.Security.Cryptography;
using System.Text.Json;

namespace Cosmic.StudioChecks;

internal static partial class Checks
{
    // Reconstruct the path identity from the expected itinerary and the
    // matrices returned over MCP. This never calls the runtime digest API.
    private static string RouteDigest(string pose,ulong total)
    {
        if (total<60) return pose;
        static ulong Word(ulong chain,ulong value)=>unchecked((chain^value)*1099511628211);
        static ulong Enter(ulong chain,uint id,ulong tick)=>Word(Word(Word(chain,id),tick),1);
        ulong visits=Enter(0,1,60);
        if (total>=180) visits=Enter(visits,0,180);
        return Word(Word(Convert.ToUInt64(pose,16),0x4c4556454cul),visits).ToString("x16");
    }

    private static async Task<string> ExportRoute(StudioGame launch,string output,CancellationToken cancel)
    {
        var game=launch.Workspace;
        string folder=Path.GetDirectoryName(game.Scene)!;
        string registry=Path.Combine(folder,"Game.levels.json");
        string level=Path.Combine(folder,"Levels","1.scene.json");
        var index=File.ReadAllBytes(registry);
        var second=File.ReadAllBytes(level);
        var home=File.ReadAllBytes(game.Scene);
        string code=game.Capture().Digest;
        using var all=IncrementalHash.CreateHash(HashAlgorithmName.SHA256);
        all.AppendData("Cosmic.Export.Levels.1"u8);
        all.AppendData(Convert.FromHexString(code));
        all.AppendData(SHA256.HashData(index));
        all.AppendData(SHA256.HashData(second));
        string expected=Convert.ToHexString(all.GetHashAndReset());
        await using var agent=await launch.Start(cancel);
        var names=(await agent.ListToolsAsync(cancellationToken:cancel)).Select(t=>t.Name).ToHashSet();
        Require(names.Contains("play_levels") && names.Contains("studio_export_info") &&
            names.Contains("studio_export_game") && !names.Contains("play_load_level") &&
            !names.Contains("scene_save_copy") && !names.Contains("studio_write_script") &&
            !names.Contains("studio_build_scripts"),"Unexpected export permissions");
        int calls=0;
        async Task<JsonElement> Query(string name,Dictionary<string,object?>? values=null,bool reject=false)
        {
            ++calls;
            var reply=await agent.CallToolAsync(name,values,cancellationToken:cancel);
            string message=string.Join(" ",reply.Content.OfType<TextContentBlock>().Select(block=>block.Text));
            Require((reply.IsError==true)==reject,name+" returned the wrong status. "+message);
            Require(!message.Contains(game.Root,StringComparison.OrdinalIgnoreCase) &&
                !message.Contains("1.scene.json",StringComparison.OrdinalIgnoreCase),
                "A private level path escaped in an export receipt");
            return reject ? default : reply.StructuredContent!.Value;
        }
        static string Read(JsonElement data,string key)=>data.GetProperty(key).GetString()!;
        const string inspect="studio_export_info",publish="studio_export_game";
        var first=await Query(inspect);
        string revision=Read(first,"revision");
        Require(Read(first,"sources")==expected && !first.GetProperty("modified").GetBoolean() &&
            first.GetProperty("levels").GetInt32()==1,"The plan omitted a scene, the index or project scripts");
        var request=new Dictionary<string,object?> { ["revision"]=revision,["sources"]=expected };

        try
        {
            File.AppendAllText(level," ");
            var changed=await Query(inspect);
            Require(Read(changed,"revision")==revision && Read(changed,"sources")!=expected,
                "Editing a level did not invalidate the export plan");
            await Query(publish,request,true);
            File.WriteAllBytes(level,[]);
            await Query(inspect,reject:true);
        }
        finally { File.WriteAllBytes(level,second); }
        try
        {
            File.AppendAllText(registry," ");
            await Query(inspect,reject:true);
            await Query(publish,request,true);
        }
        finally { File.WriteAllBytes(registry,index); }
        Require(!Directory.Exists(game.ExportFolder) ||
            !Directory.EnumerateFileSystemEntries(game.ExportFolder).Any(),"A stale route reached Builds");

        var plan=await Query(inspect);
        Require(Read(plan,"sources")==expected && Read(plan,"revision")==revision,
            "Restoring the same sources did not restore the plan");
        var receipt=await Query(publish,request);
        string relative=Read(receipt,"directory");
        string root=Path.GetFullPath(relative,game.Root);
        Require(relative=="Builds/"+Path.GetFileName(root) && Path.GetDirectoryName(root)==game.ExportFolder &&
            !File.GetAttributes(root).HasFlag(FileAttributes.ReparsePoint) &&
            Read(receipt,"revision")==revision && Read(receipt,"sources")==expected &&
            !receipt.TryGetProperty("verification",out _),"Wrong route or local diagnostics in receipt");
        string manifest=Path.Combine(root,"Game.cosmicbuild");
        string digest=Convert.ToHexStringLower(SHA256.HashData(File.ReadAllBytes(manifest)));
        Require(Read(receipt,"manifest")==digest && File.Exists(Path.Combine(root,"Play.exe")) &&
            Directory.GetFiles(root,"*",SearchOption.AllDirectories).Length==receipt.GetProperty("files").GetInt32(),
            "Invalid route export");
        var packed=JsonSerializer.Deserialize<JsonElement>(File.ReadAllBytes(Path.Combine(root,"Assets","Game.levels.json")));
        string hash=Read(packed.GetProperty("levels")[0],"sha256");
        Require(packed.GetProperty("levels").GetArrayLength()==1 &&
            hash.Equals(Convert.ToHexString(SHA256.HashData(second)),StringComparison.OrdinalIgnoreCase) &&
            File.ReadAllBytes(Path.Combine(root,"Assets","Levels","1.scene.json")).AsSpan().SequenceEqual(second),
            "An exported scene differs from its pinned source");
        Require(File.ReadAllBytes(game.Scene).AsSpan().SequenceEqual(home) &&
            File.ReadAllBytes(registry).AsSpan().SequenceEqual(index) &&
            File.ReadAllBytes(level).AsSpan().SequenceEqual(second) && game.Capture().Digest==code,
            "Export changed project sources");
        File.WriteAllText(Path.Combine(output,"Build.json"),receipt.GetRawText());
        Console.WriteLine($"Shift export passed {calls} calls, source pinning, changed level, empty file, stale index and recovery");
        return root;
    }
}
