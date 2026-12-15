# Sound in a Cosmic game

Use a Studio or managed starter kit with `ImportAudio.ps1`. Work in a new directory. A project can contain one bank of in-memory sounds. The engine mixes it at 48 kHz on the game clock. A person in Studio and an agent using MCP can inspect the same result.

## Import a bank

Choose a short seamless mono loop and a stereo chime you own. Save them as `Lead.wav` and `Chimes.wav` in a folder named `Clips`. Save this recipe beside them as `Bank.json`. The large ID exercises the full unsigned 64-bit range. Smaller positive IDs are easier to type.

```json
{
  "cosmicAudio": 1,
  "voices": 8,
  "sounds": [
    { "id": "2", "file": "Lead.wav", "name": "Lead flute" },
    { "id": "18446744073709551615", "file": "Chimes.wav", "name": "Chimes" }
  ]
}
```

Run these commands from the kit in PowerShell. Use your actual path for the source folder.

```powershell
.\NewGame.ps1 -Template DeskFan -Name "Music desk" -Destination .\Music
.\ImportAudio.ps1 -GameDirectory .\Music -Source .\Clips\Bank.json
```

Each entry needs a unique positive decimal ID written as text, a visible UTF-8 name up to 255 bytes and a distinct regular WAVE file beside the recipe. No subdirectories or links. Use PCM8/16/24/32 or float32, mono or stereo, 8–192 kHz. The current limits are 1–1,024 voices, 65,535 clips, 256 MiB per source, 512 MiB of input files and 256 MiB of decoded samples. A 48 kHz stereo second consumes 384,000 decoded bytes. Use short clips and loops until long-form streaming is available.

The importer copies the recipe and WAVs into `Assets/Audio/Sources` and builds `Assets/Audio/Game.caudio`. A failed first import leaves the project unchanged. To revise audio, edit these project sources, check the installed bank hash and rebuild. A successful replacement keeps the previous bank in a uniquely named `.bak` file. Reopen Studio to load a changed bank. Existing audio checkpoints require the same decoded samples, IDs and voice count.

```powershell
$before = Get-FileHash -LiteralPath .\Music\Assets\Audio\Game.caudio
.\ImportAudio.ps1 -GameDirectory .\Music -ExpectedHash $before.Hash
```

## Drive sound from C#

Replace `Music\Scripts\Rotor.cs` in this new example project. The example runs the existing fan at 120 Hz, fades in a loop and plays a chime every 39 ticks. At tick 23 it pauses the loop for four ticks. At tick 58 it shifts the balance.

```csharp
using Cosmic;
using System.Numerics;

// Exported copies keep one local checkpoint between interactive plays.
[assembly: SaveOnExit(0)]

// Each instance can override the motor speed in the Inspector.
// Hold A or D to change the direction while the project is playing.
[Script(1)]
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

Run `.\Project.ps1 -GameDirectory .\Music` for continuous playback. In the Studio kit use `.\Project.ps1 -Studio -TrustedProject .\Music`, open **Audio** in the status bar and press **F5** in the editor. Use **F7** to pause and **F6** to step. The local output switch changes listening only. Studio sessions started through MCP, automated checks, headless tools and frame captures use offline mixing.

Each object has one named voice shared by its scripts. `Play` starts or replaces that voice. `Adjust`, `Pause`, `Resume` and `Stop` act on it. Use `OneShot` for independent overlapping sounds. A gain of 1 is unity and the range is 0–4. Pan runs from −1 left to +1 right. Fade lengths and starting offsets count 48 kHz sample frames. One fixed tick is 400 frames. `Volume` changes a bus and `Master` changes the whole mix. Buses are Effects, Music and Interface. Check `item.Sound.Available` in reusable scripts that also run without an audio bank.

The engine validates up to 1,024 commands in a tick, then applies them only after the tick commits. The mixer can refuse playback at its voice limit. Higher numeric priorities take precedence. Check refused requests, replacement counts and clipping in the monitor. Keep the loudest mix below 0 dBFS.

Across registered level changes the Music bus retains its named voices. A matching object ID in the destination can control the same track. Start a continuous song only once, for example when `item.GameTick == 0`. Other named voices fade out over 240 frames and one-shots finish naturally. A failed arrival leaves the current mix intact. Restore applies the saved cursors and gain ramps and ignores startup sound commands on the reopened level. New fixed ticks resume normally.

## Inspect and export

Use `scene_status` followed by `play_audio` with that revision, an offset and a page size of 1–32. In play, `mix` includes the cumulative hash and game clock. Pause continuous play for a stable multi-page read. Agents receive sound IDs as strings. No audio device permission or source path is needed.

```powershell
.\ExportGame.ps1 -TrustedProject .\Music -Destination .\MusicPlayer
.\MusicPlayer\Play.exe --verify-build
.\MusicPlayer\Play.exe --frames 40 --verify --no-checkpoints --audio-out .\Music.wav
```

The published game includes only the cooked bank in `Assets/Game.caudio`. Its manifest verifies the file against the export review. The final command runs 160 fixed ticks, compares the mix with independent headless execution and writes 64,000 stereo float frames. `--audio-out` requires a fresh WAVE path and offline `--frames` or `--replay` input. For silent interactive play use `--mute`. Cached graphics, performance and speaker quality are independent of this sample comparison.
