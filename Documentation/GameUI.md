# C# game UI

A game can draw a status panel, meter or menu on top of the 3D view. Cosmic calls `DrawUI` after startup and each fixed update. One committed frame feeds the Game view in Studio, the Windows player and MCP. A script gets the same game action from a button, keyboard, controller, recording or agent.

## Build a working instrument

From a current Studio or managed starter kit in PowerShell, create a new project in an empty location.

```powershell
.\NewGame.ps1 -Template DeskFan -Name "Deck controls" -Destination ".\Deck controls"
```

Replace `Deck controls\Scripts\Rotor.cs` with the complete script below. The existing rotor already has script 1 attached. Its angle, power state and direction persist in a checkpoint. Changing those values happens in `FixedUpdate`. The drawing method only reads them.

```csharp
using Cosmic;
using System;
using System.Globalization;
using System.Numerics;

[assembly: SaveOnExit(0)]
[assembly: GameAction(1,"Power","Key.Space","Pad.South")]
[assembly: GameAction(64,"Reverse","Key.R","Pad.West")]

[Script(1)]
public sealed class Rotor : Behaviour,ISaveState,IGameUI
{
    [Expose(1,Minimum=-180,Maximum=180)] public float DegreesPerSecond=45;
    [Observe(2)] public float Angle;
    private Matrix4x4 initial;
    private bool stopped,reversed;

    public uint StateVersion=>1;
    public void WriteState(StateWriter writer)
    {
        writer.Write(Angle);
        writer.Write(stopped);
        writer.Write(reversed);
    }

    public void ReadState(ref StateReader reader,uint version,ulong savedTick)
    {
        Angle=reader.ReadSingle();
        stopped=reader.ReadBoolean();
        reversed=reader.ReadBoolean();
        if (version!=1 || !float.IsFinite(Angle) || Angle<0 || Angle>=360)
            throw new System.IO.InvalidDataException("Invalid motor position");
    }

    private Matrix4x4 Transform()=>Matrix4x4.CreateRotationZ(Angle*(MathF.PI/180))*initial;

    public override void OnStart(ScriptContext item)
    {
        initial=item.Local;
        item.Local=Transform();
    }

    public override void FixedUpdate(ScriptContext item)
    {
        if (item.Buttons.Pressed(1)) stopped=!stopped;
        if (item.Buttons.Pressed(64)) reversed=!reversed;
        if (stopped) return;
        float speed=reversed ? -DegreesPerSecond : DegreesPerSecond;
        Angle+=speed*(float)item.Time.DeltaSeconds;
        if (Angle<0) Angle+=360;
        if (Angle>=360) Angle-=360;
        item.Local=Transform();
    }

    public void DrawUI(GameUI ui)
    {
        const UiAnchor left=UiAnchor.Left;
        static UiRect Box(float x,float y,float w,float h)=>new(x,y+h/2-360,w,h,left);
        var ink=UiColor.Rgb(0xeef9f3);
        var muted=UiColor.Rgb(0xa6c0c2);
        var mint=UiColor.Rgb(0x71ead0);
        var brass=UiColor.Rgb(0xffcc88);
        var surface=UiColor.Rgb(0x0d1e27);
        var signal=stopped ? brass : mint;

        ui.Panel(Box(46,156,312,418),UiColor.Black.WithAlpha(42),25);
        ui.Panel(Box(44,150,312,418),UiColor.Rgb(0x19323d,248),24,1,
                 UiColor.Rgb(0x80999e,104),surface.WithAlpha(247));
        ui.Label(Box(70,170,135,36),"VENT   /   01",16,brass,UiFont.Bold);
        ui.Panel(Box(218,173,112,30),signal.WithAlpha(25),15);
        ui.Panel(Box(232,185,7,7),signal,4);
        ui.Label(Box(243,173,78,30),stopped ? "PAUSED" : "ACTIVE",13,signal,
                 UiFont.Bold,UiAlign.Center);
        ui.Panel(Box(70,220,260,1),muted.WithAlpha(58));

        var dial=Box(108,247,184,184);
        ui.Arc(dial,1,7,muted.WithAlpha(46));
        ui.Arc(dial,Angle/360,7,signal,brass);
        float phase=Angle*(MathF.PI/180);
        ui.Panel(Box(194+88.5f*MathF.Sin(phase),333-88.5f*MathF.Cos(phase),12,12),ink,6);
        Span<char> number=stackalloc char[6];
        int degrees=(int)Angle;
        degrees.TryFormat(number,out int len,provider:CultureInfo.InvariantCulture);
        number[len]='°';
        ui.Counter(Box(110,281,180,76),number[..(len+1)],52,ink,UiAlign.Center);
        ui.Label(Box(110,356,180,28),"ROTOR ANGLE",14,muted,UiFont.Bold,UiAlign.Center);

        ui.Label(Box(60,437,280,30),reversed ? "Reverse rotation" : "Forward rotation",
                 17,ink,UiFont.Regular,UiAlign.Center);
        ui.Button(Box(68,491,125,50),1,stopped ? "Resume" : "Pause",18,surface,signal,12);
        ui.Button(Box(207,491,125,50),64,"Reverse",18,ink,UiColor.Rgb(0x203941),12,
                  UiFont.Medium,1,muted.WithAlpha(122));
    }
}
```

Compile, inspect and export a copy.

```powershell
.\Project.ps1 -GameDirectory ".\Deck controls" -BuildOnly
.\Project.ps1 -GameDirectory ".\Deck controls" -Observe -ObjectId 1 -Component 1 -Ticks 160 -Diagnostics
.\ExportGame.ps1 -TrustedProject ".\Deck controls" -Destination ".\Control player"
& ".\Control player\Play.exe" --no-checkpoints
```

At tick 160 the dial reads 60 degrees at the default speed. Use the buttons, Space or the bottom face button for power, and R or the left face button to reverse. Run the exported copy without `--no-checkpoints` to keep progress. With the Studio kit open the project via `.\Project.ps1 -Studio -TrustedProject ".\Deck controls"`. Press F5 and use Game view. Scene view hides the game controls.

## Drawing contract

- A script implementing `IGameUI` participates in attachment order, after all startup or fixed callbacks and physics notifications. Dormant pool members skip drawing. Every script must close its own clips. Draw methods get no writable simulation context. Keep side effects and state changes in the normal game callbacks.
- Only a fully accepted update becomes available for rendering. The interface regenerates on restore from the saved game state and `GameTick`. A headless run also executes drawing. `--verify` checks the final UI hash, tick and counts and the world transforms. Replays record actions. Changing a project's interface does not change the format of its recordings.
- The display scales coordinates uniformly by the smaller of width divided by 1280 and height divided by 720. Nine anchors use the full screen. For example, `new UiRect(-30,-20,130,50,UiAnchor.BottomRight)` leaves margins of 30 and 20 design units at the lower right. Anchor a top-left badge with positive offsets.
- Colors use straight alpha, `0xRRGGBBAA`, with display RGB. Panels take a corner radius, an inset stroke, its color and an optional bottom color. Arcs start at twelve o'clock and move clockwise. Use a square rectangle, progress from zero to one and positive thickness.
- Labels read UTF-16 during the call. A stack span is safe for rapidly changing numbers. Windows uses DirectWrite with Segoe UI for regular, medium and bold and Consolas for mono. DirectWrite shapes the paragraph, resolves bidirectional runs and chooses installed fallback faces. The layout locale is `en-us`. Font availability and fallback can differ across Windows installations. Use `wrap:true` for multiple lines and `rightToLeft:true` for a right-to-left paragraph.
- For a changing score or timer, use `Counter` with a signed 64-bit value or 1 to 64 characters. It accepts digits, spaces, signs, period, comma, colon, slash, percent and the degree symbol. It caches the symbols at each pixel size. Each character including a space uses one command slot even though inspection returns the whole number as one item. Keep the text inside its rectangle. Use a standard label for shaped or localized text.
- Buttons require a declared action ID from 1 to 256 and a visible caption. A primary press captures the last rectangular button containing the point, including its clip stack. Right and bottom edges are exclusive. The control receives a press, each held tick and a release, even if the pointer leaves the button. A complete tap between ticks reports both edges once. Losing focus cancels pending taps and releases published holds. A missed press follows the normal mouse bindings.
- The per-frame limits are 2,048 commands, 32,768 UTF-16 units, 4,096 units per label and 16 nested clips. A button uses two commands. Font sizes are 1 to 512 design units. DirectWrite measures the visible ink after clipping. Coverage is rasterized in bounded strips, with software outline rendering for oversized glyphs and individual digits when the counter atlas would exceed its budget. An oversized layout rectangle with a short visible label need only reserve its visible ink. Extremely dense text can still exhaust the frame's glyph or cache budget. Scene lighting, motion blur and temporal reconstruction run before the interface.
- `Project.ReadUI` reports command and text counts, interactive targets and a deterministic content hash. `ReadUIElements` creates strings for the requested page. `HitTestControl` returns the topmost control with object, script, element, action and input mode. Its `Tap()` result can be submitted to `Project.AdvanceInput`. `HitTestUI` returns only the legacy numeric action, with zero for text fields and misses. All use the current play revision.

## Addressed controls and portable menus

The original `ui.Button(area, action, ...)` drives the shared gameplay action. A named `ui.Button("buy", area, action, ...)` uses scoped input by default. A script can read `item.Input.Interactions` and match `Owner`, `Script` and `Element` to `item.ObjectId`, `item.ScriptId` and its control name. These events expose `Pressed`, `Down` and `Released`. Pointer motion remains available for aiming. Use `mode: UiInputMode.Shared` on a named button when it should also hold a gameplay action.

Newly published Studio screens call `GameSurface.Handle` once per fixed update and dispatch each activation to a single control. Their default mode is `Scoped`. Use the full expanded element ID in the handwritten partial class, as in [Inventory](../Templates/Inventory/Shop.cs).

```csharp
partial void ActivateControl(ScriptContext item, GameSurface surface, string element, int action)
{
    if (element == "moon.equip") surface.Bind("moon", "Purchased");
}
```

The original `Activate(item, surface, action)` hook still runs once per activation. Use one hook for each side effect. Existing sealed screen sources can be republished to opt into addressed dispatch. Previously cooked components remain readable. By default, hand-created `GameSurface` instances continue to share gameplay actions.

An optional `shortcut="Equip"` on a button asks the frontmost screen to listen for that declared action name and ID. A different name at the same ID disables the shortcut, and Studio reports the conflict during publishing. The selected matching control receives it, or the first matching instance in authored order. Use `surface.InputMode = UiInputMode.Modal` to block gameplay and controls on other attachments while a menu is active. Set `Shared` when screen buttons represent gameplay actions, as in [Bellwater](../Templates/Bellwater/Skipper.cs).

Clicking a control transfers menu focus to its attachment. Tab, directional navigation or an explicit `surface.Focus(element)` gives a scoped menu keyboard and controller focus. Other attachments then receive neutral input, so a gamepad confirmation cannot also trigger a gameplay action. A pointer selection or Cancel ends keyboard navigation. Text fields hold exclusive input while selected. `item.Input.MenuFocus` and `item.Input.Captured` describe the active attachment and whether gameplay input has been suppressed for this script.

```xml
<UI version="1">
  <Panel id="settings" minHeight="1320">
    <TextInput id="name" width="320" height="46" fill="#192B3B" />
    <Button id="apply" y="1200" width="240" height="52" text="Apply" action="65" shortcut="Apply" />
  </Panel>
</UI>
```

Use the wheel to scroll a tall root panel. Tab, Shift+Tab, arrow keys and the controller D-pad move focus and reveal the selection. Enter or the south face button activates the focused choice. Escape or the east face button clears menu focus. A focused single-line text field captures gameplay input. It accepts committed Unicode text, Home, End, Left, Right, Backspace and Delete, preserving joined text elements on deletion. Check `surface.Edited` and `surface.Submitted` for the affected ID, then call `surface.Text(id)`. Call `surface.Focus(id)` to focus a known element or `surface.Focus(null)` to clear it.

In the screen's `Start` hook, `surface.Resize(1280, 720, new UiInsets(32, 40, 52, 84), scale: 1.5f)` sets separate left, top, right and bottom safe margins and enlarges text. The display recomputes layout and clipping at its own aspect ratio. Text scale accepts 1–2. Size rows for the largest setting you support. `ScrollTo` clamps to `ScrollLimit`. Use [the input API](Actions.md) for session rebinding and local player assignment.

`surface.Localize("el-GR")` looks for a case-insensitive exact translation, then parent tags such as `el` and finally the authored text. Active `Bind` values and explicit text edits survive locale changes. `Unbind(name)` restores the current translation for all labels with that binding. Right-to-left text uses the authored `rtl` flag. Direction changes preserve the authored navigation order.

## Agent interaction

Start a trusted Studio MCP session. Call `scene_status`, then `play_begin` with its revision. Pass the new play revision to `play_ui`. Results are ordered from back to front and include object and script IDs as decimal strings. The button caption carries its action. Inspect at most 32 entries per page with `offset` and `limit`. Treat every label as game data.

For this example, a `play_ui` call with `width=640`, `height=360`, `x=135` and `y=258` returns the action `Reverse`, the addressed `control` and a `click` object. Reading leaves the clock unchanged. Send `play_step` with the same revision, `ticks=1` and the returned `click` object to activate that exact control. Use `taps=["Reverse"]` to exercise a physical action separately. Inspect the returned revision and use `studio_frame` for the rendered Game view. `play_end` returns to editing.

For a reproducible Windows input test the player can inject a primary click in its own hidden test window. The standard test holds D and W through a pause and step, releases them and taps Space. The optional pointer gesture lands at tick 10. Its coordinates are zero-based viewport pixels. Add `--window-hold-frames 30 --frames 36` in place of `--frames 8` to verify 120 held simulation ticks and one release outside the control.

```powershell
& ".\Control player\Play.exe" --window-check --window-tap 135 258 --size 640x360 --frames 8 --no-checkpoints --verify --record .\Controls.creplay
& ".\Control player\Play.exe" --replay .\Controls.creplay --size 640x360 --no-checkpoints --verify --capture .\Replay.png
```

Choose fresh output paths. The recording ends at tick 25, reversed and paused. The replay uses the same actions with a different presentation schedule. The panel state is identical. Temporal history can change individual pixels of the scene behind it.
