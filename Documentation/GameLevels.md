# Change levels and keep game progress

Start with a new **Desk fan** project and a matching Windows Studio kit. This exercise uses the supplied art and rotor script. It adds a second room where the fan spins in reverse. Press **Space** to change rooms. A counter remembers the time spent on the night shift, even after you close the exported game.

## Make the two rooms

1. Open a [DeskFan project](Projects.md#your-first-component). Choose **Camera** in the hierarchy. Its role here is simply to hold one copy of the script.
2. Choose **Tools → Edit C# scripts → New behavior**. Name the class **ChangeShift**. Replace the source with the complete example below. Keep the `[Script(...)]` ID assigned by Studio if it differs from `2`. Choose **Save and build**. Attach one ChangeShift component to Camera in Inspector and save the scene with **Ctrl+S**.
3. Press **Ctrl+L**, name the level **Night** and choose **Copy current**. On a fresh project its ID is `1`. The original, called **Start**, keeps ID `0`. Creating a copy keeps the original open.
4. Select **Night**, choose **Open level** in Levels. Select **Rotor** and change `DegreesPerSecond` from `45` to `-90`. Apply the edit and press **Ctrl+S**. Reopen **Levels** and open **Start**.
5. Press **F5** and select **Camera** to inspect observed script values. **Visits** should be 1. Press **Space** with the game viewport focused. The fan reverses, **Visits** becomes 2 and **NightTicks** increases. Holding the key keeps you in Night. Release and press it again to return. The night counter stops and **Visits** becomes 3.

```csharp
using Cosmic;

[assembly: GameAction(1, "ChangeShift", "Key.Space", "Pad.South")]
[assembly: SaveOnCheckpoint(0)]

[GameState(410)]
public struct WorkLog : ISaveState
{
    [Observe(1)] public uint Visits;
    [Observe(2)] public ulong NightTicks;

    public uint StateVersion => 1;

    public void WriteState(StateWriter writer)
    {
        writer.Write(Visits);
        writer.Write(NightTicks);
    }

    public void ReadState(ref StateReader reader, uint version, ulong tick)
    {
        if (version != 1) throw new System.IO.InvalidDataException("Unknown work log");
        Visits = reader.ReadUInt32();
        NightTicks = reader.ReadUInt64();
        if (Visits == 0 || NightTicks > tick)
            throw new System.IO.InvalidDataException("Invalid work log");
    }
}

[Script(2)]
public sealed class ChangeShift : Behaviour
{
    public override void OnStart(ScriptContext item)
    {
        if (!item.IsRestoring) ++item.GameState<WorkLog>().Visits;
        var levels = item.Levels;
        if (levels.Enabled) levels.TryPrepare(levels.Current == 0 ? 1u : 0u);
    }

    public override void FixedUpdate(ScriptContext item)
    {
        var levels = item.Levels;
        if (!levels.Enabled) return;
        if (levels.Current == 1) ++item.GameState<WorkLog>().NightTicks;
        if (item.Buttons.Pressed(1) && levels.TryEnter(levels.Current == 0 ? 1u : 0u))
            item.TryRequestCheckpoint();
    }
}
```

`Rotor.cs` already declares `SaveOnExit(0)`. The example uses the same slot for `SaveOnCheckpoint(0)`. The default C# project uses implicit standard library imports.

## Check the save

In Studio return to Night. Press **F7** to pause, open **Checkpoints** and save a local slot. The save has three records, one each for the level, the rotor angle and the shared work log. Note the visits and night tick count. Stop play with **Esc**. Select the same slot and choose **Restore in play**. The night shift opens paused without adding another visit. Resume and return to Start.

Use [Build → Windows build profiles](Export.md) to build a new folder. A fresh export begins in Start when no player save exists. Run `Play.exe`, press Space once, let the rotor spin backwards, then close the game normally. Start the same executable again. It should reopen in Night. The player uses its own local save location. Keep every file in the export together.

The sample asks the exported player to save after an accepted change. `TryRequestCheckpoint()` can return false when another write is in flight or the host has no active writer. The exit policy also saves the last successful state on clean exit. For a game that must show a save confirmation, check `item.Checkpoint` for completion and errors. A request alone does not establish that a file reached disk.

## How travel works

| API | Meaning |
| --- | --- |
| `item.Levels.Current` | ID of the current level. The project’s Start scene is 0. Check `Enabled` and `Contains(id)` before using a destination. |
| `TryPrepare(id)` | Queue a background read after this batch of callbacks succeeds. One destination can be pending. Repeating the request for the same ID shares the work. |
| `TryReplacePrefetch(id)` | Redirect an outstanding read to another permitted destination. The old work is cancelled and drains before the replacement begins. |
| `CanEnter(id)` | Check whether the current scene can travel directly to this ID. `Contains(id)` checks registration only. |
| `TryCancel()` | Withdraw an outstanding preparation before requesting entry. |
| `TryEnter(id)` | From a fixed update or after physics, request entry after the current tick commits. The first accepted entry wins. Check `Result` and `LastTarget` in subsequent callbacks. |
| `TryEnter(id, priority)` | Redirect a prefetch or supersede an entry of strictly lower priority this step. Ordinary entries have priority zero. The first request wins ties. `EntryPriority` exposes the provisional winner until commit. |
| `item.Time.Tick` | Local simulation tick. Each new level starts at zero. |
| `item.GameTick` | Total committed game ticks including earlier levels and restored time. A loading wait consumes no simulation ticks. |
| `item.IsRestoring` | True at startup of a directly restored world or for a returned `ILevelState` component. New persistent participants initialize separately. |

### Run adjacent districts together

`Project.ComposeLevel` combines authored scenes into a single scene. All participating objects then share the simulation clock, lighting, solver, script assembly and asset provider. A game can bake a hub with two visible districts into a registered scene before export. A custom host can also call `PrepareLayeredLevel` and `ActivateLevel` during unregistered play to exchange the whole composition at a level boundary.

```csharp
LevelLayer[] layers = [
    new(File.ReadAllBytes("Hub.scene.json")),
    new(File.ReadAllBytes("East.scene.json"), 100000, Matrix4x4.CreateTranslation(80, 0, 0)),
    new(File.ReadAllBytes("West.scene.json"), 200000, Matrix4x4.CreateTranslation(-80, 0, 0))
];
byte[] combined = Project.ComposeLevel(layers);
ulong eastGate = layers[1].ObjectId(21);
```

Keep offsets stable across releases. Each source reserves the range from 1 through its highest assigned ID, including deleted objects, plus the offset. The composer rejects overlapping or overflowing ranges. It translates parent links and exposed object references within a district. Script, mesh and material IDs keep their project-wide meanings. Use the same ID mapping in any gameplay data that stores object IDs. Placement supports translation and rotation. It moves root transforms and rotates body velocities.

The first layer owns the world settings and cameras. Opt in to another layer's cameras with `LevelLayerOptions.IncludeCameras`. Conflicting physics or environment settings require `UseHostSettings` on that layer. Source bytes and the resulting scene each share a 64 MiB limit across the composition. Validate the result against the project's assets and scripts as for any other scene. Exchanging a complete composition follows the usual level handoff rules. Existing solver and script instances retire.

### Restrict direct travel

The version 1 level list allows every pair of registered levels. To restrict travel, use a version 2 `Assets/Game.levels.json` with a directed route list for every origin. Zero represents Start. Include a self-edge to allow a reload, or an empty array for an ending with no departures. Reopen the project after editing this file.

```json
{
  "cosmicLevels": 2,
  "levels": [{"id": 11, "name": "West"}, {"id": 27, "name": "East"}],
  "routes": [
    {"from": 0, "to": [11, 27]},
    {"from": 11, "to": [0]},
    {"from": 27, "to": [0]}
  ]
}
```

In this example both districts must return to Start before entering the other district. The engine enforces the list for preparation and entry, including competing priorities. A host can inspect `project.CanTravel(from, to)`. Returning directly to a registered level from its checkpoint is still possible. An obsolete prefetch can be cancelled by the [compatible restore policy](Checkpoints.md). Studio preserves existing routes on rename and adds a disconnected row when registering a new destination.

The old world keeps running while a prefetch finishes. Resizing the window or offscreen target during that time preserves the incoming texture uploads and pipelines. The renderer replaces only the incoming images sized to the old output, even if the current level draws at the new size first. A surface reconnect, format change or new allocation limit can still invalidate the prepared level. If entry comes first, interactive play can present the previous view while the new scene finishes loading. A failed read or startup leaves the previous world playable. A cleanup error after a successful switch belongs to the old scene. Check `LevelResult.CleanupFailed` before deciding whether to repeat anything that grants progress.

Only the last held-button state carries across a live crossing. Startup receives neutral input. A button already down does not generate an extra press. An actual press, release or one-tick pulse is delivered on the appropriate fixed update. Opening a save begins a fresh input session.

## See where a level change spent time

Run the player with `--diagnostics` or request `play_levels` through MCP. Check the following timing fields for each transition.

- **Lead** is how early the game requested preparation. A direct `TryEnter` has no lead.
- **Setup** includes request setup, any wait for old resources to retire and scheduling. **Worker** measures loading and preparation on the worker, including I/O. Their sum is total preparation time.
- **Wait** begins when the game requests entry. It includes the preparation still unfinished at entry, plus the time until the host sees the result. **Host** can include time spent presenting the last frame or waiting to poll.
- **Activate** covers starting the destination and arranging cleanup. A load that failed before startup has no activation time.

These are elapsed milliseconds. They do not measure processor utilization. For example, requesting a load 20 ms before entry can hide 15 ms of preparation. If the host then takes 2 ms to observe the result and 3 ms to activate it, the delay at entry is 5 ms. Adding the entire preparation time would count work completed during gameplay.

Agents can pass `recent` from 0 to 32 to `play_levels`. `last` contains the most recent attempt. `total` counts attempted entries including failures, and `recent` lists the requested tail in chronological order. Zero requests just the summary. A cancelled prefetch without an entry attempt creates no record. `gameTick` includes restored time, `runTick` starts at zero when play begins or a save resumes, and the local scene tick resets at each successful entry. Starting a new run, restoring or replacing the scene clears the history. Checkpoints and replay digests exclude host timings. The player prints the same breakdown with `--diagnostics`.

## Stream model assets by level

For an imported model or character project, open **Build → Windows build profiles** and choose **Stream indexed levels**. The project still uses one shared model library. The export adds `Assets/Game.cindex` beside the regular `Game.cpack`. The index lists the model pages each saved scene can use, including hidden objects, material overrides and reusable objects. Leave the option off to use the original loader.

Character games keep the checked `Game.crig` motion data available throughout play. The index selects animated parts, rigid scenery and textures by scene. A camera-only menu needs no model pages in on-demand mode. A scene using a skin reserves a deformation range per pose slot. Automatic sizing scans every registered scene and counts independent controllers, any shared rest slot and the reserved copies of each pooled branch. Review reports a lower bound while controller information is unavailable. Export verifies the peak demand using compiled script metadata. The player enforces both the character and streaming upload and GPU ceilings, using the lower value in each case. Rig and pose solver limits are separate.

You can also export the saved version of your game from the kit. Replace the paths with your project and a fresh destination.

```powershell
.\ExportGame.ps1 -TrustedProject 'D:\Games\Course' -Destination 'D:\Games\CoursePlayer' -Stream -AssetLimitMiB 512 -UploadLimitMiB 512 -GpuLimitMiB 2048 -PreloadLimitMiB 128
& 'D:\Games\CoursePlayer\Play.exe' --verify-build
& 'D:\Games\CoursePlayer\Play.exe' --no-checkpoints --diagnostics --frames 60 --validation
```

| Control | Default | What it limits |
| --- | ---: | --- |
| CPU assets | 512 MiB | Live vertex, index, section, chart and pixel arrays. Shared pages count once. Allow enough for each individual scene and the union of each permitted pair. |
| Upload | 512 MiB | Contiguous model data used to install a new graphics binding. This can coexist with CPU assets. |
| GPU allocations | 2,048 MiB | Allocations tracked by the renderer. Replacing graphics can require both the old and new resources. Validate at your target resolution with the graphics modes you intend to use. |
| Preload | 128 MiB | If the combined assets of all registered scenes fit here and within the CPU and upload limits, the player tries to install them together at startup. Zero requests per-level loading. |

Use whole MiB. The first three limits range from 1 to 65,536. Preload ranges from 0 to 65,536. These controls exclude file metadata, script and solver memory, allocator overhead and memory allocated internally by the graphics driver. They do not cap total process memory or total VRAM.

The player prints bytes for `largest`, `maxUpload`, `overlap` and `together` during `--verify-build`. These are the largest individual CPU payload, largest individual staging allocation, largest permitted two-scene union and total reachable payload. For example, an overlap of 81,547,116 bytes needs at least 78 MiB. A total of 84,682,192 needs 81 MiB to preload. Verification checks the files and model bindings without a graphics device. It cannot prove a GPU budget will fit.

Before committing an all-level preload, the Player tries to allocate the render targets, scene data, lighting, ray structures and requested capture buffer for the initial view. If that exceeds the GPU limit, it retries with only the required level before starting gameplay. Look for `Initial GPU budget requires per-level loading` in the diagnostic log. A direct checkpoint restore selects the saved level on retry.

This check uses the initial scene before scripts run. A minimized window can defer allocation. Different effects in a saved scene, a resize, script-created objects, UI or later level changes can still need more memory. Test the actual transitions and the largest target resolution you plan to ship.

During play, `--diagnostics` reports actual page reads, reused bytes, the active CPU selection, the payload high-water mark, upload bytes, tracked graphics allocations and graphics installation time at each successful crossing. `selected` is the logical size of the selected assets. `resident` counts CPU array bytes still needed by the installed binding. A full preload drops the source pixels and lighting charts after startup. If any installed material is emissive, the binding keeps the vertex, index and section data for all installed meshes so a later material assignment can make a different section emit. These arrays count against the CPU payload budget through level changes. A full preload without emissive materials retains zero array bytes. On demand, pages shared with the last installed selection can be reused. A destination that needs different bindings can still pause the game while the renderer installs them, especially with ray tracing. Use `TryPrepare` to get disk reads and CPU work out of the way early.

Save the streaming profile and choose **Review build**. Check any CPU, upload, GPU or preload limit reported by the review before choosing **Export**. A game can consist of Start alone. A camera-only menu costs zero model bytes. On demand, unused pages retire when that screen takes over. The renderer still needs graphics memory for presentation.

A client with `-AllowProjectExport` can copy `streamingDefaults` from `studio_export_info` into the optional `streaming` object of `studio_export_game`. Send all four integer fields `assetMiB`, `uploadMiB`, `gpuMiB` and `preloadMiB` along with the exact `revision` and `sources`. Omit `streaming` for a regular build. Both paths create a new folder. The player reads the chosen limits from its verified manifest and refuses command-line overrides. Pass `measureStreaming=true` to `studio_export_info` for `streamingCosts`. The response lists bytes, the IDs that determine each minimum and four rounded limits `minimumAssetMiB`, `minimumUploadMiB`, `preloadAssetMiB` and `preloadUploadMiB`. Check `uploadIsLowerBound` when using automatic pose capacity. Measurement runs without compiling the project or writing a player. GPU capacity still requires a play test.

## Decide where a value belongs

| Lifetime | Storage |
| --- | --- |
| One script component | A field on the behaviour. Implement `ISaveState` on the behaviour for checkpoint data. |
| One active scene | `item.Shared<T>()` for script coordination scoped to that world. |
| Return to the same level | Implement `ILevelState` for doors, switches or other persistent changes that belong to an individual scene. |
| Across the levels of one game | A public unmanaged struct marked `[GameState(id)]`, implementing `ISaveState`. Access by reference with `item.GameState<T>()`. |

A shared value is copied for the incoming level after the requesting tick commits. If the new level fails to start, its provisional changes are discarded. Keep IDs stable, nonzero and unique within game values. They are separate from script IDs. Use explicit serialization, a version and a reader for each supported older layout. Adding or removing a required record can make existing saves incompatible. Test migrations on copies of real saves.

The default budget allows 256 game values, 16 KiB per value and 256 KiB combined. Use an assembly declaration such as `[assembly: GameStateLimits(512, 32768, 1048576)]` to change it. Upper bounds are 4,096 types, 65,535 bytes per type and 64 MiB total. A host can further restrict the incoming copy with `LevelBudget.GameStateBytes`. The limits apply to the in-memory values. Save storage has separate limits. Use fixed-size value fields without managed references, pointers or native handles. A value may expose up to 64 public instance fields with `[Observe(id)]`. The supported types are `bool`, `int`, `uint`, `long`, `ulong`, `float`, `double` and `Vector3`. Keep numbers finite. Only marked fields are sent to the progress view.

The [courier travel check](../Tests/Managed/StudioChecks/CompanionTravel.cs) carries a flying companion and inventory between districts. Store a [spawn continuation](Checkpoints.md#continue-moving-actors) in a game value, then resume it from `OnReady` in the destination. A template ID belongs to one scene. If the destination uses a different ID, bind its corresponding template through an exposed reference and explicitly map the saved ID to that reference. Reject the arrival if a required template or pool slot is unavailable. The live world keeps its original companion and inventory if the candidate fails.

The progress window shows one page at a time. Turn **Live updates** off to keep a reading and choose **Refresh** to sample again. Pin a page before travel to compare it afterwards, including after a checkpoint restore. Changing pages or rebuilding scripts clears the pin.

## Work with an agent

Run the following PowerShell command from the extracted Studio kit after creating the game. Change the project path to your copy. Only open projects whose code you trust.

```powershell
.\Project.ps1 -Studio -TrustedProject 'D:\Games\Workshop' -McpConfig
```

That command prints configuration. Use the generated executable and argument array with the MCP client. The following capabilities are separate.

- `studio_levels` returns the active scene, its saved digest, the registry version and the current revision. `play_levels` inspects play.
- `play_game_state` reads marked fields during play. Pass the current `revision`. Optional `offset` starts at zero and the page size `limit` is between 1 and 256. Preserve the strings used for 64-bit IDs and values. Continue at `next` with the same revision. Zero means the end. Restart the read if the game advanced.
- Add `-AllowLevelWrites` only to authorize `studio_create_level`, `studio_rename_level`, `studio_open_level` and `studio_save_level`. Read `studio_levels` again after each change. These operations need the current revision and registry version. Save also needs the active ID and the matching `savedDigest`. Opening discards scene undo history and refuses unapplied edits.
- `-CheckpointSlot 5` grants read and restore access to that slot. Add `-AllowCheckpointWrites` for publication. The grant to save a level is separate.
- Source editing and compilation require `-AllowProjectAuthoring`. Game export requires `-AllowProjectExport`. Grants can change what code executes and which files a client can write.

## Project files and constraints

The optional `Game.levels.json` registry lives beside `Game.scene.json`. Additional scenes use `Levels/<id>.scene.json`. The current limit is 128 additional levels. A rename keeps its numeric ID. Levels share the project's scripts and asset provider. Exports verify the registered files and pin their contents. Editor Play starts in the open level. Exports start in Start unless loading player progress.

`Ctrl+O` during play loads a temporary scene. Project checkpoints are unavailable there. Use registered levels for repeatable travel and saves. Model streaming across unrelated providers, a snapshot of the entire live physics solver and automatic migration of arbitrary script data are outside this workflow.
