# What the sample games exercise

Use the games to try a specific workflow. Their controller rules and scene layouts live in the games. The checks below deliberately keep those decisions out of the asset importer, Player and engine.

## From loose scenes to exported games

[The portability check](../Tools/TestGamePortability.ps1) needs a current Windows StudioChecks build with its matching importer, Player and physics runtime. Keep the optional game sources in the checkout for the selected examples. The complete run includes the Highline and Moonwake template packs. After a Release build of the Studio test suite, run this from the checkout in PowerShell.

```powershell
$checks = '.\out\Managed\bin\Cosmic.StudioChecks\release\Cosmic.StudioChecks.exe'
$proof = ".\out\Tests\GameExamples-$([guid]::NewGuid().ToString('N'))"
.\Tools\TestGamePortability.ps1 -StudioChecks $checks -Output $proof -Render
```

Add `-Game Relay,MarbleRack` to check only those games. Use a new output directory for each run. Without `-Render` the test still opens, plays, saves, compiles, packs and verifies each standalone build. The additional rendering pass launches each generated `Play.exe` with Vulkan validation, the independent input tape and a headless check of every world matrix. It inspects the body count and status on every recorded tick. These runs exercise the supplied input sequences. They do not measure display latency or performance on another GPU.

| Game | What is saved | What the check proves |
|---|---|---|
| [Orbit](../Samples/Games/Orbit/Orbit.cs) | The Observatory hierarchy, material bindings and script attachments | The moving parent carries the satellite. The telescope extends in step with it and reverses under new input. |
| [Relay](../Samples/Games/Relay/Relay.cs) | Rigid roots, child art, script attachments and fields | The scripts register the ball, rails, sensor pads and moving gates during startup. The marble scores at the first sensor, brakes and clears the lap. |
| [Meridian](../Samples/Games/Meridian/Meridian.cs) | Imported glTF and the puzzle assembly | The rings unlock the shutters and raise the jewel. Reset restores the authored positions. A new play creates a fresh drive. |
| [Marble Rack](../Samples/Games/MarbleRack/Rack.cs) | Two initially suspended dynamic bodies, a static track and references to the marbles | The game launches one marble on tick 1. On tick 181 it parks that marble and launches the other. The suspension count and membership changes survive export. |
| [Balance](Balance.md) | The beam, ball, station geometry and six bodies | The pilot settles at three targets, exercises saved progress and restarts. Replay checks the packaged assembly and the exported Player. |

For the first four scenes the [same assertions](../Tests/Managed/StudioChecks/SamplePortability.cs) run on the loose scene, editable model library, saved and reopened document and independent export. The catalog games use the reviewed catalog-copy operation. The test compiles the original scripts against the current project API. Keep collision definitions in one place. Adding a second collider to Relay’s marble would compete with its script registration. Removing Marble Rack’s authored bodies leaves its references without the registrations the game expects.

## Editing the library games

The importer checks mesh and material identity when it assembles a named starter. An editable copy can change the geometry behind those bindings. The [replacement geometry fixture](../Tests/Managed/StudioChecks/SampleGeometry.cs) writes only the temporary project’s source files, reloads the library and checks that triangle counts change while the material slots and world transforms stay fixed. It then changes the scene independently and verifies the new camera, geometry and layout again after save and export.

### Highline

The [courier](../Samples/Games/Highline/Courier.cs) reads horizontal and vertical movement, Jump and Restart. It requires an upright, active kinematic capsule, a walkable surface on collision mask 1 and consecutive numbered signals above walkable surfaces. [WalkingMotor](../Samples/Games/Highline/WalkingMotor.cs) owns the jump buffer, ledge grace and platform velocity. The [follow camera and costume](../Samples/Games/Highline/Costume.cs) share the courier’s play state. For a different course, change the route and retest its jump points. The existing [pilot](../Tests/Managed/StudioChecks/HighlineTests.cs) aims for three particular gaps.

The fixture replaces the slate part of the departure platform with twelve beams. It widens the actual box collider from 2.44 to 3.28 metres, moves the follow camera and probes both sides of the new walkable edge. The script must collect all three stars without a fall.

### Moonwake

The [ferry](../Samples/Games/Moonwake/Ferry.cs) reads horizontal movement, Sail and Restart. It requires an upright kinematic box sensor, a suspended dynamic sphere with compatible masks and a reference to the [lantern](../Samples/Games/Moonwake/Lantern.cs) template. Four reserved instances serve three waves of six drops. The game places the lanes relative to the ferry’s authored home. The score checkpoint stores completed wave results. Restoring progress must leave a fresh pool with no lantern in flight.

The [water generator](../Tools/MoonwakeSource/Water.cs) supplies visual geometry. Collision, scoring and lane placement come from the game. The fixture replaces the basin with a wave grid, shifts both docks, starts the ferry off centre and moves the camera. The [pilot](../Tests/Managed/StudioChecks/MoonwakeTests.cs) catches eighteen drops, checks all releases and verifies wave checkpoints and restart.

## Reading the evidence

Each game has an editable project, an independent `Standalone` folder, a pilot recording and `Expected.json`. The simulation checks also write `States.json`. The two replacement scenes write `Revision.json`. A rendering run adds `Playback.log`, `Playback.csv` and `Playback.png`. Read the log and state checks together. A transform digest alone cannot establish that the right mesh or sensor was used.

The [template check](../Tools/TestGameTemplate.ps1) drives the normal starters through Studio. A pilot tape describes inputs and an expected world. Player recordings also carry the game identity, script assembly, seed, starting checkpoint and intermediate checks, so the two files can differ. The [recording check](../Tests/Managed/TestAssets/SampleRecording.cs) compares every input tick and verifies the expected fresh start. The exported Player verifies the build fingerprint when it replays the recording. The test compares the rendered results of the original input, the pilot and the recording.

The separate [Relay lap](../Tools/TestRelay.ps1) and [Switchyard timetable](../Tools/TestSwitchyard.ps1) checks use the same comparison. They replay the captured inputs through their catalog or cooked library and verify intermediate states. Relay checks that the distributed pilot is byte-identical to the independently generated pilot. Rebuilding Relay as `Game.dll` changes the script module ID. Each run verifies its own module ID before writing `Recorded.states.json`. [Windows verification](../Tools/VerifyWindows.ps1) compares the remaining recording metadata, all state checks, inputs and images across the two builds.

[Switchyard](SwitchyardEvidence.md) uses its own native module and packaging route. Its track protocol and performance measurements belong to that game. The portability suite covers the seven games listed above.
