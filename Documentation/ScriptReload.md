# Change a C# game between plays

Hosts can use [prepared script replacement](Phase2F.md#replacement) to compile metadata before taking the project lock for publication. The existing `ReloadScripts` convenience call uses the same revision, ownership and history checks.

Use this to test a code change without reopening the project. The tool host keeps the current scene, selection, overrides, undo and redo history, and MCP connection. A new play creates fresh behaviour instances. A running play keeps its code until you stop it.

**Load only projects you trust.** The operator chooses a game DLL when starting the host. A client cannot supply a path through the reload tools. Code in that directory still runs with the host’s privileges. Keeping a build digest prevents accidental substitution during a request. It does not authenticate the publisher.

## Try it with Orbit

Extract the [Windows C# starter](../build/Cosmic-206/Cosmic-Managed-Windows-x64.zip) into a new writable directory. Use a PowerShell prompt there with the .NET 10 SDK available.

```powershell
.\Project.ps1 -BuildOnly
.\Project.ps1 -McpConfig -ReloadScripts -Diagnostics
```

The second command prints JSON for your [local MCP client](Managed.md#local-mcp-server). Use that configuration to start a new session. Keep the connection open. No Vulkan device is required for this exercise. Each mutation requires the most recent revision from the same session.

1. Call `scene_script_status`. Keep `active` and `state.revision`. Confirm that `onDisk` equals `active` and there is no `issue`.
2. Call `play_begin` with that revision, then `play_step` with the returned revision and `ticks` set to 120. Call `scene_get` with `id` set to the string `"1"`. Record the first number of `objects[0].world`. It belongs to the Sidereal drive. End play with `play_end` using the step’s revision.
3. In the extracted `Game\Orbit.cs`, change `public float Rate = 1;` to `public float Rate = 2;`. Save the file and run `.\Project.ps1 -BuildOnly` again. The build process can replace the managed DLLs while the host is open.
4. Call `scene_script_status` again. The new `onDisk` should differ from `active`. Call `scene_reload_scripts` with `revision` set to `state.revision` and `onDisk` copied exactly from that status. Check `changed` and the new `active`. Use the new `state.revision` in the next command.
5. Repeat the 120-tick check. The drive now makes half a turn in one second instead of a quarter turn. The first element of its world matrix changes from approximately **0.453** to **−0.892** in this unedited scene. End play.

[The example behaviour](../Samples/Games/Orbit/Orbit.cs) uses its default rate only when the scene has no saved override for field 1 of script 1001. Changing a C# initializer keeps authored values intact. To return to the original build, restore the line, rebuild and repeat the status and reload calls.

## What changes

| Operation | Result |
| --- | --- |
| Status | Reads metadata and fingerprints the managed files. It does not load candidate code. Compare the two digests only after checking `issue`. |
| Same build | Returns `changed: false`. An agent can check an unchanged build without creating an edit or invalidating the current revision. |
| Compatible build | Publishes converted fields, the dispatcher and the action map together under the command lock. The scene revision advances once. The existing undo history uses the new keys. Reloading code adds no undo entry. |
| Incompatible build or concurrent edit | The previous build stays active. Keep any intervening edits. Read status again and fix the mismatch before retrying. |
| First play of a new build | Initializers, game rules and external files can still fail. Inspect [script diagnostics](ScriptDiagnostics.md). A play failure restores the edit world. It does not roll back an accepted assembly. |

Use `--stdio --scripts PATH --reload-scripts` when starting [Cosmic.Tools](../Tools/CommandLine) directly. Add `--diagnostics` to read `play_logs`. Neither flag permits arbitrary client paths. A host without replacement enabled keeps its original assembly until exit. A standalone player requires a restart to pick up a code change.

## Review a scene before Play or reload

Stop Play and choose **Tools → Review script bindings**. The first page lists missing component IDs, unknown fields, incompatible values, lossy conversions and two saved keys targeting the same field. Use **Next** to see more, or select the first affected object on a page. An unloaded assembly makes its attachments appear unresolved. Restore the trusted build or repair the stored bindings before launching. The review runs without constructing a behaviour. Asset checks and game-specific validation still run at launch.

Current issues block Play. Historical issues can block replacement even when Play works. For example, deleting an object can leave its old field in undo history. Use a compatible former-field rule and review the candidate before publishing. A successful migration updates retained undo and redo entries along with the live scene.

Use `Project.ReviewScripts(revision, candidate)` to check a prepared assembly without consuming it. Omit `candidate` to check the active one. `Current` and `Historical` count issues and `FormerValues` counts migration inputs. A page with `capacity: 0` returns counts. MCP provides `scene_review_scripts` with `revision`, `includeHistory`, `offset` and a `limit` of 0–256. Keep a single stopped-scene revision across pages. Action zero identifies the current scene. Other actions count from the oldest retained edit, starting at one.

## Compatibility rules

- Keep the entry assembly name and [script IDs](ScriptComponents.md) stable. For a simple rename keep the same field ID. Use [FormerField](ScriptComponents.md#change-a-saved-field) for an explicit ID change or a lossless conversion between integers and floats. The native session checks field kinds and numeric ranges against current attachments and the data needed by retained undo and redo commands. Deleting a component may leave its previous data in history.
- Keep the operator’s [action bindings](Actions.md) valid. If a recording is configured, its action list must still match. A build may change gameplay even when its schema is compatible. Recheck recorded poses after changing logic.
- The [loader](../Tools/Authoring/ScriptSource.cs) reads the entry DLL and its statically referenced sibling managed DLLs, up to 256 MiB combined. It shares the host’s Cosmic API and resolves private dependencies inside a collectible load context. Keep private dependencies next to the game. Dynamic plugin discovery and package restoration are outside this workflow.
- Replace a complete build and then request a status check. A managed digest covers the files actually read. It does not make a series of independent file replacements atomic. Publish interdependent outputs together.
- Restart the host after changing the SDK, a native module or the project path. The loader separately checks the adjacent native imports it knows about. It does not migrate native state or track arbitrary libraries loaded by game code.

## Lifetime and failure recovery

Stop background work, release resources and unsubscribe external events before leaving play. .NET [unloads a collectible context cooperatively](https://learn.microsoft.com/en-us/dotnet/standard/assembly/unloadability). Live objects, stack frames and delegates can retain the old assembly. `pendingUnloads` reports tracked retired builds that are still reachable or awaiting collection. A nonzero value immediately after replacement is normal. Growth across many collections needs investigation. Cosmic does not force a collection on each reload.

The host reports an exception from an unloading handler through `unloadErrors`. The new build can already be active. Read status before deciding to retry. An unload handler which blocks can delay the caller, even while the scene stays available to other commands. Keep unload handlers short.

A custom .NET host can call [`Project.ReloadScripts(expected, assembly)`](../Engine/Scripting/ReloadScripts.cs) between plays. It owns assembly loading, dependency resolution, binding and recording checks, and retirement of the previous context. Use the same native and managed ABI. See [the verification report](ScriptReloadEvidence.md) for the rejection tests, timing distribution and limits.
