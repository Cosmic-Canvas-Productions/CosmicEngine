# Relay · a C# physics game

In a prepared checkout use `.\OpenStudio.ps1 -Sample Relay -Raster` to inspect the scripts on the marble, edit a setting, play and undo. See [Studio controls](Studio.md#play-and-debug) for the Game and Scene views.

[Play Relay from this checkout](../PlayRelay.cmd) or extract the [Windows C# starter](../build/Cosmic-206/Cosmic-Managed-Windows-x64.zip) and double-click `PlayRelay.cmd`. Use a compatible Vulkan driver and .NET 10 on Windows x64. Keep the extracted game with its assets and native libraries.

![A white and gold marble on a slate course with six brass pads and two moving gates.](Relay.png)

## Finish a lap

Roll the marble onto the pad under the moving light. Each completed pad lifts a turquoise marker through the surface. Start at the lower left, go to the upper left and cross the top row. Come back down the right side and finish at the bottom centre. Start braking before you reach the next pad. The gates can redirect the ball even when you hold a straight line.

| Action | Standalone player |
| --- | --- |
| Roll | WASD, arrow keys or left stick |
| Brake | Hold Space, left mouse or gamepad south |
| Clear the lap | Tap R or gamepad north. This clears progress and leaves the marble where it is. |
| Pause or resume | F7 |
| Advance one tick | F6 while paused |
| Exit | Esc |

The clock starts on your first movement input. Pads count on entry in the required order. Leave and re-enter a pad if you rolled onto it too early. The ball brakes automatically on completion. The [game log](../build/Windows-131/Relay/Live.log) records the six contacts, their tick numbers and the final elapsed ticks. The scripted reference lap is 699 ticks, about 5.83 seconds at 120 Hz. The test records another 129 ticks to check the stopped state.

## Inspect and change the marble

The [scene](../Samples/Games/Relay/Assets/Game.scene.json) stores the pads, gates, rails, camera and meshes. The [five script types](../Samples/Games/Relay/Relay.cs) control gameplay. These commands use the .NET 10 SDK in a freshly extracted starter. They build your local scripts, inspect two points in the recording, reduce the driving force in a **new scene** and print a configuration for a local MCP client.

```powershell
$relay = @{ GameDirectory = ".\Relay"; Catalog = ".\Game\Orbit.assets.json" }
.\Project.ps1 @relay -BuildOnly
$lap = ".\Relay\Compiled\Lap.creplay"
.\Project.ps1 @relay -Observe -ObjectId 1 -Component 5201 -Replay $lap -AtTick 318
.\Project.ps1 @relay -Observe -ObjectId 1 -Component 5201 -Replay $lap
.\Project.ps1 @relay -Inspect -ObjectId 1 -Component 5201 -Set "Drive=12" -SaveAs ".\Practice.scene.json"
.\Project.ps1 @relay -McpConfig -Diagnostics -AllowCopies -ReloadScripts
```

The observation at tick 318 should report three pads. At tick 828 all six should be complete, with two gate hits and a lap time of 699 ticks. Run `.\Project.ps1 @relay -Scene .\Practice.scene.json` to play the slower version. Replaying a recording against changed simulation settings can fail the final pose check. Keep the original with its input recording.

`PlayRelay.cmd --check` replays the bundled game. In the kit the launcher uses the prebuilt assembly under `Relay\Compiled`. The project script uses your rebuilt assembly. From the repository launcher, run the [physics and managed builds](Physics.md#build-from-the-checkout) first.

## How the course works

| Script | Scene responsibility |
| --- | --- |
| `Marble` 5201 | Object 1 registers a 23 cm radius sphere, enables linear casts and requests two substeps. It applies force in `FixedUpdate`. It reads contacts, updates the lap and exposes eight fields in `AfterPhysics`. |
| `Rail` 5202 | The deck and four rails register stationary boxes. The exposed `Size` is the full size. The script halves it when defining the collider. |
| `Pad` 5203 | Six fixed sensor spheres register a unique order from 1 through 6. Duplicate or missing orders reject startup. |
| `Lamp` 5204 | The moving light follows the next target. Other lamps rise as the player completes a pad. These visuals have no physics bodies. |
| `Gate` 5205 | Objects 26 and 52 move kinematic boxes to a target derived from the fixed clock, period and phase offset. |

A shared course record belongs to one play. The game has 14 bodies and 27 script attachments in a 126-object scene. The same [marble data](../Samples/Games/Relay/Relay.cs) is available to an inspector and to an agent through `play_observe`. Changing the worker count on the marble applies at the start of the next play. For another example, see [a falling ball](Physics.md#try-a-falling-ball).

## Drive the game with an agent

Use the generated configuration with a trusted client. `-Diagnostics` permits access to game logs. `-AllowCopies` permits new files in the approved directory. `-ReloadScripts` permits replacing trusted game code. Remove options you do not need.

1. Read `scene_status` and start `play_begin` with its revision. Read `play_actions` to find Brake and NewLap.
2. Use `play_observe` for object `1` and script `5201`. Its target and velocity are in world coordinates. Positive horizontal input pushes along X. Positive vertical input pushes toward negative Z.
3. Apply a short group of ticks with `play_step`. Read the new revision and observe again. Steer against the current velocity near a pad. Repeat until `Complete` is true. Use `play_logs` to check the six contact messages.
4. Call `play_end` to return to the edit scene. Use the latest revision for any further change.

The [reference client](../Tests/Managed/Checks/RelayAgent.cs) also removes pad 3 in a temporary session, checks that startup fails, reads the error and undoes the deletion before driving. [Verification results](PhysicsEvidence.md) cover the scripted and agent versions.
