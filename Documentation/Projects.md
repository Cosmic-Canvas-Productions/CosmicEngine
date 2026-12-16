# Create a game in Cosmic

Start with [Cosmic Studio for Windows](../build/Cosmic-206/Cosmic-Studio-Windows-x64.zip), a writable folder and the .NET 10 SDK with Windows desktop support. Extract the entire archive and open `OpenStudio.cmd`. Existing projects can contain build steps and scripts that run with your account’s privileges. **Only open projects and builds you trust.**

The first viewport can take a few seconds while Studio prepares Vulkan pipelines. The kit shares a disposable graphics cache across projects it launches. On the [test PC](EditingEvidence.md), the first view with an empty cache took about 14 seconds. With Relay already open, a newly created game reached its first image in about four seconds at the median. You can check the build status in Studio. Wait for the scripts to finish before pressing Play.

**Desk fan** is a short exercise with a single script. **[Balance](Balance.md)** is a complete editable game with [saved rigid bodies](ScenePhysics.md), a moving platform, scoring and player input. With **Empty**, start with a camera and add your own objects. Choose [Import a model](Models.md) to start with a local glTF or GLB file. Press **Ctrl+I** in an imported game to add models and build assemblies. Each choice creates a separate project. Use **Ctrl+Shift+E** to [export the game](Export.md) from a trusted project.

## Your first component

1. Use **Ctrl+N** in [Studio](Studio.md). Choose **Desk fan**, give the game a name and choose a new folder under an existing directory. The project opens in its own window. The first build and first graphics startup take longer than subsequent opens.
2. Select **Rotor** in the hierarchy. Press **F5**. The five blades turn together because their parents descend from this object. Hold **A** to reverse or **D** to speed up. Press **F7** to pause and **F6** to step. Stop with **Esc**. The blades return to their authored positions.
3. In the Inspector, enable the override beside **DegreesPerSecond**, enter `90` and choose **Apply settings**. Play again. With no keys held, the fan makes a quarter turn in one second. Stop and use **Ctrl+Z** to undo the override. Use **Ctrl+Y** if you want to keep it. **Ctrl+S** saves the active project scene.
4. Open **Scripts** or press **Ctrl+E** and choose `Scripts/Rotor.cs`. Change the default from `45` to `75`. Use **Save and build** or **Ctrl+Shift+B**. Clear the override in the Inspector and apply the change before trying the new default. A saved override takes priority over the value in the source file.

![The desk fan project in Studio. Rotor is selected above the five blade assemblies and its exposed speed is visible at right.](Workshop.png)

The [Rotor source](../Tools/CommandLine/Templates/Rotor.cs.in) has three identifiers. Keep them stable when renaming fields or classes.

| Markup | Effect |
| --- | --- |
| `[Script(1)]` | Identifies this behaviour in the project’s scenes. Each attached object gets a fresh instance when play begins. |
| `[Expose(1, Minimum = -180, Maximum = 180)]` | Lets the inspector, command line and authorized agents set a speed per object. |
| `[Observe(2)]` | Exposes the current angle during play. A fresh start resets it. A checkpoint restores the saved value. |

`OnStart` remembers the authored local pose. `FixedUpdate` receives the engine’s time and input for one tick. The motor advances by speed multiplied by the fixed delta and builds its rotation from the starting pose. Children inherit the new matrix through the hierarchy. See [field types and object links](ScriptComponents.md) and [input actions](Actions.md).

Use **Checkpoints** beside Play to pause, save an angle and restore it in a new play session. A DeskFan export also restores its angle when launched interactively and writes it on clean exit. [Save and resume a game](Checkpoints.md) explains how to add the same behavior to your own scripts.

## Add another behaviour

When your project already has saved script settings, read the [field migration example](ScriptComponents.md#change-a-saved-field) before changing an exposed field ID or its type. Studio checks the active scene and the history it can still reach.

Select an object, choose **New C# script** and name the class `Turntable`. Use a unique name starting with a capital ASCII letter. Leave **Attach after the build** selected to add the new component after compilation. The [generated component](../Tools/CommandLine/Templates/Behaviour.cs.in) turns around its local Y axis. Try attaching it to a new mesh in the Empty project. Avoid placing two components that both write the same transform on Rotor.

The source editor supports **Ctrl+F**, undo and **Ctrl+S**. Double-click a compiler diagnostic with a source position to move to that file and line. If you prefer your own editor, save there and choose **Build C#** in Studio. A changed file on disk must be reviewed before Studio can overwrite it. Scene undo removes the attachment and keeps the source file. Manage code changes in your source editor or version control.

![The C# editor with Rotor open, its speed and angle fields, and a successful build shown below.](StudioCode.png)

To build a rigid-body behaviour, follow [the falling ball exercise](Physics.md#try-a-falling-ball). For a larger example, see [Relay](Relay.md). A project created from imported art can also use its own meshes. Follow [the importer guide](Content.md) for material and animation limits.

## Verify the game without opening a window

Run this in PowerShell from the extracted **Studio** kit. Use a fresh destination. The commands create a second game and a separate scene copy. The final command prints a configuration for a trusted MCP client.

```powershell
.\NewGame.ps1 -Template DeskFan -Destination ..\StudioFan -Name "Workshop fan"
$game = "..\StudioFan"
.\Project.ps1 -GameDirectory $game -BuildOnly
.\Project.ps1 -GameDirectory $game -Observe -ObjectId 1 -Component 1 -Ticks 120
$copy = "..\StudioFan\Scenes\Fast.scene.json"
.\Project.ps1 -GameDirectory $game -Inspect -ObjectId 1 -Component 1 -Set "DegreesPerSecond=90" -SaveAs $copy
.\Project.ps1 -GameDirectory $game -Scene $copy -Observe -ObjectId 1 -Component 1 -Ticks 120
.\Project.ps1 -Studio -TrustedProject $game -McpConfig -AllowProjectAuthoring
```

Look for **45°** in the first `Angle` result and **90°** in the second, allowing for floating-point rounding. Both results are at tick 120. `Fast.scene.json` holds the speed override. The project still opens its original scene by default. To inspect the copy, choose **Ctrl+O** and select it inside the `Scenes` directory.

**The last command explicitly grants code access.** Omit `-AllowProjectAuthoring` for scene editing and play with existing scripts. Add `-AllowCopies` separately to let the agent save new scenes. Starting the configured client opens a dedicated window. A project you open separately from that window does not inherit these options.

## What to keep

| File or directory | Purpose |
| --- | --- |
| `Incoming` | Place local source trees here to [offer them to an agent](Models.md#place-and-import-through-mcp). Only imported projects use this folder. Accepted assets have independent copies in `Assets`. |
| `Prefabs` | Reusable [scene branches](Prefabs.md) with project-local asset and script IDs. Keep these files in source control. Placing a branch expands it into ordinary scene objects. |
| `UserData` | Local [play checkpoints](Checkpoints.md). Leave them out of source control. Exporting a game does not include them. |
| `Builds` | Local [Windows exports](Export.md). Keep them separate from sources and the Library build cache. Each export goes to a new directory. |
| `Game.cosmicproject` | Project identity, name, format version and content kind. Open it with **Ctrl+Shift+O**. |
| `Game.csproj`, `API/Cosmic.dll` | C# build settings and the matching Cosmic API. Keep the project, host and API versions compatible. |
| `Assets` | The default `Game.scene.json` and either `Game.assets.json` for the supplied gallery or `Game.library.json` for imported art. Preserve the referenced art and its relative paths. |
| `Scripts`, root `*.cs` | Editable C# sources, including subdirectories under Scripts. Keep any custom build inputs and dependencies as well. |
| `Scenes` | Additional documents and scene copies. Include any other directories where you deliberately save scenes. |
| `Library`, `bin`, `obj` | Generated files. Studio owns private builds under Library. Imported games also keep a [local content cache](ContentCache.md) here. The command-line player and IDE have separate build outputs. |

A source file can be up to 1 MiB. Studio accepts up to 1,024 scripts totaling 32 MiB in UTF-8. A rebuild checks the scene, current sources and retained history before accepting a new assembly. Compilation runs on a worker and has a three-minute timeout. A failure during an edit leaves the previous compatible build active. Check build output before assuming play will use a recent source change.

Studio can reuse a matching build of the supplied template. With a custom project file it runs the SDK on every build, since an external import can change independently of the source list. Automatic parent-directory `Directory.Build.props` and `Directory.Build.targets` imports are disabled in Studio. Explicit imports remain trusted project code. See [script replacement](ScriptReload.md) for schema restrictions. Restart Studio to change native code.

## Edit code through MCP

Use the configuration printed above only with a client you trust to read, modify, compile and run local code. The scene and its source files have independent change checks.

1. Call `studio_project_status`. Keep `state.revision`, `sources` and the path and digest for the desired file.
2. Use `studio_script_source` with that path, digest and a zero offset. Follow each returned `next` cursor until the whole file is available. Replace the complete file through `studio_write_script` with the current revision, path, digest and content. To create a component instead, use `studio_create_script` with the revision, sources digest and a new class name.
3. Read the status again. Call `studio_build_scripts` with the current revision and sources digest. Review `succeeded`, the diagnostics and `active`. A successful file write does not guarantee a successful build.
4. Attach the returned script ID with `scene_scripts`. Supply the full ordered list of script IDs the object should retain. Use the latest scene revision.
5. Call `play_begin`, `play_step`, `play_observe` and `play_end` to check the behaviour. Use [the shared viewport](Studio.md#work-with-an-agent) for visual confirmation.

If another person or client changed a file or scene while you were working, reread the affected state and reconcile the change. Do not retry a stale write with a fresh token and old contents.

Read the [project checks](ProjectEvidence.md) for the tested failures, timing and limits of this preview.
