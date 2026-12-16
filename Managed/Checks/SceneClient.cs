using ModelContextProtocol.Client;
using ModelContextProtocol.Protocol;
using System.Security.Cryptography;
using System.Text.Json;
using static Checks.Program;

namespace Checks;

// Drive a real MCP server. Keep one revision for all pages and calls.
// Multiple tests may attach distinct clients to their own local projects.
internal sealed class SceneClient : IAsyncDisposable
{
    private readonly McpClient client;
    private readonly CancellationToken token;
    internal string Revision { get; private set; } = "";
    internal int Calls { get; private set; }

    private SceneClient(McpClient client, CancellationToken token) => (this.client,this.token)=(client,token);

    internal static async Task<SceneClient> Connect(string command, string[] arguments, CancellationToken token,
        bool gameState=false,bool levels=false,bool? observed=null,bool ui=false)
    {
        var client = await McpClient.CreateAsync(new StdioClientTransport(new()
        {
            Name="Cosmic integration", Command=command, Arguments=arguments,
            StandardErrorLines=Console.Error.WriteLine
        }),cancellationToken:token);
        var scene = new SceneClient(client,token);
        try
        {
            var tools = await client.ListToolsAsync(cancellationToken:token);
            bool Option(string value) => arguments.Contains(value);
            McpChecks.Inventory(tools.Select(t=>t.Name),scripts:Option("--scripts"),catalog:Option("--catalog"),
                library:Option("--library"),preview:Option("--preview"),copies:Option("--save-directory"),
                replay:Option("--replay"),observations:observed ?? Option("--scripts"),diagnostics:Option("--diagnostics"),
                reload:Option("--reload-scripts"),checkpoints:Option("--checkpoint-slot"),
                write:Option("--allow-checkpoint-writes"),gameState:gameState,levels:levels,ui:ui);
            await scene.Refresh();
            return scene;
        }
        catch
        {
            await client.DisposeAsync();
            throw;
        }
    }

    private async Task<CallToolResult> Send(string name, Dictionary<string,object?>? values)
    {
        ++Calls;
        return await client.CallToolAsync(name,values,cancellationToken:token);
    }

    internal async Task<JsonElement> Call(string name, Dictionary<string,object?>? values=null)
    {
        var result = await Send(name,values);
        if (result.IsError==true || result.StructuredContent==null)
            throw new Exception(name+" failed. "+string.Join(" ",result.Content.OfType<TextContentBlock>().Select(t=>t.Text)));
        return result.StructuredContent.Value;
    }

    internal async Task ExpectFailure(string name, Dictionary<string,object?> values) =>
        Check((await Send(name,values)).IsError==true,"Expected rejection of "+name);

    private static string Stamp(JsonElement state) => state.GetProperty("revision").GetString()!;
    internal async Task<JsonElement> Refresh()
    {
        var state = await Call("scene_status");
        Revision = Stamp(state);
        return state;
    }

    internal async Task<JsonElement> Change(string name, Dictionary<string,object?>? values=null)
    {
        values ??= [];
        values.Add("revision",Revision);
        var result = await Call(name,values);
        Revision = Stamp(result.TryGetProperty("state",out var state) ? state : result);
        return result;
    }

    internal async Task<JsonElement> Objects()
    {
        List<JsonElement> objects = [];
        HashSet<string> ids = [];
        int total = -1;
        do
        {
            var page = await Call("scene_list",new() { ["offset"]=objects.Count, ["limit"]=64 });
            var state = page.GetProperty("state");
            int count = state.GetProperty("objectCount").GetInt32();
            if (total<0) total = count;
            var rows = page.GetProperty("objects");
            Check(Stamp(state)==Revision && count==total && rows.GetArrayLength()==Math.Min(64,total-objects.Count),
                  "Inconsistent scene snapshot");
            foreach (var row in rows.EnumerateArray())
            {
                Check(ids.Add(row.GetProperty("id").GetString()!),"Duplicate object in paged scene");
                objects.Add(row);
            }
        }
        while (objects.Count<total);
        return JsonSerializer.SerializeToElement(objects);
    }

    internal async Task<Dictionary<string,JsonElement>> Watch(string id, string script)
    {
        var result = await Call("play_observe",new() { ["revision"]=Revision, ["id"]=id, ["script"]=script });
        Check(Stamp(result.GetProperty("state"))==Revision,"Observation advanced the clock");
        return result.GetProperty("fields").EnumerateArray()
            .ToDictionary(f=>f.GetProperty("name").GetString()!,f=>f.GetProperty("value"));
    }

    internal async Task<string> Preview(string file, bool repeated=false)
    {
        var image = await Send("scene_preview",new() { ["revision"]=Revision });
        string message = image.Content.OfType<TextContentBlock>().Single().Text;
        Check(image.IsError!=true && Stamp(JsonSerializer.Deserialize<JsonElement>(message))==Revision &&
              image.Meta?["cosmic/previewCacheHit"]?.GetValue<bool>()==repeated,"Unexpected preview. "+message);
        byte[] png = image.Content.OfType<ImageContentBlock>().Single().DecodedData.ToArray();
        await File.WriteAllBytesAsync(file,png,token);
        return Convert.ToHexString(SHA256.HashData(png));
    }

    public ValueTask DisposeAsync() => client.DisposeAsync();
}
