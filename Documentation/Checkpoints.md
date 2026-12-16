# Save and resume a game

A checkpoint keeps values that game scripts choose to write. It stays separate from the [editable scene and crash recovery](Studio.md#save-and-recover-scenes). The scripts, assets and level come from the current project. Cosmic applies saved values to matching component instances, then runs the ordinary startup callbacks.

## Try it in Studio

1. Open a trusted [DeskFan project](Projects.md) or create one with **Ctrl+N**. Start play with **F5**. The C# component turns the rotor.
2. Select **Checkpoints** beside the play controls. The running game pauses. Choose slot `0` and **Review slot**. The dialog shows the saved and live game ticks and the number of participating scripts.
3. Choose **Save checkpoint**. If the slot already has a save, check its tick and choose **Save next version**. A stale scene tick or file version causes the operation to fail. Review again before retrying.
4. Close the dialog. Use **Esc** to stop play. The editable rotor returns to its original position.
5. Open **Checkpoints** again and choose **Restore in play**. The saved angle appears in a new, paused session. Close the panel and use **F6** to step or **F5** to continue.

![The DeskFan project paused after restoring a saved angle](StudioRestore.png)

Studio stores play data under the project's `UserData` directory. Keep it out of source control. The local operator can select a decimal slot from 0 to 4,294,967,295. A Studio session opened by an agent starts with the slot chosen at launch if one was supplied. The operator’s choice in the dialog does not grant an agent access.

The [DeskFan motor](../Tools/CommandLine/Templates/Rotor.cs.in) stores its angle. Its speed comes from the current inspector settings. Earlier projects keep their existing scripts until you change them.

## Choose what to save

Implement [`ISaveState`](../Engine/Scripting/SaveSnapshot.cs) on a behaviour. Use stable script and object IDs. For example, a counter can read an old 32-bit value and write a 64-bit replacement on the next save. Choose an unused script ID when adding the class to a project.

```csharp
using Cosmic;

[Script(207)]
public sealed class Mileage : Behaviour, ISaveState
{
    [Observe(1)] public int Points;
    private ulong travelled;

    public uint StateVersion => 2;

    public override void FixedUpdate(ScriptContext item)
    {
        travelled = checked(travelled + 1);
        Points = (int)(travelled % 10000);
    }

    public void WriteState(StateWriter writer) => writer.Write(travelled);

    public void ReadState(ref StateReader reader, uint version, ulong savedTick)
    {
        travelled = version switch
        {
            1 => reader.ReadUInt32(),
            2 => reader.ReadUInt64(),
            _ => throw new System.IO.InvalidDataException("Unknown counter format")
        };
        if (travelled > savedTick)
            throw new System.IO.InvalidDataException("Counter exceeds elapsed play time");
        Points = (int)(travelled % 10000);
    }
}
```

- **Capture** runs between completed script batches, while play is paused in Studio. Keep `WriteState` and `StateVersion` free of side effects. Write the minimum authoritative values you need to continue. A component that changes global state or performs external work in its callbacks remains responsible for those effects.
- **Restore** binds scene overrides before calling `ReadState`. Cosmic checks the whole directory and every script version first. Consume exactly the record for that version. Reject non-finite numbers, invalid states and references that are no longer meaningful. A faulty record aborts play and leaves the authored scene in edit mode.
- **Startup** runs for every component after restore. Use `item.RestoredTick.HasValue` inside `OnStart` to distinguish a restored game, including a save at tick zero. Rebuild transient caches and visuals from your stored values. Avoid unconditionally resetting those values. `item.Time.Tick` uses the new session clock. `item.GameTick` adds the restored tick count, with overflow checking.
- **Schema changes** use the version written by each script. Keep the old reader until every supported save can be upgraded. Adding, removing or reassigning a persistent component changes the required record set. Current automatic restore requires an exact match of script IDs and owning object IDs. [FormerField](ScriptComponents.md#change-a-saved-field) applies to scene overrides only.

The engine does not persist the live solver, input stream, renderer history, script references or arbitrary .NET objects. Two levels that share a script and object ID in the same project can still interpret their data differently. Use separate slots for different game modes or levels and validate a level identifier in your own payload when needed.

## Exported players

A trusted assembly can request automatic restore on interactive launch and a save on clean exit by declaring the attribute once before the type declarations. The current DeskFan template already includes it.

```csharp
[assembly: Cosmic.SaveOnExit(0)]
```

An [exported game](Export.md) uses its manifest identity and the selected slot in `%LOCALAPPDATA%\Cosmic\Saves`. A second export of the same project shares that namespace. Keep the ID unchanged for updates. Copying a project also copies its identity. Treat a fork as the same game until it has a new ID.

With `SaveOnExit`, the player captures the last successful state before calling `OnStop`. Publication waits for a successful shutdown, including script cleanup and any requested independent verification. A disabled or missing profile leaves automatic saves off. A run with `--frames` uses no profile unless explicitly requested. Use `--no-checkpoints` for a fresh test. Input recordings and replay files start from the original scene and cannot be combined with a checkpoint restore.

### Save at a milestone

The [Balance template](Balance.md#progress-between-launches) saves after each station. Its [Beam component](../Tools/CommandLine/Templates/Beam.cs.in) implements `ISaveState` and uses `[assembly: SaveOnCheckpoint(0)]` to opt in on exported, interactive launches. The slot belongs to the project. A component requests a save with `item.TryRequestCheckpoint()` in `FixedUpdate` or `AfterPhysics`. A successful return means the engine accepted the request for this tick. **Wait for the receipt before telling the player their progress was saved.**

| `item.Checkpoint.Phase` | How to handle it |
| --- | --- |
| `Disabled` | Continue playing. The host has not enabled script requests. |
| `Ready` | A request can be made. `SavedTick` identifies any restored progress. |
| `Requested` | The current tick still has to commit. Further requests during this tick join the same save. |
| `Writing` | One detached snapshot is in flight. If a newer milestone matters, keep a flag and try again later. There is no queue. |
| `Saved` | `SavedTick` identifies the published checkpoint. Inspect the maintenance flags described [below](#failure-and-recovery). |
| `Failed` | Inspect `RequestTick` and `Failure`. A stale revision means another writer changed the slot. Restart with a freshly reviewed version. |

The engine checks the completed script batch, physics and poses before confirming the tick. It then runs the serializers on the simulation thread. The file write runs separately. A slow serializer still delays that tick. A failed tick cannot publish its request. A later crash or failed cleanup does not retract a previous successful save. Shutdown waits for the active write.

You can combine `SaveOnExit` and `SaveOnCheckpoint` for the same slot. A successful request at the final tick avoids a second write on exit. A host running the game through `Project` can use `PlayWithCheckpoints(expected, slot, observed)` and inspect `Checkpoint` and `CheckpointError`, including after stopping. Pass the slot revision the operator reviewed when a concurrent change should cancel startup.

Normal Studio play uses manual checkpoints. Script requests are disabled there even for an exported game template. Recordings, replay, independent verification and manual CLI slots also disable requests. For an automated player test, provide an existing scratch directory with `--checkpoint-directory PATH --use-save-profile`.

### Check the exported game

In an extracted [Studio kit](../build/Cosmic-206/Cosmic-Studio-Windows-x64.zip), use a directory where the following three names are available. These commands create an isolated project, exported game and test data. They do not read your ordinary play profile.

```powershell
.\NewGame.ps1 -Template DeskFan -Destination .\RotorProject -Name RotorProject
.\ExportGame.ps1 -TrustedProject .\RotorProject -Destination .\RotorGame
$root = (New-Item -ItemType Directory -Path .\Progress).FullName
$app = '.\RotorGame\Play.exe'
$saveOptions = @('--checkpoint-directory',$root,'--use-save-profile')
& $app @saveOptions --frames 32 --verify
& $app @saveOptions --checkpoint-info
& $app @saveOptions --frames 32 --verify
& $app @saveOptions --checkpoint-info
```

Each rendered frame advances four fixed ticks. The first save should report `Tick` equal to `"128"` and one record. After the second run it should report `"256"` and version 2 in `Selected`. Use the full opaque `Version` field for guarded writes.

## Share a checkpoint with an agent

Start from the same extracted kit. The first command prints a read-only checkpoint configuration. The second also permits saving in the chosen slot. Both let the agent operate the shared Studio scene.

```powershell
.\Project.ps1 -Studio -TrustedProject .\RotorProject -McpConfig -CheckpointSlot 0
.\Project.ps1 -Studio -TrustedProject .\RotorProject -McpConfig -CheckpointSlot 0 -AllowCheckpointWrites
```

| MCP tool | How to use it |
| --- | --- |
| `checkpoint_status` | Read `version`, `tick`, record count, size and recovery status. A new slot returns `version="empty"`. |
| `checkpoint_save` | In a paused session, send the exact scene `revision` and slot `version`. It returns the new slot metadata, including the game tick that was captured. |
| `checkpoint_restore` | With the scene in edit mode, send the exact scene `revision` and file `version`. The reply includes new play state at local tick zero and the checkpoint used. |

Use `studio_status` and `studio_pause` to pause a live game. Use `play_step` to advance a known number of ticks, then `play_end` to stop. If someone changes a file, steps the simulation or starts another play session, inspect both versions again. Write permission is independent of permission to modify C# files, create scene copies or export builds.

## Headless tools and custom hosts

For a standalone headless scene, choose one existing directory, a game UUID in dashed form and a slot in decimal. Supply `--scene FILE --scripts TRUSTED.dll --game-id UUID --checkpoint-directory DIR --checkpoint-slot N` to the [command-line host](../Tools/CommandLine/Program.cs), plus the matching catalog or library if required.

- `--checkpoint-info` prints a JSON description. It does not start play.
- `--ticks N --write-checkpoint empty` creates the first generation if the slot is still empty. A successful write includes a receipt on standard error.
- `--ticks N --resume-checkpoint` resumes without changing the slot. Append `--write-checkpoint VERSION` to publish an update if the directory contents still match what you inspected.
- `--stdio` exposes the read and restore calls. `--allow-checkpoint-writes` adds the save call.

A custom .NET host can open a [Project](../Engine/Scripting/Project.cs) with a nonempty `Guid`. [CaptureState](../Engine/Scripting/Checkpoints.cs) returns an immutable snapshot for a specific play revision. Commit the snapshot with the last revision returned by [GameSaveSlot.ReadAsync](../Engine/Scripting/GameSaveSlot.cs). The buffer owns no references to the level or its C# instances. Disk work can continue after the game resumes or stops. Use `Project.Play(revision,snapshot)` in edit mode to start a new generation.

The default C# bounds are 65,536 records and 16 MiB including the header, directory and checksum. A custom host can lower the limits or raise them up to 1,048,576 records and 256 MiB. Keep large payloads and disk operations out of the fixed update. Allocation and copy cost at the capture boundary still depend on the state you choose to serialize.

## Failure and recovery

![Studio reporting a damaged newest generation and offering a verified earlier version](StudioCheckpoint.png)

The [native storage layer](../Engine/Storage/SaveSlot.cpp) serializes cooperating writers per game and slot. The caller supplies its expected revision. A different writer that already won the race causes a stale result. Review their change, then decide whether to resume it, write a new generation or choose a separate slot. Retrying blindly can discard someone else's progress.

Every successful publication creates a new generation. The previous intact version stays available. Reading falls back to an older intact file if the newest file is damaged. Inspect `Recovered`, `Latest` and `Selected`. A later write uses a number above the damaged version. A foreign game ID, incompatible format, IO error, ambiguous file name or size limit stops the operation. Script compatibility errors also stop the restore. If no compatible save exists, preserve the files for diagnosis and use another slot or a fresh test directory.

A receipt with `SyncPending` or `CleanupPending` describes a save that was already published. Check disk health, space and permissions before continuing. Cancellation before publication keeps the last version. A canceled operation racing the final publish may still return a successful receipt.

Use an ordinary local directory. These tests cover trusted, cooperating applications. The checksum detects corruption, and all payloads still need semantic validation. There is no encryption, authentication or cloud reconciliation. A tested process interruption does not establish survival through sudden power loss or a failing drive.

See the [format, tests and measured costs](CheckpointEvidence.md).
