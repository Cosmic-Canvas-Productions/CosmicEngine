# Cosmic Engine · Phase 1B integration

**16 December 2026 · Windows x64 · Local release candidate**
[Original plan](Phase1BHandoff.md) · [Work log](../build/Phase1B/README.md) · [Windows checks](../build/Phase1B/Windows/Verification.md) · [Starline results](../build/Phase1B/Starline/Course.json)

One Windows engine now opens, edits, plays, exports and records [Starline](../Samples/Starline/README.md). People in Studio and authorized MCP clients use the same project and play operations. The original course, artwork, sound, replay and saves remain compatible. The tag `baseline-phase-1b` preserves the verified work. The original verification was local and left Hub unchanged.

## Use the candidate

The [local candidate folder](../build/Phase1B/RC/README.md) contains a matched Studio, editable Starline, a standalone game and seven [archives](../build/Phase1B/RC/Archives/). [Checksums](../build/Phase1B/RC/SHA256SUMS.txt) identify the packages. Paths under build, Exports and Recovery refer to the development machine.

- Run [Play Starline.cmd](../build/Phase1B/RC/Play%20Starline.cmd). This launcher isolates saves under UserData. Launching the player directly can use the original game's progress.
- Run [Open Starline.cmd](../build/Phase1B/RC/Open%20Starline.cmd) to open the trusted sample in Studio. Stop play to return to the edit scene. Save and reopen the project, then use **File → Export game** to create a fresh player.
- To connect an agent, open PowerShell in the candidate directory and run `.\Studio\Project.ps1 -Studio -TrustedProject .\Projects\Starline -McpConfig`. The client and the person at that Studio window share the scene, revision checks and undo stack. Grant persistent level edits, source access, checkpoint writes or exports explicitly. Only launch trusted game code.
- To record, use the [Starline commands](../Samples/Starline/README.md#export-and-record) and [recorder limits](OfflineRecording.md). Keep a take outside the source and export. A 53.5-second, 1080p60 run uses about 4.6 GiB here.

The [final assembly](../build/Phase1B/Logs/AssembleFinal.log) contains 220 files totaling 490,185,869 bytes. The [source audit](../build/Phase1B/Logs/SourceAuditFinal.log) matched the 40 versioned sample files to the editable ZIP. Its remaining 21 files are the matched API and regenerated assets. All copies of `Cosmic.dll` in Studio, the CLI, player and sample share SHA-256 `ae938e0f78749b16d338705b9dc3dcc5f224f3dc8927a1c99bd32d78c1640f95`.

[Independent readback](../build/Phase1B/Logs/FinalAudit.log) verified all 1,042 uncompressed archive entries and all 220 candidate files. The SHA-256 digest of `SHA256SUMS.txt` is `4bb3c459097111e539bf5bf96696574c1dba54d1cf406e0eaa128367dcbf8faa`.

The [relocation test](../build/Phase1B/Logs/Relocation.log) used new directories with spaces, an ampersand and Greek characters, an empty NuGet cache and a fresh .NET home. It verified the kit, both launchers, default MCP grants and 6,420 contact rows, then exported the extracted project and replayed the ordinary export to the same finish. No historical project or player was needed.

**Build identity.** At the [same Git revision](../build/Phase1B/Logs/Smoke.log), all 24 files matched immediately. After a later local commit the SDK embedded a different revision in `Scripts/Game.dll`. Only that file and the two corresponding hash entries in `Game.cosmicbuild` changed. The source fingerprint, [all 52 method bodies](../build/Phase1B/Logs/Revisions.log), world, UI, sound and final PNG agreed. A separate test export using the original `SourceRevisionId` reproduced all 24 files byte for byte. The verification script restores the environment after that export. Ordinary Studio and command-line exports keep the SDK defaults.

## What changed

| Stage | Implementation and evidence |
| --- | --- |
| 1B.0 | Started at `76dfef3`. Commit `fe9b905` preserves the three incoming documents. Rechecked 70 UI paths, ten recorder paths including four overlaps, and 30 Starline inputs against the original inventories. |
| 1B.1 | `f31bd22` adds the optional [native canvas](Canvas.md) and Vulkan composition pass. With no UI the pass stays inactive. Retained the SDK SDL revision check. |
| 1B.2 | `450e8f7` adds [C# components and input](GameUI.md). Pointer taps join the fixed-step action stream. Only a complete, validated UI frame becomes visible. A failed callback cannot publish partial commands. |
| 1B.3 | `af7dfe6` connects play controls to Studio, MCP and packages. The editor retains the clock allocation test. The build rejects mismatched managed APIs before export. |
| 1B.4 | `842421d` adds opt-in offline capture. The [recorder test](../Tests/PlayerFilm.cpp) and [water renderer test](../Tests/Film.cpp) remain separate. |
| 1B.5 | `82e0802` adds the [editable sample](../Samples/Starline/README.md), generation tools, reference input and independent checks. The project keeps ID `fcaa6573-d445-4a5f-8d02-441d3355e19f`, the six scripts, 315 objects, original scene IDs and 16 sounds. The kit supplies its API, importer and character tools. |
| 1B.6 | `eb2fabd` checks the exact MCP tool set for assemblies with UI and reload support. `cc4ddaa` preserves CLI importer failure details for diagnosis. `dfa7b9b` covers the starter path, restore measurement, Unicode contact files, player timings and recording memory. `26c8bb7` writes UTF-8 logs when redirecting paths. The packaged runtime remains at `cc4ddaa`. |
| 1B.7 | `252e412` adds [candidate packaging](../Tools/PackageCandidate.ps1) and relocation checks. `02c0d4f` verifies an ordinary export when the checkout has changed and separately reproduces the original .NET build metadata. |

## Verification

[All 15 Windows stages passed](../build/Phase1B/Windows/Verification.md) after the targeted reruns below. The [coverage comparison](../build/Phase1B/WindowsAudit.json) checks names and GPU labels against Phase 1A, with zero skipped, removed or failed native cases.

| Coverage | Phase 1A | Phase 1B |
| --- | ---: | ---: |
| Native tests | 144 | 148 |
| GPU cases within native tests | 94 | 95 |
| Managed bridge build tests | 38 | 41 |
| Physics module tests | 16 | 16 |
| Switchyard module tests | 4 | 4 |
| Studio captures / data files | 129 / 39 | 134 / 41 |
| Live simulation rows | 300 | 300 |

The four native additions are `ui.canvas`, `ui.text`, `ui.graphics` and `player.film`. The bridge configuration adds canvas, text and the managed overlay. These configurations overlap. The native SDK passed 20 tests. All 650 SDK, 100 starter and 123 Studio files matched staging after extraction. The script rechecked 90 build artifacts and five archives at the end.

All 168 shared Studio images and data files matched Windows 284 and the Phase 1A ledger. The candidate added five UI images, command JSON and a replay. All 300 committed step rows agreed. All 138 source and seven cooked Sponza files matched [the 284 inventory](../build/Phase1B/Logs/SponzaFinal.log), as did [the three scene captures](../build/Phase1B/Windows/Comparison/captures.csv).

In [separate compatibility checks](../build/Phase1B/Logs/Legacy.log), copies of the old exports and newly built players reached the same results. Moonwake matched 1,848 ticks, 60 transforms and world `4c5c911ff4fa9bce`. Sunspire matched 1,592 ticks, 63 transforms and world `86eb81680d9bf89f`. Both games reproduced their reference PNGs with zero callback bytes and no validation errors. The two Sunspire routes each passed 52 saves and 1,378 comparisons. Its 2,536-tick recovery trace, 251 MCP requests, 14 Studio captures, five player captures and three save records also matched. Four launches and the uninterrupted game reached the same result with both fresh and copied historical saves.

The [work log](../build/Phase1B/README.md) retains the interrupted attempts. A test assembly acquired UI components, so its independent MCP inventory needed `play_ui`. Servers with neither UI types nor script reloading still omit it. A later CLI import returned a nonzero exit once without a diagnostic. Both importers accepted the failed input, 32 fresh imports agreed, and the isolated preview and full managed rerun passed. The cause of the isolated importer failure remains unknown. The starter example also needed to create its parent directory before requesting a fresh project. The rerun covered that path and refused to replace an existing project. Passed stages were retained and failed stages rerun. The native binaries did not change.

When the sample runner first reached the cold start, a PowerShell function parameter shadowed the path to the Python player check. The [archive comparison](../build/Phase1B/Logs/ColdRepack.log) confirmed that only Verify.ps1 changed. Verification resumed at the first unrun stage with exactly the same player. A later [redirected log](../build/Phase1B/Logs/UnicodePlayer.log) failed while printing a Greek character through the Windows code page. [Player runs](../build/Phase1B/Logs/UnicodePlayerFinal.log) and [ZIP verification](../build/Phase1B/Logs/UnicodeTools.log) passed with UTF-8 output. The [last editable ZIP update](../build/Phase1B/Logs/RepackLog.log) changed only logging in the player, export, editing and video checks.

Windows x64 player settings are 120 bytes in 284, 144 with UI and 152 with offline recording. The script ABI remains 50. [All six mixed native and managed combinations](../build/Phase1B/Logs/AbiKit.log) rejected the layout before opening a scene. All three matched pairs reached normal argument validation. The Studio and starter kits have the same player, native runtime and physics binaries. Keep native hosts, API and managed player together. Git revision information can change the managed API hash even when its declarations stay the same.

The [managed UI](../build/Phase1B/Windows/Logs/Managed.log) reported zero managed bytes in 16,384 committed steps with hashing and pointer checks. It covered six display sizes, 49 restarts, 1,225 compared frames and 28 invalid inputs. The original Studio clock probe reported zero managed bytes over 100,000 calls. The [extracted UI example](../build/Phase1B/Windows/Logs/StudioKit.log) matched the pointer tap, replay and MCP at tick 25, including 94 transforms and UI hash `b5f760674e883746`. Of 18 MCP calls, 12 were intentional refusals. The five UI images, command list and replay were [byte-identical](../build/Phase1B/Logs/UiReadback.log) before and after integrating the recorder with capture disabled. Differences in the three full editor screenshots were confined to the live frame-time readout.

## Starline

[Gameplay screenshot](../build/Phase1B/Starline/Studio/clean/Vault.png) · [Player finish](../build/Phase1B/Starline/Runs/Direct/Player.png) · [Perfect run observations](../build/Phase1B/Starline/Studio/clean/Review.json)

The kit [regenerated](../build/Phase1B/Starline/Logs/Prepare.log) all 20 assets and both generated scripts. The [archive](../build/Phase1B/RC/Archives/Starline-Editable.zip) includes 61 files. Verification built the project from that ZIP, using the exact API and native libraries from the extracted kit. The original ID, project, authored scripts, scene, input and 21 asset hashes matched.

| Perfect run | Result |
| --- | --- |
| Simulation | 6,420 ticks at 120 Hz, 36 stars, 10 jumps, no impacts, 11,200 points |
| World / UI / sound | `855d044b8be0ca72` / `4973812069183f4c` / `0721557e73ea6d14` |
| Exported game | 1,605 frames at four ticks per frame, 315 matrices matched, zero retries, dropped ticks or measured callback bytes |

Across eight routes, [the comparison with 286](../build/Phase1B/StarlineAudit.json) checked all 58,895 ticks apart from elapsed time. The [simulation checks](../build/Phase1B/Starline/Logs/Checks.log) passed 668 disk restores including 97 airborne saves, 8,449 state comparisons, 2,661,435 pose pairs and 93,136 contact frames. Measured foot penetration stayed below 0.17 mm against the 0.5 mm limit.

Studio and the headless MCP server agreed on 40 observations across four routes. The clients sent 892 requests through Studio and 764 through the headless server. All 44 captures matched the original, including the restored editor scenes. [Edit checks](../build/Phase1B/Starline/Logs/Editing.log) moved an object in a private copy, rejected stale revisions, exercised undo and redo, saved, reopened, played, stopped and exported the edited project. Studio and the command line [produced identical exports](../build/Phase1B/Starline/Logs/Assemblies.log) for the unedited sample. All 52 method bodies and 24 player files matched.

The original control stress test intermittently reported bytes on different callbacks. A [standalone .NET 10.0.14 test](../build/Phase1B/GCProbe/Program.cs) measured the counter around an empty timed loop during a full collection. After allocating immediately before the loop, the counter rose in [29 of 30 background collections and zero of 30 blocking collections](../build/Phase1B/Logs/CounterAfter.log). Three [profiled restore runs](../build/Phase1B/Logs/SyncGCControls.log) with blocking collection reported zero callback bytes across 182,838 replayed ticks each. Only StarlineChecks uses blocking collection. It still rejects any callback bytes. The engine, Studio and exported games keep their normal GC settings.

In the [standalone player](../build/Phase1B/Starline/Logs/Runs.log), a scripted pointer tap in the window and its replay agreed at tick 25, including 315 matrices, UI and sound. Direct input, replay and automatic checkpoint runs produced identical finish images and audio. Two five-launch runs agreed at ticks 1,200, 2,620, 4,204, 6,120 and 6,420. Both matched uninterrupted audio sample for sample. The restarted finish image matched its own reference. Relative to uninterrupted play, resetting renderer history changed 13.21% of color channels with mean absolute error 0.510 on a 0–255 scale and RMS error 3.182.

[Cross-version save checks](../build/Phase1B/Logs/CrossSave.log) alternated the original and new players on one private slot. Each game resumed the other's progress. The five launches matched the original save receipts, images, stereo files and world state. The candidate also finished directly from an untouched copy of the historical tick-6,120 checkpoint.

The [recorder suite](../build/Phase1B/Windows/Logs/Film.log) matched UI, last images, sound and partial frames at 24, 30, 40, 60 and 120 fps. It rejected 21 invalid requests and a PNG quota overrun without publishing a take. The [station capture](../build/Phase1B/Starline/StationFilm.json) at 720p30 passed with Vulkan validation enabled.

The [1080p60 run](../build/Phase1B/Starline/Film.json) recorded 53.5 seconds of play. It produced 3,210 distinct PNGs, a 120 Hz input replay and 2,568,000 stereo sample frames at 48 kHz. All frame times, file lengths, hashes, input and sound agree with the historical manifest. The PNG payload was 4,876,332,942 bytes under the 6 GiB cap. Two workers needed 24,883,200 bytes of raw pixel slots. The process peaked at 342 MiB working set and 808 MiB commit. Offline capture took 284.0 seconds, including 242.4 seconds of reported encoder waits.

[Checking the preserved MP4](../build/Phase1B/Starline/Candidate/Movie.json) confirmed both streams start at zero and end at 53.5 seconds with 3,210 H.264 frames. AAC audio had correlation above 0.99948 per channel with the original float samples reproduced by the candidate. Mean absolute color difference across 26 sampled frames was 3.113 on a 0–255 scale. The full lossless take remains [separate](../build/Phase1B/Starline/Film/Film.json) from the distribution. No original media was replaced.

## Measurements

The [paired 1080p runs](../build/Phase1B/Windows/Comparison/summary.csv) alternated the 284 reference and the candidate on the same GeForce RTX 5070 Ti, NVIDIA 616.64. Each scene ran three times per build with 365 presented frames per run. Each pair below gives **284 → candidate** in milliseconds. Steady measurements exclude startup and camera cuts.

| Scene | Median frame | Frame p95 | Median GPU | GPU p95 | Renderer allocations | Allocated MiB |
| --- | ---: | ---: | ---: | ---: | ---: | ---: |
| Lightwell | 6.720 → 6.779 | 8.052 → 8.060 | 5.277 → 5.284 | 6.700 → 6.619 | 78 → 78 | 683.971 → 683.971 |
| Sponza | 11.376 → 11.321 | 12.533 → 12.592 | 9.884 → 9.866 | 10.997 → 11.139 | 452 → 452 | 1844.562 → 1844.562 |

Neither build missed 16.67 ms over 1,062 steady Lightwell frames or 1,065 steady Sponza frames. The largest steady GPU p95 increase was 0.142 ms in Sponza. Its median GPU time fell by 0.018 ms. Three pairs on one machine cannot establish the cause of these small changes.

Startup still missed budget three times in Lightwell and four times in Sponza **per build**. Maximum startup times moved from 39.92 to 41.78 ms and from 84.94 to 90.59 ms respectively. All six Sponza cuts exceeded 16.67 ms in both builds, peaking at 21.80 and 21.72 ms. All nine Lightwell cuts stayed within budget.

[Starline player measurements](../build/Phase1B/Starline/Course.json) use milliseconds except for counts and memory. Each run submitted 1,605 frames, with 1,596 steady intervals measured. Arrows compare [original Starline](../build/core286/Ready1/Course.json) → candidate on this GPU. Other columns show the candidate. The first run used an empty application pipeline cache. The GPU driver and OS caches were left alone. Hits count application pipeline cache hits. Peak MiB gives process working set / commit.

| Offscreen Starline | GPU median | GPU p99 | Frame median | Interval p99 | Max interval | Over 16.67 | First frame | Hits | Peak MiB |
| --- | ---: | ---: | ---: | ---: | ---: | ---: | ---: | ---: | ---: |
| Empty cache, 1080p ray queries | 5.036 | 7.046 | 5.018 | 7.106 | 9.405 | 0 | 397.5 | 0 | 324 / 787 |
| 720p ray queries | 2.260 → 2.274 | 2.978 → 3.080 | 2.277 → 2.286 | 3.135 | 4.622 | 0 | 326.8 | 19 | 302 / 679 |
| 720p raster | 0.848 → 0.859 | 3.792 → 1.365 | 0.851 → 0.860 | 1.413 | 4.009 | 0 | 309.4 | 0 | 245 / 512 |
| 1080p ray queries | 4.823 → 4.700 | 6.566 → 6.366 | 4.841 → 4.720 | 6.437 | 7.386 | 0 | 381.3 | 19 | 309 / 771 |
| 1080p raster | 1.524 → 1.523 | 1.826 → 1.910 | 1.531 → 1.525 | 1.942 | 4.831 | 0 | 285.3 | 20 | 235 / 718 |

The 1080p warm medians changed by −0.123 ms for ray queries and −0.001 ms for raster rendering. The 1080p raster GPU p99 rose by 0.084 ms and both 720p medians rose slightly. Across all five passes no steady interval exceeded 16.67 ms. First submission took 285–398 ms. These are offscreen replay measurements on one machine. They exclude presentation latency.

The two five-launch runs profiled all 6,420 ticks and 57 bindings each. With script profiling enabled, median step times were 17.6 and 17.0 μs, p99 was 75.0 and 75.9 μs, and maxima were 4.435 and 4.424 ms. Both recorded zero measured callback bytes, missed profiles or failed steps.

## Reproduce the checks

Check out `baseline-phase-1b` in a [separate folder](BuildingFromGit.md#milestone-tags) and use that revision’s build guide. Start from a configured Release graphics build. Use a short writable output path, and run GPU checks in sequence. The local comparison used original Sponza assets, the 284 reference and verified offline inputs. For a fresh build with those assets, adjust the following paths. Omit the reference switch when the historical comparison isn't available.

~~~powershell
$windows = 'D:\Runs\Windows'
.\Tools\VerifyWindows.ps1 -Studio -Switchyard -Cycles 4 -OutputDirectory $windows `
    -ReferenceDirectory 'D:\References\284\Runnable'
$studio = Join-Path $windows 'StudioKit\Studio & games Ω'
$native = Join-Path $windows 'Native\Extracted kit'
.\Samples\Starline\Verify.ps1 -Runtime $studio -NativeKit $native `
    -OutputDirectory 'D:\Runs\Starline' -Record
.\Tools\PackageCandidate.ps1 -WindowsVerification $windows `
    -StarlineVerification 'D:\Runs\Starline' -Destination 'D:\Runs\RC'
.\Tools\TestCandidate.ps1 -TrustedCandidate 'D:\Runs\RC' `
    -OutputDirectory 'D:\Runs\Review Ω' -StarlineVerification 'D:\Runs\Starline'
~~~

The [packager](../Tools/PackageCandidate.ps1) reads the Windows checksums, compares the APIs and binaries, verifies each ZIP and publishes only a completed folder. The [relocation test](../Tools/TestCandidate.ps1) runs code from those packages. Use PowerShell 7.4 or newer and trusted inputs. Keep the results in separate writable directories. The two commands reuse the verified kits without recompiling the engine.

The [sample guide](../Samples/Starline/README.md#verify-the-sample) covers prerequisites and the smaller default test. Add `-CompareReferenceImages` on a matching GPU, driver and font installation. The tested project and generated assets require neither the old 285–287 trees nor an old API. Original runs are comparison inputs only.

## Preservation and rollback

The [preservation check](../build/Phase1B/Logs/PreservationFinal.log) matched 165,193 protected file paths, sizes and timestamps and 2,242 SHA-256 records. The checks include all 1,884 original project descriptors, the Sponza artwork, exports, the reference kit and development inputs. All 137 snapshot directories remain. [Phase 1B output](../build/Phase1B/Logs/DiskUseFinal.log) occupied 17.17 GiB, including the full take and diagnostic attempts. Drive D had 688.67 GiB free, down from 707.69 GiB before integration. Free space includes activity outside this folder.

The Phase 1B checkpoint is `baseline-phase-1b` at `034d9f9`. The original source is `baseline-284`. For a runtime rollback use the preserved [284 kit](../build/Cosmic-284/Cosmic-Studio-Windows-x64.zip) and [original games](../Exports/README.md). Use a copy of each project and its saves with the appropriate kit. Studio 284 predates game UI and recording.

To recover the source from before Phase 1B, clone `baseline-phase-1a` at `76dfef3` into an unused directory and use separate build output. The stage commits above allow individual reversions in reverse dependency order. Never clean the entire original build directory. It holds authored content and historical references.

**Review scope.** The previous graphics pressure crash remains unresolved. Different adapters, drivers and fonts, clean deployment and redistribution still need separate verification. Both recovery copies remain on drive D. A local integration pass does not establish public release readiness. Directory reorganization, ECS decisions, renderer research and Hub work remain outside Phase 1B.
