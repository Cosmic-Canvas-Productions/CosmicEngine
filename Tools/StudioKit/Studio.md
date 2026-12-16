# Cosmic Studio on Windows

Extract the entire kit to a writable Windows x64 folder. Studio needs the .NET 10 Desktop Runtime and Vulkan 1.3. Rebuilding game components needs the .NET 10 SDK. Keep the directory layout intact.

## Open Relay

Double-click `OpenStudio.cmd`. The first launch prepares graphics pipelines. The editor loads the supplied C# assembly and the 126-object Relay scene. If you rebuild Relay, the launcher uses the rebuilt game in `Relay\bin\Release\net10.0`.

- Press **F5**. Roll with **WASD**, brake with **Space**, and press **R** to clear the lap without moving the marble. Visit the six pads in order. **F7** pauses or resumes. **F6** advances one paused tick. **Esc** returns to the authored scene. Click the Game view if the keys are going to another control.
- Select an object in Scene view or the hierarchy. Right-drag to orbit, middle-drag to pan and scroll to zoom. **F** frames the selection. **Home** resets the camera.
- Use **Q** to select, **W** to move, **E** to rotate or **R** to scale. Drag a handle. Hold **Ctrl** for increments of 0.25 units, 15 degrees or 0.1 scale. **Esc** cancels. Release to commit one edit. Use **Ctrl+Z** and **Ctrl+Y** to undo and redo.
- **Ctrl+F** searches the hierarchy. **Ctrl+D** duplicates a subtree. **Insert** creates an empty object. Use **+ Child** to create one under the selected object. Left and Right navigate and fold the tree. **F2** edits a selected name. Type an ID like `#42` to find an exact match. Double-click a mesh to create an object. Double-click a material to change the selected mesh’s first slot.
- **Ctrl+Shift+N** creates a new scene with a camera. **Ctrl+O** in edit mode opens a scene using the current project’s catalog and scripts. If the file cannot be loaded or another edit arrives, the open fails and your edits and undo history stay in place.
- During play, choose **Load level…** or **Ctrl+O** and select another trusted scene that uses the same scripts and assets. The original keeps running while the next one loads. You can also load while paused. Choose **Cancel load** to stay here. The incoming game starts at tick zero and inherits the previous running or paused mode. **Esc** returns to the original edit document with its selection, search and undo history. Project checkpoints are disabled in temporary levels.
- **Ctrl+S** asks for a new file the first time you save a bundled sample scene, a recovered scene or a new scene. Once you have named the scene, **Ctrl+S** updates that file. A file you explicitly open from the File menu can also be updated. **Ctrl+Shift+S** always asks for an unused name. Save before switching projects. Stopping play discards changes made by the running game.

## Build a game with multiple levels

In a trusted project press **Ctrl+L** to create, copy, rename, open or save a level. Press **Ctrl+Shift+G** to inspect and pin shared values during play. Follow [Change levels and keep game progress](GameLevels.md) to switch rooms, inspect a saved counter and grant an MCP client access to the project. The exported player begins in Start when there is no saved progress.

## Check a contact

Use **Probe** in the footer or **Ctrl+Shift+Q**. In the main window press **F5** to play, then **F7** to pause. In Relay select **Marble** in the hierarchy. Choose **Sphere**, **Above selection** and **Run probe**. You can also enter the origin and travel vector in metres. **From camera** uses the centre of the current view. Select a result to see its contact point and normal. Use **Select object** to inspect the hit. **Step + run** advances a tick with no input and repeats the query at the same coordinates.

**Ray** gives the nearest hit. **Sphere**, **Box** and **Capsule** report the first 64 bodies and the total. Use **Zero travel** on a shape to test for overlaps. Choose layers with the numbered buttons. Switch on **Sensors** to include triggers. In Relay the last sensor covers the starting marble. An agent can run these checks with `play_raycast` and `play_query_shapes`. Supply the current play revision. Neither tool advances time.

## Inspect a slow tick

Select **Profiler** in the footer or press **Ctrl+Shift+P**. Choose **Phases** and play. Select a tick to hold the graph while the game continues. The phase bars show where the time went. **Fit p99** brings ordinary ticks into view and marks peaks above the scale. **Go live** resumes the display. Switch to **Scripts** to identify the slowest callback and largest managed allocation on a particular tick. Per-script measurements add overhead.

Use **Save** for a new CSV of the displayed range. **Open** inspects a saved trace locally while the game continues. **Live session** returns to the current project. **Off** stops recording and keeps the samples. **Clear** drops the shared history. Closing the panel leaves recording as it was.

Studio and its MCP client share one capture. Start with `play_timing_summary`. Read `capture.version` before using `play_set_profiling`. Each reader can page separately with `play_timings`. Keep your own `next` cursor and check `missed` before joining two pages.

## Create a project

Use **Ctrl+N** in edit mode. Choose a parent directory and a new folder name. The **Desk fan** project has a working motor and a camera. **Balance** includes a playable physics scene. **Highline** creates a 3D platform game with its own model library. **Moonwake** creates a lantern-catching game with reusable bodies. **Empty** starts with a camera. Studio opens each project in its own window. Use **Ctrl+Shift+O** to open an existing `Game.cosmicproject`. Only open projects you trust. Builds and scripts run with your account’s privileges.

1. In the fan project, use **F5** to play. The motor turns at 45 degrees per second. Hold **A** for reverse or **D** for a faster forward spin. Stop with **Esc**.
2. Select **Rotor** in the hierarchy. Change its exposed speed and choose **Apply settings**. Use **Ctrl+Z** to undo and **Ctrl+Y** to redo the change. Use **Ctrl+S** to save this project’s main scene in place.
3. Use **Ctrl+E** to edit `Scripts\Rotor.cs`. **Ctrl+S** inside the code window saves the current source. **Ctrl+Shift+B** saves and builds it. Double-click a compiler error with a source location to go to the line. The last compatible assembly stays available if the build fails.
4. To add your own component, select an object and choose **New C# script** in the Inspector. Give the class a unique name. Keep the attachment option selected to attach it after a successful build. Undoing the attachment keeps the C# file. The Scripts tab also lists behaviours that you can attach with a double-click.
5. Stop play and choose **Build C#** after editing files in another program. If Studio reports a file conflict, keep the newer disk copy and review your changes before saving again. Scene undo and code editor undo are separate.

A project holds editable sources in its root and `Scripts`, content in `Assets`, extra scenes in `Scenes` and the C# reference in `API`. Keep these with the project file and `Game.csproj`. Studio keeps generated output under `Library`. It can reuse a matching build of the supplied template. For an edited project file with custom MSBuild inputs, it calls the SDK on every build. The Studio compiler disables automatic imports of `Directory.Build.props` and `Directory.Build.targets`. It leaves the IDE’s output directory alone. If the editor opens an older compatible assembly after a build failure, repair the current scripts and build again.

## Animate a character

Choose **Import a character** in the new project dialog. The [character walkthrough](CharacterGames.md) includes a sample GLB generator, controls, a C# component and instructions for independent actors and MCP inspection.

[Import and mix sound](AudioGames.md) to play music and effects from C# and monitor them through MCP. [Draw interactive game controls](GameUI.md) to add a live dial, a numeric display and two buttons. Each guide includes a complete script for a new Desk Fan project.

## Play Highline

Press **Ctrl+N**, choose **Highline** and create a project in a new folder. Press **F5** and click the Game view. Hold **D** to move right. Press **Space** near the edge of the first gap. Run up the slope, jump to the moving platform and jump again to the last deck. Light the three signals in order. **A** moves left, **W** and **S** move across the width of the deck, and **R** restarts. On a controller, move with the left stick, jump with the south button and restart with the north button.

To inspect a possible jump, pause with **F7** near the first gap. Select object **#1**. Open **Probe** with **Ctrl+Shift+Q** and choose **Path**, then **Use selection**. Set speed to **3.8, 6.25, 0**, gravity to **−18**, slope to **44**, step and snap to **0.28**, layer mask to **1** and length to **96** steps. Press **Trace path**. Select a step to see the capsule at that point. A path freezes its surroundings. The moving platform stays where it was when paused.

For launcher integration, read `CosmicStudio.json` in the extracted kit. It lists templates, capabilities, payload hashes and the supported project format. Use the fixed editor and tool paths from the kit. Confirm trust before opening a project or running any executable.

## Catch lanterns in Moonwake

Choose **Moonwake** with **Ctrl+N** and create a fresh project. Press **F5**, click the Game view and press **Space**. Use **A** and **D** to catch the falling lanterns with the star emblem. Catch at least four of six to keep a wave. Press **Space** to start the next wave or retry a missed one. Light all three crests to win. **R** resets the course. On a controller use the left stick, the south button to sail and the north button to reset.

Press **F7** during a drop and select the lantern or one of its children in the hierarchy. **Spawn pool** in the Inspector shows the root, status and use of that slot. **F6** advances one fixed tick. Check whether the root is queued, active, retiring or dormant. The original lantern and its light return to the edit scene on **Esc**. Select **Ferry** to change the travel speed and drop interval.

An authorized client can request `play_pools` for template `"2"` or one descendant. Use `play_observe_batch` with script `"7402"` and the returned root IDs to read all four lanterns together. Supply the current revision for each request and refresh after stepping.

## Capture a saved scene

For a project you trust, render a PNG from the saved camera without building scripts, starting Play, stepping physics or reading a save. Run this from the extracted kit root in PowerShell. Use absolute paths to a catalog project and a new file in an existing output folder.

```powershell
$assets = 'D:\My Games\Desk fan\Assets'
$preview = 'D:\My Games\Fan preview.png'
& '.\bin\Cosmic.Player\release\Cosmic.Player.exe' --authored --scene "$assets\Game.scene.json" --catalog "$assets\Game.assets.json" --capture $preview
if ($LASTEXITCODE) { throw 'Scene capture failed' }
```

For a project with imported art such as Highline or Moonwake, substitute `--library "$assets\Game.library.json"` for the catalog argument and its file. The first flag must be `--authored`. The default image is 640 by 360 after eight graphics frames at tick zero. Set `--size 960x540` for a larger picture. Give `--pipeline-cache` a dedicated writable folder to reuse graphics pipelines. The first run can be slow. This tool opens the scene and model files with the regular asset readers and needs Vulkan. Continue to obtain consent before processing a project.

The five built-in template images are available directly under `bin\Cosmic.Tools\release\Previews`. Use the lowercase template ID from `CosmicStudio.json` plus `.png`. Check the listed hash before displaying it. The Empty template deliberately shows the sky.

## Import a model

Press **Ctrl+N** and choose **Import a model**. Try `Meridian\Assets\Source\Meridian.gltf` from the kit. Give the project a fresh folder and a name. Leave the mesh list empty to take the active scene, or enter one exact mesh name per line. Choose **Import project**, review the result and open it. Studio copies selected dependencies into the project. Keep the `Assets` folder, including its library recipe, in source control.

In an imported project press **Ctrl+I** for the model library. The first import of a new project is already available. Use **Import model…** to select another local GLB or glTF. Choose a name and **Review model**. Read the selected meshes and any material warnings before you choose **Add to project**. The project keeps the new model and backs up the old recipe. Choose **Place copy** to add it to your scene. Ctrl+Z undoes placement. Save the scene separately.

### Project cache

The first import normally populates `Library\Content.cosmiccache`. Every time you open the project Studio checks the input files by content. This still reads source data. A changed recipe or source can reuse unchanged resource conversions. A fresh project open refreshes the cache after a library edit. Studio can rebuild from source when the file is absent or invalid.

Use only a private local cache in a trusted project. Keep the project's `Library` directory out of version control and game exports. To force a fresh conversion, close the project and remove its generated `Content.cosmiccache` file. Leave the source folders and recipe in `Assets` intact. The `--cache` flag on Studio configures graphics cache storage separately.

## Reuse a group

Select a branch in a project and press **Ctrl+P**. Choose **New prefab**, name it and use **Save prefab**. Keep the `Prefabs` folder in source control. Place independent copies in a scene from the same project. Set a parent, position and spacing, then connect any references to objects outside the branch. Each placement is a single undo step. Saving a new version of the prefab leaves existing instances unchanged.

## Give a model a collider

Start with the **Balance** project to see six saved bodies working with C# controls. Press **F5**. Hold **A** or **D** to tilt the beam. Hold **Space** to level it and slow the ball over the illuminated marker. After three stations, **R** clears the run and leaves the ball in motion.

1. In Scene view, select an object. Choose **+ Rigid body** for an unscaled, unparented rigid transform. A scaled or parented visual offers **+ Physics root**. That adds a new root around the whole selected branch. The branch leaves its previous parent and keeps its world appearance.
2. Select static, kinematic or dynamic motion. Select a box, sphere or capsule. For a box, use **Fit mesh** or **Fit branch** to enclose the transformed mesh boxes. A new root can move to the visual center. Existing bodies keep their pivot. A mesh catalog without bounds needs manual dimensions. Use child transforms to resize the art.
3. Inspect the wire outline. Gold indicates a draft. Apply the edit or create the root. Use **Ctrl+Z** to undo. A draft belongs to the local inspector. An agent cannot apply it. If the scene changes, review conflicts and fit again.
4. Save the project. During play, the editor can display velocity and activation for the selected body. Stop to return to the authored transforms. The component registers before script startup. Do not register that same object again in C#.

### Reuse a body during play

Enable **Start suspended** for a stored body. Applying this setting clears both launch velocities. The object stays visible and keeps its handle. It can return to the solver at a new pose. Scripts must request changes in `FixedUpdate`. Look for **Suspended** in the live inspector.

The sample in `MarbleRack\Rack.cs` switches between two saved bodies. Open the example with the .NET 10 SDK from this directory.

```powershell
.\Project.ps1 -Studio -GameDirectory .\MarbleRack -Catalog .\Game\Orbit.assets.json -Scene .\MarbleRack\Game.scene.json
```

Press **F5**. The first marble moves, then returns to its socket as the other starts moving. Pause with **F7** and select either marble in the hierarchy. Stop with **Esc**. Select **Marble rack** to inspect the two exposed references and adjust **Lift** between 2 and 5.

## Export a game

After exporting, [record the game](OfflineRecording.md) with its controls, UI, simulation timing and stereo mix.

In an open trusted project, stop play and finish inspector and script edits. Choose **File → Export game** or **Ctrl+Shift+E**. Select a new folder name. The default destination is the project’s `Builds` folder. Choose **Export game** and then **Open folder**. Run `Play.exe` from the complete folder.

Studio includes applied scene edits, even if the current scene has not been saved. It compiles the saved C# files and checks the package separately. An edit that invalidates the build cancels publication. Refresh, review the project and retry. A successful export leaves the editor, project files and undo history in place. The command-line export in `README.md` uses files on disk.

If the project has imported models and additional levels, review [Stream assets by level](GameLevels.md#stream-model-assets-by-level) to set CPU, upload and GPU limits. The game starts at level 0. If you have another level open, its applied changes go into that level’s file in the export.

## Protect your work

Studio checks the contents before replacing a file. If another program changed it, use **Save as** to preserve your version, then inspect both copies. Each update through Studio keeps the preceding file in a uniquely named `.bak` next to the scene. The next update in this window removes the previous backup only if its contents still match. Keep a separate backup of your project, including its catalog and scripts.

With a save directory, Studio writes recovery data about two seconds after the last edit and attempts a checkpoint every 20 seconds during continuous edits. It keeps two recent versions in `.cosmic-recovery`. If a session ends unexpectedly, launch the same project again with its original startup scene and save directory. Choose **File → Restore scene**. Studio skips the latest checkpoint if it fails its checksum. Save the recovered document under a new name. Recovery covers authored edits and excludes the running simulation, unapplied inspector fields and edits made after the last completed checkpoint.

## Attach a C# component

Select an object, open the Scripts tab and double-click a behaviour. Set the exposed properties in the inspector and choose **Apply settings**. Try this in a copy. A second copy of a game controller can break game rules. Check the Console for the object, phase and tick associated with an error. Double-click a script message to select the object.

From PowerShell in this folder, these commands rebuild and open the sample projects.

```powershell
.\Project.ps1 -Studio -GameDirectory .\Relay -Catalog .\Game\Orbit.assets.json -ReloadScripts
.\Project.ps1 -Studio -Meridian -ReloadScripts
.\Project.ps1 -Studio -ReloadScripts
```

Add `-Scene .\Scenes\YourCopy.scene.json` to choose another scene. To inspect without loading the game DLL, use `-WithoutScripts` in place of `-ReloadScripts`.

Edit `Relay\Relay.cs` and rebuild in a second PowerShell session with `.\Project.ps1 -BuildOnly -GameDirectory .\Relay -Catalog .\Game\Orbit.assets.json`. Stop play and use **Reload C#**. Changing an exposed type, removing a property still used by undo history or replacing a native plugin can require a migration or restart. See the starter kit’s `README.md` for the game project layout and further examples.

## Share a window with an MCP client

Use a trusted project. Opening or reloading a script assembly can execute arbitrary code with your account’s privileges. Generate an MCP server entry in PowerShell.

```powershell
$relay = @{ GameDirectory = ".\Relay"; Catalog = ".\Game\Orbit.assets.json" }
.\Project.ps1 @relay -BuildOnly
.\Project.ps1 @relay -McpConfig -Studio -ReloadScripts -AllowCopies
```

The last command prints JSON. Configure the client with the generated command and argument list. The client launches a **new shared Studio window**. A window opened earlier is independent. Omit `-AllowCopies` to withhold the copy, open and level tools and automatic recovery for this MCP launch. Omit `-ReloadScripts` to keep the current assembly loaded.

1. Call `studio_status`. Read the scene revision from `state.revision` and the camera token from `view`. Treat both as opaque strings.
2. Use those tokens with `studio_frame`, `studio_camera` or `studio_pick`. The pick takes normalized coordinates. It returns an ID without changing selection. Use `scene_select` to change it.
3. Pass the current scene revision with every edit. Re-read state after a rejected request. A person can move the camera or edit the scene while an agent is working.
4. Use `play_begin`, `play_step`, `play_observe`, `play_logs` and `play_end` to run repeatable checks. A play session started by an agent waits for explicit steps.
5. To share real-time play, use `studio_resume` with the current paused revision. To pause a running game, pass the `run` token from `studio_status` to `studio_pause`. The token expires on pause, manual stepping or stop. Only pause when the person wants you to. Use the returned revision to request an exact frame.
6. When allowed, call `scene_save_copy` with the current revision. It creates a new file and returns its name. It leaves the editor’s saved version unchanged. The `modified` field in `studio_status` tells you if there are unsaved edits. With the person’s agreement and a clean edit world, pass that current revision and the returned `file` to `studio_open_copy`. This replaces the shared document and clears selection history, undo and logs. Only the most recent 32 files created in this session are eligible. A modified copy or an arbitrary path is rejected.
7. For a temporary level, pause play and send `play_load_level` with `revision` and the saved `file` name. The editor keeps its original document and history. Supply `requirePrepared: true` to reject any level that needs a fresh solver on the activation thread. The response includes the new state, solver choice, preparation and activation times, memory counts and an outgoing cleanup warning. A successful switch invalidates old frame and run tokens. Use the new revision. `play_end` returns to the original document.
8. Close the window or disconnect the client. A visible Studio window stays open after a disconnect. Save wanted edits before closing.

## Share a project and edit its scripts

From the extracted Studio folder, use a trusted project in an existing parent directory. These commands create a fresh sample and print an MCP configuration for that project.

```powershell
.\NewGame.ps1 -Template DeskFan -Destination ..\StudioFan
.\Project.ps1 -Studio -TrustedProject ..\StudioFan -McpConfig -AllowProjectAuthoring
```

Use `-AllowProjectAuthoring` only with a client you trust to read, change, compile and run local code. A normal project session can edit the scene and run the available scripts. It omits the five source and build tools below. Add `-AllowCopies` separately to permit agent scene copies. Opening a second project in the UI does not carry the first window’s agent permissions to the new window.

1. Call `studio_project_status` for `state.revision`, the project `sources` digest and file names and digests.
2. Read a listed file in pages with `studio_script_source`. Supply `path`, `digest` and `offset`. Use the returned `next` cursor. After reviewing the source, replace the whole file with `studio_write_script` using the current scene revision, path, digest and content.
3. Alternatively, call `studio_create_script` with `revision`, `sources` and a new class `name`. Keep its returned script ID.
4. Re-read project status. Call `studio_build_scripts` with the current `revision` and `sources`. Check `succeeded`, the build output and `active` before using the result. Use `force` when you need the SDK to run even for an unchanged template.
5. Call `scene_scripts` with the latest revision, target object ID and the full ordered list of script IDs to retain, including the new ID. Use `play_begin`, `play_step` and `play_end` to test the behaviour. For the image, request the current scene and view tokens with `studio_status` before calling `studio_frame`.

## Share reusable assets with an MCP client

The Studio project connection can inspect and place prefabs and imported models. To let a client capture **new** prefab files include `-AllowPrefabWrites`. To allow model imports in a trusted imported project, supply only the selected source folders under the game's `Incoming` directory and include `-AllowModelImports`. Use a separate folder per model with all its external dependencies. Avoid links and unrelated files.

```powershell
.\Project.ps1 -Studio -TrustedProject ..\MyGame -McpConfig -AllowModelImports
```

Use `model_incoming` followed by `model_review`. Read the counts, meshes and warning pages. Call `model_import` in the same session with the returned revision, ID and digest. A changed input needs a new review. Use `model_list` to look up accepted IDs and `model_instantiate` to place copies. Project source editing, scene copies and export each require separate grants.

## Allow a client to export

Use a separate permission when the client may compile and verify a local Windows build. The build can execute project code. From PowerShell in the extracted kit, generate a project entry with this command.

```powershell
.\Project.ps1 -Studio -TrustedProject ..\StudioFan -McpConfig -AllowProjectExport
```

Call `studio_export_info` in edit mode. Pass its exact `revision` and `sources` to `studio_export_game`. The reply includes a fresh project-relative directory under `Builds` and a SHA-256 manifest digest. The client cannot choose an output path. Scene copies and source editing each have separate permissions. See `README.md` for how to verify and run the local game. When `streamingDefaults` is available, pass it as `streaming` to enable indexed model loading. Omit it for an ordinary export.

This is a local development preview. The editor reads back an offscreen frame for display. It does not measure player presentation speed.
