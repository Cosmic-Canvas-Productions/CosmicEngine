# Balance

Balance is an editable game template in Cosmic Studio. Tilt a brass beam, guide the ivory ball to the raised turquoise pointer and hold it steady. Three mechanical counters show your progress.

![The Balance game during a turn. A raised pointer marks the next station on the beam.](Balance.png)

## Start playing

In a [Studio kit](Studio.md#start-in-an-extracted-studio-kit) run `.\NewGame.ps1 -Template Balance -Name Balance -Destination ..\Balance` from PowerShell 7. Use **Inspect project…** to review that folder and **Open trusted project** to build it. Wait for the first build and press **F5**. The project needs the .NET 10 SDK for compilation and a Windows build with physics. Only open and compile projects you trust.

| Action | Control |
| --- | --- |
| Roll left or right | A or D. Release to return the beam toward level. |
| Brake | Hold Space. The beam levels while a force opposes the ball's motion. |
| Restart the course | R resets score and time. The ball stays in play. |
| Pause or advance one tick | F7, then F6 |
| Restore the entire starting scene | Esc in Studio, then F5 to play again |

Start with a short press of **D**. Release it before the ball reaches the first pointer. Hold **Space** as it approaches. Watch the counter rise. If the ball overshoots, tap **A** to bring it back. The next pointer is on the left. Return to the right for the third. The clock starts on the first tilt. A gamepad's south button brakes and its north button restarts.

Each station requires the ball to stay within 0.37 m of the pointer, moving at less than 0.27 m/s relative to the beam with a tilt below 2°. The ball must be over the beam at its riding height. The default hold time is 0.65 seconds. Moving out of tolerance resets the current hold. After the third point the brake engages and the console reports the time in ticks.

## Progress between launches

[Export the game](Export.md) and open `Play.exe` to continue a course across launches. When you reach a station, the game requests a [checkpoint](Checkpoints.md#save-at-a-milestone). It saves your score and elapsed ticks, the tilt and hold settings and the three station coordinates. On reopening, the markers show your progress and the ball returns to its starting pose. The run timer continues. A finished course stays finished until you press **R**.

**R** starts a new timed run and requests a checkpoint with the score reset. As in Studio, the ball stays where it is when you press the key. A later launch always starts it in the authored position. To try the game without reading or changing progress, launch `Play.exe --no-checkpoints`.

Changing the tilt, required hold time or station coordinates starts a new course on the next launch. The previous progress remains on disk until you reach a station or restart. Interactive Studio testing and input replays are independent of the exported game’s local progress.

## Create a copy from PowerShell

Extract a [Studio kit with physics](Studio.md#start-in-an-extracted-studio-kit) to a writable directory. Run these commands there. The first creates a new project called Counterweight. The second opens the trusted project in a new Studio window.

```powershell
.\NewGame.ps1 -Template Balance -Destination .\Counterweight -Name Counterweight
.\Project.ps1 -Studio -TrustedProject .\Counterweight
```

Current builds create a Balance project with its own scene, scripts and editable model library. The opening scene lives at `Assets\Game.scene.json`. The library recipe is `Assets\Game.library.json`. Projects from [earlier kits](../build/Cosmic-206/Cosmic-Studio-Windows-x64.zip) can still use their original catalog. Editing your copy leaves the template and other games alone. Use **Ctrl+S** to save changes and [Export game](Export.md) to create a separate Windows player.

## Make the game your own

- **Change the simulation.** In **Tools → Physics and contacts → Solver**, adjust the gravity or increase **Substeps** from 2 to 3, apply and play. Undo in edit mode to restore the original settings. The beam needs at least two substeps per tick. New projects [store this in the scene](ScenePhysics.md#scene-physics-settings). The beam code supplies it for older scenes when settings are absent. Changing the solver can affect your route and invalidate a recorded result.

- **Change the pace.** Stop play. Select **Tilting beam** and edit `TiltDegrees` from 4 to 15 or `HoldSeconds` from 0.2 to 3. Apply the change and play again.
- **Move a target.** Change the local X position of **Station 1**, **Station 2** or **Station 3**. The starting positions are +1.82, −1.82 and +0.82 m respectively. Keep the stations between −2.6 and +2.6 m with at least 0.74 m between centers. The marker reads its actual starting position. A moved target changes where a point is scored.
- **Change the ball.** Select **Ivory ball** and adjust friction or bounce in [Rigid body](ScenePhysics.md). Keep a dynamic, solid sphere with positive gravity and free rotation. Its collider and visible mesh are separate. Changing the radius leaves the model and guide clearance for you to adjust.
- **Change the rules.** Press **Ctrl+Alt+S** and open `Scripts\Beam.cs`. Find `settled` in `AfterPhysics` to change scoring tolerances. Save the source and build with **Ctrl+Shift+B**. The editor keeps scene undo and code undo separate.

The beam, front guide and rear guide are kinematic boxes. The two end stops are static. Only the ball is dynamic. [Beam.cs](../Templates/Beam.cs.in) drives the three moving boxes around a common axis, limiting angular speed and acceleration to avoid launching the ball on abrupt reversals. It reads the resulting poses after physics. [Markers.cs](../Templates/Markers.cs.in) shares course progress with the pointers and counters.

## Drive it through MCP

Use the [shared editor guide](Studio.md#working-with-an-mcp-client) to run a local client. This command prints a configuration for a separate session on the saved project. It does not grant source or export access.

```powershell
.\Project.ps1 -Studio -TrustedProject .\Counterweight -McpConfig
```

Read `scene_status`, call `play_begin` and pass the new revision to `play_observe` with `id="1"` and `script="1"`. The beam exposes Score, Target, Position, Speed, Angle, Progress, Complete and ElapsedTicks. Call `play_step` with horizontal input, held actions and a tick count. Reuse the revision from each reply. Read `play_physics` for the six bodies. Call `play_end` to return to the saved poses. Inspect [the client](../Tests/Managed/StudioChecks/BalanceAgent.cs) and [the controller](../Tests/Managed/StudioChecks/BalanceTests.cs) to see a complete game driven through observations.

The [local checks](ScenePhysicsEvidence.md) compare independent C# and MCP runs, a recorded play and the exported player. These results cover the shipped starting scene. Altering the course or physics can make a particular recording or controller fail.
