using Cosmic.Tools;
using ModelContextProtocol.Client;
using ModelContextProtocol.Protocol;
using System.IO;
using System.Security.Cryptography;
using System.Text.Json;

namespace Cosmic.StudioChecks;

internal static partial class Checks
{
    private sealed record StudioGame(GameWorkspace Workspace,string[] Arguments,string Folder)
    {
        internal static async Task<StudioGame> Create(string template,string output,string? entry,string? cache,string? config)
        {
            if (Directory.Exists(output)) throw new IOException("Choose a new test directory");
            Directory.CreateDirectory(output);
            GameWorkspace game;
            string[] args;
            if (config==null)
            {
                var starter=GameStarter.Find(template);
                game=await starter.Create(Path.Combine(output,starter.Name+" & Θ"),starter.Name,CancellationToken.None);
                args=[entry!,"--project",game.Manifest,"--trust-project","--cache",cache!,"--stdio"];
            }
            else
            {
                var profile=JsonSerializer.Deserialize<JsonElement>(File.ReadAllText(config))
                    .GetProperty("mcpServers").GetProperty("cosmic");
                args=profile.GetProperty("args").Deserialize<string[]>()!;
                Require(profile.GetProperty("command").GetString()=="dotnet" && args.Length==7 &&
                    Path.IsPathFullyQualified(args[0]) && Path.GetFileName(args[0])=="Cosmic.Studio.dll" &&
                    args[1]=="--project" && args[3]=="--trust-project" && args[4]=="--cache" &&
                    Path.IsPathFullyQualified(args[5]) && args[6]=="--stdio","Unexpected game launch flags");
                game=GameWorkspace.Open(args[2]);
                Require(Path.GetFullPath(game.Root).StartsWith(Path.GetDirectoryName(output)!+Path.DirectorySeparatorChar,
                    StringComparison.OrdinalIgnoreCase),"Only run a generated game in the test folder");
            }
            return new(game,args,output);
        }

        internal string[] ExportArguments(string? config)
        {
            string[] writer=[..Arguments,"--allow-project-export"];
            if (config==null) return writer;
            var profile=JsonSerializer.Deserialize<JsonElement>(File.ReadAllText(config))
                .GetProperty("mcpServers").GetProperty("cosmic");
            var arguments=profile.GetProperty("args").Deserialize<string[]>()!;
            Require(profile.GetProperty("command").GetString()=="dotnet" && arguments.SequenceEqual(writer),
                "The installed export configuration changed the project, cache or permissions");
            return arguments;
        }

        internal async Task<McpClient> Start(CancellationToken token)=>await McpClient.CreateAsync(new StdioClientTransport(new()
        {
            Name=Workspace.Name, Command="dotnet", Arguments=[..Arguments,"--validation","--check",Path.Combine(Folder,"Review")],
            StandardErrorLines=Console.Error.WriteLine
        }),cancellationToken:token);
    }

    private sealed class GameSession(McpClient agent,string output,CancellationToken token)
    {
        private JsonElement state;
        internal int Calls { get; private set; }
        internal int Count=>state.GetProperty("objectCount").GetInt32();
        internal string Revision=>state.GetProperty("revision").GetString()!;

        internal async Task Begin(params string[] required)
        {
            var names=(await agent.ListToolsAsync(cancellationToken:token)).Select(t=>t.Name).ToHashSet();
            Require(names.Contains("scene_bounds") && names.Contains("play_physics") && names.Contains("play_observe") &&
                !names.Contains("studio_write_script") && !names.Contains("play_load_level") && !names.Contains("scene_save_copy") && required.All(names.Contains),
                "Game did not run with the default scene permissions");
            state=await Call("scene_status");
        }

        private async Task<CallToolResult> Send(string name,Dictionary<string,object?>? values=null)
        {
            ++Calls;
            var result=await agent.CallToolAsync(name,values,cancellationToken:token);
            if (result.IsError==true) throw new InvalidOperationException(name+" failed. "+
                string.Join(" ",result.Content.OfType<TextContentBlock>().Select(block=>block.Text)));
            return result;
        }
        internal async Task<JsonElement> Call(string name,Dictionary<string,object?>? values=null)=>
            (await Send(name,values)).StructuredContent!.Value;

        internal async Task Change(string name,Dictionary<string,object?>? values=null)
        {
            values??=[];
            values.Add("revision",Revision);
            state=await Call(name,values);
        }

        internal async Task<Dictionary<string,JsonElement>> ReadFields(string id,string script)
        {
            var reply=await Call("play_observe",new(){ ["id"]=id,["script"]=script,["revision"]=Revision });
            Require(reply.GetProperty("state").GetProperty("revision").GetString()==Revision,"Unrequested tick");
            return reply.GetProperty("fields").EnumerateArray().ToDictionary(
                field=>field.GetProperty("name").GetString()!,field=>field.GetProperty("value"));
        }

        internal async Task<string> HashWorld()
        {
            int rows=Count;
            var objects=new List<JsonElement>(rows);
            var display=new Dictionary<string,bool>(rows,StringComparer.Ordinal);
            ulong hash=14695981039346656037;
            for (int i=0;i<rows;i+=64)
            {
                var page=await Call("scene_list",new(){["offset"]=i,["limit"]=64});
                Require(page.GetProperty("state").GetProperty("revision").GetString()==Revision &&
                    page.GetProperty("objects").GetArrayLength()==Math.Min(64,rows-i),"Object page drift");
                foreach (var item in page.GetProperty("objects").EnumerateArray())
                {
                    objects.Add(item);
                    display.Add(item.GetProperty("id").GetString()!,item.GetProperty("visibleInHierarchy").GetBoolean());
                }
            }

            // Parents can appear after their children or on another page.
            // Reconstruct the two visibility flags independently from MCP.
            foreach (var item in objects)
            {
                string parent=item.GetProperty("parent").GetString()!;
                uint hidden=item.GetProperty("visible").GetBoolean() ? 0u : 1u;
                if (parent!="0" && !display[parent]) hidden|=2;
                Require((hidden==0)==item.GetProperty("visibleInHierarchy").GetBoolean(),"Display inheritance drift");
                var matrix=item.GetProperty("world");
                Require(matrix.GetArrayLength()==16,"Missing world pose");
                foreach (var v in matrix.EnumerateArray())
                    hash=unchecked((hash^BitConverter.SingleToUInt32Bits(v.GetSingle()))*1099511628211);
                if (hidden!=0) hash=unchecked((hash^(0x56495300u|hidden))*1099511628211);
            }
            return hash.ToString("x16");
        }
        internal async Task<string> Capture(string file)
        {
            var status=await Call("studio_status");
            string? view=status.GetProperty("view").GetString();
            // The first presented frame may include cold graphics pipeline startup.
            var readyAt=System.Diagnostics.Stopwatch.StartNew();
            while (!status.GetProperty("displayed").GetBoolean() && !status.GetProperty("failed").GetBoolean() &&
                   readyAt.Elapsed<TimeSpan.FromSeconds(70))
            {
                await Task.Delay(TimeSpan.FromMilliseconds(250),token);
                status=await Call("studio_status");
                Require(status.GetProperty("view").GetString()==view,"Game view changed during paused capture");
            }
            Require(status.GetProperty("displayed").GetBoolean() && !status.GetProperty("failed").GetBoolean(),
                $"Frame {file} did not reach the display for revision {Revision}, view {view}.");
            var response=await Send("studio_frame",new(){["revision"]=Revision,["view"]=view});
            var info=JsonSerializer.Deserialize<JsonElement>(response.Content.OfType<TextContentBlock>().Single().Text);
            Require(info.GetProperty("state").GetProperty("revision").GetString()==Revision &&
                info.GetProperty("view").GetString()==view,"Received a different frame");
            byte[] png=response.Content.OfType<ImageContentBlock>().Single().DecodedData.ToArray();
            await File.WriteAllBytesAsync(Path.Combine(output,file+".png"),png,token);
            return Convert.ToHexString(SHA256.HashData(png));
        }
    }
}
