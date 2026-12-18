using Cosmic.Studio;
using Cosmic.Tools;
using ModelContextProtocol.Client;
using ModelContextProtocol.Protocol;
using System.Buffers.Binary;
using System.Diagnostics;
using System.IO;
using System.Security.Cryptography;
using System.Text.Json;

namespace Cosmic.StudioChecks;

internal static partial class Checks
{
    // Run the actual application startup on the STA. The dispatcher must
    // service a close even while dotnet owns the project's build lease.
    private static void CloseDuringStartup(string output,string cache)
    {
        if (Directory.Exists(output)) throw new IOException("Use a new opening test directory");
        Directory.CreateDirectory(output);
        var game=GameWorkspace.Create(Path.Combine(output,"Initial build"),"Initial build",ProjectTemplate.DeskFan);
        var original=game.Capture().Digest;
        var scene=File.ReadAllBytes(game.Scene);
        string lease=Path.Combine(game.Root,".authoring.cosmic-lock");
        string check=Path.Combine(output,"Opening");
        string[] arguments=["--project",game.Manifest,"--trust-project","--check",check,"--cache",cache,"--validation",
            "--profile",Path.Combine(output,"Profile"),"--no-user-packages"];
        int heartbeat=0;
        var timer=new Avalonia.Threading.DispatcherTimer
        {
            Interval=TimeSpan.FromMilliseconds(20)
        };
        long start=Stopwatch.GetTimestamp();
        bool observed=false;
        timer.Tick+=(_,_) =>
        {
            if (File.Exists(lease) && ++heartbeat>=3)
                observed=true;
            if (!observed && Stopwatch.GetElapsedTime(start)<TimeSpan.FromSeconds(15)) return;
            timer.Stop();
            if (Avalonia.Application.Current?.ApplicationLifetime is not
                Avalonia.Controls.ApplicationLifetimes.IClassicDesktopStyleApplicationLifetime lifetime)
                throw new InvalidOperationException("No desktop lifetime during startup");
            lifetime.Shutdown();
        };
        timer.Start();
        int code=Cosmic.Studio.Program.Launch(arguments);
        timer.Stop();
        Require(code==0 && observed && !File.Exists(lease) && !File.Exists(Path.Combine(check,"Studio.png")) &&
            !File.Exists(Path.Combine(game.Cache,"ScriptBuilds","Accepted.json")),
            "Initial build could not be interrupted cleanly");
        Require(game.Capture().Digest==original && File.ReadAllBytes(game.Scene).AsSpan().SequenceEqual(scene),
            "Canceled opening changed project sources or its scene");
        using var retrySource=new ScriptSource(game.AssemblyPath,deferred:true);
        using var reopened=retrySource.Open(game.Scene,game.Assets,null);
        var after=new SceneTools(reopened,null,null,reopened.Actions,null,retrySource);
        var result=game.Start(after).GetAwaiter().GetResult();
        Require(result.Succeeded && !result.Cached,"Failed to rebuild after closing during startup. "+result.Issue);
        Console.WriteLine("Responsive startup, cancellation, unchanged sources, lease release and clean rebuild passed.");
    }

    // One window stays alive while another project starts. Use the same
    // arguments as a trusted project launcher with its own status and transport.
    private sealed record StartupResult(string Stage,double ConnectedMs,double StateMs,double ImageMs,
        int Objects,string FrameSha256,long CacheBytes);

    private static async Task Startup(string root,string bin,string output,bool isolated,bool faults)
    {
        if (Directory.Exists(output)) throw new IOException("Use a new startup test directory");
        Directory.CreateDirectory(output);
        string entry=Path.Combine(bin,"Cosmic.Studio",Cosmic.Tools.GameWorkspace.HostConfiguration,"Cosmic.Studio.dll");
        string scene=Path.Combine(root,"Samples","Games","Relay","Assets","Game.scene.json");
        string assets=Path.Combine(root,"Samples","Games","Orbit","Orbit.assets.json");
        string script=Path.Combine(bin,"Relay",Cosmic.Tools.GameWorkspace.HostConfiguration,"Relay.dll");
        string cache=Path.Combine(output,"Shared cache Ω");
        var game=GameWorkspace.Create(Path.Combine(output,"Desk fan & Σ"),"Desk fan",ProjectTemplate.DeskFan);
        string[] relay=["--scene",scene,"--catalog",assets,"--scripts",script,"--reload-scripts"];
        string[] parent=[..relay,"--cache",cache];
        string[] project=["--project",game.Manifest,"--trust-project"];

        var origin=Options.Read([..parent,"--stdio","--save-directory",output]);
        Require(!origin.LocalSoundOutput && Options.Read(parent).LocalSoundOutput &&
            !Options.Read([..parent,"--check",Path.Combine(output,"Offline")]).LocalSoundOutput,
            "Only an interactive launch should open a local audio device");
        var next=StartRequest.Next(origin,false);
        Require(Path.GetFileName(next.FileName)=="Cosmic.Studio.exe" && !next.UseShellExecute &&
            next.ArgumentList.SequenceEqual(["--start"]),"Unexpected child flags or permissions");
        var projectSource=Options.Read([..project,"--stdio","--allow-project-copies","--allow-project-authoring"]);
        Require(projectSource.Cache==game.ViewCache && projectSource.LaunchCache==null &&
            StartRequest.Next(projectSource,false).ArgumentList.SequenceEqual(["--start"]),
            "An implicit cache or MCP permissions escaped the project");
        string[] shared=[..project,"--cache",cache];
        var explicitCache=Options.Read([..shared,"--stdio","--allow-project-authoring"]);
        Require(explicitCache.LaunchCache==cache &&
            StartRequest.Next(explicitCache,true).ArgumentList.SequenceEqual(["--start","--safe-mode"]),
            "Recovery start propagated trust or project-specific state");
        using var limit=new CancellationTokenSource(TimeSpan.FromMinutes(6));
        var token=limit.Token;
        List<StartupResult> rows=[];
        string? Blob(string path)
        {
            if (!Directory.Exists(path)) return null;
            return Directory.EnumerateFiles(path,"vk-*.cache").SingleOrDefault();
        }
        // Verify the file envelope independently. The Vulkan payload is
        // opaque. Only a driver can produce, validate and reuse that data.
        static void Validate(string path)
        {
            using var file=new FileStream(path,FileMode.Open,FileAccess.Read,FileShare.Read|FileShare.Delete);
            Require(file.Length is >64 and <=134217760,"Unexpected pipeline file size");
            Span<byte> header=stackalloc byte[32];
            file.ReadExactly(header);
            Require(header[..8].SequenceEqual("COSPSO\u0001\0"u8) &&
                BinaryPrimitives.ReadUInt32LittleEndian(header[12..])==IntPtr.Size &&
                BinaryPrimitives.ReadInt64LittleEndian(header[16..])==file.Length-32,"Invalid pipeline file header");
            ulong hash=14695981039346656037ul;
            Span<byte> page=stackalloc byte[16384];
            int n;
            while ((n=file.Read(page))>0)
                for (int i=0;i<n;++i) hash=unchecked((hash^page[i])*1099511628211ul);
            Require(hash==BinaryPrimitives.ReadUInt64LittleEndian(header[24..]),"Invalid pipeline checksum");
        }
        async Task<McpClient> Open(string stage,string[] arguments,int count,string cacheDirectory)
        {
            long start=Stopwatch.GetTimestamp();
            double Elapsed()=>Stopwatch.GetElapsedTime(start).TotalMilliseconds;
            var client=await McpClient.CreateAsync(new StdioClientTransport(new()
            {
                Name="Studio startup "+stage,Command="dotnet",Arguments=[entry,..arguments,"--stdio","--validation",
                    "--check",Path.Combine(output,stage)],StandardErrorLines=Console.Error.WriteLine
            }),cancellationToken:token);
            try
            {
                double handshake=Elapsed();
                var result=await client.CallToolAsync("studio_status",cancellationToken:token);
                double stateMs=Elapsed();
                var status=result.StructuredContent!.Value;
                var state=status.GetProperty("state");
                Require(state.GetProperty("objectCount").GetInt32()==count && !state.GetProperty("playing").GetBoolean() &&
                    !status.GetProperty("failed").GetBoolean() && !status.GetProperty("modified").GetBoolean(),
                    "Wrong startup state "+status);
                var frame=await client.CallToolAsync("studio_frame",new Dictionary<string,object?>
                {
                    ["revision"]=state.GetProperty("revision").GetString(),["view"]=status.GetProperty("view").GetString()
                },cancellationToken:token);
                var image=frame.Content.OfType<ImageContentBlock>().Single().DecodedData;
                double imageMs=Elapsed();
                string digest=Convert.ToHexString(SHA256.HashData(image.Span));
                var blob=Blob(cacheDirectory);
                if (blob!=null) Validate(blob);
                var row=new StartupResult(stage,handshake,stateMs,imageMs,count,digest,blob==null?0:new FileInfo(blob).Length);
                rows.Add(row);
                Console.WriteLine(JsonSerializer.Serialize(row));
                File.WriteAllBytes(Path.Combine(output,stage+".png"),image.ToArray());
                if (count==94)
                {
                    var scripts=await client.CallToolAsync("scene_script_types",cancellationToken:token);
                    Require(scripts.StructuredContent!.Value.GetProperty("scripts").GetArrayLength()>0,
                        "New project did not load the compiled component");
                }
                return client;
            }
            catch { await client.DisposeAsync(); throw; }
        }
        await using (var owner=await Open("Initial",parent,126,cache))
        {
            void Running()=>Require(!token.IsCancellationRequested,"Studio session timed out");
            string? snapshot=Blob(cache);
            DateTime? timestamp=snapshot==null ? null : File.GetLastWriteTimeUtc(snapshot);
            string[] child=isolated ? project : shared;
            string dir=isolated ? game.ViewCache : cache;
            await using (var fan=await Open("Created",child,94,dir)) Running();
            if (!isolated) Require(!Directory.Exists(game.ViewCache),"Unexpected project-local pipeline store");
            await using (var again=await Open("Reopened",child,94,dir)) Running();
            Require(rows[1].FrameSha256==rows[2].FrameSha256,"Reopened project changed pixels");
            await using (var repeat=await Open("Second",parent,126,cache)) Running();
            Require(rows[0].FrameSha256==rows[3].FrameSha256,"Shared cache changed Relay pixels");
            var live=await owner.CallToolAsync("studio_status",cancellationToken:token);
            Require(live.StructuredContent!.Value.GetProperty("displayed").GetBoolean(),"First viewport no longer available");
            if (snapshot!=null)
            {
                Validate(snapshot);
                Console.WriteLine("Store changed by another window "+(File.GetLastWriteTimeUtc(snapshot)!=timestamp));
            }
        }
        if (!isolated && Blob(cache) is { } saved)
        {
            Validate(saved);
            Require(rows[0].CacheBytes>0,"Pipeline cache was written only after exit");
            if (faults)
            {
                string broken=Path.Combine(output,"Damaged");
                Directory.CreateDirectory(broken);
                string payload=Path.Combine(broken,Path.GetFileName(saved));
                File.Copy(saved,payload);
                using (var stream=File.Open(payload,FileMode.Open,FileAccess.ReadWrite))
                {
                    stream.Position=stream.Length-1;
                    int last=stream.ReadByte();
                    stream.Position--;
                    stream.WriteByte((byte)(last^1));
                }
                await using (var repaired=await Open("Recovered",[..relay,"--cache",broken],126,broken))
                    Validate(payload);
                Require(rows[^1].FrameSha256==rows[0].FrameSha256,"Damaged cache changed pixels");
            }
        }
        if (faults)
        {
            // A broken source edit must not delay the viewport indefinitely
            // or let the server observe a partially initialized scene.
            using (var bad=new StreamWriter(new FileStream(Path.Combine(game.Scripts,"Broken.cs"),FileMode.CreateNew,FileAccess.Write)))
                bad.WriteLine("#error Intentional startup failure");
            await using (var old=await Open("LastGood",shared,94,cache))
                Require(rows[^1].FrameSha256==rows[1].FrameSha256,"Fallback build changed the scene");
            string file=Path.Combine(output,"File in the way");
            File.WriteAllText(file,"Keep this file");
            await using (var blocked=await Open("Unwritable",[..relay,"--cache",file],126,file))
                Require(File.ReadAllText(file)=="Keep this file","Replaced a non-cache file");
            Require(rows[^1].FrameSha256==rows[0].FrameSha256,"Cache write failure changed pixels");
        }
        Require(!Directory.EnumerateFiles(output,"vk-*.tmp",SearchOption.AllDirectories).Any(),"Left a temporary pipeline file");
        File.WriteAllText(Path.Combine(output,"Startup.json"),JsonSerializer.Serialize(rows,new JsonSerializerOptions{WriteIndented=true}));
        Console.WriteLine($"Verified {rows.Count} startup paths including a new project with the original session still running.");
    }
}
