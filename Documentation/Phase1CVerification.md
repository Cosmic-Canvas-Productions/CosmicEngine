# Phase 1C verification ledger

[Running migration report](Phase1CMigrationReport.md)

[Design and decisions](Phase1C.md) · [Build and storage](Phase1CBuild.md) · [Versions, migration and Hub](Phase1CCompatibility.md)

## Baseline

On 16 December 2026 the clean local `codex/phase-1b` branch ended at `034d9f9b9182d1faf6f2c9ec3f7a33de511f68ab`. The annotated `baseline-phase-1b` tag points there. Work continues on `codex/phase-1c`. The original source, local main, 284 reference, Studio 224 and Phase 1B candidate are separate from new output.

- The read-only [preservation check](../build/Phase1B/Preservation.py) matched 165,193 protected file records and 2,242 checksums. Drive D began at 739,450,245,120 bytes free.
- The Studio 224, 284 and Phase 1B file lists, byte counts, SHA-256 digests and payload IDs matched across 48, 59 and 59 entries. Studio 224 lacks character project support. All three declare project format 1.
- The [previous Windows run](../build/Phase1B/Windows/Verification.md) passed 15 stages and 148 native cases including 95 GPU cases. The additional bridge, physics and Switchyard configurations had 41, 16 and four cases. [Starline](Phase1B.md#starline) passed 23 stages with 6,420 perfect-course ticks, 668 restores, 40 Studio and headless observations, 3,210 recorded frames and 2,568,000 stereo frames. These are comparison values from Phase 1B.

## Acceptance checklist

- [x] Record decisions, preserve the baseline and check historical input identities.
- [x] Isolate development and verification output. Check dependency reuse and storage preview.
- [x] Exercise independent builds, unchanged requests, dependency edits and error handling.
- [ ] Check the migrated Player, engine, Studio, CLI, MCP, SDK, templates and games.
- [x] Verify installation descriptors, legacy readers, pinned choices, unsupported input and a reversible upgrade.
- [x] Verify launch status and permission boundaries.
- [ ] Run clean Windows, SDK and Starline checks. Compare behavior and performance, report failures and recheck preservation.

A checked item requires evidence. Keep historical GPU pressure, the earlier isolated importer failure, startup and camera-cut timing and single-machine coverage visible in the final report.

## Lightwell and Sponza

[The 284 and Phase 1C comparison](../out/Clean/out/Tests/Windows-be0eb807c5094b1586b9c9343376d543/Comparison/summary.csv) ran on a GeForce RTX 5070 Ti, driver 616.64. Each sample alternated the reference and the candidate three times at 1920 × 1080 with immediate presentation and 365 frames per launch. [Phase 1B](../build/Phase1B/Windows/Comparison/summary.csv) provides a previous measurement on this machine. Only the 284 and 1C rows are paired in this run.

Steady frame and GPU times are in milliseconds. Steady counts exclude startup and camera cuts. The last column shows renderer allocations and memory. [The independent comparison](../out/Logs/ComparisonMetrics.json) reads the CSVs and individual renderer logs.

| Scene and build | Frame median | Frame p95 | Frame p99 | GPU median | GPU p95 | Over 16.67 ms | Startup max | Cut max | Allocations / MiB |
| --- | ---: | ---: | ---: | ---: | ---: | ---: | ---: | ---: | ---: |
| Lightwell 1B | 6.779 | 8.060 | 8.396 | 5.284 | 6.619 | 0 / 1062 | 41.78 | 10.75 | 78 / 684.0 |
| Lightwell 284 | 6.576 | 7.164 | 7.466 | 5.254 | 5.624 | 0 / 1062 | 45.13 | 9.96 | 78 / 684.0 |
| Lightwell 1C | 6.692 | 7.492 | 7.966 | 5.264 | 5.842 | 0 / 1062 | 45.17 | 10.37 | 78 / 684.0 |
| Sponza 1B | 11.320 | 12.592 | 13.156 | 9.866 | 11.139 | 0 / 1065 | 90.59 | 21.72 | 452 / 1844.6 |
| Sponza 284 | 11.391 | 12.516 | 13.373 | 9.837 | 10.913 | 0 / 1065 | 193.72 | 21.93 | 452 / 1844.6 |
| Sponza 1C | 11.338 | 12.399 | 13.024 | 9.794 | 10.726 | 0 / 1065 | 94.55 | 21.14 | 452 / 1844.6 |

All three captures (Lightwell board, Sponza tour and Sponza cut) matched the 284 reference and the Phase 1B files exactly. Each of the 175 Studio files and all 300 live steps also matched Phase 1B.

In the paired comparison the median steady frame rose by 0.116 ms for Lightwell and fell by 0.053 ms for Sponza. GPU p95 rose by 0.218 ms and fell by 0.188 ms respectively. The steady frame and GPU counts above 16.67 ms were zero for both scenes. Renderer memory and allocation counts were unchanged. Three pairs on one device do not establish the cause of the timing differences.

**Startup and camera cuts remain expensive.** The 1C build exceeded 16.67 ms on three startup frames in each sample and on all six Sponza cuts. No Lightwell cut exceeded that budget. The older [Windows 269 graphics pipeline crash](../build/core278/README.md) remains unexplained. This comparison does not reproduce that pressure test.

## Comparing two verification runs

Run these optional migration checks from a trusted source tree in PowerShell 7.4 or newer. Supply two complete local Windows folders. Both need their full Studio, sample comparison and test evidence. The [API comparison](../Tests/ScriptApi.ps1) loads only trusted engine assemblies. Run it in a PowerShell host using .NET 10, such as the tested PowerShell 7.6. The [evidence comparison](../Tests/MigrationEvidence.py) reads files and outputs JSON. It never launches a game.

```powershell
$baseline = 'D:\CosmicEngineNew\build\Phase1B\Windows'
$windows = 'D:\Runs\Windows'
$api = 'StudioKit\Studio & games Ω\bin\Cosmic.Tools\release\Cosmic.dll'
.\Tests\ScriptApi.ps1 -TrustedBaseline (Join-Path $baseline $api) -TrustedCandidate (Join-Path $windows $api)
python -B Tests/MigrationEvidence.py --baseline $baseline --windows $windows
```

The comparison checks the Phase 1B case names and labels, SDK files and exported targets, Studio files and live steps, sample captures, archive hashes and completion of the 15 stages. It reads timings and GPU memory from the individual benchmark runs. Timing changes require interpretation on the same hardware. Signature and membership comparisons supplement gameplay, layout, save and MCP checks.

### Checking the original renderer outputs

[RendererEvidence.py](../Tests/RendererEvidence.py) compares PNG and OpenEXR contents independently of the aggregate measurements. Use the original local build trees on the same machine before repeating any render tests there. Supply each run’s actual CTest XML and native binary directory. Here the historical desktop build directory is `build` and the isolated one is `out/Clean/out/Build/win-x64/Desktop`.

```powershell
python -B Tests/RendererEvidence.py --baseline-results "$baseline/Results.xml" --baseline-build build --results "$windows/Results.xml" --build out/Clean/out/Build/win-x64/Desktop --full-logs
```

The reader uses CTest’s local start time and the original report’s write time to exclude older captures. It compares 908 OpenEXR files and 109 PNGs by relative output name and SHA-256. It also reports a fingerprint for each normalized inventory and compares the output of the 45 reference tests after normalizing build paths and temporary folder names. A changed diagnostic is reported separately from the file comparison. It disregards random folder IDs and retains both occurrences of each restart image. A missing file, an unexpected inventory or a changed hash needs investigation. Changes to unique linear captures include mean absolute, maximum and relative L1 errors across all RGB channels. The reader accepts the engine's uncompressed RGB scanlines from this archive. It flags truncated diagnostics because CTest clips long output after 1,024 bytes in these runs. Use `--full-logs` while both original `Testing/Temporary/LastTest.log` files are available to compare the uncut reports too. The timestamp, case list and untruncated outputs must match the corresponding XML. A byte difference returns a failure even if the original numeric test passed. A different driver or device may render different bytes.

## Starline comparison

[The Starline evidence reader](../Tests/StarlineEvidence.py) compares a completed 23-stage run to the local Phase 1B run. It reads the archives and files in place. It does not execute game code or extract a second take. Use a candidate with the same reference GPU and strict image comparisons enabled. The proof covers all eight routes, callbacks, replay inputs, contacts, Studio observations and pictures, private restore counts, the exact installation pin, editable sources and published game. The standalone comparison reads all 18 player images and 17 WAV files, including the pointer replay. Each five-launch restore run retains a complete script profile of 6,420 ticks. The reader checks sequence, binding count, callback bytes and failures for every tick. It compares both recording manifests and rehashes every recorded image, audio track and input recording. Startup, frame distributions and peak memory are retained for review.

```powershell
$baseline = 'D:\CosmicEngineNew\build\Phase1B\Starline'
$starline = 'D:\Runs\Starline'
$kit = Join-Path $windows 'StudioKit\Studio & games Ω'
python -B Tests/StarlineEvidence.py --baseline $baseline --starline $starline --kit $kit
```

When two exports have different Git version stamps, [compare their compiled game methods](../Tests/GameMethods.ps1). Supply trusted assemblies. The reader checks method headers, signatures, local variables, exception regions, IL, user strings and reference rows without loading project code. These checks complement the route, save, API and asset comparisons. They do not prove that every assembly attribute or runtime dependency is identical.

```powershell
$game = 'Candidate/Starline/Scripts/Game.dll'
.\Tests\GameMethods.ps1 -TrustedBaseline (Join-Path $baseline $game) -TrustedCandidate (Join-Path $starline $game)
```

### Trial upgrade of an existing game

[The migration trial](../Tests/StarlineUpgrade.py) executes trusted scripts, a private export and Studio. Supply a trusted Phase 1B Starline run and a separately verified Phase 1C kit. Reuse the paths in the previous example and choose a fresh work folder.

```powershell
$trial = 'D:\Runs\UpgradeStarline'
python -B Tests/StarlineUpgrade.py --trusted-baseline $baseline --trusted-kit $kit --output $trial
```

The trial creates a private fixture from the 61 verified archive members. It checks the source GUID, engine identity, API hashes, destination and plan before confirming a copy. It compares all 61 original files and verifies every input in the copy twice. Studio must report ready. The exported player uses no checkpoints and must reproduce the known 6,420-tick route, poses, UI and stereo mix. No Hub association is changed. The fixture's original metadata can declare audio and character data. Its C# game UI requires a playback check. A source maintainer can explicitly record `game-ui` in the sidecar after review.

### Original games and save continuity

The [earlier game trials](../Tests/PriorGames.ps1) and [cross-version Starline check](../Tests/StarlineContinuity.py) require the trusted local historical inputs. They are optional when working from a Git-only checkout. Choose a fresh private destination. The historical root contains the Phase 1B run, Windows 284, core270 and core286. It is read-only throughout these tests. The copied C# sources, PowerShell and Python test harnesses and player executables will run.

```powershell
$history = 'D:\CosmicEngineNew\build'
$prior = 'D:\Runs\EarlierGames'
.\Tests\PriorGames.ps1 -TrustedHistory $history -TrustedKit $kit -OutputDirectory $prior
python -B Tests/StarlineContinuity.py --history $history --trusted-original-copy "$prior\Historic\Starline" --trusted-player "$starline\Candidate\Starline" --output 'D:\Runs\StarlineSaves'
```

`-InputsOnly` prepares and checks 34 project files, their checksum list, six harness sources and 72 original export files. `-UsePreparedInputs` rechecks a trusted unused fixture before starting the game trials. A fully used test directory will contain additional files and must be retained as evidence. Run the prior games test before the continuity check to supply the original Starline player copy.

Moonwake and Sunspire run from private folders with explicit cache and save locations. Compare the newly exported and archived replays, Sunspire's three simulations, 14 Studio captures, five rendered save checks and archived slot recovery. The separate Starline test alternates the old and new programs over five generations, then resumes another copy of the archived tick 6,120 slot. No real player profile is required.

## Development checks

- **Default configuration.** The default `Test -Suite Core` produced RelWithDebInfo native outputs and passed all ten CPU checks. The default `Build -Target Scripting` compiled one optimized .NET Development API with `COSMIC_DEVELOPMENT`. SHA-256 fingerprints of the existing Release core library and scripting API stayed unchanged. See `out/Logs/developmentProbe.log` and the two `Development-*.json` receipts.

- **Recovery.** The first isolated run failed to reopen a real 272-character autosave path. Preserving the original exception stack localized it to the native JSON reader. The [deep recovery regression](../Tests/Managed/StudioChecks/RecoveryTests.cs) reproduced the fault at 361 characters. After the [path correction](../Engine/Platform/FilePath.h), it passed at 373 characters including collision handling. The full document workflow passed at 272 characters through save, restore, reopen, play and close. See `out/Logs/deepBefore.log`, `deepAfter.json` and `docDeepRoundtrip.log`.

- **Controlled script timing.** Use four-worker grouped results from `out/Benchmarks/ScriptScale2/summary.csv` for an eight-round comparison with the frozen 1B checks. The median of 240-tick trial medians was 0.7944 ms before and 0.8164 ms after for 8,192 scripts and 65,537 transforms. The median p99 was 1.1575 ms before and 1.1704 ms after. Callback and thread allocations were zero in all 224 runs. The [report](Phase1CMigrationReport.md) also records the earlier noisy result, the traced trials, the individual tails and the other configurations.

- **Development dependencies.** The [isolated probe](../Tests/Incremental.ps1) verified that documentation, implementation and public header edits compiled zero, one and two native sources, respectively. A missing static library required one archive step and no compilation. The deliberate compile failure, recovery and subsequent no-op passed. An Orbit-only edit compiled one game and kept the public API hash. See `out/Logs/incProbe1.log`.

- **Selective work.** [The shader probe](../Tests/ShaderIncremental.ps1) passed eight stages. The entire renderer adopted separate completion stamps for 112 shaders while preserving all generated header hashes and timestamps. No native recompilation or link was needed. The unchanged follow-up took 5.359 s. The [build driver](../Cosmic.ps1) also refused a concurrent request while serving a verified Starline cache hit in 15.664 s. See the [migration report](Phase1CMigrationReport.md) for measurements and log names.

- **Versioned package.** [Protocol tests](../Tests/Compatibility.py) with the second trial kit and a trusted 224 installation passed in 49.8 s. The reader also compared the verified archived 171, 284 and Phase 1B kits. Five templates received exact pins. Metadata rejection, source preservation, stale plans, prefab and level identity, isolated validation failure, a published copy and its 80-tick playback passed. Startup reported readiness, repair and trust failure. A private damaged kit failed verification. See `out/Logs/compat01.log` and the [migration log](Phase1CMigrationReport.md).

- **Agent identity.** The project agent checked the engine's declared features separately from granted tools in both the restricted and authoring sessions. All 546 calls passed, including bad source, repair, undo, redo, migration and play checks. See `out/Logs/agentPins.log`.
- **Starline development player.** A first request took 27.174 s and regenerated 20 assets. An unchanged request took 14.173 s without compiling or regenerating them. The 480 × 270 raster run verified all 315 matrices after 6,420 ticks. The world was `855d044b8be0ca72`, UI `4973812069183f4c` and audio `0721557e73ea6d14`. The 2,568,000 stereo frames produced WAV SHA-256 `AE9F2C679D190788D6B0338B3E185B04777DEF4941E46CF72B70455EC015FA59`. See `out/Logs/dedicated-1.json`, `out/Logs/starRepeat.log` and `out/Tests/StarlineFirst/Run.log`.

- **Authoring and transport.** Studio, Cosmic.Tools and the dedicated Cosmic.MCP executable use common authoring and transport libraries. Studio and the agent agreed on `8009b7a091b645fd` across 32 contested plays. The clock test ran 180,000 ticks with zero managed bytes. A further check decoded 47 PNGs and checked 5,928,805 pixels. The isolated agent passed restricted and trusted sessions including 41 advertised tools, concurrent batches, undo and isolated play with and without explicit `--stdio`. A CLI creation command failed without making a project. The legacy CLI's full managed test also passed. An unchanged kit request after the split took 18.084 s, with no object, compiler, archive, link, shader or cook work. Checked 1,073 local source references after the moves.

- **C# relocation.** All 441 tracked paths from the previous Managed directory were accounted for. The 14 game scripts and 42 other game inputs, excluding project build files, matched their baseline Git blobs. The lifecycle, CLI and MCP checks passed. With 8,192 moving groups, a camera and four workers the 240-tick development run measured 0.8077 ms median and 1.1128 ms p95 with zero callback and thread bytes. Use the clean verification run for comparisons.
- **Traversal.** The first grouped kit request after changing the native build graph took 18.175 s and still relinked two host DLLs. A follow-up desktop-only build reported up-to-date outputs in 6.56 s, down from 12.30 s of desktop work on the original unchanged kit. The report now counts new or changed native objects, libraries and linked images separately from C# compiler, shader and cook log entries.

- **Host move.** Player now owns streaming, scene access and its native entry. Studio owns the viewport. The interop layer remains shared. The three hosts rebuilt, all 41 headless cases passed, and the same eight-frame Orbit run after the move produced the identical PNG (`BB00DBDC4155681E1BAE13B4C00BC7C1242EDB44FA555041FD9E3A184AB9D666`) and world hash `7311ba260c24083f`.

- **Shared content and timing.** The first Lightwell compile exposed two missing enum type imports after the model separation. After fixing them, the simulation, renderer graph, standard, scene and performance recorder cases passed. The GPU comparison `renderer.lightwell` passed in 32.11 s across fresh, reloaded, inset and raster paths. Both desktop hosts built using the shared gallery without the board simulation. The SDK now exports the two libraries for native consumers.

- **Isolation.** The offline source cache was populated from 23 inputs matching the Phase 1A SHA-256 inventory, 101,003,785 bytes. Core, headless and desktop configurations were generated with samples disabled. All ten core tests passed. The headless bridge and importer compiled. The desktop graph built both hosts and passed `player.film` without the sandbox, Lightwell or Sponza. The first independent Player build had no `Orbit.dll`.
- **Incremental requests.** A Release scripting request compiled the managed API once. The repeated request took 2.896 s with no compiler or cook work. These are development observations on the reference machine. Capture final results after source migration.
- **Storage.** [The policy tests](../Tests/BuildPolicy.ps1) exercised path containment, independent target selection, an exclusive file lock, modified and unknown files and preview-only behavior. An over-budget request, insufficient free space and redirected output were refused. The preview selected one eligible unchanged fixture and removed nothing.
- **Physics.** The first isolated Jolt compilation encountered MSVC C1902 with a forced shared compiler database. The module now leaves symbols to the configuration and uses embedded debug information for Debug and RelWithDebInfo on MSVC. Release built successfully. All 16 physics tests passed including determinism, parallel simulation and allocations.
- **Studio kit.** Initial incremental assembly of the Release kit took 121 s. The unchanged request took 25.409 s, with no compile, link, shader or cook work observed. Most of the time went to build graph traversal.
- **First move.** Both recorder files moved unchanged into Player/Recording. The renderer water surface files stayed in place. The native recorder test passed. The managed player rejected 21 invalid requests. An eight-frame take at 480 × 270 matched 138 replayed world matrices after 16 ticks. Ordinary capture without recording ran 32 ticks. Both runs reported zero validation errors and zero managed fixed callback bytes. A 1 MiB image limit failed without publishing a take. The initial PowerShell log assertion used the wrong positional argument. Checking the recorded error and absence of a published folder separately confirmed rejection.
