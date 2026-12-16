# Phase 1C verification ledger

[Migration report](Phase1CMigrationReport.md)

[Design and decisions](Phase1C.md) · [Build and storage](Phase1CBuild.md) · [Versions, migration and Hub](Phase1CCompatibility.md)

## Baseline

On 16 December 2026 the clean local `codex/phase-1b` branch ended at `034d9f9b9182d1faf6f2c9ec3f7a33de511f68ab`. The annotated `baseline-phase-1b` tag points there. The migration is on `codex/phase-1c`. The original source, local main, 284 reference, Studio 224 and Phase 1B candidate are separate from new output.

- The read-only [preservation check](../build/Phase1B/Preservation.py) matched 165,193 protected file records and 2,242 checksums. Drive D began at 739,450,245,120 bytes free.
- The Studio 224, 284 and Phase 1B file lists, byte counts, SHA-256 digests and payload IDs matched across 48, 59 and 59 entries. Studio 224 lacks character project support. All three declare project format 1.
- The [previous Windows run](../build/Phase1B/Windows/Verification.md) passed 15 stages and 148 native cases including 95 GPU cases. The additional bridge, physics and Switchyard configurations had 41, 16 and four cases. [Starline](Phase1B.md#starline) passed 23 stages with 6,420 perfect-course ticks, 668 restores, 40 Studio and headless observations, 3,210 recorded frames and 2,568,000 stereo frames. These are comparison values from Phase 1B.

## Acceptance checklist

- [x] Record decisions, preserve the baseline and check historical input identities.
- [x] Isolate development and verification output. Check dependency reuse and storage preview.
- [x] Exercise independent builds, unchanged requests, dependency edits and error handling.
- [x] Check the migrated Player, engine, Studio, CLI, MCP, SDK, templates and games.
- [x] Verify installation descriptors, legacy readers, pinned choices, unsupported input and a reversible upgrade.
- [x] Verify launch status and permission boundaries.
- [x] Run clean Windows, SDK and Starline checks. Compare behavior and performance, report failures and recheck preservation.

These results cover one Windows machine. See [timings](#windows-results), [image differences](#exact-image-comparison) and [preservation and open issues](#final-preservation-and-disk-use) for limits on those results.

## Local candidate and recovery

[Play Starline with isolated saves](../out/Staging/Phase1C-RC/Play%20Starline.cmd) · [Open Starline in Studio](../out/Staging/Phase1C-RC/Open%20Starline.cmd) · [Review instructions](../out/Staging/Phase1C-RC/README.md) · [Seven ZIP archives](../out/Staging/Phase1C-RC/Archives/) · [Checksums](../out/Staging/Phase1C-RC/SHA256SUMS.txt)

The Windows x64 candidate contains 229 files and 491,501,804 bytes before first use. The [archive and installation audit](../out/Logs/CurrentPackageAudit.json) verified 11 top-level checksums, 1,066 archive file entries and 217 installed files. The [candidate inspection](../out/Logs/auditCandidate.log) verified the project pin, scripting assembly and relative links in the candidate, Studio and project guides. The SHA-256 of `SHA256SUMS.txt` is `E6683F6ADEFC16C027AC0EA6456FCA21803D5426AB25A54E84155C94DEB9C7FE`.

The [relocation test](../out/Logs/relocateFinal.log) used `out/Tests/Relocated & review Ω`. Studio opened the trusted project. Its default MCP configuration used only relocated files and granted no extra permissions. Unicode paths reproduced all 6,420 foot contact samples. The ordinary export replay matched the 1280 × 720 reference, all 315 final matrices, the world state, UI and audio with zero validation errors, dropped ticks and managed fixed callback bytes.

The .NET SDK stamped the ordinary export with the enclosing checkout's revision `89d1558`. The archive used `da646bd`. A second export in a separate directory with the original revision metadata reproduced all 24 archived files exactly. The [compiled game comparison](../out/Logs/methodsFinal.log) matched the original 52 Starline method bodies and signatures in the clean, packaged, ordinary and second exports. It also matched 29 Sunspire and 52 Moonwake methods.

To reproduce the check from the workspace with the trusted verification runs below, use PowerShell 7.4 or newer. The first command assembles existing packages. The second runs the trusted project, compiles its scripts and tests the resulting game. Each run needs two new directories. Use `-CompareReferenceImages` for the reference hardware and driver.

~~~powershell
$windows = '.\out\Clean\out\Tests\Windows-be0eb807c5094b1586b9c9343376d543'
$starline = '.\out\Clean\out\Tests\Starline-Final'
$run = [guid]::NewGuid().ToString('N').Substring(0,8)
$candidate = ".\out\Staging\Review-$run"
$private = ".\out\Tests\Relocated & review Ω-$run"
.\Tools\PackageCandidate.ps1 -WindowsVerification $windows -StarlineVerification $starline -Destination $candidate
.\Tools\TestCandidate.ps1 -TrustedCandidate $candidate -OutputDirectory $private -StarlineVerification $starline -CompareReferenceImages
~~~

For recovery, keep the [Phase 1B installation](../build/Phase1B/RC/README.md), the original project and its saves together. An upgrade writes to a new project directory. Reopen the original with its prior engine and use a private save folder when comparing versions. Preserve the local verification evidence and both candidates. This branch has not been merged or published.

## Package identity

The [Windows run](../out/Clean/out/Tests/Windows-be0eb807c5094b1586b9c9343376d543/Verification.md) used the separate clean checkout at `da646bd8caa92053efbd0934a6d37c85972529bd` with offline dependencies. It reused up-to-date build intermediates across the focused corrections. The first compilation in that tree is described in the [migration report](Phase1CMigrationReport.md). The final build stage took 19.1 seconds and did not regenerate shaders or Sponza. Treat this as an incremental build time.

| Property | Verified installation |
| --- | --- |
| Version | `0.1.0-dev.1`, development channel, build 1, Windows x64 Release |
| Studio content ID | `44ECF6BD8CA020361F996F14D1F566EEE3C05D726F009262DE62E3F4024DF685` |
| Scripting assembly SHA-256 | `C58885826BDF37DDD0E5522AE7A55DBFDEF61C445E3D7C6C3BB037DF22D05564` |
| Toolchain | .NET SDK 10.0.403, CMake 4.4.4, MSVC 19.51.36260.0 |
| Slang SHA-256 | `306CF17C6B9C795ECF7B5D951414E6A41AE0E6D1442E94EB8E965524A82D702D` |

The content ID identifies the installation. Separately compare the archive SHA-256 before extraction and verify the installed files with `Tools/StudioInfo.ps1 -Kit $kit -Verify`. Trust the source of the package before executing its contents. A matching local digest establishes consistency with a known build.

The source branch subsequently gained documentation, evidence readers, tests and a [checkpoint reader fix](Phase1CBuild.md#dependency-inputs-and-checkpoints). None of these changes rebuilds or re-labels the installation. Review `git diff --name-status da646bd HEAD` to distinguish these changes from the package revision.

The [fresh extraction](../out/Logs/installFinal.log) compared every file to its archive. The native SDK had 653 files and Studio had 131. Studio inspection verified 67 payload hashes and five templates. The [API and layout results](../out/Logs/finalAPI.log) matched 159 exported types and 3,737 declared members. The Phase 1B and Phase 1C scripting assemblies have different hashes. Review the project association and rebuild scripts on a separate copy when moving between them.

Three generations of Player still report script ABI 50. Across the nine managed and native combinations with 120, 144 and 152 byte settings, all three matching pairs reached argument validation. All six mismatches were rejected before the test could load a game.

### Interrupted Studio stage

An attempt to create a Desk Fan project failed with access denied on a temporary directory. The cause remains unknown. The same dialog passed two isolated trials, and 24 further creations succeeded with normal permissions. A separate occupied destination was refused without changing its manifest. The [failed attempt](../out/Clean/out/Tests/Windows-be0eb807c5094b1586b9c9343376d543/Attempt-Studio-0b644f7c500c447c9dd21c0cadccbdb3/) remains available. The driver revalidated the five completed stages before resuming the Studio stage. That stage passed in 748.9 s. The separate [installed Studio check](../out/Clean/out/Tests/Windows-be0eb807c5094b1586b9c9343376d543/Logs/StudioKit.log) passed in 529.5 s.

## Windows results

The [15 Windows stages](../out/Clean/out/Tests/Windows-be0eb807c5094b1586b9c9343376d543/Verification.md) passed. The [independent comparison](../out/Logs/windowsAuditFinal.json) matched the test names and labels against Phase 1B. The native suite passed 148 cases, including all 95 GPU cases and all 45 reference cases. The separate headless, physics and Switchyard configurations passed 41, 16 and four cases. The comparison also rechecked the five archives, the sample captures, Studio output and the SDK interface.

The native SDK retained 596 public headers and 15 existing exported targets. The two additions were `Cosmic::Diagnostics` and `Cosmic::Gallery`. The private benchmarking example moved into the shared diagnostics library. The kit grew from 650 files and 121,671,300 bytes to 653 files and 123,816,176 bytes. The SDK passed all 20 tests. An unchanged Phase 1B Lightwell consumer also built against the new package.

The [case timings](../out/Logs/NativeCaseTimes.json) totaled 2,736.67 s against 2,169.75 s in Phase 1B, an increase of 566.92 s or 26.1%. Nineteen cases took more than ten additional seconds and two took more than ten seconds less. The largest increases were Sponza streaming (+60.20 s), surface GI (+56.09 s) and software visibility (+49.41 s). The native suite includes repeated process starts, shader and pipeline setup, validation and file access. Only the dedicated frame measurements below describe steady rendering.

All [15 stage checksums](../out/Logs/allCompletedReceipts.log) matched when re-read with `4ab07ae`. The original [reader](../out/Logs/cacheOldReader.log) included a cache the sandbox created after compilation, which would have blocked a later resume. Tests covering changes to the binaries, the cache and unknown files passed. The original resume happened before the renderer wrote this cache. Completed runs remain protected against resumption.

### Setup time on repeated launches

The original software visibility test spent 3.510 s in setup in Phase 1B and 52.840 s in 1C. Automatic mode took 2.001 s and 29.388 s. Both modes then finished their 51 verified frames in under 80 ms. To test order effects, I ran the same verified executables on private copies, first [starting with Phase 1C](../out/Benchmarks/Visibility/Times.csv) and then [starting with Phase 1B](../out/Benchmarks/VisibilityReverse/Times.csv) from fresh folders. The [commands and comparison readers](../out/Logs/RendererTrials/) are retained locally. No shared GPU cache was cleared.

Each entry shows the build, setup seconds and **total** milliseconds for 51 frames. All launches passed. Software mode used 31,597,312 GPU bytes and automatic mode used 31,609,104 bytes throughout. Both modes had 768 receivers.

| Mode | First | Second | Third | Fourth |
| --- | ---: | ---: | ---: | ---: |
| software | 1C · 52.330 s / 92.0 ms | 1B · 3.486 s / 47.3 ms | 1B · 3.566 s / 50.2 ms | 1C · 3.631 s / 51.9 ms |
| automatic | 1C · 28.890 s / 75.3 ms | 1B · 2.023 s / 49.3 ms | 1B · 1.972 s / 54.4 ms | 1C · 1.979 s / 50.8 ms |
| software | 1B · 51.242 s / 96.9 ms | 1C · 3.605 s / 46.9 ms | 1C · 3.450 s / 47.4 ms | 1B · 3.427 s / 43.6 ms |
| automatic | 1B · 27.559 s / 99.8 ms | 1C · 2.175 s / 51.2 ms | 1C · 1.921 s / 50.5 ms | 1B · 2.121 s / 56.7 ms |

The slow setup followed the first launch for each mode in both orders. These measurements do not identify the responsible subsystem. No further changes were made to the renderer. The cost remains relevant to cold starts, and the two checks cannot explain the entire suite time difference.

### Exact image comparison

The extra [byte comparison](../out/Logs/RendererEvidence.json) returned a difference. All 109 PNGs and 897 of 908 OpenEXR files matched exactly. Each run produced 1,031,253,814 bytes. The 11 remaining pairs had identical headers and dimensions. Errors below use unscaled linear RGB values. Relative L1 divides the sum of absolute differences by the sum of the absolute Phase 1B values. No threshold was changed to accept these differences.

| Capture | Changed channels | Mean absolute | Maximum | Relative L1 |
| --- | ---: | ---: | ---: | ---: |
| `focus-back-sharp.exr` | 2,253 / 442,368 | 5.636e-11 | 9.537e-07 | 3.286e-10 |
| `focus-lamps.exr` | 9,929 / 442,368 | 3.557e-10 | 3.815e-06 | 4.906e-09 |
| `fog-check-clear.exr` | 1,044 / 248,832 | 1.657e-10 | 1.669e-06 | 4.348e-10 |
| `fog-check-lit.exr` | 822 / 248,832 | 1.516e-10 | 1.311e-06 | 3.774e-10 |
| `pane-cache.exr` | 736 / 248,832 | 2.177e-11 | 1.676e-07 | 1.934e-10 |
| `sampling-still-adaptive.exr` | 614 / 250,635 | 5e-11 | 2.384e-07 | 2.055e-10 |
| `shutter/closed.exr` | 2,441 / 442,368 | 9.007e-11 | 5.96e-07 | 2.899e-10 |
| `tracking/hall-live.exr` | 10,678 / 338,688 | 5.55e-09 | 4.53e-05 | 1.482e-08 |
| `tracking/lamps-ref.exr` | 310,357 / 338,688 | 6.126e-06 | 0.05852 | 2.116e-05 |
| `wet-check-dry.exr` | 1,363 / 248,832 | 7.761e-11 | 4.768e-07 | 5.128e-10 |
| `wet-check-paths.exr` | 76,734 / 248,832 | 6.157e-07 | 0.006308 | 4.724e-06 |

The [complete logs](../out/Logs/RendererFullMeasurements.json) matched for 39 of 43 nonempty reference reports. Two more reports differed only in timing. Wet-floor log error went from 0.103081 to 0.103084. Tracked lamps changed from 0.0971519 to 0.0971526 normalized L1. Daylight and software relighting emitted no diagnostics. Two apparent differences in [XML](../out/Logs/RendererMeasurements.json) disappeared when using the uncut reports.

The [generated header comparison](../out/Logs/ShaderComparison.json) found the same 115 active shader headers, generated header and display lookup table. Two historical unused headers stayed in the old build tree. No source under `Engine/Renderer` or `Engine/Assets` changed between `baseline-phase-1b` and `da646bd`. The three changed lines in `Samples/Renderer/Main.cpp` concern only the moved benchmark class.

### Repeatability of all eleven differences

The original strict comparison remains **1,006 of 1,017 byte-identical**. I repeated each affected capture twice on each build in separate output folders. Both sets of verified executables used identical [cooked inputs](../out/Benchmarks/Wet/Inputs.txt). The full [wet surface](../out/Logs/wetRepeat.json) and [tracking](../out/Logs/trackRepeat.json) comparisons ran in 1C, 1B, 1B, 1C order. All four trials of each comparison passed. The [seven remaining images](../out/Logs/linearRepeat.json) used their original camera, sampling and quality settings in the opposite order. The 28 targeted captures completed with zero validation errors.

For every affected file, one and the same executable produced **both** original hashes across the original and repeat runs. Phase 1C reproduced five original Phase 1B hashes and Phase 1B reproduced eight original 1C hashes. Two files matched in both directions. The original maximum absolute differences also occurred within a build. Relative L1 uses the first capture as denominator and can differ slightly when the same images are compared in reverse. See the [per-file results](../out/Logs/LinearRepeatSummary.json).

This establishes run-to-run variation on this system. It does not establish a hardware or software cause, bitwise determinism or equivalence on other machines. The two full-scene timing comparisons and the separate strict Starline recording check use their own evidence.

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

## Historical candidate and recovery data

An [inventory of the local roots](../out/Logs/ProtectedRoots.json) recorded paths, lengths, creation times and last writes after the Windows run. The `build` tree held 697,352 files. The check found no file dates since the first 1C commit in Hub, ArtExamples, Exports, Recovery, the two historical pipeline folders or `D:\CosmicRecovery`. This date check supplements the earlier protected-file inventory. It cannot detect all changes to older files and cannot identify the writing process.

Five files under the Phase 1B candidate's `UserData` had new dates. A Studio cache appeared at 20:05, before the supplementary Phase 1B inventory. Around 22:23 a lock, two save generations and a playback cache appeared. The [comparison](../out/Logs/Phase1BChangesReview.json) found these four additions and matched the size and last-write time of all 16,649 previously listed files. The launch scripts use those directories. The migration logs contain no recorded launch of this historical candidate. All five files have been left in place.

A [separate checksum pass](../out/Logs/OriginalPackageAudit.json) verified the 11 Phase 1B release candidate checksums, all 1,042 file entries across seven ZIPs, 123 installed Studio files, 61 editable project files and the 24-file installed game. The existing 21 generated project Library files are outside the archive. Checks on archived ZIPs use file entries and verify the checksum of each complete archive, including any directory records.

## Final preservation and disk use

The [post-package check](../out/Logs/preserveFinal.log) verified 165,193 protected records, 2,242 hashes and 137 snapshot directories. The [wider scan](../out/Logs/widePreservationFinal.log) matched the post-Windows inventory, including 697,352 files and 236,023 directories in `build/`. The [final Phase 1B comparison](../out/Logs/Phase1BFinalReview.json) confirmed the same four additions since the supplementary inventory, no deletions and no changed size or last-write time among its 16,649 original entries. The metadata scan and the selected content checks cover different sets of files.

The [storage report](../out/Logs/StorageFinal.json) measured 36,056,238,563 bytes (33.580 GiB) under `out/`, with 654.97 GiB free and no redirected entries. This stays below the 40 GiB warning and 50 GiB budget. The clean checkout and its verification runs account for 23.14 GiB. The [cleanup preview](../out/Logs/PreviewFinal.json) identified no eligible files and removed nothing.

**Open issues.** The isolated [Phase 1B importer exit](Phase1B.md#verification) still has no known cause. The earlier attempts included 32 successful repetitions. Phase 1C passed the [managed content checks](../out/Clean/out/Tests/Windows-be0eb807c5094b1586b9c9343376d543/Logs/Managed.log). Keep the original importer and graphics incidents, the Studio interruption and timing observations available for investigation. The recovery copy is on the same drive as the workspace. A local pass cannot establish clean installation or performance across other devices.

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

## Installed compatibility and Hub protocol

The [protocol test](../out/Logs/compat03.log) and [receipt](../out/Tests/Compatibility/Check-03/Passed.json) used the extracted kit identified above. The reader recognized 171, 224, 284 and Phase 1B. The trusted private 224 installation created a legacy Desk Fan project. Editing was supported by its historical reader, recording was unsupported, and the 1C trial compiled, exported and played an upgraded copy. A second conversion deliberately failed validation, preserved the original and retained evidence in private storage.

All five templates selected the matching kit. The tests covered missing and invalid metadata, operation requirements, relative glTF and GLB inputs, unsupported dependencies, linked prefabs, explicit patch opt-in, version ordering, a changed descriptor, a changed payload and an unexpected file. The Studio processes sent ordered start, opening and [ready](../out/Tests/Compatibility/Check-03/ready.jsonl) or [repair](../out/Tests/Compatibility/Check-03/repair.jsonl) events. Declined trust produced [failure](../out/Tests/Compatibility/Check-03/failed.jsonl). Correlation and occupied status paths were checked. These are engine-side checks against the [Hub contract](Phase1CCompatibility.md). They leave the separate Hub application unchanged.

## Two installations with the same version

The [two-level Desk Fan trial](../out/Logs/TwoPinsUpgrade.json) used real Studio kits from the integration runs. Both identified themselves as `0.1.0-dev.1` and had the same script API. Their content IDs began with `853E0226` and `44ECF6BD`. The plan covered 19 entries and 633,910 bytes, with the original Library left in place. Opening the original against the new kit required migration. After reviewing the exact plan, the new kit compiled, exported and verified a separate copy under a path containing spaces, an ampersand and a Greek character.

The copy retained the project GUID, both levels, the creator ID and all 13 copied input files other than the changed sidecar. All 35 original files still had their old hashes and timestamps. The [four compatibility results](../out/Logs/pairedLive.log) reported `exact` on both intended pairs and `migration-required` on the two cross-pairings. This demonstrates why matching version strings alone cannot select an installation.

## Migrating an existing Starline project

The [first isolated trial](../out/Logs/upgradeFinal.log) validated a copy of the original project and reproduced the expected game and audio. The test required the fixed-callback byte count but omitted `--diagnostics`, so it failed on the missing line. The [corrected trial](../out/Logs/upgradeChecked.log) used a fresh private destination. No engine binary was rebuilt. Both reviewed copies preserved the project GUID, 61 original input files and the original API in the source. Only the API was replaced and the pin added in the new copy.

Studio reached [ready](../out/Tests/UpgradeStarlineDiagnostics/Launch.jsonl) for the selected installation. The [upgraded game](../out/Tests/UpgradeStarlineDiagnostics/Player.log) ran 6,420 ticks, reproduced 315 world matrices and the UI and audio hashes, and reported zero retries, dropped ticks, managed fixed-callback bytes and validation errors. The 2,568,000 stereo frames matched the reference SHA-256. All 52 [game methods](../out/Logs/upgradeMethods.log), the final game image and the audio agreed across the two upgrade attempts. In the 1,660 × 982 Studio screenshots, [111 pixels](../out/Logs/UpgradeStudioPixels.json) differed in a 19 × 9 rectangle in the status bar where the displayed script load times were 3,914 and 3,861 ms.

## Earlier games

The [Moonwake and Sunspire checks](../out/Logs/priorGamesFinal.log) matched 34 source files, their checksum list, six harness sources and 72 original export files before starting. The tests used private copies. Both projects stayed unpinned.

| Original versus exported from 1C | Ticks | World matrices | Final world | Last picture |
| --- | ---: | ---: | --- | --- |
| Moonwake | 1,848 | 60 | `4c5c911ff4fa9bce` | Identical |
| Sunspire | 1,592 | 63 | `86eb81680d9bf89f` | Identical |

Sunspire reproduced the two routes and recovery traces. Each route exercised 52 saves and 1,378 comparisons. Studio completed 251 requests, matched 14 views and restored the edit scene. The standalone save trial compared four launches with uninterrupted play, matched three records and all five pictures, then checked copies of the original saves. The game won at tick 1,496 and reached tick 1,592. All checks passed in 104.5 s.

## Starline comparison

### Measured results

All [23 stages](../out/Clean/out/Tests/Starline-Final/Stages.csv) passed. Their measured time totaled 513.03 s versus 495.65 s in Phase 1B. The [independent audit](../out/Logs/StarlineEvidence.json) checked eight routes and 58,895 updates, 668 restores, 8,449 comparisons and 2,661,435 pose pairs. The perfect run earned 11,200 points with all 36 stars and no hits. The [contact check](../out/Clean/out/Tests/Starline-Final/Logs/Checks.log) measured 6,960 contacts, with peak deviation 0.16768 mm and peak penetration 0.166558 mm, identical to the earlier log.

Studio and the headless tools completed 892 and 764 requests respectively, with 40 matching observations and 44 matching Studio pictures. The [editing test](../out/Clean/out/Tests/Starline-Final/Logs/Editing.log) exercised changes, undo, redo, stale requests, saving, reopening, playing, stopping and a changed export. Two exports and the ZIP extraction agreed on 24 files totaling 86,580,006 bytes. Compared with 1B, the files changed only in the game manifest and six binaries. The editable archive adds `Game.cosmicversion`. Its game content is unchanged. The scripting assembly, `Prepare.ps1` and `Checks/PackageProject.py` changed.

The 18 standalone pictures and 17 audio tracks matched their original counterparts. Both five-launch trials recorded all 6,420 ticks, with 57 bindings and zero managed script and heap bytes per measured tick. Median script time was 18.6 and 16.8 µs. The two p99 values were 73.1 and 68.6 µs. The longest sample was 4.105 ms. The same measures in Phase 1B were 17.6 and 17.0 µs, 75.0 and 75.9 µs, and 4.435 ms.

Direct and restored play each matched its own reference. The direct and restored pictures can differ from one another after restart. Their mean absolute channel error was 0.510 on a 0 to 255 scale. Both finished at world `855d044b8be0ca72`, UI `4973812069183f4c` and audio `0721557e73ea6d14`. See the [course report](../out/Clean/out/Tests/Starline-Final/Course.json).

### Offscreen timing and memory

Values are milliseconds except the final column, which shows peak process working set and commit in MiB. Arrows compare 1B to 1C. The remaining columns describe 1C. Each row covers 1,596 steady intervals of a 1,605-frame run on the same RTX 5070 Ti. The first run used a fresh application pipeline cache. The first raster run also had no matching application entries.

| Standalone Starline | GPU median | GPU p99 | Frame median | Interval p99 | Longest interval | Over 16.67 ms | First submission | Peak MiB |
| --- | ---: | ---: | ---: | ---: | ---: | ---: | ---: | ---: |
| Cold 1080p ray queries | 5.036 → 4.613 | 7.046 → 6.112 | 5.018 → 4.615 | 6.257 | 8.359 | 0 | 4657.6 | 625 / 829 |
| 720p ray queries | 2.274 → 2.250 | 3.080 → 2.957 | 2.286 → 2.261 | 2.974 | 4.858 | 0 | 323.7 | 302 / 682 |
| 720p raster | 0.859 → 0.849 | 1.365 → 0.937 | 0.860 → 0.851 | 1.193 | 3.783 | 0 | 3512.3 | 454 / 621 |
| 1080p ray queries | 4.700 → 4.590 | 6.366 → 6.940 | 4.720 → 4.598 | 6.968 | 7.645 | 0 | 324.0 | 308 / 770 |
| 1080p raster | 1.523 → 1.518 | 1.910 → 1.770 | 1.525 → 1.514 | 1.838 | 4.242 | 0 | 318.5 | 235 / 723 |

Across the 7,980 steady intervals no submission interval exceeded 16.67 ms. First submission was expensive in the two runs with no matching pipelines. Peak working set rose 301 MiB for the first 1080p ray query run and 209 MiB for the first 720p raster run. For the other three launches it stayed within 1 MiB of the baseline. At 1080p with cached ray queries, median GPU time fell by 0.110 ms while GPU p99 rose by 0.574 ms. The offscreen run does not measure input latency, display refresh or frame pacing in an interactive window.

### Controlled startup and script checks

To check the first-use spike I launched [two private copies of each verified game](../out/Logs/RendererTrials/launchTrials.py) in reversed orders. Each copy began with its own empty application cache. In each series both builds ran once, then again with the same cache, in reverse order. System and driver caches were left intact. The [16 launches](../out/Benchmarks/StarlineLaunch/Summary.json) reproduced the course, UI and audio and one final picture per mode. The largest of 25,536 steady submission intervals was 12.41 ms.

| First use per private copy | Ray queries at 1080p | Raster at 720p | Peak working set MiB, ray / raster |
| --- | ---: | ---: | ---: |
| 1C first, series 1 | 4,256 ms | 3,820 ms | 619 / 445 |
| 1B second, series 1 | 384 ms | 323 ms | 324 / 246 |
| 1B first, series 2 | 366 ms | 315 ms | 325 / 245 |
| 1C second, series 2 | 371 ms | 318 ms | 325 / 245 |

For the first 1C copy the renderer reported 8,937 and 5,617 ms of [summed pipeline creation time](../Engine/Renderer/Vulkan/PipelineCache.cpp) in the driver. This sum can exceed elapsed time. The later 1C copy reported 238 and 173 ms, also without application hits. All eight subsequent launches with a populated cache reported 19 of 19 or 20 of 20 hits and first submission within 281 to 391 ms after rounding. Cache hits alone cannot explain the difference. The long startup and transient memory increase are reproducible, and the cause remains open.

The direct simulation initially measured 34.0 → 39.6 µs median for the perfect route and 35.0 → 43.7 µs for practice. A supplementary check initially compared the headless harness DLL to the graphical Player host and stopped before running a route. The [corrected check](../out/Logs/RendererTrials/routeTrialsVerified.py) verifies both hosts against the matching binaries in each trusted kit and checks the common API.

In [eight alternating trials](../out/Benchmarks/StarlineRoutesVerified/Summary.json), four per build, the median of route medians was 35.2 → 35.5 µs for the perfect route and 36.55 → 36.4 µs for practice. Median p99 was 56.15 → 59.90 and 64.45 → 53.50 µs respectively. Across 75,768 updates, all non-timing trace fields matched Phase 1B and callback bytes were zero. Controls, stereo data, motion and practice restores matched too. Timing distributions omit the first update of each route. No measured update in those distributions exceeded 8.33 ms.

### Cross-version saves

The [save continuity test](../out/Logs/crossFinal.log) alternated the original Starline player and the 1C export in a private profile through ticks 1,200, 2,620, 4,204, 6,120 and 6,420. Every stage matched 315 matrices, the world state, UI, stereo output, picture and save receipt. A separate copy of the archived tick 6,120 checkpoint reproduced the ending. Both executable directories retained their contents. The [recorded results](../out/Tests/Legacy-1C/CrossSaved/Checks.json) matched the corresponding Phase 1B continuity run.

### Recording and audio

The [short recording](../out/Clean/out/Tests/Starline-Final/StationFilm.json) contained 24 distinct 720p frames at 30 fps, 96 ticks and 38,400 stereo frames. The [full recording](../out/Clean/out/Tests/Starline-Final/Film.json) contained 3,210 distinct 1080p frames at 60 fps, 6,420 ticks and 2,568,000 stereo frames. The two recording manifests matched Phase 1B. Every new PNG, control recording and audio file matched its recorded hash.

The full take used 4,876,332,942 bytes of images, within its 6 GiB image limit. The Player took 278.65 s against 284.02 s previously. Peak working set was 342.55 MiB and peak commit 815.29 MiB. The final image sequence is in [the verified take](../out/Clean/out/Tests/Starline-Final/Film/Frames/). The original video and exported players remain separate.

### Repeating the comparison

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
- **Incremental requests.** A Release scripting request compiled the managed API once. The repeated request took 2.896 s with no compiler or cook work. These were early development observations on the reference machine. The [migration report](Phase1CMigrationReport.md) includes the later incremental checks.
- **Storage.** [The policy tests](../Tests/BuildPolicy.ps1) exercised path containment, independent target selection, an exclusive file lock, modified and unknown files and preview-only behavior. An over-budget request, insufficient free space and redirected output were refused. The preview selected one eligible unchanged fixture and removed nothing.
- **Physics.** The first isolated Jolt compilation encountered MSVC C1902 with a forced shared compiler database. The module now leaves symbols to the configuration and uses embedded debug information for Debug and RelWithDebInfo on MSVC. Release built successfully. All 16 physics tests passed including determinism, parallel simulation and allocations.
- **Studio kit.** Initial incremental assembly of the Release kit took 121 s. The unchanged request took 25.409 s, with no compile, link, shader or cook work observed. Most of the time went to build graph traversal.
- **First move.** Both recorder files moved unchanged into Player/Recording. The renderer water surface files stayed in place. The native recorder test passed. The managed player rejected 21 invalid requests. An eight-frame take at 480 × 270 matched 138 replayed world matrices after 16 ticks. Ordinary capture without recording ran 32 ticks. Both runs reported zero validation errors and zero managed fixed callback bytes. A 1 MiB image limit failed without publishing a take. The initial PowerShell log assertion used the wrong positional argument. Checking the recorded error and absence of a published folder separately confirmed rejection.
