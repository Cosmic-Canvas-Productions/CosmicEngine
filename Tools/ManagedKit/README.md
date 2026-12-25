# Cosmic C# starter project

[Change levels and keep game progress](GameLevels.md) includes a C# component for a two-room project. The visual steps use the Windows Studio kit. The same scripting and checkpoint APIs are in the starter.

Extract this local preview to a writable Windows x64 folder and keep the directory layout intact. The player requires the .NET 10 runtime and a compatible Vulkan 1.3 driver. Building your own components requires the .NET 10 SDK.

## Play

Double-click `PlayMeridian.cmd` to play the brass dial puzzle. A/D turn the sun, W/S turn the moon. Align both under the red marker at the top and release the controls. Press F5 after changing an imported texture. The title reports the reload result. Run `.\PlayMeridian.cmd --check` to replay the solution offscreen and compare the final transforms to a separate headless run.

Double-click `Play.cmd` to open `Game\Observatory.scene.json` with the bundled Orbit components. Use A/D to reverse or accelerate the orbit, W/S to raise or lower the ivory moon, Space to pause, F6 to step while paused, and Esc to exit. You can also drop a scene copy onto `Play.cmd`.

Run `.\Play.cmd --check` for a 15-frame offscreen run with the bundled assembly. It verifies the final transforms against a headless replay. The launchers reuse Vulkan pipeline data in the sibling `Cache` directory when supported. The first launch can take longer. The cache is disposable. Keep it out of source control and share only your game files.

## Relay and rigid bodies

If this kit includes `PlayRelay.cmd`, double-click it to play a 3D marble course with the optional Jolt module. Roll with WASD or the arrow keys, brake with Space and use R to start a new lap. Clear all six pads in the order shown by the moving light. Two moving bars can knock the ball away from its route. F7 pauses and F6 advances one tick while paused.

Run `.\PlayRelay.cmd --check` to verify the recorded lap against the bundled scripts. To rebuild the C# source and play or inspect your version, run the commands below from the extracted directory.

```powershell
.\Project.ps1 -GameDirectory .\Relay -Catalog .\Game\Orbit.assets.json -BuildOnly
.\Project.ps1 -GameDirectory .\Relay -Catalog .\Game\Orbit.assets.json -Diagnostics
.\Project.ps1 -GameDirectory .\Relay -Catalog .\Game\Orbit.assets.json -McpConfig -Diagnostics -ReloadScripts
```

The launcher uses the bundled `Relay\Compiled` build. `Project.ps1` uses your local build. The recording checks exact poses and can fail after changes to physics, gameplay or the scene. The native module and its license are included only in physics builds.

## Marble Rack

Physics builds include a two-marble example in `MarbleRack\Rack.cs`. Both marbles start suspended in `MarbleRack\Game.scene.json`. The script puts one marble in motion, then returns it to its original socket and rolls the other. The decorative needle updates independently. Use the .NET 10 SDK and run these commands from the kit folder.

```powershell
$rack = @{
    GameDirectory = ".\MarbleRack"
    Catalog = ".\Game\Orbit.assets.json"
    Scene = ".\MarbleRack\Game.scene.json"
}
.\Project.ps1 @rack -BuildOnly
.\Project.ps1 @rack -Observe -ObjectId 1 -Component 7120 -Ticks 181
.\Project.ps1 @rack -McpConfig
```

At tick 181, expect two turns, one stored marble and two membership changes. Use `.\Project.ps1 @rack` to watch the loop in the player. The MCP configuration grants a local client access to the project in memory. Run only trusted assemblies.

## Script diagnostics

Call `item.Log("Checkpoint reached")` from `OnStart`, `OnReady` or `FixedUpdate`. Include values with `item.Log($"Fuel left={fuel:F2}", LogLevel.Warning)`. Prefer changes of state and unexpected events over per-tick messages. Each record captures the generation, tick, object ID, script ID and phase. A logged error leaves play running. An exception aborts play and is marked as a failure.

Run `.\Project.ps1 -GameDirectory .\MyGame -Diagnostics` for player output at exit. Add `-Diagnostics` to an `-Observe` command to send messages to the error stream while keeping the result on standard output. The current log retains the last 256 records, each with up to 512 UTF-8 bytes. Exceeding either limit is reported. Exiting the host discards its in-memory history.

To share messages with a trusted agent, add `-Diagnostics` when generating `-McpConfig`. Call `play_logs` with an optional `limit` from 1 to 32. Pass the returned `next` string as `cursor` on the next call. Continue while `more` is true. A positive `missed` count reports overwritten records. Each reader has its own cursor. Reuse it across play and stop, including after a failed command. Start a new cursor when you restart the server.

Only share diagnostics with clients you trust. Messages may include exception details from the game. Keep passwords, keys and private data out of log messages. The server offers this command only when started with trusted scripts and diagnostics enabled.

## Measure fixed ticks

Use a new CSV path for each run. These commands exercise the suspended bodies and save the last 360 ticks. Expect one membership change at tick 1 and two at tick 181. The final command prints an MCP configuration for a separate session.

```powershell
$rack = @{
    GameDirectory = ".\MarbleRack"
    Catalog = ".\Game\Orbit.assets.json"
    Scene = ".\MarbleRack\Game.scene.json"
}
.\Project.ps1 @rack -BuildOnly
.\Project.ps1 @rack -Observe -ObjectId 1 -Component 7120 -Ticks 360 -TickProfile scripts -TickCsv .\Rack.csv
Import-Csv .\Rack.csv | Where-Object MembershipChanges -gt 0 |
    Select-Object Tick, Suspended, MembershipChanges, SlowObject, SlowScript
.\Project.ps1 @rack -McpConfig -Diagnostics
```

Use `-TickProfile phases` for the whole callback pass and solver costs. Use `scripts` for callback identity at additional cost. The player also accepts `--profile phases` or `--profile scripts` with an optional `--profile-csv FILE`. It keeps the last 2,048 fixed tick attempts. The summary goes to standard error. In Studio, press **Ctrl+Shift+P** and use **Open** to inspect a CSV.

A trusted diagnostics client can read `play_timing_summary`, supply `capture.version` to `play_set_profiling` with `mode` set to `off`, `phases` or `scripts`, and page through `play_timings` with the returned `next` cursor. Recording starts off. Turning it off keeps the samples. Passing `clear = true` discards the history for all readers.

## Controls and recordings

Use the [offline recording guide](OfflineRecording.md) to render an exported game to a timed PNG sequence with its input replay and synchronized audio.

The samples use WASD, arrows, the first available gamepad's D-pad and its left stick. Games can assign up to eight local players. Developer shortcuts only take unclaimed keys. F7 or Pause toggles pause, Space also works when unbound, and F6 advances one paused tick. Escape exits unless the game consumes it. Use `--no-developer-keys --game-escape` on Play.exe to give your game those controls. A script can call `item.RequestExit()` from a Quit action. Gamepads can connect and disconnect during play.

Meridian's **Reset** action is bound to R, the middle mouse button and the north gamepad button. The alternative below uses IJKL or arrows to turn, and Space, right mouse or the right trigger to reset. Omit `-Bindings` to use the defaults.

```powershell
.\Project.ps1 -Meridian -BuildOnly
.\Project.ps1 -Meridian -Inspect -Bindings .\Meridian\Alternate.bindings.json
.\Project.ps1 -Meridian -Bindings .\Meridian\Alternate.bindings.json -Record .\Dial.creplay
.\Project.ps1 -Meridian -Replay .\Dial.creplay
.\Project.ps1 -Meridian -McpConfig -Replay .\Dial.creplay
```

The third command starts the game. Play and exit with Esc. Choose a new recording name each time. The fourth command replays offscreen and checks the final world transforms. The last prints a configuration that allows the server to inspect that recording. Inspect the steps with `play_inputs`. Use `play_begin` and then `play_replay` to follow the recording at up to 1,200 ticks per call. Supply the latest revision, then read `state.revision` and `remaining`. When `remaining` reaches zero, check `matched` and inspect the scene before `play_end`. You can still send individual steps to `play_step`. Only a recording chosen at startup is accessible. The agent cannot name a different file.

A recording holds up to 24 hours of 120 Hz input in 4,096-tick pages, subject to a 512 MiB input budget and 16 MiB for checks. Both `.creplay` and `.replay` work. Keep the matching game, scripts and art. The Player checks the script module, game, seed, starting checkpoint and export identity when present. New recordings check transforms and script contributions at the start, during play and at the end. Implement `IReplayState.ReplayChecksum` for important private state. Use `item.ReplaySeed` to initialize deterministic game logic. Pauses, presentation timing, external services and other sources of randomness are outside the recording.

Declare game actions once in the game assembly. Use stable IDs from 1 to 256 and unique names. These lines go below `using Cosmic;` and above the namespace or first class.

```csharp
[assembly: GameAction(1, "Sprint", "Key.LeftShift", "Mouse.Right", "Pad.South")]
[assembly: GameAction(2, "Jump", "Key.Space", "Pad.North")]
```

In `FixedUpdate`, use `item.Buttons.Down(1)` to sprint while held and `item.Buttons.Pressed(2)` to jump once. Read `item.Buttons.Released(2)` for the release. All scripts see the same transitions during a tick. The `Move.cs` template already declares Sprint. Edit the existing declaration when using that template.

The command-line inspector lists action IDs, names and bindings. The MCP command `play_actions` returns them for a trusted game. A step with `"held":["Sprint"]` holds the button throughout the step. Include the name again to keep holding it. Omitting it releases the button. A step with `"taps":["Jump"]` produces both transitions on its first tick. See `Meridian\Reset.input.json` for a hand-authored solution that resets and solves the puzzle again.

You can also replay and verify that example from the extracted kit with the bundled game assembly.

```powershell
$player = '.\bin\Cosmic.Player\release\Cosmic.Player.exe'
$game = @('--scene','.\Meridian\Assets\Game.scene.json',
          '--library','.\Meridian\Assets\Game.library.json',
          '--scripts','.\Meridian\Compiled\Meridian.dll')
& $player @game --frames 201 --input .\Meridian\Reset.input.json --record .\Solve.creplay --verify
& $player @game --replay .\Solve.creplay --verify --capture .\Solved.png
```

The final tick is 804 in both runs. Choose fresh file names for the recording and image.

## Create a C# project

From the extracted folder, run these commands in PowerShell. Use a new destination whose parent already exists.

```powershell
.\NewGame.ps1 -Template DeskFan -Destination ..\MyFan -Name "Workshop fan"
.\Project.ps1 -GameDirectory ..\MyFan -BuildOnly
.\Project.ps1 -GameDirectory ..\MyFan -Inspect -ObjectId 1 -Component 1
.\Project.ps1 -GameDirectory ..\MyFan
```

The example has 94 objects. The engine starts the scene, creates the attached `Rotor` behaviour and calls its fixed update 120 times per simulated second. The fan spins at 45 degrees per second. Use **A** to reverse it and **D** to speed it up. Change `Scripts\Rotor.cs` and rebuild to change the game.

Choose `-Template Empty` for one camera and no attachments. With the physics module, use `-Template Balance` for a playable tilting beam. For a character course with its own model library, choose `-Template Highline` in a kit with physics. Choose `-Template Moonwake` in the same kit to try a game with reusable objects. All templates include `Game.cosmicproject`, a C# project, a copy of the Cosmic API, either a mesh catalog or a model library, and editable sources. The Studio archive also lets you open these projects with `.\Project.ps1 -Studio -TrustedProject ..\MyFan`. Only open trusted projects. MSBuild and game code can run with your account’s privileges.

In Balance, hold **A** or **D** to tilt the beam toward the illuminated station. Use **Space** to level the beam and brake. Settle at all three stations to finish. Press **R** to clear the score while retaining the ball’s momentum.

## Animate a character

[Create GPU particle effects](Particles.md) from C# or attach an emitter to a scene object in Studio. The guide covers playback, time, appearance and GPU budgets.

[Generate Mica, a clockwork courier](CharacterGames.md), or bring your own skinned glTF. The character project includes an editable C# controller. The guide shows how to blend clips, inspect the pose clock through Studio and MCP and export a standalone game.

[Import and mix sound](AudioGames.md) to play music and effects from C# and monitor them through MCP. [Draw interactive game controls](GameUI.md) to add a live dial, a numeric display and two buttons. Each guide includes a complete script for a new Desk Fan project.

## Climb and jump in Highline

From a kit with physics, create a working copy and use PowerShell 7 to play it. Keep your own work outside the installation.

```powershell
.\NewGame.ps1 -Template Highline -Destination ..\MyCourse -Name "My course"
.\Project.ps1 -GameDirectory ..\MyCourse -BuildOnly
.\Project.ps1 -GameDirectory ..\MyCourse
```

Hold D to travel right and jump with Space near the edge of a platform. Collect three stars and press R for another run. Edit `Scripts\Courier.cs` to change the movement settings. `WalkingMotor.cs` drives a kinematic capsule with `item.Physics.TestMove`. The chosen world velocity includes gravity, jump input and motion inherited from supports. `TraceCapsule` predicts a sequence against the current positions of solid static and kinematic bodies. Only moving a body and completing a tick changes the scene.

## Catch lanterns in Moonwake

Use PowerShell 7 from a kit with physics. Choose an unused destination.

```powershell
.\NewGame.ps1 -Template Moonwake -Destination ..\Harbor -Name "My harbor"
.\Project.ps1 -GameDirectory ..\Harbor -BuildOnly
.\Project.ps1 -GameDirectory ..\Harbor
```

Press Space to start each wave or retry. Steer with A and D. Catch four of the six falling lanterns to light a crest. Complete three waves or press R to start over. The ferry records completed waves in a checkpoint when saving is enabled. Mid-wave saves depart from the last completed wave.

In `Scripts\Ferry.cs` the kinematic sensor issues spawns and checks contacts after physics. In `Scripts\Lantern.cs`, `[Script(7402,PoolSize=4)]` reserves the original root and three extra copies of its branch. The engine starts all four scripts once per Play. Each activation gets its own handle. Reset script-owned values in the spawn and despawn listeners. Hiding a visual using `item.Visible=false` leaves physics and scripts active. Retire a handle through `item.Spawns.TryRetire` when you need to park the body too.

## Capture a saved scene

For a project you trust, render a PNG from the saved camera without building scripts, starting Play, stepping physics or reading a save. Run this from the extracted kit root in PowerShell. Use absolute paths to a catalog project and a new file in an existing output folder.

```powershell
$assets = 'D:\My Games\Desk fan\Assets'
$preview = 'D:\My Games\Fan preview.png'
& '.\bin\Cosmic.Player\release\Cosmic.Player.exe' --authored --scene "$assets\Game.scene.json" --catalog "$assets\Game.assets.json" --capture $preview
if ($LASTEXITCODE) { throw 'Scene capture failed' }
```

For a project with imported art such as Highline or Moonwake, substitute `--library "$assets\Game.library.json"` for the catalog argument and its file. The first flag must be `--authored`. The default image is 640 by 360 after eight graphics frames at tick zero. Set `--size 960x540` for a larger picture. Give `--pipeline-cache` a dedicated writable folder to reuse graphics pipelines. The first run can be slow. This tool opens the scene and model files with the regular asset readers and needs Vulkan. Continue to obtain consent before processing a project.

## Export a local Windows game

Use the .NET 10 SDK on the build machine. Choose a trusted project and an unused folder. Export compiles the saved C# files, opens the saved main scene, packages the assets and verifies the result in a child process. An optional `-Scene` chooses another saved scene from the same project.

```powershell
.\ExportGame.ps1 -TrustedProject ..\MyFan -Destination ..\WorkshopGame
..\WorkshopGame\Play.exe --verify-build
..\WorkshopGame\Play.exe
```

Keep the entire folder together, including `Game.cosmicbuild`, `Assets`, `Scripts` and `licenses`. The player needs the .NET 10 x64 runtime and a compatible Vulkan driver. It does not need the editor, project, compiler or source art. Launch `Play.exe` with that exact file name. The local pipeline cache lives under `%LOCALAPPDATA%\Cosmic\Games`.

For imported model projects with registered levels, add `-Stream` to opt into [model streaming and memory limits](GameLevels.md#stream-model-assets-by-level). The defaults try to preload up to 128 MiB of reachable assets. Run the exported player with `--verify-build` to see the maximum two-level overlap.

The verification command checks every listed file and the scene bindings. Test gameplay too. An intact manifest cannot establish that a project is safe to run. Use trusted games only. This build supports local testing. Review licenses and test on your target PCs before sharing a game.

## Start a game from your own art

From the extracted folder, use a local glTF 2.0 or GLB with rigid triangle meshes. Keep any external buffers and PNG or JPEG files beside the model or below its folder. Choose a new game directory with an existing parent. This example uses Meridian's art to create a fresh project without the puzzle scripts.

```powershell
.\NewGame.ps1 -Source .\Meridian\Assets\Source\Meridian.gltf -Destination ..\MyGame
.\Project.ps1 -GameDirectory ..\MyGame -BuildOnly
.\Project.ps1 -GameDirectory ..\MyGame -McpConfig -Preview -AllowCopies
```

The importer copies the selected sources under `MyGame\Assets\Source` and creates `Game.library.json` and `Game.scene.json` under `Assets`. Use `-Mesh 'Solar dial'` for a single named mesh or `-SceneIndex 1` for the second glTF scene. Optional controls include `-TextureSize 512` and `-ChartDensity 16`. Unsupported material features and omitted attributes need explicit `-Approximate` where a fallback exists. Read the warnings.

The new project includes `Move.cs` as script ID `"1"`. Hold Left Shift, right mouse or the south gamepad button to double its speed. To attach it to the solar dial with a custom speed, run the following in PowerShell. Use another mesh name for your own art.

```powershell
$game = '..\MyGame'
$index = .\Project.ps1 -GameDirectory $game -Inspect | ConvertFrom-Json
$dial = $index.objects | Where-Object name -eq 'Solar dial'
.\Project.ps1 -GameDirectory $game -Inspect -ObjectId $dial.id -Component 1 -Attach -Set 'Speed=0.75' -SaveAs ..\MyGame\Edited.scene.json
.\Project.ps1 -GameDirectory ..\MyGame -Scene ..\MyGame\Edited.scene.json
```

Use A/D and W/S to move the attached object. Edit the scripts at the project root or in its `Scripts` folder. After changing C#, rebuild and restart the player. A server with `-ReloadScripts` can replace the build between plays.

The script declares `[Observe(10)] public bool Sprinting` and `[Observe(11)] public System.Numerics.Vector3 Position`. Inspect the saved settings and live values separately. The following example reuses `$game` and `$dial` from the previous commands.

```powershell
$scene = Join-Path $game 'Edited.scene.json'
.\Project.ps1 -GameDirectory $game -Inspect -Scene $scene -ObjectId $dial.id -Component 1
.\Project.ps1 -GameDirectory $game -Observe -Scene $scene -ObjectId $dial.id -Component 1 -Ticks 43
```

The second command starts a private session, advances 43 ticks with no input and reads the fields at that tick. `-Ticks` accepts 1 through 65,536. Replace `-Ticks 43` with `-Replay FILE` to read the final values of a matching recording. With `-Replay FILE -AtTick 65538`, the inspector follows the first 65,538 inputs. The recording must reach the requested tick. Tick zero shows the initialized state. Partial playback checks the verification points it crosses. Reaching the end also checks the final poses.

Use `-GameDirectory` for a project that has a `Game.cosmicproject` file. The launcher passes the project ID to Player, the live inspector and the MCP session for recording or replay. This lets you inspect a Studio recording against the same project and compiled scripts. Older recordings made without a project ID still work. For a direct command, include `--game-id UUID` from the project manifest alongside `--record` in Player or `--replay` in Player or Cosmic.Tools. The ID alone opens no save files. A recording from a published game needs that export, and a recording started from a checkpoint also needs the same starting save.

Over MCP, `scene_script_fields` lists the available observations. After `play_begin` or `play_step`, supply `play_observe` with the exact current `revision`, object `id` and `script`. Reading leaves the revision unchanged. Observations never enter the saved override list.

An agent can use `scene_list` to choose the mesh, `scene_scripts` to attach script `"1"`, `scene_set_script_fields` to set its speed and `scene_save_copy` to save a new document. Supply the returned filename to `-Scene`.

The new game also has a project ID and a `Game.cosmicproject` file. In the Studio kit, use `.\Project.ps1 -Studio -TrustedProject ..\MyGame` to edit the project. Drag another copy from Project into Scene or use **Assets → Import glTF or GLB** to review additional art. Save the scene to keep the placements. **Ctrl+P** opens the prefab library for objects with scripts, physics and references. See `Studio.md` in the Studio kit.

### Reopen an imported game

The importer can prime `Library\Content.cosmiccache` during project creation. In a trusted project Studio checks the source bytes and cooker version before reusing this file. Keep `Library` out of source control. Use only a private cache on local storage. Close the project before removing a disposable cache. Keep `Assets` and its source library recipe.

To compare loading a source recipe with a private cache, use a separate writable folder outside the game’s `Assets` folder. Choose a new name below an existing parent directory.

```powershell
$tool = '.\bin\Cosmic.Tools\release\CosmicImport.exe'
& $tool check ..\MyGame\Assets\Game.library.json --cache ..\MyGame\CheckCache --repeat 2
```

Look for `cache=empty` on the first read and `cache=hit` on the second. An occupied, incompatible or damaged cache never makes missing source files usable. The player reads the exported pack independently of the editor cache.

### Add more art and cook a pack

Place a second model and its local dependencies inside the game's `Assets` folder. Use a project-relative path for the model. The two recipe arguments are filesystem paths. The output must be a new sibling of the input recipe. The existing IDs, import settings and authored objects are preserved. No new objects are placed automatically.

```powershell
$importer = '.\bin\Cosmic.Tools\release\CosmicImport.exe'
$assets = '..\MyGame\Assets'
& $importer add "$assets\Game.library.json" 'Props/Lamp.glb' "$assets\Room.library.json" --details
.\Project.ps1 -GameDirectory ..\MyGame -Library "$assets\Room.library.json" -McpConfig -Preview -AllowCopies
& $importer cook "$assets\Room.library.json" "$assets\Room.cpack"
.\Project.ps1 -GameDirectory ..\MyGame -Library "$assets\Room.cpack"
```

Use your own filename for `Props/Lamp.glb`. The pack contains the model, images, lighting charts and dependency information. Keep the scene file and game assembly alongside your deployment. For further art edits open the JSON recipe. F5 reloads compatible changes to the chosen library while the player is running. Reopen the project when changing its asset layout.

## Modify an example

Change `Game\Orbit.cs` and run `.\Project.ps1` in PowerShell. It compiles the C# project and starts the player with your new assembly. `Play.cmd` always uses the original assembly. To open another document with your compiled scripts, pass `-Scene .\Game\MyCopy.scene.json`.

For the imported puzzle edit `Meridian\Meridian.cs` and run `.\Project.ps1 -Meridian`. Add `-Meridian` to the build and MCP commands below to select that project. `PlayMeridian.cmd` always uses its bundled assembly.

A public component inherits `Cosmic.Behaviour`. Assign a unique nonzero ID with `[Script(7001)]` and attach it to an object with `"scripts": ["7001"]`. Cosmic calls `OnStart`, then `FixedUpdate` at 120 Hz, then `OnStop`. Write `context.Local` to move the object. Its children inherit that motion. `context.World` is the pose at the beginning of the phase. `context.Move` contains the two input axes. Assemblies run with your process privileges. Build and load only trusted code.

Orbit's six meshes and ten materials are listed in `Game\Orbit.assets.json`. Its source keys refer to the compiled procedural model. You can change display names independently. Keep the stable IDs consistent with scene references. Matrices use 16 numbers, with translation at offsets 12 through 14. The first camera is active.

When a component needs its peers to finish registering before it can initialize a pose, implement `IPlayReady` and add `public void OnReady(ScriptContext item)`. Cosmic calls it once after all `OnStart` calls, before publishing tick zero. Both passes see the original world and can update the local transform. If startup fails, every component whose `OnStart` returned successfully receives `OnStop` in reverse order.

## Replay an art change

To compare two versions of the same art, keep two compatible libraries. The following PowerShell example uses a fresh directory, copies Meridian's art there, changes two textures in that copy, cooks both versions and schedules a switch before frame 7. The original source stays intact. Use a new destination each time.

```powershell
$ErrorActionPreference = 'Stop'
$folder = (New-Item -ItemType Directory -Path .\Comparison).FullName
Copy-Item -LiteralPath .\Meridian\Assets -Destination "$folder\Assets" -Recurse
$importer = '.\bin\Cosmic.Tools\release\CosmicImport.exe'
& $importer cook "$folder\Assets\Game.library.json" "$folder\Before.cpack"
if ($LASTEXITCODE) { throw 'Original cook failed' }
$art = "$folder\Assets\Source"
Copy-Item -LiteralPath "$art\Stars.png" -Destination "$art\Walnut.png" -Force
Copy-Item -LiteralPath "$art\Celadon.png" -Destination "$art\Spun.png" -Force
& $importer cook "$folder\Assets\Game.library.json" "$folder\After.cpack"
if ($LASTEXITCODE) { throw 'Second cook failed' }
$files = @('--scene',"$folder\Assets\Game.scene.json",'--scripts','.\Meridian\Compiled\Meridian.dll',
           '--library',"$folder\Before.cpack",'--reload-from',"$folder\After.cpack")
$run = @('--apply-at','7','--input','.\Meridian\Unlock.input.json','--frames','100','--size','960x540',
         '--verify','--diagnostics','--validation','--capture',"$folder\Result.png")
& .\bin\Cosmic.Player\release\Cosmic.Player.exe @files @run
if ($LASTEXITCODE) { throw 'Replay failed' }
```

Look for the installed frame and accepted library digest in the log. This is an offscreen check. It can block to apply the change on the requested frame. Use F5 for interactive edits. Use the same input and install frame when comparing two captures because lighting and motion can depend on previous frames.

## Inspect and change a component

The inspector uses a private session. Every edit writes a new scene, leaving the input untouched. This example changes the height and spin direction of the jewel in Meridian. Run the following in the extracted folder, solve the puzzle and look at the center.

```powershell
.\Project.ps1 -Meridian -BuildOnly
.\Project.ps1 -Meridian -Inspect
.\Project.ps1 -Meridian -Inspect -ObjectId 13 -Component 4109
.\Project.ps1 -Meridian -Inspect -ObjectId 13 -Component 4109 -Set 'Height=0.98','Reverse=true' -SaveAs '.\Raised.scene.json'
.\Project.ps1 -Meridian -Scene '.\Raised.scene.json'
```

Use `-Scene .\Raised.scene.json` with the inspector for further changes. To restore just the height use `-Reset Height` and a new `-SaveAs` filename. Use `-Detach` to remove an existing component and its settings. Add `-WithoutScripts` to read stored values without loading a game assembly. The inspector prints JSON. A missing value uses the component's initializer at play start.

Expose a setting in your own public behaviour with a stable numeric ID. Keep the ID when renaming the field. Only public, writable instance fields marked with `[Expose]` are editable.

```csharp
[Expose(1, Minimum = 0, Maximum = 100)] public float Speed = 1;
[Expose(2)] public ObjectReference Target;
```

Use `-Set 'Speed=0.75','Target=13'` or the equivalent numeric keys `-Set '1=0.75','2=13'`. Use decimal points, `true` or `false` for booleans, and comma-separated components such as `'Offset=0,0.5,1'` for a `System.Numerics.Vector3`. Text may contain spaces and equals signs. Set an object reference to `0` to clear it. Test `Target.IsSet` before using `context.WorldOf(Target)`. That pose is read-only and reflects the start of the current simulation phase. Only the current component's local transform is writable.

## Work with an MCP client

Run these commands from the extracted folder to print a local stdio configuration for your client.

```powershell
.\Project.ps1 -BuildOnly
.\Project.ps1 -McpConfig -Preview -AllowCopies
```

The second command prints JSON only. For inspection without running your code, use `.\Project.ps1 -McpConfig -WithoutScripts`. Omit `-AllowCopies` to disable saving scene copies. Omit `-Preview` to use the tools without Vulkan. By default, restart the server after rebuilding scripts. For replacement within one MCP session, enable `-ReloadScripts` as described below.

With `-Preview`, the server can reuse the launcher's local Vulkan pipeline data in `Cache`. Remove the `--preview-cache` option and its directory from the printed arguments to disable writing pipeline data. The server may reuse up to three PNGs in memory during the session. A successful asset reload forces a new render.

The server opens an independent headless project. Start with `scene_status`, `scene_list`, `scene_assets` and `scene_script_types`. Use the most recent revision from the server with each mutation or preview. Use `scene_asset_users` to inspect references. After `play_begin`, call `play_step` with `ticks` equal to 60. `scene_preview` renders a frozen PNG. `play_end` returns to editing. `scene_save_copy` writes a new file at the chosen game project's root. Reopen that copy in the player to see edits. Unsaved changes disappear on server exit.

For a temporary change during play, make a scene copy in edit mode, retain its returned `file`, and begin play. Call `play_load_level` with that file name and the current paused revision. The host checks the bytes, prepares a world with the same project assets and script types, then starts it at tick zero. Each activation gets a fresh revision. Use the returned `state.revision` for the next step. A rejected load leaves the running world available. A successful result with `cleanupFailed` means the previous scripts failed during shutdown. `play_end` restores the original editing document. Only the last 32 copies made by this session are eligible. No client path is accepted.

Use `scene_script_fields` with `{"id":"13","script":"4109"}` in Meridian to see the jewel's schema and saved values. Send the same IDs and the latest revision to `scene_set_script_fields` with `"values":[{"field":1,"number":0.98},{"field":2,"boolean":true}]`. This replaces the complete list for that script. Keep the fields you still want. An empty array restores all initializers. For a creation batch, each field also needs its owning script ID. A zero-based `targetIndex` can link to another object created by the same batch.

To edit just the named fields and keep other settings, use `scene_patch_script_fields`. For example, to change Height alone in Meridian, use the latest revision and `"changes":[{"id":"13","script":"4109","values":[{"field":1,"number":0.98}]}]`. Replace `values` with `"reset":[1]` to use the Height initializer. Each component can receive one to 64 distinct field assignments or resets. The command accepts up to 1,024 components together. Undo restores the whole selection.

To replace complete lists across many components use `scene_set_script_fields_batch`. Supply the latest revision and a `changes` array with one to 1,024 entries. Each entry has `id`, `script` and `values`. Use each object and script pair once. An invalid target rejects the entire group and one undo restores it.

For imported games `scene_asset_sources` lists files and content hashes. Use `scene_source_users` to see which meshes and materials depend on a file and `scene_asset_details` to inspect a mesh's local bounds and material IDs. Check `scene_import_warnings` for approximations. After an art change call `scene_reload_assets` in edit mode. Group creation accepts entries such as `{"name":"Lamp","importedMesh":"14","scripts":["1"]}`. Replace the IDs with a mesh and script from your project. The command fills in the default materials. To override them supply `components.mesh` instead.

Bodies can run without scripts when the solver is present. Use `scene_bounds` to fit a mesh or branch. Use `scene_set_bodies` to replace body definitions on up to 1,024 unparented rigid roots, or `scene_group` to create a root for selected visuals. Use `play_physics` during play to inspect live body poses and contact events. Use `play_raycast` for line segments or `play_query_shapes` for [box, sphere and capsule probes](#query-the-physics-world). Body information stored in a document requires scene version 3.

Try `scene_create_batch` with your current `revision` and the array in [AddMoon.json](AddMoon.json) as `objects`. This creates a turquoise moon, a gold ring and a pivot with the `Orbit.Float` behaviour. Both meshes refer to the third row using `parentIndex` equal to 2. Use `state.revision` from the result to preview the new moon. One `scene_undo` removes all three objects. `scene_redo` restores their original IDs. Use `scene_save_copy` if you want to keep the result.

## Replace scripts between plays

Use this option only with a trusted game, build folder and MCP client. It permits the server to execute replacement code with your privileges. Build the game, then print a configuration with script replacement enabled. These commands use Orbit. Add `-Meridian` or `-GameDirectory ..\MyGame` to both commands for another project.

```powershell
.\Project.ps1 -BuildOnly
.\Project.ps1 -McpConfig -ReloadScripts -Diagnostics
```

After launching the configured server, edit a behaviour and rerun the build command. The running game keeps its version until you stop it.

1. End an active play with `play_end`. Call `scene_script_status`. If `issue` describes a problem, correct it first. Compare `active` and `onDisk`. Equal values mean the managed build is unchanged.
2. Call `scene_reload_scripts` with `revision` from `state.revision` and the inspected `onDisk`. The server reads only the operator-selected project. A stale revision or a new rebuild invalidates the request.
3. Use the returned `state.revision` to inspect fields and start another play. The scene, selection, saved component overrides, undo and redo stay in place. Each new play creates fresh behaviour instances. Recheck `play_logs` if startup fails.

A build that would invalidate the scene, either side of a retained edit, the configured bindings or a recording’s action list is rejected. Keep compatible script and field IDs. Rebuild and read fresh status before retrying. Avoid background tasks and external event subscriptions that survive play. Use `pendingUnloads` and `unloadErrors` to monitor cleanup.

Restart the host when changing the SDK, native libraries or the project path. Static data, running behaviour instances and native state are outside the replacement contract. The standalone player still requires a restart after a C# change.

The separate Studio kit includes a Windows visual editor. When using that kit, read `Studio.md` and double-click `OpenStudio.cmd` to create or inspect a project. Launch the Relay sample with `.\Project.ps1 -Studio -GameDirectory .\Relay -ReloadScripts`. The commands in this guide also work without Studio.

This is a local development build. Scripts run with full process privileges. Live migration during play and animated glTF remain future work. Public distribution is pending further testing and review. Keep the dependency notices in `licenses`.

## Query the physics world

Query a live solver from `OnReady`, `FixedUpdate` or `AfterPhysics`. A stationary `ShapeQuery` checks overlap. Give it a displacement to sweep without rotating. For example, `item.Physics.QueryShape(new ShapeQuery(Collider.Sphere(.25f), item.World.Translation, new(0,-2,0), ignore:item.ObjectId))` checks two metres down. A hit includes the other object ID, travel fraction, normal, contact point and any initial penetration. Use `QueryShapes` for batches. With `QueryAll`, inspect only `Count` results and check `Truncated` before assuming the list is complete.

Agents can pass the current play revision and an array of `rays` to `play_raycast`. Each ray needs an XYZ `origin` and a nonzero XYZ `displacement`. Pass `queries` to `play_query_shapes` with an origin and a `collider` using the same schema as a scene body. The displacement is optional. Boxes and capsules also accept a fixed XYZW unit `rotation` on the query. Supply `limit` to count all hits and return the first few. Neither operation changes the scene. The layer mask defaults to all eight layers. Sensors require `includeSensors`. Suspended bodies are excluded. Use a string ID to `ignore` one body.

To reproduce a sphere sweep at the Relay start, build its components and copy the generated configuration into a trusted local client.

```powershell
$relay = @{
    GameDirectory = ".\Relay"
    Catalog = ".\Game\Orbit.assets.json"
}
.\Project.ps1 @relay -BuildOnly
.\Project.ps1 @relay -McpConfig
```

Call `scene_status`, `play_begin` and `play_step` for 180 ticks. Pass each new revision on to the next call. Use `play_query_shapes` with that last revision and `limit` set to 2. In `queries` supply one sphere of radius 0.125 with origin `[0,1.73,1.3]` and displacement `[0,-3,0]`. Expect the marble at 1.145 m and the deck at 1.605 m. End play with `play_end`.
