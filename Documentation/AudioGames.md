# Sound in a Cosmic game

A game shares one sound bank across all registered levels. The engine mixes it at 48 kHz on the game clock. Studio, scripts, MCP and the exported Player all use the same clip IDs and cooked samples.

## Manage clips in Studio

In a trusted project, stop Play and choose **Assets → Manage game audio…**. You can add WAVE files, choose a verified source from an embedded package, change a clip name or storage mode, replace its source, or retire the clip. Set the voice count for this game.

- **Add WAVE…** assigns unused positive IDs in a deterministic order. Use **Edit clip…** to choose a specific ID before first publication. A published ID stays with its clip through replacements and renames. Retiring a clip reserves that ID.
- **Review bank…** or **Review and recook…** shows the proposed file hash, memory use, declared references, missing IDs and compatibility with existing local mixer checkpoints. Resolve missing references before publishing. The review includes the current editor scene, saved levels, prefabs and available script declarations.
- **Publish changes** replaces the active bank in Edit. You can start Play immediately. A changed input, scene revision or save invalidates the review. The previous bank stays active if installation fails. The script assembly and saved games remain untouched.

Find installed clips under **Project → Sounds**. Use `t:sound #96` to find ID 96. Double-click a clip to inspect its size and object uses, or drag it to a typed sound field in the Inspector. The field’s picker supports both selection and clearing.

Check **Sources**, **Installed**, **Cooked from** and **Exported** in the manager. Hover over the row to compare full SHA-256 values and the last known export path. An edited WAVE or recipe can leave the installed bank playable while blocking export. Review and recook to publish the intended files. For an external bank replacement, reopen Studio to synchronize the loaded game.

The project stores local inputs in `Assets/Audio/Sources`, cooked audio in `Assets/Audio/Game.caudio` and the recipe and source digests in `Assets/Audio/Revision.json`. Check these in together. A verified embedded WAVE stays in `Packages/<package-id>/Assets/Audio/…`. The recipe stores its package path. Updating a package requires the corresponding package lock and an audio review.

Successful replacements save the previous bank as `Assets/Audio/Game.<revision>.caudio.bak`. `Assets/Audio/History/<revision>/` contains the change record and the old versions of any replaced or retired inputs, recipe and revision receipt. A failed operation rolls back the files it changed. Keep source control or backups for power loss during a multi-file change. Export also checks older banks without receipts by comparing a private recook when their recipe is present.

## Import a bank from a recipe

Choose a mono loop and a stereo effect you own. Save them as `Lead.wav` and `Chimes.wav` in a folder named `Clips`. Save this recipe beside them as `Bank.json`. The large ID exercises the full unsigned 64-bit range. Smaller positive IDs are easier to type.

```json
{
  "cosmicAudio": 2,
  "voices": 8,
  "sounds": [
    { "id": "2", "file": "Lead.wav", "name": "Lead flute", "storage": "resident" },
    { "id": "18446744073709551615", "file": "Chimes.wav", "name": "Chimes", "storage": "auto" }
  ]
}
```

Run these commands from the kit in PowerShell. Use your actual path for the source folder.

```powershell
.\NewGame.ps1 -Template DeskFan -Name "Music desk" -Destination .\Music
.\ImportAudio.ps1 -GameDirectory .\Music -Source .\Clips\Bank.json
```

Each local entry needs a unique positive decimal ID written as text, a visible UTF-8 name up to 255 bytes and a distinct regular WAVE file beside the recipe. A local file name cannot contain directories or links. Embedded files use their verified project-relative package paths. Accepted RIFF WAVE sources are mono or stereo, 8–192 kHz, PCM8/16/24/32 or float32, within the 32-bit RIFF length field.

Choose 1–1,024 voices and 1–65,535 clips. A 48 kHz stereo second consumes 384,000 decoded bytes. Cooking converts the source in blocks. The game reads decoded float samples directly.

| Storage | Budget and playback |
| --- | --- |
| `resident` | Up to 256 MiB of decoded PCM per bank. Use this for frequent, latency-sensitive clips. Resident bytes count toward the shared level budget. |
| `mapped` | Up to 16 GiB of decoded PCM in the bank file. Playback uses a read-only mapping and the OS page cache. Useful for lengthy tracks and large dialogue libraries. |
| `auto` | Honors explicit choices first. Assigns short clips under 16 MiB to resident memory in ascending ID order while space remains. Prefers mapping for larger clips, using the other budget if necessary. |

The full file is verified on load. Mapped playback saves dedicated sample allocations. Cold reads can still incur disk latency and OS cache pages use memory. Review both budgets and measure underruns on target hardware. Recipes with `cosmicAudio` 1 default to resident clips and preserve the original CAUDIO01 layout. Version 2 defaults to automatic placement. Banks cooked with automatic or mapped entries use aligned CAUDIO02 rows.

The script imports or recooks files without running game code. For a command-line update, edit the project sources and pin the installed bank hash. Reopen any Studio instance that still has the old file loaded. Use the Studio review when you need reference and save diagnostics before replacing the bank.

```powershell
$before = Get-FileHash -LiteralPath .\Music\Assets\Audio\Game.caudio
.\ImportAudio.ps1 -GameDirectory .\Music -ExpectedHash $before.Hash
```

## Drive sound from C#

Replace `Music\Scripts\Rotor.cs` in this new example project. The example runs the existing fan at 120 Hz, fades in a loop and plays a chime every 39 ticks. At tick 23 it pauses the loop for four ticks. At tick 58 it shifts the balance.

```csharp
using Cosmic;
using System;
using System.Numerics;

// Exported copies keep one local checkpoint between interactive plays.
[assembly: SaveOnExit(0)]

// Each instance can override the motor speed in the Inspector.
// Hold A or D to change the direction while the project is playing.
[Script(1), RequiresSound(2), RequiresSound(ulong.MaxValue)]
public sealed class Rotor : Behaviour, ISaveState
{
    [Expose(1, Minimum = -180, Maximum = 180)]
    public float DegreesPerSecond = 45;

    [Observe(2)] public float Angle;
    private Matrix4x4 initial;

    public uint StateVersion => 1;
    public void WriteState(StateWriter writer) => writer.Write(Angle);
    public void ReadState(ref StateReader reader, uint version, ulong savedTick)
    {
        Angle = reader.ReadSingle();
        if (version != 1 || !float.IsFinite(Angle) || MathF.Abs(Angle) >= 360)
            throw new System.IO.InvalidDataException("Invalid rotor angle");
    }

    public override void OnStart(ScriptContext item)
    {
        initial = item.Local;
        item.Sound.Play(2,loop:true,gain:.31f,pan:-.2f,bus:SoundBus.Music,
                        priority:205,fadeFrames:6007);
        item.Sound.OneShot(ulong.MaxValue,.1f);
        if (item.RestoredTick.HasValue)
            item.Local = Matrix4x4.CreateRotationZ(Angle * (MathF.PI / 180)) * initial;
        item.Log("Rotor ready");
    }

    public override void FixedUpdate(ScriptContext item)
    {
        if (item.GameTick==23) item.Sound.Pause();
        if (item.GameTick==27) item.Sound.Resume();
        if (item.GameTick==58) item.Sound.Adjust(.1f,.8f,8277);
        if (item.GameTick%39==0) item.Sound.OneShot(ulong.MaxValue,.13f,.3f);
        float speed = DegreesPerSecond + 120 * item.Move.X;
        Angle = (Angle + speed * (float)item.Time.DeltaSeconds) % 360;
        item.Local = Matrix4x4.CreateRotationZ(Angle * (MathF.PI / 180)) * initial;
    }
}
```

Run `.\Project.ps1 -GameDirectory .\Music` for continuous playback. In the Studio kit use `.\Project.ps1 -Studio -TrustedProject .\Music`, open **Tools → Audio monitor** and press **F5** in the editor. Use **F7** to pause and **F6** to step. The local output switch changes listening only. Studio sessions started through MCP, automated checks, headless tools and frame captures use offline mixing.

Each script attachment owns its own default voice on channel zero. `Play` starts or replaces that voice. `Adjust`, `Pause`, `Resume` and `Stop` act on the addressed channel. `TryPosition(out var position)` reads its last committed cursor. Use numbered channels for independently controlled loops on the same object and `OneShot` for overlapping sounds that can finish by themselves.

```cs
item.Sound.Channel(1).Play(21, loop: true);   // motor
item.Sound.Channel(2).Play(22, loop: true);   // tyres
item.Sound.Channel(3).Play(23);               // horn
item.Sound.Channel(2).Adjust(.3f, pan: .2f);
```

A gain of 1 is unity and the range is 0–4. Pan runs from −1 left to +1 right. Fade lengths and starting offsets count 48 kHz sample frames. One fixed tick is 400 frames. `Volume` changes a bus and `Master` changes the whole mix. Buses are Effects, Music and Interface. Check `item.Sound.Available` in reusable scripts that also run without an audio bank.

Declare constant requirements with `[RequiresSound(21)]` on a script class or `[assembly: RequiresSound(21)]` for a game-wide dependency. For per-instance selection, expose a field such as `[Expose(7, Asset = AssetKind.Sound)] public AssetReference Motor;` and choose a clip in the Inspector. Check `Motor.IsSet` before using `Motor.Id`. Typed overrides participate in `scene_asset_users`, prefab remapping, edit reviews and launch validation. Also declare code defaults and computed IDs if they must be checked before execution. An undeclared runtime lookup can only be checked when the script uses it.

The engine validates up to 1,024 commands in a tick, then applies them only after the tick commits. The mixer can refuse playback at its voice limit. Higher numeric priorities take precedence. Check refused requests, replacement counts and clipping in the monitor. Keep the loudest mix below 0 dBFS.

## Ownership across levels and restores

Level changes and pooled despawns release local voices on every bus with a 240-frame fade. Reused object IDs cannot acquire another actor's voices. A failed level arrival leaves the current mix intact. To keep a voice across levels, assign an explicit game-wide key on any bus. Use the same key for every control addressing that voice. Pick a unique nonzero key for each persistent channel.

```cs
var ambience = item.Sound.Persistent(701);
if (!ambience.TryPosition(out _))
    ambience.Play(24, loop: true, bus: SoundBus.Music);
```

When updating earlier games, migrate Music voices intended to cross levels to `Persistent` in all scripts that control them. Legacy object-only mixer checkpoints can be opened. The first matching script to control the object's default channel takes ownership until that level ends.

Exact mixer restore requires the same decoded samples, IDs and voice count. It resumes the saved cursors and gain ramps and ignores startup sound commands on the reopened level. For a changed or removed bank, use [Compatible, reset sound](Checkpoints.md#restore-across-game-updates) to keep gameplay while starting a fresh mixer at the saved game tick.

With a newly installed bank or an explicit mixer reset, `item.Restoration?.SoundInitialized` reports a fresh mixer. Its startup commands run normally. An exact mixer restore keeps the saved voices and suppresses duplicate commands.

## Spatial sound

Construct a `SoundField` from the current world-space listener poses. Each listener supplies its right axis and an optional weight. Multiple listeners share one stereo mix. Their contributions are combined by weighted sound energy. Use `PlayAt` once for a loop, then `AdjustAt` from subsequent fixed updates as the actors move. `OneShotAt` samples the field at emission time. The following example accepts two current listener transforms in a game with physics.

```cs
static void MoveMotor(ScriptContext item, Matrix4x4 driver, Matrix4x4 passenger)
{
    Span<SoundListener> seats = stackalloc SoundListener[2];
    seats[0] = new SoundListener(driver);
    seats[1] = new SoundListener(passenger, weight: .5f);
    var field = new SoundField(seats, item.Physics);
    var motor = new SoundEmitter(item.World.Translation, Near: 2, Far: 60,
                                 ObjectId: item.ObjectId, Occluders: 4, BlockedGain: .2f);
    var channel = item.Sound.Channel(1);
    if (channel.TryPosition(out _)) channel.AdjustAt(field, motor);
    else channel.PlayAt(21, field, motor, loop: true);
}
```

Distance is in scene units. Gain is full through `Near`, then follows `(Near / distance)^Rolloff` with a smooth taper to silence at `Far`. When passing an active physics context during OnReady or FixedUpdate, the engine tests one segment per audible listener against the selected collision layers. Set listener and emitter object IDs to avoid self-occlusion. A blocking hit scales the level by `BlockedGain`. Omit the physics argument for distance and pan only.

## Inspect and export

Use `scene_status` followed by `play_audio` with that revision, an offset and a page size of 1–32. In play, `mix` includes the cumulative hash and game clock. Pause continuous play for a stable multi-page read. Agents receive sound IDs as strings. No audio device permission or source path is needed.

`scene_assets` lists sounds after meshes and materials. Pass `kind="sound"` and the decimal ID to `scene_asset_users` to find owners in the active scene. Use `studio_assign` with `kind="sound"`, the object `id`, `script`, `field` and `target` sound ID. A target of `"0"` clears the field.

For changes, launch a trusted project with `--stdio --allow-audio-imports`. Call `studio_audio_sources` with the scene revision to inspect source freshness, retired IDs, verified package paths and the last export. Use `studio_review_audio` before `studio_import_audio`. Repeat the reviewed parameters and include its `fingerprint` to publish. Source paths are relative to `Incoming` or refer to verified files under `Packages`. Use a positive decimal ID or `"auto"` on new clips.

For an existing bank, set `update` to true. Use `clips` for additions, `replace` for ID-preserving WAVE replacements, `edit` for name and storage settings, and `retire` for IDs to remove. Set `clips` to an empty array for a recook with no additions. Omitting `voices` keeps the installed voice count. Set `sourceRevision` to the inspected `revision.source` to reject concurrent edits. Read additional pages by increasing `offset` in increments of 128.

```powershell
.\ExportGame.ps1 -TrustedProject .\Music -Destination .\MusicPlayer
.\MusicPlayer\Play.exe --verify-build
.\MusicPlayer\Play.exe --frames 40 --verify --no-checkpoints --audio-out .\Music.wav
```

The published game includes only the cooked bank in `Assets/Game.caudio`. Its manifest verifies the file against the export review. The final command runs 160 fixed ticks, compares the mix with independent headless execution and writes 64,000 stereo float frames. `--audio-out` requires a fresh WAVE path and offline `--frames` or `--replay` input. For silent interactive play use `--mute`. Cached graphics, performance and speaker quality are independent of this sample comparison.
