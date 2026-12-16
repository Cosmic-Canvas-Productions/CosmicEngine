# Fixed-tick input and replay

Cosmic turns physical input into two movement axes and up to 64 named buttons. The engine samples the controls once per simulation tick. The player, headless project and MCP use the same C# callback. A script needs no SDL handle or platform event loop.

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

Names are 1 to 48 ASCII letters, digits and underscores and start with a letter. Names must be unique without regard to case. Commands and binding files use the exact spelling. Each button can have zero to 16 distinct bindings. Two buttons can share a physical control. One action can be held by two devices. Releasing one device keeps the action held until the other releases it.

| Method | Meaning on the current tick |
| --- | --- |
| `item.Buttons.Down(id)` | At least one binding is held at the end of sampling. |
| `item.Buttons.Pressed(id)` | A press occurred since the last tick. |
| `item.Buttons.Released(id)` | A release occurred since the last tick. |
| `item.Buttons.Sample` | Numeric held and pulse masks sufficient to reproduce these three facts from the previous held state. |

A complete tap between simulation ticks reports both edges once. A release followed by a new press can report both edges while the button is still down. Multiple transitions inside the same tick are coalesced. Scripts that need the exact order or count of physical events still need a native event consumer.

## Change bindings

Use `--bindings FILE` with the managed player or tool host, or `-Bindings FILE` with the starter's `Project.ps1`. The loader accepts a JSON file of up to 64 KiB. It rejects duplicate keys, unknown names, invalid source names and unsupported versions. An empty array unbinds that action's digital controls. Entries omitted from the file keep their assembly defaults. Loading produces a separate immutable map.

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
| `Key.` | A through Z, 0 through 9, F1 through F4, F8 through F12, Enter, Backspace, Tab, Space, Minus, Equals, LeftBracket, RightBracket, Backslash, Semicolon, Quote, Grave, Comma, Period, Slash, CapsLock |
| `Key.` | Insert, Home, PageUp, Delete, End, PageDown, Left, Right, Down, Up, LeftCtrl, LeftShift, LeftAlt, RightCtrl, RightShift, RightAlt |
| `Mouse.` | Left, Middle, Right, X1, X2 |
| `Pad.` | South, East, West, North, Back, Guide, Start, LeftStick, RightStick, LeftShoulder, RightShoulder, Up, Down, Left, Right, LeftTrigger, RightTrigger |

The player reserves Escape for exit, F5 for imported content reload, F6 for a paused step and F7 or Pause to toggle pause. Space also toggles pause when the game leaves it unbound.

Movement defaults to A/D and W/S, the four arrow keys and the D-pad. `MoveLeft`, `MoveRight`, `MoveDown` and `MoveUp` configure those directions. They use IDs 65 through 68 only at the device boundary. Read movement through `item.Move`. Do not pass a movement ID to `Buttons`.

A gamepad's left stick supplies continuous movement. Radial magnitude below 0.18 maps to zero. The remaining range is scaled to full deflection and the length is capped at one. A digital direction takes priority on its own axis. Holding both opposite directions cancels that axis. The axes are independently bounded by -1 and 1. Normalize the resulting vector in your script if diagonal motion must have the same speed as horizontal motion. Triggers turn on near 55 percent travel and release near 40 percent to limit noise.

## Timing and ownership

The [native adapter](../Engine/Platform/SDLPlatform.cpp) keeps the first gamepad it can open. It picks another on disconnect. An unavailable gamepad subsystem produces a diagnostic and leaves keyboard and mouse controls active. The managed player enables controllers only in interactive mode. This is a single-player input path.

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

Each request supplies the entire held set. A name missing from the next set is released. Taps affect only the first tick of a request. A name in both arrays reports a tap ending held. An invalid action or stale revision leaves the play world unchanged. A failure inside user code follows the game's normal callback failure handling.

## Hand-authored input

The player accepts a JSON array with `--input FILE --frames N` for offscreen simulation. One frame contains four ticks. The file is limited to 4 MiB. Each row gives the duration in ticks. Omitted axes default to zero and omitted button sets default to empty. A shorter recording leaves the remaining ticks idle. Use [the 804-tick Meridian recording](../Samples/Games/Meridian/Reset.input.json) for a complete example.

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

A recording is created only on a successful run with at least one tick. Recording is opt-in. The maximum is 65,536 ticks, about 9 minutes 6 seconds at 120 Hz. The interactive player ends the session at the limit. The input buffer is allocated before play. The fixed update writes one 24-byte sample per tick without formatting or file I/O. Pauses, render attempts and elapsed wall time are excluded. Recording also works with a hand-authored input file.

The [replay reader](../Engine/Scripting/InputReplay.cs) checks the length, SHA-256, format version, sample rate, action dictionary, axis values and button masks. The file stores the two movement values as binary32 numbers and two 64-bit masks per tick. The action dictionary contains the declared button IDs and names. Physical bindings may differ on the playback machine. The checksum detects damaged files. It does not authenticate their creator.

Replay checks the final 64-bit fingerprint of the ordered world transforms. It can detect divergent poses and prevents a mismatching player run from publishing a capture. It does not compare controller hardware, every intermediate tick, arbitrary script data or pixels. The recording contains no scene, code or art. Reuse the same project and provide the same seeds and external inputs. For pixel comparisons, match the render schedule and [asset transition frame](Managed.md#replaying-an-art-change) as well.

## Give a recording to an agent

Use the following commands in PowerShell after creating `Keys.creplay`. The first checks the recording without opening a graphics device. The last starts the stdio server with read access to that recording.

```powershell
$bin = '.\build\managed\bin'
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
