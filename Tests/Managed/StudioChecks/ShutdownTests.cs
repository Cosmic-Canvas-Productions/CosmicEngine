using Cosmic.Tools;
using Cosmic.Studio;
using System.IO;
using System.Diagnostics;
using System.Windows;
using System.Windows.Threading;
using ModelContextProtocol.Client;
using ModelContextProtocol.Protocol;

namespace Cosmic.StudioChecks;

internal static partial class Checks
{
    // Use real OS pipes. During a normal user-initiated close, stdin may
    // have a blocked read pending until the client notices our process exit.
    private static int CloseChild(string root,string bin,string output)
    {
        Console.SetOut(Console.Error);
        string scene=Path.Combine(root,"Samples","Games","Relay","Assets","Game.scene.json");
        string catalog=Path.Combine(root,"Samples","Games","Orbit","Orbit.assets.json");
        string dll=Path.Combine(bin,"Relay",Cosmic.Tools.GameWorkspace.HostConfiguration,"Relay.dll");
        var options=new Options(scene,catalog,null,dll,true,null,null,
            Path.Combine(output,"Cache"),Path.Combine(output,"Review"),true,true,false);
        using var source=new ScriptSource(dll);
        using var project=source.Open(scene,catalog,null);
        var tools=new SceneTools(project,null,null,project.Actions,null,source);
        var timer=new DispatcherTimer { Interval=TimeSpan.FromMilliseconds(20) };
        timer.Tick+=(_,_) =>
        {
            if (!File.Exists(Path.Combine(output,"Close.request"))) return;
            timer.Stop();
            lock (tools.Commands) tools.SealSession();
            Console.Error.WriteLine("Closing with MCP connected");
            Application.Current.Shutdown();
        };
        timer.Start();
        return Cosmic.Studio.Program.Run(options,project,tools);
    }

    private static async Task Shutdown(string root,string bin,string output)
    {
        Directory.CreateDirectory(output);
        var start=new ProcessStartInfo(Path.Combine(bin,"Cosmic.StudioChecks",Cosmic.Tools.GameWorkspace.HostConfiguration,"Cosmic.StudioChecks.exe"))
        {
            UseShellExecute=false, CreateNoWindow=true, RedirectStandardInput=true, RedirectStandardOutput=true,
            ArgumentList={"--close-child",root,bin,output}
        };
        using var server=Process.Start(start) ?? throw new InvalidOperationException("Failed to start Studio");
        using var limit=new CancellationTokenSource(TimeSpan.FromSeconds(120));
        var cancel=limit.Token;
        try
        {
            var transport=new StreamClientTransport(server.StandardInput.BaseStream,server.StandardOutput.BaseStream);
            await using var client=await McpClient.CreateAsync(transport,cancellationToken:cancel);
            var result=await client.CallToolAsync("studio_status",cancellationToken:cancel);
            Require(result.IsError!=true,"Studio status failed");
            while (!File.Exists(Path.Combine(output,"Review","Studio.png")))
            {
                Require(!server.HasExited,"Child stopped before the first frame");
                await Task.Delay(20,cancel);
            }
            var startTick=Stopwatch.GetTimestamp();
            using (File.Open(Path.Combine(output,"Close.request"),FileMode.CreateNew)) { }
            if (!server.WaitForExit(15_000))
            {
                server.StandardInput.Close();
                throw new TimeoutException("Closing Studio required an MCP client disconnect");
            }
            Require(server.ExitCode==0,"Studio shutdown failed");
            Console.Error.WriteLine($"Closed Studio with MCP connected in {Stopwatch.GetElapsedTime(startTick).TotalMilliseconds:F2} ms");
        }
        finally
        {
            server.StandardInput.Close();
            if (!server.WaitForExit(10_000)) { server.Kill(); server.WaitForExit(); }
        }
    }
}
