# Finding a script failure

For frame, worker, GPU and memory context around a failed script, use the [shared Studio and MCP engine trace](Phase2A.md#studio-and-mcp). To collect evidence when the game cannot flush its own trace, use the [Windows supervisor](Phase2A.md#local-failure-reports).

When a component fails, Cosmic stops play and restores the authored scene. The project keeps a short log of what happened. It can identify the object, script and tick that failed even when the object’s play instance no longer exists.

## Follow a game from PowerShell

Extract the [Switchyard kit](../build/Cosmic-206/Switchyard-Windows-x64.zip) into a writable folder. In PowerShell, start in that folder. The first command builds the trusted game scripts. The second advances one tick without opening a window. The last command prints the messages separately.

```powershell
$game = Join-Path $PWD 'Switchyard'
.\Project.ps1 -GameDirectory $game -BuildOnly
$reading = .\Project.ps1 -GameDirectory $game -Observe -Diagnostics -ObjectId 1 -Component 5101 -Ticks 1 2> .\Yard.log | ConvertFrom-Json
$reading.state
Get-Content .\Yard.log
```

Look for `Yard ready period=144 manifest=0` on object 1, script 5101, phase `Ready` and tick 0. No dispatch input was sent. The board remains at rest. In a real round the controller also reports dispatch, reset and each delivery. A wrong route is a warning. A missing cart prevents the controller from starting. See the [component](../Samples/Games/Switchyard/Components.cs) and [agent test](../Tests/Managed/Checks/SwitchyardAgent.cs).

To see the same game in the player, run `.\Project.ps1 -GameDirectory $game -Diagnostics`. At exit the player prints one line per record, including failed play. In the headless tools, each diagnostic page is compact JSON on the error stream following `Cosmic diagnostics `. Standard output contains the requested result only after a successful stop. A failed component may also cause ordinary error text on the error stream.

## Write a useful message

```csharp
using Cosmic;

[Script(4201)]
public sealed class Checkpoint : Behaviour
{
    [Expose(1, Minimum = 1, Maximum = 6000)] public int Deadline = 360;
    public override void OnStart(ScriptContext item) =>
        item.Log($"Checkpoint ready with {Deadline} ticks");

    public override void FixedUpdate(ScriptContext item)
    {
        if (item.Time.Tick == (ulong)Deadline)
            item.Log("Time is up", LogLevel.Warning);
    }
}
```

Call `item.Log` during `OnStart`, `OnReady` or `FixedUpdate`. `Info`, `Warning` and `Error` are severity levels. A call to `Log` does not stop play. An exception marks the corresponding record as failed. Use [observations](ScriptComponents.md) for continuously changing values and events for changes worth investigating. Keep private data, credentials and large payloads out of messages.

The [C# handler](../Engine/Scripting/Diagnostics.cs) accepts text, booleans and values supporting `ISpanFormattable`. Interpolated numbers use invariant culture. The handler writes directly into a fixed buffer. Once it fills, later arguments can be skipped. Avoid side effects inside interpolation. Building a string first, accessing the decoded message or writing to a console can allocate.

## Read the log from MCP

Generate a configuration for a **trusted** client with `.\Project.ps1 -GameDirectory $game -McpConfig -Diagnostics`. A server started without this flag does not offer `play_logs`. Each server owns a separate project. Only a client connected to that server can read its history.

1. Call `play_logs` with `{"limit":8}`. The server starts at the oldest retained record. The default limit is 16. The allowed range is 1 through 32.
2. Keep the returned `next` string unchanged. Supply it as `cursor` on the next call. Continue while `more` is true. When caught up, keep the same cursor for the next event. Calls leave the scene revision unchanged.
3. On a failed edit or play command, read again and inspect `failed`, `phase`, `generation`, `tick`, `objectId` and `script`. Use the response’s `state` to get the current scene revision. A record describes the event when it happened, even if the scene is now in edit mode.
4. A nonzero `missed` means older events were overwritten. Start a new cursor when reconnecting to a new host. Cursors from other sessions and cursors ahead of the log are rejected. Readers never consume one another’s messages.

For example, the [host](../Tools/Authoring/DiagnosticTools.cs) returns sequence, time and large IDs as decimal strings. Treat `next` as an opaque token. A restart loses the ring. Store any evidence you need outside the host while the project is still open.

## Read from the C# host

```csharp
using Cosmic;

static ulong ReadChanges(Project project, ulong after)
{
    Span<DiagnosticEntry> entries = stackalloc DiagnosticEntry[4];
    DiagnosticPage page;
    do
    {
        page = project.ReadDiagnostics(after, entries);
        if (page.Missed != 0) Console.WriteLine($"Missed {page.Missed}");
        foreach (ref readonly var item in entries[..(int)page.Count])
            Console.WriteLine($"{item.Generation} {item.Tick} {item.Phase} {item.Message}");
        after = page.Next;
    } while (page.More);
    return after;
}
```

Start at sequence zero. Reuse the returned number with the same project. Read from outside script callbacks. A page copies records into caller-owned storage. The records stay valid across edits and shutdown. An empty span can poll the counters. Use a nonempty span to make progress through available records. For allocation-sensitive code, pass a 512-byte span to `CopyMessage` and use the returned byte count. The console example deliberately decodes the text.

## What survives a failure

The [native log](../Engine/Core/Diagnostics.hpp) retains 256 records, each with up to 512 UTF-8 bytes of message text. Truncation respects character boundaries and sets `truncated`. Script messages replace embedded zero bytes. Nanoseconds measure elapsed time from project opening in the headless bridge. For game order, use generation and tick. Sequence numbers order messages across plays.

Failed constructors and field assignments use `Bind`. A callback failure names its phase. `Commit` indicates rejected script output, such as a nonfinite transform. `Stop` and `Dispose` identify failures during cleanup. Object or script zero means there is no unique binding for that event. If the same shutdown triggers many failures, the log keeps the first 32 details for each cleanup phase and counts the rest. The primary exception remains the error reported to the caller. A separate flood of messages can still overwrite older records.

The [C bridge](../Engine/Interop/Runtime.h) exposes `cosmic_read_log`. The [callback ABI](../Engine/Interop/ScriptABI.h) borrows its journal only for the current call. A native host resolves the binding to the object and script and supplies phase and time information. The log does not retain references to managed objects or callback-owned buffers.

See [diagnostic measurements](DiagnosticEvidence.md), [the C# workflow](Managed.md) and [overall progress](OverallProgress.md).
