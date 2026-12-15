# Switchyard

A short game for the Cosmic Engine Windows x64 development player. Unzip to a writable folder. You need the .NET 10 runtime and a Vulkan 1.3 driver to play. Keep the files together, including the Flecs notice in `licenses`.

## Route all twelve carts

Double-click **PlaySwitchyard.cmd**. Tap Space to dispatch. The clock counts down to the next switch. Match the mark on the freight car to the destination.

| Destination | Keyboard | Gamepad |
| --- | --- | --- |
| Top · yellow triangle | Hold W or Up | D-pad up or left stick up |
| Middle · red diamond | Release both directions | Center |
| Bottom · blue circle | Hold S or Down | D-pad down or left stick down |

Only the direction at the instant a cart reaches the switch counts. A delivery earns a green check for a match or a red cross for a miss. Press Space after the last cart to play again. R resets the board, F7 pauses, F6 advances one tick while paused and Escape closes the player. Left mouse or the south gamepad button also dispatches. Middle mouse or the north button resets.

## Record and replay

From PowerShell in this folder, use a fresh filename for each recording. Escape ends the recording. The player also stops at 65,536 ticks.

```powershell
.\PlaySwitchyard.cmd --record MyRound.creplay
.\PlaySwitchyard.cmd --replay MyRound.creplay --verify --capture Finish.png
.\PlaySwitchyard.cmd --check
```

The check plays a complete solution offscreen in 540 frames and verifies all world transforms against a second simulation. Recordings contain logical input for 120 Hz simulation. Keep the matching scene, scripts and game files.

## Edit, inspect and automate

The bundled launcher always uses the compiled game. To try your own changes, install the .NET 10 SDK and build the C# project. The scripts and native gameplay module run with your process privileges. Use trusted code.

```powershell
$game = (Get-Item .\Switchyard).FullName
.\Project.ps1 -GameDirectory $game -BuildOnly
.\Project.ps1 -GameDirectory $game -Inspect -ObjectId 1 -Component 5101
.\Project.ps1 -GameDirectory $game -Observe -ObjectId 1 -Component 5101 -Ticks 1
.\Project.ps1 -GameDirectory $game -Observe -ObjectId 1 -Component 5101 -Replay .\MyRound.creplay -AtTick 288
.\Project.ps1 -GameDirectory $game -Observe -ObjectId 1 -Component 5101 -Replay .\MyRound.creplay
```

Choose a tick that exists in your recording. Tick zero is the initialized board. If you pressed Space on tick one, the first route locks at tick 288, and the first delivery reaches the ledger at tick 576. Each command runs a fresh simulation from the saved scene. Only a replay through the last tick checks the final pose digest.

Change the interval between carts (`Period`, 60 to 300 ticks) and destination order (`Pattern`, 0 to 5) in a new scene. This example gives you a new cart every half second.

```powershell
.\Project.ps1 -GameDirectory $game -Inspect -ObjectId 1 -Component 5101 -Set 'Period=60','Pattern=4' -SaveAs .\Express.scene.json
.\Project.ps1 -GameDirectory $game -Scene .\Express.scene.json
```

Generate a local MCP configuration with the command below. Add `-Replay .\MyRound.creplay` for the two recording tools. This prints JSON without changing your client settings. Each server session has its own world.

```powershell
.\Project.ps1 -GameDirectory $game -McpConfig -Preview
```

1. Call `scene_status` then `play_begin` with the returned revision.
2. Call `play_observe` with `id` equal to `"1"`, `script` equal to `"5101"` and the current play revision. Find `Next` and `TicksToSwitch` in the returned fields.
3. Call `play_step` with `ticks` equal to that countdown and `vertical` equal to `2 - Next`. On the first step include `"taps":["Dispatch"]`.
4. Read the next decision at the new revision. Repeat until `Next` is zero. Advance another two cart intervals to deliver the last two carts.
5. Read `Score` and `Delivered`. Use `scene_preview` to see the board or `play_end` to return to the original edit state.

## Follow diagnostics

Add `-Diagnostics` to an observation to read script messages on the error stream while the regular output remains JSON. The first message identifies the schedule on object 1, script 5101 at tick zero.

```powershell
.\Project.ps1 -GameDirectory $game -Observe -Diagnostics -ObjectId 1 -Component 5101 -Ticks 1 2> .\Yard.log
Get-Content .\Yard.log
```

With a trusted client, add `-Diagnostics` when generating `-McpConfig`. Call `play_logs` after starting the game, stepping a round or even after ending play. A wrong delivery produces a warning with the new score. Pass the last `next` as `cursor` to see new entries. If `more` is true, continue reading. A positive `missed` count reports older entries that have left the buffer. A new server needs a new cursor. Keep private data out of game messages.

## Replace a trusted build in the current MCP session

Add `-ReloadScripts` to the configuration command. Only enable it for a trusted project, folder and client. The host can execute a new build with your privileges.

1. Edit a C# component. Run `.\Project.ps1 -GameDirectory $game -BuildOnly` again. The active round keeps its original code.
2. Use `play_end` to stop the round. Call `scene_script_status` and check `issue`. If the build is ready, copy `state.revision` and `onDisk`.
3. Supply them as `revision` and `onDisk` to `scene_reload_scripts`. Use the returned `state.revision` for the next command. The new behaviours start on the next `play_begin`. The selection, component settings, undo and redo survive.
4. A changed native `Switchyard.dll` requires a restart. If a replacement would break a saved component or retained edit, the host keeps the old build. Correct the incompatibility, rebuild and request fresh status before retrying.

This local pilot uses Flecs in one game module. The engine owns the scene, scripts, timing, controls and rendering. The gameplay simulation is separate from the display slots. A recording starts from the saved scene. It cannot restore an arbitrary running C# object graph.
