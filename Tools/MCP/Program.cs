using Cosmic.Tools;

try
{
    return await HeadlessSession.Run(args, stdioOnly: true);
}
catch (Exception error)
{
    Console.Error.WriteLine($"Cosmic MCP: {error.Message}");
    return 1;
}
