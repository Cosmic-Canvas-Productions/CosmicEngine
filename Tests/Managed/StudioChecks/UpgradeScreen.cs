using Cosmic.Tools;
using ModelContextProtocol.Client;
using ModelContextProtocol.Protocol;
using System.Text.Json;

namespace Cosmic.StudioChecks;

internal static partial class Checks
{
    private static async Task TestUpgradeScreen(string kit,string target,string output)
    {
        if (Directory.Exists(output)) throw new IOException("Use a new check directory.");
        Directory.CreateDirectory(output);
        using var limit=new CancellationTokenSource(TimeSpan.FromMinutes(6));
        var cancel=limit.Token;
        string entry=Path.Combine(kit,"bin","Cosmic.Studio","release","Cosmic.Studio.dll");
        string? fingerprint=null,scriptDigest=null;
        for (int pass=1;pass<=2;pass++)
        {
            await using var client=await McpClient.CreateAsync(new StdioClientTransport(new()
            {
                Name="Copy and publish",Command="dotnet",Arguments=[entry,"--project",target,"--trust-project",
                    "--stdio","--allow-project-authoring","--allow-project-export","--no-user-packages",
                    "--profile",Path.Combine(output,"Profile"),"--cache",Path.Combine(output,"Cache"),
                    "--raster","--check",Path.Combine(output,"Studio"+pass)],
                StandardErrorLines=Console.Error.WriteLine
            }),cancellationToken:cancel);
            async Task<JsonElement> Call(string name,Dictionary<string,object?>? values=null)
            {
                var response=await client.CallToolAsync(name,values,cancellationToken:cancel);
                Require(response.IsError!=true,name+" failed. "+
                    string.Join(" ",response.Content.OfType<TextContentBlock>().Select(block=>block.Text)));
                return response.StructuredContent!.Value;
            }
            static string Read(JsonElement data,string key)=>data.GetProperty(key).GetString()!;
            async Task<string> Revision()=>Read(await Call("scene_status"),"revision");
            if (pass==2)
            {
                var previous=await Call("studio_screen_source",new(){["name"]="Panel"});
                Require(Read(previous,"fingerprint")==fingerprint,"Reopened screen changed");
            }
            string text=$"""<UI version="1"><Panel id="root" width="{120*pass}" height="80" fill="#397B77"/></UI>""";
            var written=await Call("studio_write_screen",new(){["revision"]=await Revision(),["name"]="Panel",
                ["fingerprint"]=fingerprint ?? "absent",["content"]=text});
            fingerprint=Read(written,"fingerprint");
            var published=await Call("studio_publish_screen",new(){["revision"]=await Revision(),["name"]="Panel",
                ["fingerprint"]=fingerprint,["scriptDigest"]=scriptDigest ?? "absent"});
            var digest=Read(published,"digest");
            Require(digest!=scriptDigest,"Published screen did not change");
            scriptDigest=digest;
            var files=await Call("studio_project_status");
            var built=await Call("studio_build_scripts",new(){["revision"]=await Revision(),["sources"]=Read(files,"sources")});
            Require(built.GetProperty("succeeded").GetBoolean(),"Compilation failed. "+built);
            var plan=await Call("studio_export_info");
            var result=await Call("studio_export_game",new(){["revision"]=Read(plan,"revision"),["sources"]=Read(plan,"sources")});
            Require(result.GetProperty("packed").GetBoolean(),"Missing assets in upgraded build");
        }
        Console.WriteLine("Reopened, changed, republished and exported a screen on the new UI API.");
    }
}
