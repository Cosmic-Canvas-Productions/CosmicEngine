using ModelContextProtocol;
using ModelContextProtocol.Client;
using ModelContextProtocol.Protocol;
using System.Buffers.Binary;
using System.Diagnostics;
using System.Security.Cryptography;
using System.Text.Json;

namespace Cosmic.OrbitChecks;
internal static partial class Checks
{
    // Tests the public protocol in a different process. Do not retain source
    // arguments, document contents, diagnostic text or image bytes in the trace.
    private sealed class AgentDriver(McpClient client,string output,CancellationToken cancel) : IAsyncDisposable
    {
        private readonly List<object> trace=[];
        internal static async Task<AgentDriver> Connect(string command,string[] arguments,string output,CancellationToken cancel)
        {
            var transport=new StdioClientTransport(new()
            {
                Name="Cosmic Studio verification",Command=command,Arguments=arguments,
                StandardErrorLines=line=>
                {
                    Console.Error.WriteLine(line);
                    lock (arguments) File.AppendAllLines(Path.Combine(output,"Host.log"),[line]);
                }
            });
            var client=await McpClient.CreateAsync(transport,cancellationToken:cancel);
            return new(client,output,cancel);
        }
        internal async Task<string[]> Tools()=> (await client.ListToolsAsync(cancellationToken:cancel))
            .Select(t=>t.Name).Order().ToArray();
        private void Record(string tool,double ms,bool failed,int bytes=0,string? sha=null)
        {
            lock(trace) trace.Add(new{tool,ms,failed,bytes,sha});
        }
        internal async Task<JsonElement> Call(string tool,object? args=null,bool reject=false,string? image=null)
        {
            var map=args==null ? null : JsonSerializer.SerializeToElement(args,Json).EnumerateObject()
                .ToDictionary(p=>p.Name,p=>(object?)p.Value);
            long start=Stopwatch.GetTimestamp();
            CallToolResult reply;
            try {reply=await client.CallToolAsync(tool,map,cancellationToken:cancel);}
            catch (Exception e) when (reject && !cancel.IsCancellationRequested && e is McpException or OperationCanceledException)
            {
                Record(tool,Stopwatch.GetElapsedTime(start).TotalMilliseconds,true);
                return default;
            }
            double ms=Stopwatch.GetElapsedTime(start).TotalMilliseconds;
            bool failed=reply.IsError==true;
            var text=reply.Content.OfType<TextContentBlock>().FirstOrDefault()?.Text ?? "";
            if (failed!=reject)
            {
                Record(tool,ms,failed);
                throw new InvalidOperationException(tool+(failed ? " failed · "+text[..Math.Min(text.Length,768)] : " unexpectedly succeeded."));
            }
            if (image==null)
            {
                Record(tool,ms,failed);
                return reply.StructuredContent ?? default;
            }
            var data=reply.Content.OfType<ImageContentBlock>().Single().DecodedData.ToArray();
            Require(data.Length>600 && data[0]==137 && data[1]==80 && BinaryPrimitives.ReadInt32BigEndian(data.AsSpan(16))>=64,
                "Invalid or empty PNG from "+tool);
            string hash=Convert.ToHexString(SHA256.HashData(data));
            File.WriteAllBytes(Path.Combine(output,image+".png"),data);
            Record(tool,ms,false,data.Length,hash);
            return JsonSerializer.Deserialize<JsonElement>(text);
        }
        internal Task<JsonElement> State()=>Call("scene_status");
        internal async Task<string> Revision()=>StringOf(await State(),"revision");
        internal void Save(string name,object value)=>File.WriteAllText(Path.Combine(output,name+".json"),JsonSerializer.Serialize(value,Json));
        internal async ValueTask Stop()
        {
            try {await client.DisposeAsync();}
            finally {Save("Protocol",trace);}
        }
        public ValueTask DisposeAsync()=>Stop();
    }
    private static string StringOf(JsonElement value,string key)=>value.GetProperty(key).GetString() ??
        throw new InvalidDataException("Missing "+key);
}
