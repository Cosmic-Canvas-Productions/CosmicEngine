using ModelContextProtocol.Client;
using ModelContextProtocol.Protocol;
using System.Diagnostics;
using static Checks.Program;

namespace Checks;

// Retain the process handle for memory samples and verify that EOF
// releases it without an explicit shutdown command or a forced exit.
internal static class McpSoak
{
    internal static async Task WithServer(ProcessStartInfo start, TimeSpan budget,
        Func<McpClient,Process,CancellationToken,Task> run)
    {
        using var server = Process.Start(start) ?? throw new InvalidOperationException("Failed to start the tool host");
        using var timeout = new CancellationTokenSource(budget);
        bool forced = false;
        try
        {
            var transport = new StreamClientTransport(server.StandardInput.BaseStream, server.StandardOutput.BaseStream);
            await using var client = await McpClient.CreateAsync(transport, cancellationToken: timeout.Token);
            await run(client,server,timeout.Token);
        }
        finally
        {
            server.StandardInput.Close();
            if (!server.WaitForExit(10_000))
            {
                forced = true;
                server.Kill();
                server.WaitForExit();
            }
        }
        if (forced) throw new TimeoutException("MCP server did not stop on EOF");
        Check(server.ExitCode == 0, "MCP server did not shut down cleanly");
    }
}
