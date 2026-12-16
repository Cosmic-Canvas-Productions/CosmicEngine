# Switchyard

In this tabletop game you operate a single railway switch. Twelve carts leave the depot. Match the mark on each cart to the sign at its destination. The first cart gives you twice as much time to decide as each one that follows.

![A round of Switchyard running in Cosmic](Switchyard.png)

## Play

Extract the [Windows game](../build/Cosmic-206/Switchyard-Windows-x64.zip) in a writable folder and run **PlaySwitchyard.cmd**. A local .NET 10 runtime and a Vulkan 1.3 driver are required. The [included guide](../Tools/SwitchyardKit/README.md) covers controls, recordings and rebuilding the C# scripts.

Tap **Space** to start. Watch the clock. The direction you hold when the cart reaches the junction locks its route. You can set the next direction as soon as the hand returns to twelve.

| Freight mark | Destination | Keyboard | Gamepad |
| --- | --- | --- | --- |
| Yellow triangle | Top | W or Up | D-pad or left stick up |
| Red diamond | Middle | Release both directions | Center |
| Blue circle | Bottom | S or Down | D-pad or left stick down |

The brass frame marks the selected destination. The mechanical sign above the depot shows the score and whether the round is waiting, running or complete. The twelve numbered windows show deliveries in order. A green check earns one point. A red cross marks a miss. Press Space after the final delivery to send a new set, R to reset, F7 to pause, F6 for one paused tick and Escape to quit. The left mouse button or south gamepad button also starts a round. Middle mouse or the north button resets.

## What changes during play

[Cosmic](EngineCore.md) owns time, input, script lifetimes, persistent objects, transforms and rendering. Seven C# component types on the [imported board](../Samples/Games/Switchyard/Assets/Game.scene.json) connect to a small [C++ module](../Samples/Switchyard/Switchyard.cpp). Flecs 4.2.0 is a private dependency of that module. The [earlier storage comparison](GameplayEvidence.md) motivated this trial.

- **Register.** On startup the [controller](../Samples/Games/Switchyard/Components.cs) opens a separate simulation through a [per-play service](../Samples/Games/Switchyard/Dispatch.cs). The turnout, route selector, freight, delivery indicators, clock hand and score display register their roles. After every `OnStart` returns, `IPlayReady.OnReady` checks the board and places the first cart. A missing slot or duplicate aborts startup and releases the session.
- **Advance.** The first component to read a new tick sends the gate and button edges to the module. All components use the same 256-byte result for that tick. A held start button cannot restart a finished round. Reset wins over a simultaneous start.
- **Simulate.** Flecs owns the moving actors and runs systems for progress, branch selection and delivery. A cart takes two intervals to reach the junction. The chosen branch becomes a component and stays fixed for two more intervals. Delivery updates the ledger and destroys the actor. Families use an indexed table of shared defaults.
- **Publish.** The engine owns four display slots for each freight type. A slot can be reused as soon as its previous occupant leaves. New carts receive new 64-bit actor IDs, even on a reset. Scripts update transforms only when the corresponding visual state changes. The renderer never sees a Flecs entity.
- **Stop.** Stopping play discards the temporary poses and disposes the shared service. A safe handle closes the world. The next play starts from the saved scene.

The game has two [editable fields](ScriptComponents.md) on object `1`, script `5101`. `Period` ranges from 60 to 300 ticks. `Pattern` selects one of six freight orders. The default 144-tick interval means 1.2 seconds between carts at 120 Hz. A default round lasts 2,160 ticks or 18 seconds. The schedule can change without altering a mesh or rebuilding the native module.

## Inspect a decision

Use PowerShell 7 from the extracted game folder. Rebuilding the C# project requires the .NET 10 SDK. Use only trusted scripts and native libraries. The commands below play the [supplied solution](../Samples/Games/Switchyard/Express.input.json) offscreen and record it to a new file.

```powershell
$game = (Get-Item .\Switchyard).FullName
.\Project.ps1 -GameDirectory $game -BuildOnly
.\PlaySwitchyard.cmd --frames 540 --input .\Switchyard\Express.input.json --record .\Express.creplay --verify
$watch = @{ GameDirectory = $game; Observe = $true; ObjectId = 1; Component = 5101; Replay = '.\Express.creplay' }
foreach ($tick in 0,287,288,575,576,2160) {
    $status = .\Project.ps1 @watch -AtTick $tick | ConvertFrom-Json
    $status.fields | Where-Object Name -in 'Phase','Score','Next','TicksToSwitch' |
        Select-Object @{ Name='Tick'; Expression={ $status.state.tick } }, Name, Value
}
```

At tick zero the board is waiting. At 287 the yellow triangle is one tick from the switch. At 288 the route is locked and the next target is the blue circle. At tick 576 the first delivery scores. At 2,160 the ledger shows 12/12. Each local inspection simulates the requested prefix from the beginning. The recording stores a digest of the final transforms. A shorter replay cannot verify those final values.

An [MCP client](Managed.md#local-mcp-server) can make each choice without knowing the order in advance. Generate its local configuration with `.\Project.ps1 -GameDirectory $game -McpConfig -Preview`. Supply `-Replay .\Express.creplay` to enable `play_inputs` and `play_replay` too. This prints JSON. It leaves client settings unchanged.

1. Read `scene_status` and submit its revision to `play_begin`.
2. Call `play_observe` at the new revision with `id` equal to `"1"` and `script` equal to `"5101"`. Use the integer values of `Next` and `TicksToSwitch`.
3. Advance with `play_step` for exactly that many ticks. Supply `vertical = 2 - Next`. On the first step include `"taps":["Dispatch"]`.
4. Read the next decision with the returned revision. When `Next` reaches zero, advance twice `TicksPerCart` to deliver the final cars.
5. Read `Score`, `Delivered` and `CorrectMask`. A perfect ledger has all twelve bits set, or 4095. Use `scene_preview` to see the result and `play_end` to restore the edit state.

The [stdio client test](../Tests/Managed/Checks/SwitchyardAgent.cs) plays two different manifests this way. It also checks stale reads, reset, undo and replay. Preview renders a frozen pose in a separate process. The game window and server each have their own session.

## Build from source

Use the [Windows build setup](../README.md) and PowerShell 7 from the repository root. The [module CMake project](../Samples/Switchyard/CMakeLists.txt) verifies a pinned Flecs archive. For an offline build, pass `-FlecsSource PATH` pointing at an existing extraction of that version.

```powershell
.\Tools\BuildManaged.ps1 -Player
.\Tools\BuildSwitchyard.ps1 -Player -VerifyAssets
.\PlaySwitchyard.cmd --check
.\Tools\MeasureOrbit.ps1 -Switchyard -Frames 1080 -Repeat 3
```

[BuildSwitchyard.ps1](../Tools/BuildSwitchyard.ps1) runs module tests and builds the C# game. `-VerifyAssets` regenerates the [model](../Tools/SwitchyardSource/Yard.cs), textures, import recipe and scene and checks each file. `-Player` adds Vulkan validation, captured previews, keyboard input, source and cooked playbacks. The [timing tool](../Tools/MeasureOrbit.ps1) requires complete 540-frame rounds. It repeats the solution and checks the resulting world. Pass `-Pack PATH` to run a cooked library. [PackageSwitchyard.ps1](../Tools/PackageSwitchyard.ps1) takes a matching `-StarterZip` and a fresh `-OutputDirectory`, extracts the new game package and verifies it again.

## Scope of the trial

The [native checkpoint](../Samples/Switchyard/Switchyard.h) is 40 bytes of in-memory state. Restoration validates the tick, order, routes, gate and actor range, then reconstructs live entities and scores. The [C client](../Samples/Switchyard/Client.c) exercises that contract. A player recording replays inputs from the saved scene. It does not contain arbitrary script state, a portable save file or a copy of the native world.

At most four carts move together. The display slots, timetable and native interface are specific to Switchyard. This trial tests real structural changes, mixed C++ and C# lifetimes and human and agent play. A general gameplay ECS, high-density actor presentation, persistence across script changes and physics still need separate evaluation. See the [measurements and limitations](SwitchyardEvidence.md).
