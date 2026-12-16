# Cosmic Engine · Phase 1C migration report

**In progress · 16 December 2026, 20:03 Athens time**
Work is on `codex/phase-1c`. The protected starting point is `baseline-phase-1b` at `034d9f9`. The local Phase 1B candidate is still the known-good fallback.

This is the running migration log. Update the status and append a dated entry after each milestone, material failure or change in direction. Keep measured results separate from planned checks. Times below are local to the development machine. Logs under `out/` belong to this workspace and are excluded from Git.

[Decisions and sequence](Phase1C.md) · [Verification ledger](Phase1CVerification.md) · [Build guide](Phase1CBuild.md) · [Project and Hub contract](Phase1CCompatibility.md)

## Status

| Area | Evidence to date | Next check |
| --- | --- | --- |
| Preservation | Baseline recorded for 165,193 protected files and 2,242 hashes | Recheck after integrated verification |
| Source migration | Player, Engine, Studio, Tools, Tests, Templates and Samples have their own responsibilities | Clean source build and SDK consumer checks |
| Daily builds | Independent targets and offline inputs work. A repeat StudioKit build did no compilation, linking, shader or asset work | Clean checkout and controlled source edits |
| Runtime and agents | Targeted CPU, physics, renderer, recorder, managed, Studio and MCP checks passed | Full Windows and Starline regression runs |
| Engine selection and upgrades | Four historical installations identified. A 224 game upgraded and exported in a private copy | Repeat against the integrated clean package |
| Storage | New output measured 3.63 GiB after focused playback. Drive D had about 685 GiB free | Track growth against the 40 GiB warning and 50 GiB budget |

## Migration log

### 16 December · 19:01–19:15 · Baseline and build boundaries

Recorded the [approved decisions](Phase1C.md) in `2abb54b`. Isolated generated data under `out/` in `f5d00e4`. Verified 23 offline dependency inputs. The first physics build exposed an MSVC debug database failure. Using embedded development symbols fixed it. Ten core and 16 physics checks passed. Storage checks refused redirected and over-budget output. The cleanup command only previews.

### 16 December · 19:19–19:28 · Native ownership

Moved recording in `2c4119f`, shared gallery and diagnostics code in `9d550c6`, then Player, Studio viewport and interop in `cec4a26`. Fixed two missing enum imports in Lightwell. The GPU comparison passed. All 41 headless cases passed. Orbit produced the same world and PNG hashes before and after the move. The recorder rejected an undersized quota without publishing a partial take.

### 16 December · 19:30–19:34 · Managed projects and MCP

Accounted for 441 relocated paths in `b3c1b6f`. Verified that 14 scripts and 42 game inputs remained byte-identical. Split shared authoring and transport from the two command-line hosts in `89a9d9c`. A repeat kit build took 18.084 seconds with zero compiler, linker, shader or cook work. Studio and agent results matched in 32 contested play sessions.

### 16 December · 19:34–19:51 · Compatibility and initial playback

- The development Starline player ran 6,420 ticks, matched 315 matrices and reproduced the reference audio checksum. This was the short raster test. The complete film and integrated run are pending.
- The new reader verified the 171, 224, 284 and Phase 1B payloads. An incomplete loose 171 installation was rejected. The original verified archive supplied the private comparison copy.
- A same-length edit with its timestamp restored invalidated the Desk fan upgrade plan. After restoring the reviewed bytes, a separate copy kept the original GUID. Compilation and private export verification passed. Original saves and exports stayed in place.
- Corrected the inspector to read the engine's compact prefab UUIDs and the editable Starline archive to include its installation pin. The Studio agent passed 546 calls with independent permission checks. The second Studio package took 63.375 seconds. Five template projects received matching pins. Failure and launch checks are running.

### 16 December · 19:51 · Installed kit and Hub protocol passed

The [repeatable compatibility checks](../Tests/Compatibility.py) passed in 49.8 seconds. All five templates received exact pins. A new 224 fixture with a level and a prefab upgraded into a separate directory. Its Player matched 94 matrices at tick 80 with zero validation errors. A deliberate compile failure left only private evidence. Studio reported `ready` after script startup and the first frame, `repair` for invalid source and `failed` for missing trust. Collisions, inconsistent metadata, an extra file and changed payload bytes were rejected. See `out/Logs/compat01.log` and `out/Tests/Compatibility/Check-01`. Output reached 3.47 GiB.

### 16 December · 19:56 · Incremental shaders and missing output recovery

A minimal MSBuild experiment exposed a missing-header failure when only the compilation stamp was tracked. [The regression test](../Tests/ShaderIncremental.ps1) now covers edits to a Slang include, identical output, changed code, missing headers, a same-length corruption with a preserved timestamp and subsequent reuse. All eight steps passed. The full renderer compiled 112 shader variants once to adopt the new rules in 38.679 s. All 112 prior header hashes **and timestamps** stayed identical, with zero C++ compilations or links. A repeat took 5.359 s with zero shader work. See `out/Logs/rendererRule.log`. Nested offline verification now forwards offline mode to all native configuration stages. The clean build can use a read-only art directory.

### 16 December · 20:01 · Selected tests, cache reuse and build locking

The [build policy suite](../Tests/BuildPolicy.ps1) now tests affected-file selection, coalescing shared prerequisites, interrupted cache entries, changed source and unexpected MSBuild inputs. The focused Player test reproduced Orbit at tick 32 with all 138 matrices. `Test -Affected` chose build policy and Starline. It cooked once, exported once and passed all 6,420 ticks, 315 matrices, world, UI and 48 kHz stereo comparisons. The next build took 15.664 s with one verified player cache hit, zero compiles, links, cooks or exports, and 18,336 bytes of additional records. A simultaneous second request was refused by the build lock. Cleanup preview removed zero files. Output now uses 3.63 GiB. See `out/Logs/starFocused.json` and `out/Logs/starHit.json`.

### 16 December · 20:03 · Verification guards

All 55 build-policy checks passed, including a verification checkpoint round trip, rejection of a changed configuration and same-size evidence edit, and retention of an earlier failed log and partial product. Completed runs cannot be resumed. The next check is an intentional interruption in a small standalone fixture before commissioning the clean integrated build. See `out/Logs/checkpointTest.log`.

## Boundaries and recovery

No edits to the separate Hub application, historical builds, original artwork, existing projects or playable exports are part of this migration. Keep the existing branch and tags available. A reviewed upgrade creates another project. Reopening the older project and its original installation remains the recovery path. No merge, upload or release is scheduled.
