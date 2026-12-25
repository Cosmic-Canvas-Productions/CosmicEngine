# Save and resume a game

A checkpoint keeps values that game scripts choose to write. It stays separate from the [editable scene and crash recovery](Studio.md#scripts-project-health-and-recovery). The scripts, assets and level come from the current project. Cosmic applies saved values to matching component instances, then runs the ordinary startup callbacks.

## Try it in Studio

1. Open a trusted [DeskFan project](Projects.md#your-first-component). Start play with **F5**. The C# component turns the rotor.
2. Press **F7** to pause and **Ctrl+F7** for **Play debugger**. Under **Local checkpoint** choose slot `0` and **Inspect**.
3. Choose **Save slot**. Before replacing a save, check the reported tick. If another writer changed the slot, inspect again before retrying.
4. Press **F5** to stop play. The editable rotor returns to its original position.
5. Inspect the saved slot and choose **Restore**. The saved angle appears in a new, paused session. Use **F6** to step or **F7** to resume.

See [Play and debug](Studio.md#play-and-debug) for the controls and simulation limits.

Studio stores play data under the project's `UserData` directory. Keep it out of source control. The local operator can select a decimal slot from 0 to 4,294,967,295. A Studio session opened by an agent starts with the slot chosen at launch if one was supplied. The operator’s choice in the dialog does not grant an agent access.

Enter an optional profile name before **Inspect**. The debugger shows the effective folder and slot. **Export backup** saves a new detached archive. To load one, inspect a destination slot, choose **Open backup** and review the paused game. The destination stays unchanged until you choose **Save slot**. A stale selection needs another inspection.

The [DeskFan motor](../Templates/Rotor.cs.in) stores its angle. Its speed comes from the current inspector settings. Earlier projects keep their existing scripts until you change them.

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
- **Startup** runs for every component after restore. Use `item.IsRestoring` inside a persistent component's `OnStart` to learn whether that component received prior state. `item.RestoredTick.HasValue` identifies the entire restored game, including new components. Rebuild transient caches and visuals from your stored values. `item.Time.Tick` uses the new session clock. `item.GameTick` adds the restored tick count, with overflow checking.
- **Schema changes** use the version written by each script. Keep the old reader until every supported save can be upgraded. See [restore across game updates](#restore-across-game-updates) for additions, removals and changed identities. [FormerField](ScriptComponents.md#change-a-saved-field) applies to scene overrides only.

The engine does not persist the live solver, input stream, renderer history, script references or arbitrary .NET objects. Registered levels have their own identities. Validate any additional game mode or chapter identifiers that affect how your scripts interpret saved data.

## Continue moving actors

Store `BodyContinuation` and `SpawnContinuation` values on a persistent owner. Use `ILevelState` when the game should also remember them while visiting another level. The [combat continuation checks](../Tests/Managed/Checks/ContinuationChecks.cs) show the complete pattern with a vehicle, a projectile and a nonphysical scout.

1. In `OnReady`, capture initial values so a checkpoint at tick zero can include queued actors. Use `item.Physics.CaptureBody(handle)` and `item.Spawns.TryCapture(handle, out state)`. For active physics, update these values in `AfterPhysics`. For a script-driven actor, sample after its movement for that tick. A retiring actor has no next lifetime to save.
2. In `WriteState`, call `state.Write(writer)` alongside game-owned values such as inventory and health. In `ReadState`, use `BodyContinuation.Read(ref reader)` or `SpawnContinuation.Read(ref reader)`. Validate the result against the game's rules, including permissible age, tags and templates.
3. In `OnStart`, use `item.RestoreBody(savedMotion)` on the owner of an existing body. For bodies registered by code, call it after `AddBody`. An incoming prepared solver may need rebuilding to install the new motion. Dynamic bodies keep velocities and any active [kinematic drive](Physics.md#give-a-moving-body-back-to-the-solver). Body and spawn continuations write version 2 for a driven dynamic and version 1 otherwise. Their readers accept both versions. Static and kinematic bodies keep pose and suspension. Reissue gameplay targets for kinematic movement.
4. In `OnReady`, call `item.Spawns.TryResume(template, savedActor, out newHandle)`. Reject a missing template or insufficient pool capacity. A resumed actor gets a fresh handle, its original tag and launch pose, and the next age in its lifetime. In `OnSpawn`, check `item.Spawns.IsResuming` before applying any launch impulse. Newly queued actors still receive their first launch. Restoring a moving or driven pooled body takes two physics commands on its first step. Budget any new target, release or gameplay impulses separately.

For an actor with its own script records, use [`SpawnSnapshot` and `ISpawnState`](GameplayScene.md#save-a-specific-actor). Participating components on the root and children restore before `OnSpawn`. The persistent owner stores the snapshot in its record. Spare capacity and dormant slots consume no extra checkpoint directory entries.

Keep the actor's current collision shape, mass and collision rules in the authored game. Adjust saved motion explicitly if its body type or template changes. Child object poses, gameplay visual edits, sleeping schedules and the solver's contact caches require separate gameplay decisions. A reconstructed contact can generate a fresh event.

## Restore across game updates

Automatic Player profiles use **Compatible** by default. Manual Player resume, Studio, the managed API and the checkpoint tool default to **Exact**. Each policy applies to the restored run. If it contains records for an inactive level, those participants are checked when the level is entered. In compatible mode a new `ILevelState` participant receives the prior departure tick through `INewSaveState.InitializeState`. Only components that read a retained record report `LevelDepartureTick` and `IsRestoring` upon return.

| Choice | What happens |
| --- | --- |
| Exact | Every saved participant must have a matching current key, and every current participant must have a record. Readers can upgrade older supported versions. |
| Compatible | Apply declared moves and retirements. Initialize new components, global values and a newly installed mixer. Cancel a missing prefetch. Keep the saved game clock. A missing active level, unmatched old gameplay record or invalid schema still stops restoration. |
| Compatible, reset sound | Make the same checks and discard the saved mixer, even if its bank still matches. Start a fresh mixer at the saved tick and process ordinary startup sound commands. |

Use `--checkpoint-restore exact`, `--checkpoint-restore compatible` or `--checkpoint-restore reset-sound` in Player. The `checkpoint_restore` tool accepts the corresponding `mode`. On a failed upgrade the original slot remains available. To play independently, select a fresh profile or use `--no-checkpoints` for a run without writes.

### State records and defaults

New `ISaveState` instances retain their constructor values and authored fields. Implement `INewSaveState.InitializeState(ulong savedTick)` for a clock-dependent default or to reject an unsafe initialization. This hook runs only when a permitted new component or game value lacks a record. Existing participants still receive their own `ReadState` call. Startup runs after all readers and initializers succeed. Inspect `Project.Restoration` or `item.Restoration` for counts, mixer decisions and the cancelled prefetch ID.

These declarations cover an owner move, a retired component and a global value whose ID changed. The numbers refer to the **old** key and schema version followed by the **current** key. The first argument selects the level. Use zero for Start and `uint.MaxValue` for global values across all levels.

```csharp
[assembly: Cosmic.SaveRecordMigration(0, 207, 42, 2, 207, 84)]
[assembly: Cosmic.SaveRecordMigration(0, 208, 43, 1)]
[assembly: Cosmic.SaveRecordMigration(uint.MaxValue, 11, 0, 3, 21, 0)]
```

A move keeps the payload and schema. Teach the destination reader to handle that version. Declare direct moves to the current key for each supported release. Avoid reusing a retired key for another purpose. A collision, a move across namespaces or an unmatched old gameplay record aborts restoration before deserialization. The host can also use `SaveSnapshot.ChangeRecords` to prepare an immutable candidate, then `UpgradeComponents` for payload changes.

```csharp
var observed = slot.Read();
var original = observed.Snapshot ?? throw new InvalidOperationException("Empty slot");
game.Play(game.State.Revision, original.ForRestore(RestoreOptions.Compatible));
SaveSnapshot updated;
try { updated = game.CaptureState(game.State.Revision, slot.Limits); }
finally { game.Stop(game.State.Revision); }
slot.Commit(observed.Revision, updated);
```

The example requires a game in edit mode. A failed startup, capture or shutdown cannot reach the commit. The slot still rejects a stale writer. Preserve a longer rollback history by keeping the original profile untouched and committing to a separate destination with its own observed revision.

### Remember a level between visits

Use `ILevelState` on a behaviour whose state should survive leaving a registered level. It has the same methods as `ISaveState`. The engine captures the departing state after the travel tick commits. On return a fresh instance reads the record before startup. Its `item.LevelDepartureTick` identifies the earlier visit and `item.GameTick` still reports current game time. Keep `WriteState` free of side effects because the candidate can fail to start.

The checkpoint carries the inactive records alongside the current world's records. A failed transition preserves the current world and its previous return data. Unmarked components retain their usual fresh-level startup. Each active scene still has one solver and pool set. Keep inventory and follower identity in game-wide state. Recreate transient handles and bodies from the game's saved data. Solver contacts and internal caches are outside this policy.

Registered games with `ILevelState` declarations keep the last departure tick for every visited inactive level. An inactive level with no retained scripts costs 20 bytes in the checkpoint, regardless of how often the player visited it. Adding a room's first retained script or replacing its last one follows the same initialization policy as adding a second script. With `ApplyDeclaredChanges`, retiring the last record keeps the departure tick through a subsequent save. Removing a registered level or the game's last `ILevelState` declaration requires explicit retirements for all affected records. A move, a version mismatch or a missing retirement prevents their removal.

The current reader accepts level memory versions 1 and 2. Version 1 stored only visits with records. Where it has no visit history, a level starts normally. New captures write version 2. A version 1 reader rejects that newer record, so keep an original checkpoint when testing a release rollback.

### Clips and timelines

A character checkpoint identifies the two active clips by their names, channels, target nodes, times and values. Reordering the library preserves a fade. Replacing the motion or removing a referenced clip requires a game-specific migration. Exact duplicates use occurrence within their matching set. Older tracks have only numeric clip positions. Confirm that the original order is unchanged before using **Confirmed legacy clip order**, `--trust-checkpoint-clip-order` or `RestoreOptions.TrustLegacyClipOrder`. The next capture stores identities.

Generated timeline controllers write payload schema 2 for transform and pose tracks. Renaming a take preserves the cursor. A revised transform curve is sampled at the resumed frame. Duration, looping, clip transitions, event order and the list of keyed joints must match the saved schedule. Republish a verified legacy controller in Studio while the schedule still matches to preserve its old reader. A skinned legacy take also needs the original clip order.

Physics tracks use schema 3 and own the rigid body's save and restore. Avoid restoring the same body in a second script. The checkpoint includes the solver pose, dynamic velocities and whether the timeline still drives the body. The controller checks the body type, release tick and root curve before resuming so an edited trajectory cannot silently change the launch. In a pool the spawner owns the lifetime and body continuation. The controller uses the original spawn transform and age.

### Profiles and capacity

A blank Studio profile keeps its original `UserData` location. Enter 1–48 lowercase letters, digits, hyphens or underscores for a separate profile. Player accepts `--checkpoint-profile NAME` and `--use-save-profile --checkpoint-slot N`. The managed equivalent is `GameSaveSlot.OpenProfile(root, name, gameId, slot)`. Each named profile uses `profile-NAME` beneath the trusted root. The same game ID and slot in another profile have independent revisions and writes. Studio displays its effective directory after inspection. Player includes the directory and limits in `--checkpoint-info`.

Managed limits default to 65,536 records and 16 MiB including the archive envelope. Player accepts `--checkpoint-max-records N` and `--checkpoint-max-bytes N`, up to 1,048,576 records and 256 MiB. Check `Project.InspectCheckpointCapacity(revision, limits)` before offering saves. `FitsDirectory` checks the complete participant directory. `PayloadBudget` is the remaining space for every serialized record including the level payload. Scripts can inspect `item.CheckpointCapacity` when a request slot is enabled. A single write can be in flight. Inspect the final checkpoint status because serialization and publication can still fail.

### Shared archive keys

The native archive can store unrelated schemas. Hosts exchanging managed game saves must follow [GameSaveKeys in C#](../Engine/Scripting/SaveMigration.cs) and [GameSaveKeys in C++](../Engine/Storage/SaveArchive.hpp).

| Type | Owner | Meaning |
| --- | --- | --- |
| 1 | 0 | Level header version 1. Five little-endian 32-bit words contain `0x314C564C`, active ID, optional prefetch ID, optional prior target and level result. Missing IDs use `uint.MaxValue`. |
| 2 through 4,294,967,296 | 0 | Game value ID plus one |
| 4,294,967,297 | 0 | Mixer version 1 |
| 4,294,967,298 | 0 | Retained level records version 2, present in registered games with `ILevelState` declarations |
| Any nonzero script ID | Any nonzero object ID | Component-owned version and payload |

A valid native archive checksum alone cannot establish gameplay compatibility. Use the same game identity, level registry and state readers when exchanging checkpoints.

## Exported players

A trusted assembly can request automatic restore on interactive launch and a save on clean exit by declaring the attribute once before the type declarations. The current DeskFan template already includes it.

```csharp
[assembly: Cosmic.SaveOnExit(0)]
```

An [exported game](Export.md) uses its manifest identity and the selected slot in `%LOCALAPPDATA%\Cosmic\Saves`. A second export of the same project shares that namespace. Keep the ID unchanged for updates. Copying a project also copies its identity. Treat a fork as the same game until it has a new ID.

With `SaveOnExit`, the player captures the last successful state before calling `OnStop`. Publication waits for a successful shutdown, including script cleanup and any requested independent verification. A disabled or missing profile leaves automatic saves off. A run with `--frames` uses no profile unless explicitly requested. Use `--no-checkpoints` for a fresh test. Input recordings and replay files start from the original scene and cannot be combined with a checkpoint restore.

### Save at a milestone

The [Balance template](Balance.md#progress-between-launches) saves after each station. Its [Beam component](../Templates/Beam.cs.in) implements `ISaveState` and uses `[assembly: SaveOnCheckpoint(0)]` to opt in on exported, interactive launches. The slot belongs to the project. A component requests a save with `item.TryRequestCheckpoint()` in `FixedUpdate` or `AfterPhysics`. A successful return means the engine accepted the request for this tick. **Wait for the receipt before telling the player their progress was saved.**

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

### Move progress between profiles or devices

Export a detached backup to a **new file**. An existing backup is never replaced. Transport those bytes through the game's own storage service or copy them to the destination device. Inspect the destination slot before choosing its version. This example starts a second profile in slot 5 and advances one frame before publishing the transferred progress.

```powershell
$backup = Join-Path $root 'Journey.save'
& $app @saveOptions --checkpoint-info --checkpoint-export $backup
$target = @('--checkpoint-directory',$root,'--checkpoint-profile','second','--checkpoint-slot','5')
& $app @target --checkpoint-info
& $app @target --checkpoint-import $backup --write-checkpoint empty --frames 1 --verify
& $app @target --checkpoint-info
```

For an existing destination, review the selected generation and pass its `Version` instead of `empty`. Import requires an explicit slot and version. It reads a detached archive, checks the game identity and size limits, restores the game and only publishes after a successful run. A changed destination rejects the write. Use `--checkpoint-restore compatible` to apply the declared migration policy. A backup for a different game or an invalid archive fails before gameplay begins.

Hosts can call `SaveSnapshot.ExportArchive()` and `SaveSnapshot.ImportArchive(gameId, bytes, limits)`, or `WriteArchive(path)` and `ReadArchive(gameId, path, limits)` for local files. Transport archives use the ordinary checked native format with slot 0 and serial 1. The receiving slot owns its own revision. Validate the candidate through play, capture the resulting game state and commit with the destination's original revision. The checksum detects damaged bytes. A cloud service remains responsible for account authorization and conflict resolution.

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

Local headless sessions accept the Player's profile, record and byte limit options. Add `--checkpoint-export NEW_PATH` to `--checkpoint-info` to back up the selected generation. Use `--ticks N --checkpoint-import FILE --write-checkpoint VERSION` to test and publish a transferred save. File transport is available only to the local operator. The stdio client always uses the slot granted at launch.
- `--stdio` exposes the read and restore calls. `--allow-checkpoint-writes` adds the save call.

A custom .NET host can open a [Project](../Engine/Scripting/Project.cs) with a nonempty `Guid`. [CaptureState](../Engine/Scripting/Checkpoints.cs) returns an immutable snapshot for a specific play revision. Commit the snapshot with the last revision returned by [GameSaveSlot.ReadAsync](../Engine/Scripting/GameSaveSlot.cs). The buffer owns no references to the level or its C# instances. Disk work can continue after the game resumes or stops. Use `Project.Play(revision,snapshot)` in edit mode to start a new generation.

The default C# bounds are 65,536 records and 16 MiB including the header, directory and checksum. A custom host can lower the limits or raise them up to 1,048,576 records and 256 MiB. Keep large payloads and disk operations out of the fixed update. Allocation and copy cost at the capture boundary still depend on the state you choose to serialize.

`Project.InspectCheckpointCapacity(revision, limits)` reports the number of records, fixed directory bytes and mandatory payload bytes before play. Check `FitsMinimum` before offering saves. It counts level metadata, retained records and mandatory mixer fields where present. Actual script data and active voices can need additional bytes. The writer validates the final payload against the same slot limits before changing any generation.

## Failure and recovery

![Studio reporting a damaged newest generation and offering a verified earlier version](StudioCheckpoint.png)

The [native storage layer](../Engine/Storage/SaveSlot.cpp) serializes cooperating writers per game and slot. The caller supplies its expected revision. A different writer that already won the race causes a stale result. Review their change, then decide whether to resume it, write a new generation or choose a separate slot. Retrying blindly can discard someone else's progress.

Every successful publication creates a new generation. The previous intact version stays available. Reading falls back to an older intact file if the newest file is damaged. Inspect `Recovered`, `Latest` and `Selected`. A later write uses a number above the damaged version. A foreign game ID, incompatible format, IO error, ambiguous file name or size limit stops the operation. Script compatibility errors also stop the restore. If no compatible save exists, preserve the files for diagnosis and use another slot or a fresh test directory.

A receipt with `SyncPending` or `CleanupPending` describes a save that was already published. Check disk health, space and permissions before continuing. Cancellation before publication keeps the last version. A canceled operation racing the final publish may still return a successful receipt.

Use an ordinary local directory. These tests cover trusted, cooperating applications. The checksum detects corruption, and all payloads still need semantic validation. There is no encryption, authentication or cloud reconciliation. A tested process interruption does not establish survival through sudden power loss or a failing drive.

See the [format, tests and measured costs](CheckpointEvidence.md).
