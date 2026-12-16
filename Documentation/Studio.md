# Cosmic Studio

Studio is the Windows editor for Cosmic projects. It shows the scene through the engine’s Vulkan renderer. You can edit objects, attach C# behaviours, play, inspect results and return to the authored world. A connected MCP client can share that same session.

**[Open Studio with Relay](../OpenStudio.cmd)** from a built checkout, or extract the [Windows Studio kit](../build/Cosmic-206/Cosmic-Studio-Windows-x64.zip) and double-click `OpenStudio.cmd`. Keep the entire kit in a writable folder. Use Windows x64, the .NET 10 Desktop Runtime and a Vulkan 1.3 driver. Creating and building projects requires the .NET 10 SDK. The first launch prepares graphics pipelines. Wait for the course to appear before testing controls.

![The move tool previews a change to the marble. The authored position remains in the inspector until the gesture is committed.](Studio.png)

## Take a first lap

1. Press **F5**. Roll with **WASD** or the arrow keys. Use **Space** to brake on each pad under the moving light. Two gates sweep across the course. **R** clears the lap and leaves the ball in place.
2. Press **F7** to pause. Use **F6** for one fixed step or **F7** to continue. Click the game view if the keys are going to another control. Press **Esc** to leave play.
3. Select **Marble** or type `#1` in the hierarchy. Enable the override beside **Drive**. Try `20`, choose **Apply settings** and play again. Stop to return to the edit world. Undo the change with **Ctrl+Z**.
4. To keep your own version, press **Ctrl+Shift+S** and choose a new file. The bundled scene stays available.

The [course guide](Relay.md) explains the game rules and replay. To create a project from scratch, follow [Create a game in Cosmic](Projects.md).

## Edit a scene

| Task | Control |
| --- | --- |
| Select | Click a mesh or choose an object in the hierarchy. Click **Scene** for the editor camera or **Game** for the game camera. |
| Navigate | Right-drag to orbit, middle-drag to pan and scroll to zoom. **F** frames the selected branch using its mesh bounds when available. **Home** resets the view. |
| Search | **Ctrl+F** focuses the hierarchy. Type a name or an exact ID like `#42`. Enter or Down selects the first match. Esc clears the search. Use Left and Right on the tree to navigate branches. |
| Create | **Insert** creates an empty object. **+ Child** adds one below the selection. Double-click a mesh under **Assets** to add it. |
| Change an object | **F2** focuses its name. **Ctrl+D** duplicates a subtree. Delete removes it. Undo and redo with **Ctrl+Z** and **Ctrl+Y**. |
| Manipulate | In edit mode, use **Q** to select, **W** to move, **E** to rotate or **R** to scale. Drag an axis and release to commit one edit. Esc cancels it. Hold Ctrl to snap to 0.25 units, 15° or 0.1 scale. |
| Set values | Enter transform values in the Inspector and use **Apply transform**. Use **Apply settings** for script overrides. Double-click a material under Assets to change the selected mesh’s first slot. |
| Add logic | Select an object and double-click a behaviour under **Scripts**. The Inspector also offers attachment controls. In a project, **New C# script** creates a source file. **Ctrl+E** opens the code editor. |
| Reuse physics bodies | Select [**Start suspended**](BodyPools.md). The object stays visible while waiting outside the solver. While paused, inspect **State** to distinguish suspension from sleep. |
| Add physics | Use **+ Rigid body** for a unit-scale rigid root. Use **+ Physics root** to wrap a scaled model or child. Box colliders offer **Fit mesh** and **Fit branch**. Toggle the collider overlay to inspect the proposed shape. See [physics authoring](ScenePhysics.md). |
| Export | In a trusted project, stop play, apply any unfinished edits and save the C# source. **Ctrl+Shift+E** opens [Export game](Export.md). It can capture committed scene edits before you save them. |
| Inspect a failure | Open **Console** to see messages, including the component, object, execution phase and tick. Double-click an object message to select the object when it still exists. See [script diagnostics](ScriptDiagnostics.md). |

The viewport renders at 1280 × 720 and scales to the available space. Studio checks the scene and camera associated with a pick before using its result. An edit or camera change that arrives during a gesture can invalidate the preview. Repeat the operation against the current view.

Use **File → Scene physics** for [gravity, solver steps and capacity](ScenePhysics.md#scene-physics-settings). Studio reviews conflicts when another editor changes the same setting. Applying a change adds one entry to the scene history. After **+ Physics root**, the hierarchy scrolls to the new parent. Clearing a search that hides the parent reveals the selection again.

Use **Ctrl+N → Import a model** for a [game with your own art](Models.md). In an imported game, press **Ctrl+I** to review more sources and place models from the library. You can also use **Models…** in Assets. The library stores a model once. Each placement creates independent scene objects. Studio checks the project sources on open and can [reuse conversions](ContentCache.md) from the last session.

Try **Ctrl+N → Balance** to [create a small physics game](Balance.md). The beam and guides are kinematic. The ball is dynamic. Select it in Play to see its motion in the inspector. Stop play to change friction or bounce. The official Relay sample creates bodies from scripts when Play starts. Its edit scene has no saved body components.

## Keep unfinished edits

Changing C# member names while keeping the same IDs preserves your saved script settings. For a different key or numeric type, use [FormerField](ScriptComponents.md#change-a-saved-field). The editor validates overrides in undo and redo before accepting a new assembly.

Click a value to edit it. If you change the selection while a field is pending, the Inspector stays on the object you were editing. This also happens when a connected agent selects a new object. Apply the pending section or discard it to follow the selection again.

If the scene changed, **Apply** checks each value you edited. For example, a rename can survive an independent position edit. Two edits to the same value require review. Check the latest object and the proposed change before confirming. If someone deletes the object, you can undo the deletion to recover the target.

Save and Play use committed values. An unapplied field stays local to this window and has no recovery copy.

## Save and recover scenes

**Ctrl+Shift+N** creates a scene with one camera. **Ctrl+O** opens a scene using the current asset catalog and scripts. Stop play first. To change catalogs or source projects use **Ctrl+Shift+O** and open the project file. A project opens in its own window.

- **Ctrl+S** updates the current writable document. In a new, recovered or bundled startup scene, Studio asks for a fresh file first. The default scene of a project you open can be updated in place. So can a file opened explicitly through the File menu.
- **Ctrl+Shift+S** always writes a new file. If another program changed the current file, use this to preserve your version, then compare both documents.
- Studio keeps the previous file in a uniquely named `.bak` next to the document. On a subsequent save it can remove its older backup after checking that the backup contents still match. Keep independent project backups or use version control.
- Opening checks a candidate scene before switching. A failed parse, missing asset, incompatible script or intervening edit leaves the current document and history available. A successful open starts a new history.

With an approved save directory, Studio writes a recovery checkpoint about two seconds after the last edit. During continuous editing it attempts one every 20 seconds. After an interruption, relaunch with the same project, startup scene and save directory. Choose **File → Restore scene**. Studio keeps two recent checkpoints per session and can fall back to the earlier one if the latest fails its checksum. It excludes active sessions. Save a recovered scene under a new name.

Scene recovery files cover committed authored changes. They exclude the live simulation, unapplied inspector fields, unsaved code buffers and edits made after the last completed checkpoint. Choosing to discard changes on a normal close can remove that session’s checkpoints.

## Reuse a group of objects

Stop play, select a branch and press **Ctrl+P** in a trusted game project. Choose **New prefab** to save the selection and its descendants. To place a copy, select a library entry, choose the parent and supply any required targets. The entire placement is one undo step. Saving or replacing a prefab is a separate file operation. The [prefab guide](Prefabs.md) covers spacing, external references, recovery and MCP permissions.

## Save a game in play

In a trusted game project, **Checkpoints** opens the local play slots. It pauses a running game. Select a slot and choose **Review slot**. A game that implements `ISaveState` can write the current values to a new version. Stop play and choose **Restore in play** to start a paused session from the saved data. When resuming, the clock shows the overall game tick and the current session tick. Use the [DeskFan exercise](Checkpoints.md#try-it-in-studio) to try this with one component.

Local controls do not grant writes to clients. A client with a configured slot can request its [status and restore](Checkpoints.md#share-a-checkpoint-with-an-agent). Enabling checkpoint writes authorizes new versions in that slot.

## Work with an agent

**Only use trusted local scripts and clients.** From inside the extracted Studio kit, generate a configuration for Relay.

```powershell
$relay = @{ GameDirectory = ".\Relay"; Catalog = ".\Game\Orbit.assets.json" }
.\Project.ps1 @relay -BuildOnly
.\Project.ps1 @relay -McpConfig -Studio -ReloadScripts -AllowCopies
```

The last command prints JSON for an MCP client. The client starts a new shared Studio window over standard input and output. A previously opened window has its own independent session. Omit `-AllowCopies` to withhold copy and reopen tools and the recovery directory for this launch. Omit `-ReloadScripts` to keep the current scripts. See [project access](Projects.md#edit-code-through-mcp) for the separate permission to edit and build C# files. For an export under the project’s Builds directory, see [export permission](Export.md#from-an-mcp-client).

| Operation | Procedure |
| --- | --- |
| Check current state | Call `studio_status`. Keep `state.revision`, `view` and, for real-time play, `run` as opaque strings. Check `inspectorTarget` and `pendingSections` before changing the selection. Review `modified` and `filePending` before switching scenes. |
| Inspect the image | Pass the scene revision and view token to `studio_frame`. The PNG contains the viewport, excluding the desktop and inspector. Move the camera with `studio_camera`, then obtain the updated tokens. |
| Pick | Use `studio_pick` with the current scene and view and normalized image coordinates. It reports an object ID. Call `scene_select` explicitly to select it. |
| Edit | Give each scene command the latest revision. Read the current state and reconcile changes if the command is rejected. A human edit has the same revision checks. |
| Place art | In an imported game, use `model_list` and `model_instantiate`. Only a client with `-AllowModelImports` can [review and add sources](Models.md#place-and-import-through-mcp) from `Incoming`. |
| Reuse objects | In a trusted project, inspect the [prefab](Prefabs.md#use-from-mcp) with `prefab_inspect` and pass its digest with the scene revision to `prefab_instantiate`. Only a client with `-AllowPrefabWrites` can use `prefab_capture`. |
| Reproduce a tick | `play_begin` starts paused for the agent. Use `play_step`, `play_observe`, `play_logs` and `play_end`. Request a frame while paused to inspect a particular tick. A paused capture starts a fresh lighting history. Intermediate views do not accumulate into that frame. |
| Share play | Use `studio_resume` with the current paused revision. To pause real-time play with the person’s agreement, pass the current run token to `studio_pause`. An earlier run token cannot stop a later play session. |
| Preserve a scene | `scene_save_copy` writes a new scene and returns a file name. It leaves the human editor’s save point unchanged. With a clean stopped world and the person’s agreement, use `studio_open_copy` with that file and the latest revision. The host checks the contents and limits this to its most recent 32 copies. |

A connected user can keep editing after the client disconnects. Closing the window ends the shared session. The [command implementation](../Studio/Editor/StudioCommands.cs) and [agent exercises](../Tests/Managed/StudioChecks/AgentTests.cs) show the expected tokens and error cases.

## Build from this checkout

Follow [the build instructions](../README.md) to prepare the C++ graphics build, physics module, managed projects and optional Switchyard game. Then run the Studio build from PowerShell in the repository root.

```powershell
.\Tools\BuildStudio.ps1 -Switchyard
.\OpenStudio.cmd
```

Omit `-Switchyard` if you have not built that game. The editor runs in a separate process from the player. The native SDK and native games can still build without the editor or .NET. Read the [editor checks](StudioEvidence.md) and [shared editing tests](EditingEvidence.md) for measurements and limits. See the [extracted kit guide](../Tools/StudioKit/Studio.md) for launch options.
