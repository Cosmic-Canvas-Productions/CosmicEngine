# Record an exported game

Run the Windows x64 player in a complete trusted export. Choose a **new folder** under an existing local directory with room for the sequence. The example records two seconds at 60 fps. PowerShell paths below are relative to the folder containing Play.exe.

```powershell
.\Play.exe --film .\Take01 --frames 120 --size 1280x720 --no-checkpoints --diagnostics
```

To reproduce the same actions at a different frame rate, use the saved replay. A replay already specifies its input and length.

```powershell
.\Play.exe --film .\Take02 --replay .\Take01\Controls.creplay --film-fps 30 --size 1280x720 --no-checkpoints
```

The simulation runs at 120 Hz. The player renders once per group of ticks and waits for encoding when necessary. Recording time on the host can exceed playback time. It checks the final state against an independent headless run before publishing the directory. Ordinary interactive play and still capture leave recording disabled.

## Choose a budget

| Option | Default | Meaning |
| --- | ---: | --- |
| --film-fps | 60 | 24, 30, 40, 60 or 120 frames per second, respectively 5, 4, 3, 2 or 1 ticks per frame |
| --film-workers | 2 | One to four PNG encoders |
| --film-images-mib | 8192 | Combined PNG payload limit in MiB, from 1 to 1,048,576 |
| --film-pixels-mib | 128 | Raw readback and worker slots in MiB, from 1 to 2,048 |

Multiply width by height by four bytes by the worker count plus one. For example, two workers at 1920 × 1080 require 24,883,200 bytes of raw pixel storage. Leave additional space for the renderer, game, encoder scratch memory, audio, input, manifest and filesystem overhead. No disk space is reserved in advance. Use a short test to estimate image sizes before a long recording.

A take supports up to 24 hours at 120 Hz, subject to 512 MiB of stored input, 16 MiB for replay checks and the image and pixel budgets. A stereo float WAV has a separate RIFF size limit of 1,342,177 ticks, about 3 hours 6 minutes. Use `--frames` with optional `--input` JSON or `--replay` with an existing `.creplay` or `.replay` file. A replay can end between regular output frames. Read the final duration from the manifest. Use an external --pipeline-cache directory if desired. Save profiles, live replay, window testing, authored stills, reload, --capture, --benchmark-csv, --audio-out and separate --record output are incompatible with recording.

## Read the result

- **Film.json** lists the dimensions, simulation rate, frame rate, total ticks, final world digest, optional UI and audio hashes, and SHA-256 checksums. Each frame has a one-based filename, ending tick, durationTicks, byte count and hash. Presentation starts at (tick − durationTicks) / 120 seconds.
- **Frames** holds the final display PNGs including game UI. The first file is Frame-000001.png.
- **Controls.creplay** records the logical gameplay input. Keep the matching game build for playback.
- **Mix.wav** is present for games with audio. It contains stereo 32-bit floating-point samples at 48 kHz, exactly 400 sample frames per simulation tick.

A failed request returns a nonzero exit code. The player stages the take beside the destination, joins its workers and publishes by renaming the completed folder. It refuses to overwrite an existing destination. If a process is terminated externally or cleanup fails, inspect the reported staging folder before removing any files. Keep the source export and earlier takes intact.
