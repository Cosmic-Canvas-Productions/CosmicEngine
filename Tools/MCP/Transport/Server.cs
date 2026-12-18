using ModelContextProtocol.Server;
using System.Runtime.CompilerServices;

[assembly: InternalsVisibleTo("Cosmic.Tools")]
[assembly: InternalsVisibleTo("Cosmic.MCP")]
[assembly: InternalsVisibleTo("Cosmic.Studio")]
[assembly: InternalsVisibleTo("Cosmic.StudioChecks")]

namespace Cosmic.Tools;

internal static class StdioHost
{
    // Construct the transport after the session has fixed its permissions.
    // Studio supplies the same session and any authorized editor tools.
    internal static async Task Serve(this SceneTools session, bool diagnostics,
        CancellationToken cancellationToken = default, IEnumerable<McpServerTool>? extra = null,
        Action<McpServerOptions>? configure=null)
    {
        var options = session.ServerOptions(diagnostics, extra);
        configure?.Invoke(options);
        await using var server = McpServer.Create(new StdioServerTransport(options), options);
        await server.RunAsync(cancellationToken);
    }
}
