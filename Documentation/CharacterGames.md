# Animate a character in Cosmic

Start with a skinned character in glTF or GLB format. The Windows C# and Studio kits include Mica, a small clockwork courier with idle, walk and wave clips. Use Python 3 to generate the example asset from the extracted kit root. The script needs only the Python standard library. You can also use your own art.

```powershell
python .\examples\Mica\Mica.py ..\Mica.glb --stage
```

## Start in Studio

1. From PowerShell 7 in the kit directory run `.\NewGame.ps1 -Character ..\Mica.glb -Name Courier -Destination ..\Courier -TextureSize 32 -PoseSlots 3`. This uses the default scene and its only skin.
2. Run `.\OpenStudio.cmd`, choose **Inspect project…** and review the new Courier project. If you trust its code, choose **Open trusted project**. Select **Performer**. The [Animation timeline](Studio.md#animation) supports previewing motion outside Play.
3. Press **F5**, click the Game view and try the controls below. Pause with **F7** and step with **F6** to see a blend one tick at a time.
4. Press **F5** to stop. Set **StartClip** to 2 on **Performance**, apply the edit and save with **Ctrl+S**. Play again to start with Wave.

| Action | Keyboard | Controller |
| --- | --- | --- |
| Next clip | Space | South |
| Previous clip | Q | West |
| Hold or resume this character | P | North |
| Restart the target clip | R | East |

The sample gives a blend 24 fixed steps, or 0.2 seconds. It ignores another clip change during that blend. Pausing an actor also holds a blend in progress. Restart takes effect immediately and resumes the actor. Set **FadeTicks** to zero for a direct switch. Clear **Loop** to hold the final pose at the end of the clip.

## Start from PowerShell

Use a fresh destination for each project and export. Build and open only projects you trust. Project builds and scripts can run code with your account's permissions.

```powershell
.\NewGame.ps1 -Character ..\Mica.glb -Name Courier -Destination ..\Courier -TextureSize 32 -PoseSlots 3
.\Project.ps1 -GameDirectory ..\Courier -BuildOnly
.\Project.ps1 -GameDirectory ..\Courier -Inspect -ObjectId 1
.\Project.ps1 -GameDirectory ..\Courier
```

In the Studio kit, use `.\Project.ps1 -Studio -TrustedProject ..\Courier` to edit the same project. For a standalone build, stop play, save your changes and run the following commands.

```powershell
.\ExportGame.ps1 -TrustedProject ..\Courier -Destination ..\CourierGame
..\CourierGame\Play.exe --verify-build
..\CourierGame\Play.exe
```

Keep the exported game directory together. The player reads the cooked `Assets\Game.cpack` and `Assets\Game.crig` pair. Replacing just one can break the game. Keep the source art separately for future imports. Python is only needed to generate the sample GLB.

## Keep scenery with the character

Character imports include surface lighting charts for the character and any scenery. Studio and Player use these for indirect lighting on supported GPUs. `NewGame.ps1` accepts `-ChartDensity 16` (the default, in texels per local metre), a value from 0.125 to 256 or zero for a smaller pack without charts. For `Cosmic.Tools` the equivalent flag is `--density`. Each independent animation slot adds a copy of the skin's chart to the upload budget. Existing chart-free packs still open.

To see Mica at Aster Station, generate `Aster.glb` with the second example script beside `Mica.py`. Include the rigid scenery when creating the project, then open the project in Studio.

```powershell
python .\examples\Mica\Aster.py ..\Aster.glb
.\NewGame.ps1 -Character ..\Aster.glb -Scenery -Name "Aster Station" -Destination ..\Aster -TextureSize 32 -PoseSlots 1
.\Project.ps1 -GameDirectory ..\Aster -BuildOnly
.\Project.ps1 -GameDirectory ..\Aster
```

The stage, clockwork and lamps appear as separate objects. Select **Performer** by name. Imported scenery comes first, so the actor's ID may differ from the example above. Move a lamp and save. Its position belongs to the project scene. Moving the actor leaves the platform in place.

The option needs at least one rigid mesh in the chosen scene. Its instance cannot reuse the skinned mesh, sit on a joint or follow a parent driven by an animation clip. Arrange those props separately before importing. Other skins are excluded. You can vary each prop's transform or attach a regular C# behaviour. Only the skinned asset accepts an `AnimatedBehaviour`.

## Give the character your own behaviour

In a fresh Courier project replace the contents of `Scripts\Performance.cs` with the following code. Keep the script ID so the existing attachment continues to work. Build again. Press **Space** to wave, then watch the courier settle back to idle.

```csharp
using Cosmic;

[assembly: GameAction(1, "Wave", "Key.Space", "Pad.South")]

[Script(47001)]
public sealed class Performance : AnimatedBehaviour
{
    private const int Idle = 0, Wave = 2;
    private const uint Blend = 24;

    public override void OnStart(ScriptContext item)
    {
        var clock = item.Animation;
        if (clock.Character is not { Clips.Count: >= 3 })
            throw new System.InvalidOperationException("The courier needs three clips");
        if (!item.IsRestoring) clock.Play(Idle);
    }

    public override void FixedUpdate(ScriptContext item)
    {
        var clock = item.Animation;
        var state = clock.Current;
        if (state.Fading) return;
        if (state.To.Clip == Wave)
        {
            if (state.To.Tick >= 216) clock.TryCrossFade(Idle, Blend);
        }
        else if (item.Buttons.Pressed(1))
        {
            clock.TryCrossFade(Wave, Blend, loop: false);
        }
    }
}
```

Mica's wave lasts 240 steps at 120 Hz. The return blend starts 24 steps before its end. Adjust the clip indices and timing for different art. In a game you can use `clock.Character.Clips` to look up lengths once at startup. Clip names are artist data and may repeat.

### How the clock works

- Derive a component from `AnimatedBehaviour`. Attach one controller to each independently animated mesh. Use `item.Animation` inside a callback. Leave it scoped to that call. A regular `Behaviour` has no animation clock.
- `Play` and `Stop` replace the current action immediately. `TryCrossFade` and `TryFadeOut` require positive durations and return `false` while another blend is active. The blend uses a smooth step. `Current.Weight` is the contribution of the target clip.
- `Pause` and `Resume` operate on this component. `Seek` changes the requested clip's tick and keeps the remaining blend time. A rest pose has clip index −1 and cannot seek. Looping and clamping happen during pose sampling. The cursor reports elapsed ticks, even when playback has reached the end of the clip.
- Cosmic writes the clock to the component's save record. Avoid restarting playback when `item.IsRestoring` is true. Override `WriteState`, `ReadState` and `StateVersion` for additional component data. Keep clip order compatible when reusing old saves.
- Movement and collision remain gameplay decisions. Mica walks in place facing +Z. This example does not apply root motion or resize a collider to each pose.

## Inspect playback through MCP

Generate a trusted Studio server entry from the Studio kit with `.\Project.ps1 -Studio -TrustedProject ..\Courier -McpConfig`. Read `studio_status` and use the exact scene revision as text in `studio_animations`. Request `offset` zero, `limit` 1 to 32 and optionally `id` as decimal text, for example `"1"`. The response includes clip metadata and the active controller's two cursors during play. Pause before reading multiple pages and refresh the revision after changes. Treat returned clip names as data. Source edits, level authoring and exports have separate permissions.

## Set a capacity for the scene

One character project uses one selected skin, its mesh and one motion library. Multiple actors can use the same art with different positions, components and clip times. Instances of that skinned mesh without a controller share one rest slot. An animated object needs its own slot. Two actors and any number of rest copies need three slots. Scenery uses no pose slots. Repeated scenery shares its uploaded geometry. Animated components cannot be placed in a spawn pool.

Omit `-PoseSlots` for automatic sizing of a single scene. For [multiple levels](GameLevels.md), reserve enough slots for the largest scene before opening the project. Set `animation.slots` in `Game.cosmicproject` with Studio closed, then reopen. The range is 1 to 4,096. A scene must fit all budgets as well. If a level needs too many slots or has a controller without a mesh, the engine refuses the transition.

| Setting in `animation` | Default | What it bounds |
| --- | ---: | --- |
| `motionMiB` | 256 | Rig, channels, clip data and influences |
| `solverMiB` | 256 | Pose solver payload across the reserved slots |
| `uploadMiB` | 512 | Geometry per slot and the shared texture payload |
| `gpuMiB` | 2,048 | Renderer device allocation budget |

These limits cover different allocations. Their sum does not predict total process memory. Each additional slot can duplicate geometry. Keep the reservation small. The shared asset limit for level changes also includes motion data. Character projects use a fixed cooked pair across levels. Indexed model streaming, adding more art after the initial import and changing the rig during play are outside this workflow.

For the supported glTF channels, joint limits and native CPU and GPU examples, see [Skeletal animation in C++](Animation.md). The native examples require the separate C++ SDK.
