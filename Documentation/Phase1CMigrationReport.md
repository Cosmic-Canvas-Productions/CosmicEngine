# Cosmic Engine · Phase 1C migration report

**Complete locally · 16 December 2026, 23:38 Athens time**

The tag `baseline-phase-1c` preserves the completed migration at `6674e31`. The local Windows x64 candidate came from clean commit `da646bd`. Later commits cover verification, checkpoint handling and documentation. The protected starting point is `baseline-phase-1b` at `034d9f9`.

[Play Starline with isolated saves](../out/Staging/Phase1C-RC/Play%20Starline.cmd) · [Open Starline in Studio](../out/Staging/Phase1C-RC/Open%20Starline.cmd) · [Candidate instructions](../out/Staging/Phase1C-RC/README.md) · [Checksums](../out/Staging/Phase1C-RC/SHA256SUMS.txt)

[Decisions and sequence](Phase1C.md) · [Verification ledger](Phase1CVerification.md) · [Build guide](Phase1CBuild.md) · [Project and Hub contract](Phase1CCompatibility.md)

## Status

| Area | Result | Evidence |
| --- | --- | --- |
| Preservation | Verified 165,193 protected records, 2,242 hashes and 137 snapshots. All 1,042 archived and 208 installed Phase 1B payload files matched. | [Final checks and user-data additions](Phase1CVerification.md#historical-candidate-and-recovery-data) |
| Source migration | 20 SDK tests and the prior Lightwell client passed. All 596 public headers, 15 existing targets, 159 C# public types and 3,737 declared members retained. | [SDK and Windows](Phase1CVerification.md#windows-results) · [Game methods](../out/Logs/methodsFinal.log) |
| Daily builds | Independent targets and 23 offline inputs exercised. An unchanged StudioKit request produced no compiler, linker, shader or asset work. A documentation-only plan selected no targets. | [Development checks](Phase1CVerification.md#development-checks) |
| Runtime and agents | 15 of 15 Windows stages and 23 of 23 Starline stages passed. All 3,210 recorded images and 2,568,000 stereo frames matched. | [Windows](../out/Clean/out/Tests/Windows-be0eb807c5094b1586b9c9343376d543/Verification.md) · [Starline](Phase1CVerification.md#starline-comparison) |
| Engine selection and upgrades | Historical installations 171, 224, 284 and Phase 1B tested. Copy upgrades, launch status, private saves and a relocated Studio and MCP project passed. | [Compatibility](Phase1CVerification.md#installed-compatibility-and-hub-protocol) · [Saves](Phase1CVerification.md#cross-version-saves) |
| Local candidate | Seven archives, 1,066 archived files and 217 installed files verified. The relocated export completed the game with zero validation errors. | [Review and recovery](Phase1CVerification.md#local-candidate-and-recovery) |
| Storage | 33.580 GiB under `out/`, below the 40 GiB warning and 50 GiB budget. 654.97 GiB free. No cleanup deletions. | [Disk report](../out/Logs/StorageFinal.json) · [Preview](../out/Logs/PreviewFinal.json) |

## What remains open

- These measurements cover one Windows machine. The native test cases took 26.1% longer in total than in Phase 1B. [Startup time and peak memory](Phase1CVerification.md#controlled-startup-and-script-checks) varied between launches. All six Sponza camera cuts exceeded 16.67 ms. The [steady frame samples](Phase1CVerification.md#lightwell-and-sponza) stayed within that budget.
- The additional [strict image comparison](Phase1CVerification.md#repeatability-of-all-eleven-differences) matched 1,006 of 1,017 files exactly. For each of the 11 OpenEXR differences, repeated runs of a single executable produced both original hashes. The cause remains open.
- [Studio creation](Phase1CVerification.md#interrupted-studio-stage) failed once with access denied. It passed on resume and in isolated trials. The Windows 269 graphics pipeline crash and the isolated Phase 1B importer exit also remain unexplained.
- Five new files appeared in the older Phase 1B candidate's `UserData`, including two save generations. Their origin is unknown. All five remain in place. The [comparison](../out/Logs/Phase1BFinalReview.json) recorded four additions because the Studio cache predated that supplementary inventory.

## Migration log

Each entry records the state at that time, including failed attempts and the checks that followed. Times are local to Athens. The evidence under `out/` is local to this workspace and excluded from Git.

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

### 16 December · 20:07 · Clean integrated verification started

In the small verification fixture, only the deliberately failed identity check reran. The earlier build log retained its timestamp and the failed attempt stayed available. See `out/Logs/checkpointFlow.log`. The isolated local Git checkout at `out/Clean` contains `51c752e` and 23 independently verified dependency archives (101,003,785 bytes). It uses the original Sponza inputs without duplicating them. The 15-stage run began at 20:05 under `out/Clean/out/Tests/Windows-2e8673ed92d6471aa0191728635e2f4c`. Native compilation is in progress. Active commands in the source guides now use `out/`. A targeted scan found all 1,093 local source references.

### 16 December · 20:11 · Controlled edits and recovery passed

[The Development probe](../Tests/Incremental.ps1) used a fresh source subset outside the active and clean trees. A documentation edit triggered no compilation. A private implementation edit compiled one source and a shared header edit compiled exactly two consumers. Moving the generated library aside recreated only the archive. A deliberate C++ error recorded failure. Correcting it compiled just the affected source, then the unchanged request ran without compiling. The first C# build compiled the API and Orbit, a repeat compiled neither and an Orbit edit recompiled only Orbit with the same API hash. See `out/Logs/incProbe1.log`. Timings overlapped the clean native build, so use the work counts for this comparison. All 112 renderer shader variants have built in the clean tree. New output was 4.50 GiB at 20:10.

### 16 December · 20:12 · Relative model URI regression reproduced

A private Meridian model with the valid dependency `./Meridian.bin` imported through the native development path. The new inspection code rejected that dependency and blocked installed creation. The clean `51c752e` verification remains isolated. The correction will cover local URI decoding, unsafe paths and the successful installed workflow before sign-off.

### 16 December · 20:17 · Clean native build and physics passed

The first clean native build took 564.1 s. The separate physics and C17 consumer stage took 42.0 s. The native log recorded two Sponza imports. Both `SponzaAssets` and `SponzaBlocks` had independently generated the FBX rule. In the revised primary configuration only `SponzaAssets.vcxproj` owns the rule. `SponzaBlocks` still works as a named dependency. Confirm the cooked hashes against 284. The corrected loose inspection accepted the Meridian fixture, Moonwake and Highline. See `out/Logs/modelCli.log` and `out/Logs/sponzaRules.json`. Output was 6.18 GiB at 20:16.

### 16 December · 20:20 · Installed import and compatibility corrected

The packaged test of the changes in `0537162` passed the expanded protocol checks in 59.78 s. It imported Meridian with `./Meridian.bin`, found escaped dots and GLB dependencies and rejected unsafe paths, a truncated GLB, missing buffers and the wrong model owner. Five template pins, historical discovery, independent upgrade and playback (94 matrices at tick 80), deliberate failure, launch correlation and installation damage checks all passed. See `out/Logs/compat02.log` and `out/Tests/Compatibility/Check-02`. This interim package was built from the modified development tree before committing the change.

The Player and Studio host libraries enter the desktop directory after the native build. Checkpoints now assign each to its producing stage. All 60 policy checks passed, including altered hosts and an unexpected binary. See `956a4f4` and `out/Logs/checkpointHosts.log`. All 138 source hashes (3,695,166,152 bytes) and seven cooked hashes (1,141,539,276 bytes) from the first clean Sponza build matched 284. See `out/Logs/sponzaFirst.log`. Recheck after `0a67b03`, which gives one target ownership of the import and narrows cook invalidation.

### 16 December · 20:24 · Public scripting and Player layouts compared

[The script API check](../Tests/ScriptApi.ps1) matched 159 exported types and 3,737 declared members against Phase 1B. The assembly bytes differ. In the scripting sources only two additional internal friend assemblies were needed for the Authoring and Transport split. The check correctly distinguished the older 284 API. The [Player pairing matrix](../Tools/TestPlayerCompatibility.py) passed all nine combinations of the 120, 144 and 152 byte layouts. See `out/Logs/apiTrial.log` and `out/Logs/abiTrial.log`.

[The Windows evidence reader](../Tests/MigrationEvidence.py) passed a self-check on the old results, including the 134 images, 41 data files and 300 live steps. The first clean run passed 41 native bridge cases. Once the Player host was present the original build checkpoint no longer matched. The revised reader reproduced the initial native digest using exactly the same files. No running verification files were modified. See `out/Logs/checkpointRealHosts.log`. Private copies of 34 Moonwake and Sunspire source files match the Phase 1B inventory digest and all 72 historical export files for the two games and Starline are isolated. Measured output was 7.46 GiB before making these copies.

### 16 December · 20:29 · Clean Player, MCP, physics and Switchyard passed

Managed Player and MCP passed in 613.6 s including the initial headless build. The native and managed tick comparison passed in 6.1 s. Switchyard passed in 112.8 s, including the first Flecs build, four tests, 64,800 ticks across 30 dispatches and all restart poses. Studio is running. The [reference preflight](../Tools/Build/Reference.ps1) now detects missing sample assets and mismatched BC7 settings. All 66 build-policy checks and the ten 284 reference inputs passed. See `out/Logs/referencePolicy.log`.

The same 64 scripting source files initially produced different DLL hashes in the primary and clean directories. Embedded paths were normalized, then the symbol comparison identified 62 extra embedded source records in untracked copies. [The new test](../Tests/ReleaseIdentity.ps1) matched the primary Release build, a private source copy and a relocated Unicode copy after disabling automatic untracked source embedding for Release. Scripting DLL `C58885826BDF37DDD0E5522AE7A55DBFDEF61C445E3D7C6C3BB037DF22D05564`, symbols `6106CBDE73737CC587A0EDF1F53562FD46EB57DD0A47F274EA638527758A6B07`. See `out/Logs/releaseIdentity2.log`. The installed payload ID still accounts for binaries and provenance.

### 16 December · 20:35 · Preservation, Starline pins and patch selection

The read-only mid-run check matched all 165,193 protected records, 2,242 digests and 137 snapshots in 52.3 s. Fourteen scripts and 42 other migrated inputs still match the old blobs. See `out/Logs/preserveDuring.log`. Studio 284 and Phase 1B passed their five-template descriptor checks again. See `out/Logs/trustedDescriptors.log`.

The Starline trial regenerated 20 assets and packaged 62 editable files. After extraction, the compatibility check returned `exact` for recording with required features `audio`, `character` and `game-ui`. The tested script changes in `147bd5a` preserve the game ID, scene format 2 and selected installation. See `out/Logs/starPin.log`. The complete candidate and relocation still need verification.

The simulated patch trial first rejected a valid higher patch with build metadata. The updated comparison passed all 14 cases covering the opt-in policy, explicit validation, stable channels, 0.x, downgrades, numeric ordering, build metadata and major or minor changes. These were data-only simulated releases. See `out/Logs/patchBefore.log` and `out/Logs/patchAfter.log`. Current new output occupies 9.37 GiB.

### 16 December · 20:39 · Live startup feedback and controlled environment

The first assertion expected a generic rejection instead of the precise missing-argument diagnostic. The [corrected check](../Tests/Managed/StudioChecks/LaunchFeedback.cs) passed all seven malformed cases, including a device filename, and observed startup and opening while the writer was active. Closing before the first frame produced `cancelled`. Closing the reader left exactly one final `ready` event. PNG decoding passed 5,928,805 pixels, 180,000 clock ticks allocated zero managed bytes, and the 32 contested plays matched world `8009b7a091b645fd`. See `out/Temporary/BuildLogs/78ddeff321bd491589e6b71f2a1ceb70.log` and `out/Logs/launchFeedback2.log`. All 66 build-policy checks passed with the caller’s Python and .NET settings restored. See `out/Logs/envCheck.log`. The first clean Studio run also passed checkpoint recovery, prefab placement, model undo, game export and level return.

### 16 December · 20:46 · First integrated attempt stopped at Studio recovery

The isolated Windows run `2e8673ed92d6471aa0191728635e2f4c` at `51c752e` passed its first five stages. During `--documents`, native JSON open failed after Studio wrote two 272-character recovery paths. The original run, logs, recovery documents and checkpoint remain under `out/Clean/out/Tests/Windows-2e8673ed92d6471aa0191728635e2f4c`. Next steps are to isolate long-path handling, add a regression check and run verification on the corrected source.

A separate unchanged StudioKit request took 26.82 s with zero compilers, linkers, shader jobs or cooks. MCP passed its 41-tool session. Under competing load 8,192 scripts with four workers recorded a 0.9615 ms median and 9.2902 ms p99. A controlled comparison with the frozen 1B binaries is pending. See `out/Logs/cleanFull.log`, `mappedKitReuse.json` and `mappedMCP.json`.

### 16 December · 20:50 · Recovery reproduced, corrected and exercised

The same Studio host passed a short document path in 19.38 s and failed at native scene open on a 268-character path. A separate [headless recovery case](../Tests/Managed/StudioChecks/RecoveryTests.cs) reproduced that failure at 361 characters without UI, concurrent edits or a timer. The stack trace now keeps the original open call. See `out/Logs/docShort1.log`, `docLong1.log` and `deepBefore.log`.

The [native file boundary](../Engine/Platform/FilePath.h) now handles deep Windows paths during JSON reads, save staging and no-replace publication. Stored filenames and recovery identity are unchanged. Studio's focused suite passed the read, save, reopen, collision and cleanup checks at 373 characters. The entire document workflow passed at 272 characters with Unicode and an ampersand in the folder name in 20.02 s, including conflict handling, recovery, restore, play and clean shutdown. See `out/Logs/deepAfter.json` and `out/Logs/docDeepRoundtrip.log`. This check is now part of `Test -Suite Studio` and integrated verification.

### 16 December · 20:53 · Alternating script timings against Phase 1B

Before any timing runs, 18 files were copied from the original Release checks to `out/Tests/Scale-1B`. All six project modules matched the recorded Phase 1B digests. Both programs ran 14 layouts with 65,537 transforms and 240 measured ticks per case. The order alternated each round with no other builds or GPU tests. All hot loops reported zero callback and measuring-thread allocations.

The first four rounds retained per-tick traces for 1C. For 8,192 moving groups and four workers, the median of the medians went from 0.7889 ms to 0.8187 ms and the median p99 from 1.1075 ms to 1.2671 ms. The worst 1C tick on that case was 1.7142 ms. The earlier 9.2902 ms p99 under concurrent work did not recur here. The largest relative change was a 19.6% increase in the single-worker grouped median, so eight more rounds were scheduled with identical arguments on both sides. See `out/Benchmarks/ScriptScale1`.

The eight untraced rounds in `out/Benchmarks/ScriptScale2` completed 224 cases. The single-worker grouped median went from 1.3290 to 1.3397 ms (+0.8%). On four workers the grouped median went from 0.7944 to 0.8164 ms (+2.8%), p95 from 1.0202 to 1.0434 ms and p99 from 1.1575 to 1.1704 ms. Across all 14 cases the median relative changes were +0.8% for median, −0.6% for p95 and +0.7% for p99. Individual p99 changes ranged from −9.0% to +14.4% (largest increase on four-worker Layers). Treat these as machine-specific observations. The first run's large single-worker median increase did not persist.

### 16 December · 20:55 · Second integrated attempt on the corrected source

The clean local checkout advanced from `51c752e` to `bf0a5ad` with the compiler trees and offline input cache intact. A fresh `Verify -Full -Offline` started at 20:53 in `out/Clean/out/Tests/Windows-966ac00b3ad24e8e98b514e350630250`. No prior stage results were credited to changed source. It uses the original Sponza folder as read-only input and 284 as the rendering reference. The earlier failed run and its diagnostic files remain separate. The new checkpoint input digest is `3AC4388AC50C424CB17A167B857D294F05E2A7C6EC7536EBFC047AB1CC525100`.

The older Phase 1B preservation script covers snapshots, selected historical builds, recovery, original projects, exports and art. A supplementary scan now records lengths and modification times of 16,649 files under `build/Phase1B` itself in `out/Logs/Original-1B.json`. This second inventory begins during the migration and will be rechecked at completion.

### 16 December · 20:59 · Native build, original art and scripted play

Windows `966ac00b…` passed the desktop build in 90.2 s and its native physics and C17 consumer in 11.1 s. The Release build reused the Sponza import, baked 32 BC7 pairs in one pass and listed 34 C++ source filenames in its log. `out/Logs/sponzaFinal.log` rechecked all 138 original inputs (3,695,166,152 bytes) and seven generated files (1,141,539,276 bytes) against 284. The corrected managed stage passed its 41 headless cases and both replays. With 8,192 scripts, 65,537 transforms and four workers it measured 0.8434 ms median, 1.1247 ms p95, 1.3519 ms p99 and zero managed callback or thread bytes.

The [independent Starline reader](../Tests/StarlineEvidence.py) read the archived 23-stage run including 58,895 updates, 668 restores, 44 Studio images, 40 observations and 3,234 recorded images across two takes. Synthetic changes to state, allocations, row count, timing and a companion file were all rejected. See `out/Logs/starAuditBaseline.log` and `out/Logs/starAuditNegative.log`. Candidate results are pending.

### 16 December · 21:00 · Default build configurations verified

A targeted default Core test selected RelWithDebInfo and all ten checks passed in 3.72 s after the build. Its 301 configuration-specific files occupied 276,086,232 bytes. A separate default Scripting build compiled one optimized C# API with `COSMIC_DEVELOPMENT`. The pre-existing Release library and Release API kept their original SHA-256 values. No additional shader, game export or cook work was observed. See `out/Logs/developmentProbe.log`. All new output, including the isolated verification checkout and failed evidence, measured 11.116 GiB with 677.48 GiB free and no redirected entries.

### 16 December · 21:04 · Five corrected stages and a real upgrade plan

The managed Player and MCP stage passed in 364.0 s. Both command-line and agent replays matched, including 65,536 ticks. Meridian completed four solutions. Relay solved 6/6 in 699 ticks with world `e1c28f9184922bb9` at one, two, four and eight workers. Physics agreement took 6.3 s across eight workloads and six closest-hit comparisons. Switchyard took 46.2 s, solved 12/12 deliveries at tick 2,160 with 129 matrices and matched world `94125ecafc8b73e9`. All five stage digests were independently rechecked after the Studio host began building. See `out/Logs/firstFiveRechecked.log`.

The trusted reader inspected Phase 1B Starline as legacy project format 1 with scene, content and motion format 2. A read-only comparison against the trial kit returned `rebuild-required` because the API hash changed. A metadata-only plan preserved the GUID and excluded `Builds`, `Library`, `bin` and `obj`. The proposed destination remained absent. See `out/Logs/InspectStarline1B.json`, `oldStarlineCheck.json` and `oldStarlinePlan.json`. The [private upgrade trial](../Tests/StarlineUpgrade.py) will verify the reviewed copy with the final kit.

### 16 December · 21:09 · Historical fixtures and documentation paths

[PriorGames](../Tests/PriorGames.ps1) checked 34 original project files, their checksum list, six harness sources and 72 isolated export files. All 113 entries matched. The independent small fixture accepted a fresh preparation and exact reuse, then refused a location inside history, an occupied destination and a modified project input. See `out/Logs/priorInputs.log` and `out/Logs/legacyProbe.log`. The [save trial](../Tests/StarlineContinuity.py) uses a private, explicitly selected checkpoint tree. The final game trials still require the new kit and player.

A case-sensitive path audit found 2,112 references to source paths with no missing or incorrectly capitalized destinations. There were no case collisions across 1,434 current source entries. A separate heading check matched 111 references in the main handoff and migration guides. These checks exclude historical paths and packaged guide templates that resolve only after installation. Studio has passed script repair, concurrent edit protection, compiler cancellation, 131 prefab library calls and the Windows file-lock publication test.

### 16 December · 21:12 · Source relocation and in-editor behavior

The [directory map](Phase1C.md#finding-code-after-the-move) traces the old paths to the current owners. Between the 1,368-file baseline and the 1,430-file engine revision `bf0a5ad`, Git identified 464 moves at its normal similarity threshold, including 418 byte-identical moves. Nine further files were small rewritten project definitions, shared props or the CLI entry point. The lower-threshold report accounts for those transformations as well. See `out/Logs/SourceMigration.json` and `out/Logs/SourceMigrationLowThreshold.json`. All 441 paths from `Managed/` are accounted for. A separate byte check matched 14 sample scripts and 42 other game inputs. Later commits `e29ce93` and `eb07b69` contain tests and documentation only.

The clean Studio run passed recovery at 386 characters. Balance solved 3/3 in 1,397 ticks and Highline 3/3 in 840 ticks. The human and agent clocks agreed across 32 contested plays. Shift matched four Studio worlds and three replays. Six damaged builds were rejected. The streamed export rejected five malformed and two undersized budgets. A read-only check also matched all historical Starline receipt, image and stereo hashes across five save generations. See `out/Logs/crossHistory.log`. The actual cross-version player trial is still pending.

### 16 December · 21:16 · Original document failure cleared in the integrated run

`Studio File tests passed` in the corrected `Logs/Studio.log`. The 272-character recovery name was retained, including the original interrupted snapshot. The workflow exercised a new scene, save and conflict handling, bad opens, stale discard, background autosave, restore, reopen, play and clean shutdown. The regression also passed at 386 characters. The first failure remains in the earlier checkout's separate run directory. Additional passes included the character MCP trial (53 calls), game UI (18 calls with 12 rejections), display changes, large-scene filtering and viewport editing.

The documentation-only `Plan -Affected -Offline` probe selected zero targets in 3.193 s with both the build receipt and binaries untouched. See `out/Logs/docPlanFinal.log`. All 2,135 source references in the broader case-sensitive check resolve, alongside 111 checked heading links. The earlier trial Studio package resolved its 18 local guide links.

### 16 December · 21:18 · Studio and binary checks complete

The complete Studio stage passed in 815.9 s. It included 21 filters across 65,536 hierarchy rows, two 65,536-object document trials, shutdown checks, agent sessions in four games and the repaired document case. The identity stage recorded 100 binaries in 0.8 s. The six Release copies of `Cosmic.dll` all matched SHA-256 `C58885826BDF37DDD0E5522AE7A55DBFDEF61C445E3D7C6C3BB037DF22D05564`. All seven earlier checkpoints verified again while the SDK consumer built. See `out/Logs/firstSevenRechecked.log`.

The [size comparison](../out/Logs/ReleaseSizes.json) used binaries rehashed against both runs' inventories. The scripting and Player assemblies are still 540,160 and 95,232 bytes. The native Player, Studio and headless hosts grew by 5,120, 5,632 and 4,608 bytes respectively. Lightwell shrank by 512 bytes and the Sandbox executable stayed the same size. This is a file size comparison. Memory and runtime timings are separate measurements. New output occupied 13.825 GiB with 674.76 GiB free.

### 16 December · 21:22 · External SDK and unmodified 1B client

Native SDK and Lightwell passed in 216.1 s, including 20 SDK checks and both standalone 7,200-step game tests. The SDK preserved all 596 original include files byte for byte and all 15 existing CMake targets. It adds `Cosmic::Gallery` and `Cosmic::Diagnostics`. The earlier bundled example had two local benchmark files. New examples use the shared diagnostics library. Extracted SDK contents increased from 121,671,300 to 123,816,176 bytes across 650 and 653 files.

For a separate backwards-compatibility check, 15 unmodified Phase 1B Lightwell and Common files were copied from the frozen SDK after verifying their recorded hashes. The client compiled and linked using only the new extracted `Cosmic_DIR` and passed its 7,200 physics steps and ordered-target self-test in a total of 18.55 s. No engine rebuild was needed. See `out/Logs/SDKInventory.json`, `sdkAudit.log` and `sdk1BClient.log`.

### 16 December · 21:29 · Installed level-authoring check stopped

The second Windows run, `966ac00b3ad24e8e98b514e350630250`, passed through the managed starter. The extracted Studio kit then stopped during level authoring. Its test called the development host’s argument parser on a pinned project before launching the selected Studio. The host correctly declined. The log is in `StudioKit.log` under this run’s `Logs`. Keep the failed run intact and test the refusal separately from installed authoring. The engine selection rules stay in force.

### 16 December · 21:31 · Installed and development level sessions passed

Rebuilt just the Studio check project with no warnings. In a separate extraction of the same ZIP, the development host rejected the pinned project as expected. The installed reader, editor and reopened reader reported its exact content ID, version and grants. Both installed and development sessions passed 66 MCP calls apiece with 23 expected rejections each. See `out/Logs/levelsFixed.log`. All nine completed stage digests matched in `out/Logs/secondNineRechecked.log`. Changing test code invalidates a run’s source fingerprint. Use a fresh verification record and reuse the existing build tree. Failed outputs stay available for diagnosis.

### 16 December · 21:34 · Incremental build and storage forecast

The fresh Windows [verification run](../out/Clean/out/Tests/Windows-be0eb807c5094b1586b9c9343376d543/Verification.md) uses `da646bd` and the existing offline inputs. Native build took 19.1 s without shader or Sponza regeneration. All 16 physics cases passed in a 10.0 s stage. The first managed checks advertised 41 MCP tools, reproduced 65,536 ticks and exercised competing edits on 1,024 scripts. The full managed stage is still running.

At 15.41 GiB used, the previous 6.43 GiB Windows run, 5.55 GiB Starline run and smaller legacy, installation and relocation checks suggest roughly 30 GiB total output. Recheck before recording and after packaging. Use fresh private extractions of the checksummed Studio and SDK archives for project trials to keep the integrated evidence unchanged.

### 16 December · 21:36 · Compared compiled Starline methods

[GameMethods.ps1](../Tests/GameMethods.ps1) read the game assemblies as metadata. Both earlier development exports, `2770f89` and `b3c1b6f`, matched the 52 Starline method bodies, signatures, reference rows and literal data of the Phase 1B game stamped `cc4ddaa`. It rejected a different game and a private fixture with one changed letter and identical file length. See `out/Logs/gameMethods2.log` and `gameMethodsNegative.log`. Run this supplementary comparison on the final exports alongside actual playback and save checks.

### 16 December · 21:38 · Player, physics and Switchyard agreed

Managed Player and MCP passed in 274.0 s, including all 41 headless cases. The 8,192-script, 65,537-transform, four-worker workload measured 0.9218 ms median and 1.6158 ms p99 over 240 ticks with zero callback or thread bytes. Keep this single run separate from the alternating measurements. Eight physics workloads and six query traces agreed in 6.1 s. The Player, extracted library, CLI and agent agreed on every Switchyard shipment in 35.4 s. The fifth stage is complete.

The Starline evidence reader now checks 18 standalone images and 17 stereo files and validates every row of the two five-launch script profiles. It reproduced the Phase 1B medians of 17.6 and 17.0 μs and rejected eight altered or incomplete profile inputs in memory. See `out/Logs/profileValidation.log` and `profileNegative.log`. New Starline results are pending.

### 16 December · 21:41 · A real checkpoint recovery at Studio

At 21:39 the project dialog reported access denied for a temporary `.cosmic-create-*` directory while creating Desk Fan. Only the earlier successful Meridian project remained. The same executable passed two independent dialog runs with all five templates, cancellation, retry, 18 imported objects, 60 ticks and undo. The second used the ordinary workspace permissions. See `out/Logs/isolatedStudioDialog.log` and `isolatedStudioDialogNormal.log`. The cause of the one denial is unconfirmed.

The verifier revalidated the source identity and all five passed stages, preserved the [failed attempt](../out/Clean/out/Tests/Windows-be0eb807c5094b1586b9c9343376d543/Attempt-Studio-0b644f7c500c447c9dd21c0cadccbdb3/Logs/Studio.log) and resumed from Studio. No earlier stage was rerun. No access policy or engine code changed.

### 16 December · 21:43 · Project creation passed after resumption

The integrated project dialog passed every template and its import failure, cancellation, busy state, review and retry cases. In a separate CLI test the same development build created 24 Desk Fan fixtures with distinct GUIDs, matching API files, no unexpected pin and no orphaned staging directories. A request to use an occupied folder failed with the existing manifest unchanged. See `out/Logs/projectPublishStress.log`. These checks did not reproduce the earlier access denial.

### 16 December · 21:47 · Studio permissions, recovery and exports

The resumed Studio stage passed project authoring (175 MCP calls), local checkpoints (88), model edits (193), prefabs (128) and game export (15). The model replay matched the Studio world at tick 92. The 23-file export checks exercised a Windows reader blocking publication, bounded retries, five cancellation phases, seven corruptions, relocation and replay. Balance restored at all three stations with zero callback bytes. The forced reader case concerns game exports. It does not establish the cause of the earlier project creation failure.

### 16 December · 21:50 · Levels, streaming and character projects

The development level check passed 66 calls and 23 expected rejections in the integrated run. Shift matched four Studio worlds and all three replays. Six damaged exports were refused. Read and write sessions restored the same pictures and preserved progress. The streamed model game matched Studio at tick 240 across two crossings, then matched uninterrupted play after a direct resume and return. The character dialog and inspector passed. The agent exercised 53 calls, including seven invalid pages and six views.

### 16 December · 21:54 · Studio and binary checks passed

Studio completed in 748.9 s after the verified resume. The sound export matched 64,000 stereo frames and the UI hash `b5f760674e883746` matched pointer input, recorded input, headless simulation and MCP. Seven startup paths, the draft editor, long-path recovery and scene switches passed. Relay, Orbit, Meridian and Switchyard recovered dirty edit history and matched level tick 180.

Binary identity passed in 0.8 s. The independent recheck read all 100 files again. Comparing the second run’s inventory with this one, 99 matched exactly and only `Cosmic.StudioChecks.dll` changed. See `out/Logs/verifiedCleanBinaries2.log`. All new output, including isolated trials, measured 18.354 GiB. Drive D had 670.22 GiB free.

### 16 December · 21:58 · Clean SDK package matched the prior client proof

All 653 SDK files, totaling 123,816,176 bytes, matched the exact kit used for the earlier unmodified Phase 1B consumer test. [The independent comparison](../out/Logs/SDKRecheck.json) rehashed the extracted files in both directories. The current native stage passed in 219.1 s with 20 SDK cases and two 7,200-step Lightwell checks. Eight of 15 stages are complete. The extracted starter advertised 41 MCP tools and passed its conflict, batching and isolated-play checks.

### 16 December · 22:03 · Extracted starter and external game passed

The managed starter completed in 308.6 s. Independent reads matched all 106 files (87,617,706 uncompressed bytes) to the previous archive. See `out/Logs/ComparedStarter.json`. Marble Rack passed 137 calls, and Meridian completed four solves. The two launcher replays reached `4ae89bdeb169e005` at tick 60. The rebuilt game matched the bundled image. The checkpoint test retained confirmed progress across a later failed tick and matched the uninterrupted world `a999196c0980c215` after 16 ticks. The extracted Studio kit is the next stage.

### 16 December · 22:04 · Installed level authoring and same-version selection

The clean Studio archive passed all 66 level calls, including the 23 expected rejections. Shift completed 129 MCP calls and the two checkpoint sessions matched restored views. Comparing all 131 Studio archive members with the earlier build found 129 matches. The only payload change was the clean revision in `bin/Cosmic.Engine.json`. The containing descriptor and its content ID changed accordingly.

Two real installations both report `0.1.0-dev.1`. The compatibility reader allowed all five operations on a pinned private two-level project only with its original fingerprint. The new selection returned `migration-required` for all five, with separate-copy migration available. The read-only plan inventoried 19 entries and left 35 project files unchanged. See `out/Logs/ComparedStudio.json`, `PairedKits.json` and `planTwoPins.log`. Execution on a separate extraction remains pending.

### 16 December · 22:08 · Installed character, UI, sound and editing checks

The installed kit matched the streamed course, independent character controls and mid-fade resume. Character export passed its limit and corruption cases. Its UI and sound results matched the development build, including `b5f760674e883746` for UI and 64,000 stereo frames. The installed model agent passed 208 calls and the project agent passed 179. The editor refused a lossy redo and matched the original image. Balance restored at all three stations with zero measured callback bytes.

### 16 December · 22:12 · Installed Studio and recording passed

The packaged Studio stage passed in 529.5 s. All 131 archive files verified. [Development and installed Studio](../out/Clean/out/Tests/Windows-be0eb807c5094b1586b9c9343376d543/StudioComparison/Summary.json) matched 134 captures, 41 data files and 300 live steps. Exported Balance matched 1,524 ticks, Highline 932 and Moonwake 1,848. Balance and Moonwake restored all three saves each. Still capture verified 16 images and 28 rejections with no simulation ticks.

Offline recording passed in 15.8 s at 24, 30, 40, 60 and 120 fps. Both exported games matched on audio, UI, final frames and partial-frame handling. This is the short recording suite. The complete Starline take remains a separate test.

### 16 December · 22:16 · Switchyard and the reference comparison passed

Extracted Switchyard passed in 48.2 s, with 77 files and identical delivery ledgers across independent sessions. The reference comparison took 113.3 s. The three capture hashes, 175 Studio files and 300 live steps all matched Phase 1B. See [measurements and limitations](Phase1CVerification.md#lightwell-and-sponza). There were no steady frame misses at 60 Hz. Both scenes still exceed the frame budget at startup. All six Sponza camera cuts exceeded it, peaking at 21.14 ms. Median frame time changed by +0.116 ms for Lightwell and −0.053 ms for Sponza against the paired 284 run. GPU allocations and renderer memory stayed the same.

### 16 December · 22:18 · Investigating renderer setup time

The current native run passed the visibility and pressure checks. For the software and automatic visibility cases, setup took 52.840 s and 29.388 s compared with 3.510 s and 2.001 s in Phase 1B. The following 51 frames took 78.4 ms and 68.3 ms total. GPU memory was unchanged. All 115 active shader headers, the generated header and display lookup table [match the historical build](../out/Logs/ShaderComparison.json). Two older unreferenced Sponza headers remain in the protected tree. Repeat the two visibility cases on copies of the verified binaries after the suite to distinguish first-use and repeat timings.

### 16 December · 22:24 · Native suite and storage check

The first 98 native cases passed, including the pressure, streaming, spotlight, soak, performance budget, ray query and display tests. The remaining reference cases accounted for nearly 32 minutes in Phase 1B. Seven completed tests took more than 10 s longer than their historical measurements. The earlier visibility breakdown identifies setup as the largest cost for those two checks. A paired repeat is pending. Total new output was 22.411 GiB with 666.15 GiB free and no redirected entries.

### 16 December · 22:30 · Historical render inventory established

[The capture comparison](../Tests/RendererEvidence.py) identified 908 OpenEXR and 109 PNG files from the original CTest time window, totaling 1,031,253,814 bytes. It ignores unrelated older renders in the same folder and compares both occurrences of each restart image. An in-memory test detected a missing repeat and a changed hash. The current run has passed 104 cases, including path tracing, surface lighting, fog, lens, metering and wet surfaces. Wait for the final CTest XML before comparing the new inventory.

### 16 December · 22:35 · Numerical reference checks

At 113 of 148 native cases the completed set includes the software and fabric comparisons, atmosphere, weather, materials, solar illumination, raster lights and emitters. For the visual audit, 43 of the 45 reference cases print numerical diagnostics. Daylight and software relighting have no recorded text. The reader normalizes only location and random folder names when comparing these reports. A single altered fog measurement in memory was correctly detected. The source inputs stayed read-only.

### 16 December · 22:40 · Image reconstruction, memory and device restart

The first 120 native cases passed. Glass, defocus, shutter, temporal upscaling and sampling met their image criteria. Renderer memory checks measured 62.499 MiB reused in the native rendering case and 84.188 MiB in the optics case. Fresh and restored device captures matched in Sponza. Remaining cases include streaming, motion, animated scenes, camera effects and visibility.

### 16 December · 22:49 · Native suite and checkpoint recovery

The clean Windows run has passed 13 of 15 stages and 131 of 148 native cases so far. The first 131 cases took 2,031.5 s versus 1,530.4 s for the same Phase 1B cases. No failing cases have been reported. Final duration, repeat timings and capture comparisons are pending.

A native application wrote a Vulkan cache after the build checkpoint. A disposable test reproduced a false change to the recorded product digest. The main checkout now ignores only known, regular GPU cache entries at the expected location. Tests for new cache files, a changed executable and an unexpected file pass. The active clean checkout and its receipts remain untouched. I will rehash the actual receipts with the updated reader.

### 16 December · 22:52 · All 13 completed stage receipts matched

The corrected [checkpoint reader](../Tools/Build/Checkpoints.ps1) rehashed [all completed products and logs](../out/Logs/activeReceipts13.log) against the untouched run in 46.2 s. The [build policy test](../out/Logs/buildPolicyCache-0.json) passed without compiling, linking or cooking. It covers the legitimate GPU cache, its temporary write, an unexpected DLL, a cache in the wrong folder and changes to separately built hosts. The package source remains `da646bd`.

At 134 of 148 native cases the wet-surface numeric test passed. A separate byte check found differences in the dry and traced images. On the traced image the mean absolute difference was 6.16 × 10⁻⁷ and the largest channel difference was 0.00631. The filtered image matched. The reference reader detected an altered hash and a missing repeated image, and reported zero changes when reading each file against itself. The full file audit and an isolated repeat with both binaries are pending.

### 16 December · 22:55 · Uncut renderer output and disk use

The first 137 native cases passed. CTest clipped two historical reports at 1,024 bytes. The [capture comparison](../Tests/RendererEvidence.py) can now verify and read the complete CTest log when the case set, timestamps and other outputs agree. A deliberate in-memory diagnostic change was rejected. The previously clipped software comparison agrees in full. Two moving-light captures differ slightly. The repeated cases will use the same commands as the suite and private copies of the original and new executables.

`git diff baseline-phase-1b da646bd -- Engine/Renderer Engine/Assets` is empty. The only change in `Samples/Renderer` is the benchmark header and its namespace. The disk check reported 23.219 GiB under `out`. The private rendering trials will share a single copy of the seven cooked input files.

### 16 December · 22:59 · Numerical differences narrowed before the last cases

The first 143 native cases passed. Uncut CTest output now agrees for both previously clipped reports, including sky motion. Of the 41 reference cases finished through sky motion, two reported different execution times and two reported slightly different measurements for wet surfaces and a tracked object. Both met their existing thresholds. The planned [private replay commands](../out/Logs/RendererTrials/) use the same test scripts as Phase 1B and verify input hashes. No threshold was changed.

The [package record](Phase1CVerification.md#package-identity) identifies the exact clean revision and Studio, scripting and compiler fingerprints. Local links to the original and new evidence resolved in the source guides and ledger.

### 16 December · 23:02 · Windows verification passed, separate exact image check found differences

All 15 stages in the [clean Windows run](../out/Clean/out/Tests/Windows-be0eb807c5094b1586b9c9343376d543/Verification.md) passed. The driver rechecked its inputs before publishing completion. [Independent evidence](../out/Logs/windowsAuditFinal.json) matched all 148 native cases and labels, 95 GPU cases, 41 headless, 16 physics and 4 Switchyard checks, all 134 Studio images, 41 data files and 300 live steps. All [15 receipts](../out/Logs/allCompletedReceipts.log) matched when rehashed with `4ab07ae`. The [older reader](../out/Logs/cacheOldReader.log) failed to match the build receipt after the GPU cache appeared. No receipt or prior result was edited.

The native cases took [2,736.67 s against 2,169.75 s](../out/Logs/NativeCaseTimes.json) in Phase 1B. Nineteen were more than ten seconds slower and two more than ten seconds faster. The [separate strict image comparison](../out/Logs/RendererEvidence.json) exited with a difference. All 109 PNGs and 897 of 908 linear images were byte-identical. Nine of the eleven changed files had a maximum channel difference below 0.00005. The two larger differences came from the tracked lamp and wet path reference. The render tests passed their original numerical criteria. Isolated repeats follow.

### 16 December · 23:06 · Alternating visibility tests and fresh kit verification

Setup followed launch order. Starting with 1C, software and automatic setup took 52.33 and 28.89 s. Starting with 1B in fresh folders, they took 51.24 and 27.56 s. All subsequent launches took 1.92 to 3.63 s. All 16 launches verified 51 frames with the same expected receivers and GPU memory. The [timings](Phase1CVerification.md#setup-time-on-repeated-launches) isolate first use on this machine. They do not determine the driver or application cause.

[Freshly extracted](../out/Logs/installFinal.log) private SDK and Studio installations matched all 653 and 131 files. Studio verified five templates and 67 hashes. The [public API](../out/Logs/finalAPI.log) matched 159 exported types and 3,737 declared members despite a different DLL fingerprint. The three matched Player layouts passed and all six mismatched combinations were refused. The seven original and current cooked Sponza inputs now have [matching hashes](../out/Benchmarks/Wet/Inputs.txt) for the repeated image trials.

### 16 December · 23:10 · Two installations, preserved user data and wet-surface repeat

The reviewed [two-level upgrade](../out/Logs/TwoPinsUpgrade.json) published a private Desk Fan copy after validating its export. Both real installations identified themselves as `0.1.0-dev.1`. Each intended pairing selected the correct pin. Both cross-pairings required migration. The copy retained all 13 input files apart from the sidecar, the project GUID and the creator identity. All 35 files in the original fixture retained their hashes and timestamps.

A [wider scan](../out/Logs/ProtectedRoots.json) of 697,352 files in `build` found five files with timestamps during this migration, all under `build/Phase1B/RC/UserData`. A Studio cache predated the 20:53 supplementary inventory. A lock, two save generations and a playback cache appeared around 22:23. The [comparison](../out/Logs/Phase1BChangesReview.json) shows every one of the original 16,649 Phase 1B file sizes and modification times matched. The launcher scripts point to these user-data locations. No matching launch was found in the migration logs, and the writing process remains unknown. Preserve all additions. All [11 candidate checksums, 1,042 archived files and 208 installed payload files](../out/Logs/OriginalPackageAudit.json) matched the original manifest. The 21 existing generated project library files are outside the archive.

[Four private wet-surface runs](../out/Logs/wetRepeat.json) passed. The same 1C executable produced both original traced image hashes in successive trials with the prescribed scene and seed. Both dry files matched the original 1B capture on repeat. Slight variation also occurred in the filtered output within each build. This demonstrates that the exact difference in the original traced capture can occur within one build.

### 16 December · 23:14 · Tracked objects and repeated image measurements

All four [tracking repeats](../out/Logs/trackRepeat.json) passed. Two fresh Phase 1B runs matched the original 1C results on all nine captured files, including both differences detected in the strict audit. A later 1C repeat also showed variation in the hall reference while meeting the same quality checks. Seven smaller differences are being replayed separately using the exact scene parameters in [these commands](../out/Logs/RendererTrials/recheckMinor.ps1). The trials alone do not identify a cause of the variation.

The [storage check](../out/Logs/afterRenderStorage.log) found 25.266 GiB of new data and 663.29 GiB free. Both builds shared one private set of cooked test assets. The [affected-test planner](../out/Logs/DocPlanFinal.json) selected no tests for the documentation changes.

### 16 December · 23:18 · Image repeats complete and installed Hub contract passed

[All 11 original pairs](../out/Logs/LinearRepeatSummary.json) occurred within at least one of the two builds. Phase 1C reproduced five original Phase 1B hashes, Phase 1B reproduced eight original 1C hashes and two images matched in both directions. Each original peak channel error was equaled or exceeded in a same-build comparison. The [28 additional targeted captures](../out/Logs/linearProofSummary.log) reported no validation errors. The original strict audit still records the eleven byte differences. The trials establish output variation, without assigning a cause.

The [installed protocol tests](../out/Logs/compat03.log) passed in 74.2 s. The reader recognized 171, 224, 284 and Phase 1B. Studio 224 created a legacy Desk Fan fixture, the new engine upgraded it as a copy and the game played. Deliberate validation failure retained the original and diagnostic evidence. The checks exercised five new pinned templates, relative glTF and GLB inputs, stale plans, explicit patch approval, changed payloads, trust refusal and launch correlation. The ready and repair paths each went through opening. Declining trust led to a failed status. These checks cover the engine side of the contract. The Hub application was left alone.

### 16 December · 23:20 · Starline upgrade and Moonwake playback

The [first upgrade](../out/Logs/upgradeFinal.log) stopped at an assertion for the fixed-callback byte count. The test had omitted `--diagnostics`. The [corrected trial](../out/Logs/upgradeChecked.log) used a fresh copy. The engine did not change. All 61 original files were preserved and the new copy received the selected API and pin. The game reproduced all 6,420 ticks, 315 matrices, the HUD and 2,568,000 stereo frames. The game showed zero allocated callback bytes, dropped ticks, retries and validation errors. The two trials agreed on the final game picture and audio. All [52 compiled methods](../out/Logs/upgradeMethods.log) matched Phase 1B. The [111 differing editor pixels](../out/Logs/UpgradeStudioPixels.json) were in the status bar where Studio reports load time.

The private [older game trials](../out/Logs/priorGamesFinal.log) matched both original and newly exported Moonwake at 1,848 ticks, 60 matrices and world `4c5c911ff4fa9bce`. Both final pictures had the same SHA-256. Sunspire replay and saves are running.

### 16 December · 23:22 · Sunspire saves completed and the new Starline project reached Studio

Moonwake and Sunspire passed all checks in 104.5 s. Sunspire repeated 1,592 ticks and 63 matrices with world `86eb81680d9bf89f`. Studio completed 251 requests and matched all 14 pictures. Four launches agreed with uninterrupted play, matching three records and all five save pictures. Copies of the historical save records passed too.

The [new Starline run](../out/Clean/out/Tests/Starline-Final/Stages.csv) started from the clean package revision after rechecking 67 Studio files and five templates. The 62-file editable archive adds a pin to the previous 61 entries. Only the API, packaging check and preparation script differ. The pin identifies the selected kit and requires audio, characters and game UI. Eleven stages passed. [Course and contact checks](../out/Clean/out/Tests/Starline-Final/Logs/Checks.log) matched the Phase 1B totals of 668 save trials, 8,449 comparisons, 2,661,435 pose pairs and 6,960 contacts. The perfect route earned 11,200 points with all 36 stars and no hits. The editor workflow is in progress.

### 16 December · 23:26 · Strict Starline play, editing and short recording checks passed

The first 21 of 23 Starline stages passed. Editing covered transform, undo, redo, stale requests, save, reopen, play, stop and changed exports. The two exports and extracted player matched all 24 files and 86,580,006 bytes. The [course evidence](../out/Clean/out/Tests/Starline-Final/Course.json) includes 58,895 updates, 892 Studio calls, 764 tool calls, 44 views and 40 UI and audio checks. Direct and resumed captures each matched their respective references. The 24-frame 720p test recorded 38,400 stereo frames. The full 1080p recording is in progress with a 6 GiB image limit.

All 7,980 steady intervals in the five offscreen runs were within 16.67 ms. First submission took 4,657.6 ms on the initial ray query run and 3,512.3 ms on the first raster run, with zero applicable cache hits on each. Compared with 1B these runs used 301 and 209 MiB more peak working set. The other three launches had full application hits and reached first submission in 318 to 324 ms. A controlled repeat with both launch orders will check whether the pattern also occurs on the earlier release.

### 16 December · 23:32 · All 23 Starline stages and the independent replay audit passed

The [final run](../out/Clean/out/Tests/Starline-Final/Stages.csv) took 513.03 s of measured stages. The [full take](../out/Clean/out/Tests/Starline-Final/Film.json) contains 3,210 distinct images at 1920 × 1080 and 60 fps, 4,876,332,942 image bytes and 2,568,000 stereo frames. The recorder process took 278.65 s. The [independent evidence comparison](../out/Logs/StarlineEvidence.json) verified the Phase 1B recording manifests, the new images, audio and input hashes, 18 standalone pictures, 17 standalone stereo tracks and all 6,420 ticks in each of two five-launch script profiles. Both profiles had zero callback and managed heap bytes.

[Sixteen controlled game launches](../out/Benchmarks/StarlineLaunch/Summary.json) produced one final image hash per mode. No steady interval exceeded 16.67 ms. First submission took 4,256 ms for ray queries and 3,820 ms for rasterization on the first private 1C copy. The same bytes in a fresh copy reached 371 and 318 ms with no application cache hits. The reversed order did not reproduce the spike. The effect remains open. See [the timing table](Phase1CVerification.md#offscreen-timing-and-memory).

### 16 December · 23:36 · Private saves, relocation and the seven archives passed

The [save test](../out/Logs/crossFinal.log) alternated the original Starline player and the 1C export in one isolated profile through ticks 1,200, 2,620, 4,204, 6,120 and 6,420. Both players agreed on the world, 315 matrices, picture, audio, UI and save receipt. A copy of the archived tick 6,120 save also reproduced the ending. In [eight alternating trials](../out/Benchmarks/StarlineRoutesVerified/Summary.json), all non-timing trace data matched across 75,768 updates with zero callback bytes. The median of route medians moved from 35.2 to 35.5 µs for the perfect route and from 36.55 to 36.4 µs for practice. The first comparison script stopped before play because it compared different native hosts. The [corrected check](../out/Logs/routeTrialsVerified.log) used corresponding hosts.

[Packaging](../out/Logs/packageFinal.log) assembled the [local candidate](../out/Staging/Phase1C-RC/README.md) from clean revision `da646bd`. The [integrity audit](../out/Logs/CurrentPackageAudit.json) verified 11 checksums, 1,066 archived files and 217 installed files. In the [relocation trial](../out/Logs/relocateFinal.log), a path with spaces, an ampersand and Unicode worked for Studio, MCP configuration, 6,420 contact samples, export and replay. The ordinary export used the enclosing Git revision in its metadata. A separate export using the original revision matched all 24 archived files exactly. [Method bodies and signatures](../out/Logs/methodsFinal.log) matched the original games for all 52 Starline, 29 Sunspire and 52 Moonwake methods.

### 16 December · 23:37 · Preservation and storage checks completed

The [final inventory](../out/Logs/preserveFinal.log) verified 165,193 protected records, 2,242 hashes and 137 snapshots. The [wider scan](../out/Logs/widePreservationFinal.log) matched the earlier post-Windows inventory, including 697,352 files in `build/`. The [supplementary Phase 1B comparison](../out/Logs/Phase1BFinalReview.json) matched all 16,649 previously listed files by size and last-write time. The same four additions remain in `RC/UserData`. The earlier Studio cache was already present when this supplementary inventory was taken. The writing process remains unknown. All five files have been retained.

[Storage](../out/Logs/StorageFinal.json) measured 33.580 GiB under `out/`, with 654.97 GiB free. No redirected entries were found. The [cleanup preview](../out/Logs/PreviewFinal.json) selected zero files and removed nothing. The handoff, roadmap and project guides now link to the verified local candidate.

The closing source check matched all 14 moved game scripts and 42 other game inputs to their Phase 1B Git blobs. The documentation checks resolved 2,169 references to tracked paths, plus 132 heading references and 745 local evidence and workspace links in the reviewed guides. No case collisions or missing references were found in those checks. Phase 1C ends with local verification on this Windows machine.

## Boundaries and recovery

No edits to the separate Hub application, historical builds, original artwork, existing projects or playable exports are part of this migration. The [milestone tags](BuildingFromGit.md#milestone-tags) preserve the source before and after the migration. A reviewed upgrade creates another project. Reopening the older project and its original installation remains the recovery path.
