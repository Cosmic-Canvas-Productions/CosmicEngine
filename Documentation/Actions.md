# Fixed-tick input and replay

Cosmic samples controls on the simulation clock. Each of up to eight local players has a movement vector, two analog sticks, two continuous triggers and up to 256 named buttons. Scripts can also read a pointer, wheel movement, committed text, menu commands and addressed UI gestures. Studio, Player, the headless project and MCP use the same C# callback.

## Define the controls

The [starter](../Tools/ManagedKit/README.md#controls-and-recordings) includes an example you can run with Meridian and an external project template. Declare the game actions in exactly one source file inside your trusted game assembly. This example gives the object one active speed multiplier and a way to restore its original pose.

```csharp
using Cosmic;
using System.Numerics;

[assembly: GameAction(1, "Sprint", "Key.LeftShift", "Mouse.Right", "Pad.South")]
[assembly: GameAction(64, "Home", "Key.Space", "Mouse.Middle", "Pad.North")]

[Script(6001)]
public sealed class Slide : Behaviour
{
    [Expose(1, Minimum = 0, Maximum = 50)] public float Speed = 3;
    private Matrix4x4 origin;

    public override void OnStart(ScriptContext item) => origin = item.Local;

    public override void FixedUpdate(ScriptContext item)
    {
        if (item.Buttons.Pressed(64))
        {
            item.Local = origin;
            return;
        }

        float scale = Speed * (float)item.Time.DeltaSeconds;
        if (item.Buttons.Down(1)) scale *= 2;
        item.Local.M41 += item.Move.X * scale;
        item.Local.M42 += item.Move.Y * scale;
    }
}
```

Use a fresh game assembly or remove overlapping action declarations. The project template already declares `Sprint`. A component number, a field number and a button number each have a separate meaning. Button IDs are shared across the game's scripts. Use `game.Actions.Id("Sprint")` if you need to resolve a name at startup. During play the button checks use numeric IDs.

Names are 1 to 48 ASCII letters, digits and underscores and start with a letter. Names must be unique without regard to case. Commands and binding files use the exact spelling. Each button can bind any subset of `GameActions.PhysicalControls`. Two buttons can share a physical control. One action can be held by two devices. Releasing one device keeps the action held until the other releases it.

| Method | Meaning on the current tick |
| --- | --- |
| `item.Buttons.Down(id)` | At least one binding is held at the end of sampling. |
| `item.Buttons.Pressed(id)` | A press occurred since the last tick. |
| `item.Buttons.Released(id)` | A release occurred since the last tick. |
| `item.Buttons.Sample` | Numeric held and pulse masks sufficient to reproduce these three facts from the previous held state. |

A complete tap between simulation ticks reports both edges once. A release followed by a new press can report both edges while the button is still down. Multiple transitions inside the same tick are coalesced. Scripts that need the exact order or count of physical events still need a native event consumer.

## Change bindings

Use `--bindings FILE` with the managed player or tool host, or `-Bindings FILE` with the starter's `Project.ps1`. Version 1 accepts up to 64 KiB of JSON. Version 2 accepts up to 1 MiB. The loader rejects duplicate keys, unknown names, invalid physical controls and unsupported versions. An empty array unbinds that action's digital controls. Entries omitted from the file keep their assembly defaults. Loading produces a separate immutable map.

```json
{
  "cosmicBindings": 1,
  "controls": {
    "MoveLeft": ["Key.J", "Key.Left", "Pad.Left"],
    "MoveRight": ["Key.L", "Key.Right", "Pad.Right"],
    "Sprint": ["Key.K", "Pad.LeftTrigger"],
    "Home": ["Key.Enter", "Mouse.Middle"]
  }
}
```

The [source list](../Engine/Scripting/GameActions.cs) and [native mapping](../Engine/Platform/Controls.cpp) use physical keyboard positions. `Key.W` means the position of W on a US keyboard. It is independent of text input and the active language.

| Prefix | Accepted suffixes |
| --- | --- |
| `Key.` | A through Z, 0 through 9, F1 through F12, Enter, Escape, Pause, Backspace, Tab, Space, Minus, Equals, LeftBracket, RightBracket, Backslash, Semicolon, Quote, Grave, Comma, Period, Slash, CapsLock |
| `Key.` | Insert, Home, PageUp, Delete, End, PageDown, Left, Right, Down, Up, LeftCtrl, LeftShift, LeftAlt, RightCtrl, RightShift, RightAlt |
| `Mouse.` | Left, Middle, Right, X1, X2 |
| `Pad.` | South, East, West, North, Back, Guide, Start, LeftStick, RightStick, LeftShoulder, RightShoulder, Up, Down, Left, Right, LeftTrigger, RightTrigger |

In the Player the game gets the first chance to handle Escape and the developer shortcuts. A bound Escape can open a menu. Binding capture uses Escape to cancel. With the default window policy, unclaimed Escape exits, F5 reloads compatible imported artwork, F6 advances one paused tick and F7, Pause or unbound Space toggles pause. Call `item.RequestExit()` from a game script for a menu's Quit action. The interactive Player handles the request at a settled tick. A verification pass still consumes the recording.

### Select the window policy

An export can include a `window` object in its build profile in `ProjectSettings/Windows.json`. The defaults are shown below.

```json
{
  "width": 1280, "height": 720, "display": 0, "fullscreen": false,
  "developerKeys": true, "escapeExits": true, "maxCatchUp": 12
}
```

- Use `--size 1600x900`, `--windowed` or `--fullscreen` to override the initial size or mode. Width and height each accept 64 through 8,192 pixels. Use `--display 0` for automatic placement or a one-based monitor number up to 256. A missing monitor falls back to automatic placement.
- Set `developerKeys` and `escapeExits` to false for a game that owns the keyboard. Use `--developer-keys` or `--no-developer-keys`, and `--escape-exits` or `--game-escape`, to override them on launch.
- `--max-catch-up N` permits 1–120 simulation steps in a slow interactive frame. Excess elapsed ticks are counted and dropped. The fixed rate remains 120 Hz. Audio still produces 400 sample frames per tick at 48 kHz. A loading hold suspends simulation and a render retry reuses the same logical frame.
- The primary touch acts as the pointer with the left button held. The Player suppresses duplicate mouse events synthesized from that touch. Test touch cancellation and monitor changes on the target hardware.

For a bounded interactive run, use `--visible --frames 480`. The frame count is a ceiling. Call `RequestExit()` or close the window to finish early. Use `--record NEW.creplay --verify` to check the actual input. For a hidden SDL test choose `--window-check` or supply `--window-events Events.json --frames N`. The latter accepts an ordered array of zero-based frame numbers. Use a separate logical `--input Expected.json` tape with `--verify`. A divergence reports its first tick.

```json
[
  { "frame": 0, "kind": "down", "key": "Key.Q" },
  { "frame": 1, "kind": "up", "key": "Key.Q" },
  { "frame": 1, "kind": "text", "text": "Ω船" },
  { "frame": 2, "kind": "touchDown", "x": 0.25, "y": 0.5 },
  { "frame": 3, "kind": "touchUp", "x": 0.25, "y": 0.5 }
]
```

The [window test](../Tools/TestPlayerWindow.ps1) includes the matching logical inputs for a complete example. Use normalized touch coordinates between 0 and 1 and at most 63 UTF-8 bytes per text event. The file budget is 4 MiB with at most 65,536 events and 1,024 events per frame.

Movement defaults to A/D and W/S, the four arrow keys and the D-pad. `MoveLeft`, `MoveRight`, `MoveDown` and `MoveUp` configure those directions. The original compact native adapter uses 65 through 68 for directions. The managed mapper keeps directions separate, so games can freely declare button IDs 65 through 68. Read movement through `item.Move`. The integer `Held` and `Pulses` masks cover the first 64 IDs. Use `WithHeld`, `WithPulse`, `IsHeld` and `IsPulsed` for any ID.

A gamepad's left stick supplies continuous movement. Radial magnitude below 0.18 maps to zero. The remaining range is scaled to full deflection and the length is capped at one. A digital direction takes priority on its own axis. Holding both opposite directions cancels that axis. The axes are independently bounded by -1 and 1. Normalize the resulting vector in your script if diagonal motion must have the same speed as horizontal motion. Triggers turn on near 55 percent travel and release near 40 percent to limit noise.

### Analog input and player assignment

The following version 2 file gives the first controller to slot 1, the second to slot 0, and later devices to the remaining slots in ascending order. It keeps both sticks available to scripts and restricts `Move` to digital controls. The dead zone is a radial fraction from zero up to, but excluding, one.

```json
{
  "cosmicBindings": 2,
  "controls": { "Sprint": ["Mouse.X2", "Pad.RightTrigger"] },
  "gamepadOrder": [1, 0],
  "deadZone": 0.12,
  "injectLeftStick": false
}
```

```csharp
var first = item.Input.Player(0);
var second = item.Input.Player(1);
Vector2 aim = first.Gamepad.Right;
float brake = second.Gamepad.LeftTrigger;
Vector2 mouseAim = item.Input.Pointer.Delta;
```

Slot zero combines keyboard, pointer and its assigned pad. Slots 0–7 always support lookup. `PlayerCount` includes empty slots through the last occupied one. Check `Gamepad.Connected` before using a pad. `Connection` identifies a device during the current session. `item.Input.AssignGamepad(connection, slot)` swaps occupied slots at the next host boundary. Keyboard and pointer stay with slot zero. Up is positive for sticks and movement. Pointer position is normalized to the whole game viewport with the origin at top left. Pointer delta is in 1,280 × 720 reference units and the wheel reports scroll steps.

To build a settings screen, call `item.Input.CaptureBinding("Sprint")` once, then inspect `item.Input.Binding` on later ticks. A completed capture replaces the action's controls and reports its physical control name. Escape or focus loss returns a null control. `item.Input.Rebind("Sprint", "Key.K", "Pad.West")` applies a known set directly. Live changes belong to this session. Persist choices in your own settings if needed. A custom host can feed events to `GameInputRouter`, submit `Advance()` via `Project.AdvanceInput` and call `Project.ApplyInputRequests(router)` before the next batch.

## Timing and ownership

Studio and the interactive Player both drain ordered SDL gamepad events and reconcile the latest states, including after focus changes. Studio enables this path when controller input is enabled and a running Game view has focus. Removing a device leaves other assignments intact. A replacement takes the first free preferred slot. The [native adapter](../Engine/Platform/SDLPlatform.cpp) also retains its original single-controller mode for C++ applications.

[Application](../Engine/Application/Application.cpp) defers events during a render retry or a subframe. A fresh logical frame consumes the queued events. A fixed update reads the latest levels and latched transitions. Frames with no fixed tick retain taps until the next tick, except while paused. A paused frame without a single step discards completed taps while preserving final levels. Focus loss, minimization and input queue overflow clear pending input and release previously published holds at the next tick. Control input while unfocused is ignored. A disconnected controller releases only that controller's bindings.

A native game can create `cosmic::Controls`, bind an array of `cosmic::ActionBinding` pairs, set `ApplicationConfig::gamepad` and supply `ApplicationCallbacks::controls`. The game owns the map for the duration of `Application::run`. Read `controls.current()` from the fixed update. See [the executable example](../Tests/Controls.cpp). Existing raw SDL and keyboard callbacks are still available.

## Drive a game from C# or MCP

Open a [project](Managed.md), attach the components and enter play first. Resolve named input before submitting the command. Here Sprint is held for 60 ticks and Home is tapped once on the next tick.

```csharp
var controls = game.Actions;
game.Play(game.State.Revision);
game.Advance(game.State.Revision, 60, new Vector2(1, 0), controls.Sample(held: ["Sprint"]));
game.Advance(game.State.Revision, 1, default, controls.Sample(taps: ["Home"]));
ulong digest = game.WorldDigest(game.State.Revision);
game.Stop(game.State.Revision);
```

With a trusted script assembly, `play_actions` lists the controls for this session. Use `play_begin`, then send `play_step` a new revision for each request. The following object is one step. Replace the placeholder with the latest revision string. Each call accepts 1 to 1,200 ticks.

```json
{
  "revision": "current revision",
  "ticks": 60,
  "horizontal": 1,
  "vertical": 0,
  "held": ["Sprint"],
  "taps": []
}
```

Each request supplies the entire held set. A name missing from the next set is released. Taps, text, menu commands, wheel motion and pointer deltas affect only the first tick of a request. A name in both arrays reports a tap ending held. An invalid action or stale revision leaves the play world unchanged. A failure inside user code follows the game's normal callback failure handling.

`play_step` also accepts `extra` with `gamepad`, `pointer`, `text`, `menu`, `additionalPlayers` and `interactions`. The corresponding `play_inputs` entries can be passed back unchanged. For example, `"extra":{"menu":["Next"],"additionalPlayers":[{"horizontal":1,"vertical":0,"held":["Sprint"]}]}` moves menu focus while a second player runs. For an exact button hit pass the `click` returned by `play_ui` with the same revision.

## Hand-authored input

The player accepts a JSON array with `--input FILE --frames N` for offscreen simulation. One frame contains four ticks. The file is limited to 4 MiB. Each row gives the duration in ticks. Omitted axes default to zero and omitted button sets default to empty. A shorter recording leaves the remaining ticks idle. Use [the 804-tick Meridian recording](../Samples/Games/Meridian/Reset.input.json) for a complete example.

Player rows and `play_step` use the same `extra` fields. The next example supplies four ticks of aim, two independent triggers and a second player. The first tick also has pointer motion, a wheel event and committed text. Each connected pad has one positive connection number, unique within a tick. The `additionalPlayers` array starts at slot one.

```json
[
  {
    "ticks": 4,
    "extra": {
      "pointer": { "x": 0.5, "y": 0.5, "deltaX": 6, "wheelY": 2 },
      "text": "Hello 🌠",
      "additionalPlayers": [
        {
          "horizontal": -1, "vertical": 0,
          "gamepad": {
            "connection": 4, "leftX": 0, "leftY": -1,
            "rightX": 0.75, "rightY": 0.25, "leftTrigger": 0.25, "rightTrigger": 0.75
          }
        }
      ]
    }
  }
]
```

Simple rows can omit `extra` entirely.

```json
[
  { "ticks": 60, "horizontal": 1, "held": ["Sprint"] },
  { "ticks": 1, "taps": ["Home"] },
  { "ticks": 59 }
]
```

## Capture a session

Run the following from the engine checkout after building the managed player. The first command opens Meridian with alternate bindings. Turn the dials with IJKL or the arrow keys and press Space to reset. Exit with Esc. The second runs the recording through the player and a separate headless project. Choose fresh paths for both outputs.

```powershell
.\PlayMeridian.cmd --bindings .\Samples\Games\Meridian\Alternate.bindings.json --record .\Dial.creplay
.\PlayMeridian.cmd --replay .\Dial.creplay --verify --capture .\Last.png
```

For an automated example, the hidden window simulates two held keys, a pause, a single step and a release. This yields exactly 53 ticks. Playback uses 14 frames with one tick in the last frame. No physical input is required.

```powershell
.\PlayMeridian.cmd --window-check --frames 15 --record .\Keys.creplay --verify
.\PlayMeridian.cmd --replay .\Keys.creplay --verify
```

Recordings require at least one completed tick and a new `.creplay` or `.replay` path. Both extensions use the same reader. Input is recorded on simulation ticks. Pauses, rendering attempts and wall time are excluded. Recording also works with a hand-authored input file.

The [paged recorder](../Engine/Scripting/PagedReplay.cs) writes `COSMICR3` in 4,096-tick blocks. There is a 24-hour ceiling at 120 Hz, a 512 MiB limit on stored input and 16 MiB for the verification manifest. Dense input can reach the byte budget earlier. Use the indexer or `CopyTo` for slices of large recordings. Reading `Samples` materializes the entire tape. The [reader](../Engine/Scripting/InputReplay.cs) also accepts compact `COSMICR1` and [extended `COSMICR2`](../Engine/Scripting/ExtendedReplay.cs) recordings. Each file has an integrity checksum. Trust the project and scripts separately.

### Check the same game state

The Player checks the game identity, script module, export digest when present, seed and starting checkpoint before replay. It checks the ordered world transforms and any script contributions at the start, at settled tick boundaries roughly one simulated second apart, and at the end. Legacy recordings provide the final world fingerprint only. Keep the matching scene, scripts and game assets. A recording carries their inputs and checks, without the files themselves.

Use `--seed 34567` to choose a seed. Scripts can read `item.ReplaySeed` and use it to initialize deterministic game logic. Playback uses the recorded seed. An explicit conflicting seed fails. A game can include private state in the replay checks by implementing [IReplayState](../Engine/Scripting/ReplayVerification.cs).

```csharp
[Script(101)]
public sealed class Counter : Behaviour, IReplayState
{
    private ulong score;
    public ulong ReplayChecksum => score;
    public override void FixedUpdate(ScriptContext item) => ++score;
}
```

Return the same value for the same gameplay state without mutating that state or reading wall time. A mismatch reports the first check that differs. Intermediate behavior between checks, unreported private variables, external services and rendered pixels require independent tests.

To start from an existing checkpoint, supply `--checkpoint-directory PATH --checkpoint-slot 1 --resume-checkpoint` on both runs. Recording and playback read the selected checkpoint without writing progress. The saved tick, restore settings and logical records must match. Otherwise the replay fails before applying its input. Use `--no-checkpoints` for a fresh start.

A custom recorder calls `Observe(project)` before its first tick and again at settled batch boundaries, then `Finish(project)`. Call `PrepareReplay` before Play to select a matching seed and checkpoint. For pixel comparisons, match the render schedule and [asset transition frame](Managed.md#replaying-an-art-change) as well.

### Inspect a project recording

The kit launcher reads the project ID from `Game.cosmicproject` when you supply `-GameDirectory`. A Studio recording can then be checked against the same compiled scripts in Player, the headless inspector and MCP. Older recordings made without a project ID retain their original checks. A recording made in an exported build requires that export.

For direct commands, supply the project ID from the trusted game on both runs. This example uses a library project with no audio or character data. Run it from the installed kit and choose a new recording filename.

```powershell
$game = '..\MyGame'
.\Project.ps1 -GameDirectory $game -BuildOnly
$id = (Get-Content -LiteralPath "$game\Game.cosmicproject" -Raw | ConvertFrom-Json).id
$source = @('--scene', "$game\Assets\Game.scene.json", '--library', "$game\Assets\Game.library.json",
            '--scripts', "$game\bin\Release\net10.0\Game.dll", '--game-id', $id)
& .\bin\Cosmic.Player\release\Cosmic.Player.exe @source --frames 2 --verify --record .\Run.creplay
& .\bin\Cosmic.Tools\release\Cosmic.Tools.exe @source --replay .\Run.creplay --at-tick 5
```

Two frames record eight simulation ticks at the default capture rate. The final command reads the scene after five inputs. Omit `--at-tick` to verify the whole recording. A project ID by itself opens no checkpoint store.

## Give a recording to an agent

Use the following commands in PowerShell after creating `Keys.creplay`. The first checks the recording without opening a graphics device. The last starts the stdio server with read access to that recording.

```powershell
$bin = '.\out\Managed\bin'
$tools = "$bin\Cosmic.Tools\release\Cosmic.Tools.dll"
$game = @('--scene','.\Samples\Games\Meridian\Assets\Game.scene.json',
          '--library','.\Samples\Games\Meridian\Assets\Game.library.json',
          '--scripts',"$bin\Meridian\release\Meridian.dll",
          '--replay','.\Keys.creplay')
dotnet $tools @game
dotnet $tools @game --stdio
```

Only the operator can supply the path. With `--stdio`, the server exposes two additional commands for that recording.

1. Use `play_inputs` to read up to 16 runs without advancing simulation. Begin at `offset=0`. The response includes the frequency, total ticks, expected final world fingerprint, steps and next offset. Each input step fits one `play_step` request.
2. Use `play_begin` with the current revision, then `play_replay` with the new revision. Each call follows the recording from the current play tick. By default it advances up to 1,200 ticks or stops at the end. Pass `ticks` to advance an exact amount within that range. Even constantly changing analog input needs just one request per range.
3. Use `state.revision` for the next command. At any boundary you can inspect an object, request a preview if enabled, or send a custom `play_step`. The next `play_replay` continues from the resulting tick. On the final tick, `remaining` is zero and `matched` compares `world` with `expectedWorld`. A mismatch leaves the final state available for inspection. Use `play_end` to discard play changes.

For example, after `play_begin` the following `play_replay` request stops immediately before the Reset tap in Meridian's recorded 804-tick solution. Substitute the current revision.

```json
{ "revision": "current revision", "ticks": 400 }
```

Inspect the pole star with `scene_get` and ID `"13"`. Advance one tick to observe the reset. A final `play_replay` without `ticks` runs the remaining 403 ticks. The original game should finish with `matched=true` and `world="3270c5628df2935d"`.

A native C client can call `cosmic_advance_actions` with axes and the two masks or pass up to 65,536 consecutive `CosmicTickInput` samples to `cosmic_advance_samples`. Keep the samples immutable for the duration of the call. A C# host can use `InputReplay.Load` and `Project.AdvanceRecorded` for exact ranges. Use `Project.AdvanceReplay` in a fresh play session to check the full recording. It raises an error on a mismatch and leaves the final play world available for inspection.
