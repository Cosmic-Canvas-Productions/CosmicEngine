using Cosmic;
using ModelContextProtocol;
using ModelContextProtocol.Server;
using System.ComponentModel;
using System.Globalization;
using System.Text.Json;

namespace Cosmic.Tools;

internal sealed record LogLine(string Sequence, string Nanoseconds, string Generation, string Tick,
                               string ObjectId, string Script, string Phase, string Level, bool Failed,
                               bool Truncated, string Category, string Message);
internal sealed record LogHistory(Snapshot State, string Next, string Latest, string Missed,
                                  bool More, LogLine[] Records);

internal sealed partial class SceneTools
{
    private static ulong ReadCursor(string? cursor, string prefix)
    {
        if (cursor == null || cursor.Length > prefix.Length+20 || !cursor.StartsWith(prefix,StringComparison.Ordinal) ||
            !ulong.TryParse(cursor.AsSpan(prefix.Length),NumberStyles.None,CultureInfo.InvariantCulture,out ulong value) ||
            cursor != prefix + Number(value))
            throw new McpException("Supply the current token from this host");
        return value;
    }

    // A diagnostic cursor belongs to one host and spans play generations.
    // It is independent of the scene revision so a client can recover the
    // cause of a failed command after the native world has been discarded.
    [McpServerTool(Name = "play_logs", ReadOnly = true, OpenWorld = false, UseStructuredContent = true)]
    [Description("Read the bounded script diagnostic history, including failures from stopped play sessions. Omit cursor for the earliest retained records. Pass next back unchanged to continue. Missed counts overwritten entries. Limit 1 to 32. The call does not clear records or run scripts.")]
    public LogHistory Logs(string? cursor = null, int limit = 16) => Access(() =>
    {
        if (limit is < 1 or > Project.MaxDiagnosticPage) throw new McpException("Limit must be 1 to 32");
        string prefix = session + ".log.";
        ulong after = cursor == null ? 0 : ReadCursor(cursor,prefix);
        Span<DiagnosticEntry> data = stackalloc DiagnosticEntry[limit];
        var page = project.ReadDiagnostics(after,data);
        if (after > page.Latest) throw new McpException("The cursor is ahead of this log");
        var records = new LogLine[page.Count];
        for (int i = 0; i < records.Length; ++i)
        {
            ref readonly var v = ref data[i];
            records[i] = new(Number(v.Sequence),Number(v.Nanoseconds),Number(v.Generation),Number(v.Tick),
                             Number(v.ObjectId),Number(v.Script),v.Phase.ToString(),v.Level.ToString(),
                             v.Failed,v.Truncated,v.Category,v.Message);
        }
        return new LogHistory(Describe(project.State),prefix+Number(page.Next),Number(page.Latest),
                              Number(page.Missed),page.More,records);
    });

    internal void WriteDiagnostics(TextWriter outputStream)
    {
        string? cursor = null;
        while (true)
        {
            var page = Logs(cursor,Project.MaxDiagnosticPage);
            if (page.Records.Length != 0)
                outputStream.WriteLine("Cosmic diagnostics " + JsonSerializer.Serialize(page,JsonSerializerOptions.Web));
            if (!page.More) return;
            cursor = page.Next;
        }
    }
}
