# Phase 2A · Performance and diagnostics

Start with the [measurement results and verification journal](Phase2AReport.md). The [roadmap](Roadmap.md#phase-2-engine-foundations) keeps the wider engine-foundation work separate. The [build guide](Phase1CBuild.md) explains the independent targets and local storage limits. The Windows kits staged for Phase 1C still contain the original binaries. Use a Phase 2A build to try the new tools.

## Choose a question

| Question | First check | Follow-up |
| --- | --- | --- |
| Did a revision make the game slower? | [Paired cases and policies](#compare-revisions) | Keep the original result, then repeat a suspicious series with fresh inputs of identical content. |
| What delayed a frame? | [Engine trace](#studio-and-mcp) and frame CSV | Match the frame, tick, world and GPU submission. Compare individual passes and separate retries. |
| Where did a fixed tick spend time? | Tick profiler, `play_timing_summary` and `play_timings` | Enable `play_set_profiling` for phases or scripts. Compare with engine queue, worker and wait events. |
| Did a level change allocate too much? | Asset diagnostics, `graphicsInstall` and `allocatorActive/geometryOverlap` | Inspect new GPU resources, upload payloads, world changes and CPU preparation. |
| What was the last completed work before exit? | [Supervised run](#local-failure-reports) | Check device status, the last rendered frame, the terminal session and the journal's loss indicators. |

A 120 FPS rendering target gives 8.333… ms per frame. A 60 FPS quality target gives 16.666… ms. The fixed simulation runs at 120 Hz independently. One offscreen Player frame normally spans four fixed ticks. A fast submission, a completed GPU frame and visible presentation are different measurements. This release adds no display or simulation rate cap. Keep the existing quality defaults when comparing revisions.

## Quick CPU check

Use PowerShell 7 from the repository root with the toolchain on `PATH`. Add `-Offline` if the required dependencies are already cached. The focused performance suite builds only the CPU probe, checks the comparator and converter, and exercises failure recovery in isolated children on Windows. The commands below use a fresh destination every time.

```powershell
.\Cosmic.ps1 Test -Suite Performance -Configuration Release
if ($LASTEXITCODE) { throw 'Performance checks failed' }
$dir = New-Item -ItemType Directory -Path "out/Benchmarks/Local-$([guid]::NewGuid().ToString('N'))"
$probe = 'out/Build/win-x64/Core/Release/CosmicTelemetryTests.exe'
& $probe --json > "$dir/Core.json"
python -B Tools/Performance/Trace.py "$dir/Core.json" --summary "$dir/Summary.json" --events "$dir/Events.json" --require-complete
& $probe --measure > "$dir/Jobs.csv"
python -B Tools/Performance/Jobs.py "$dir/Jobs.csv" "$dir/Jobs.json"
```

The synthetic comparison rotates one and four workers through no session, counters and full tracing. It updates packed integer transforms and churns generations in a fixed-size array. Every mode must end with the same hash. The baseline uses the same instrumented executable without a bound session. [The recorded run](Benchmarks/Phase2A.3.json) includes raw per-round medians and missed simulation deadlines. Managed callback costs and object behavior have their own game and script tests. The ECS decision remains open.

## Studio and MCP

Open **Profiler** in Studio. In **Tick profiler**, open **Engine trace…**. Select **Start recording**, operate Play, then stop recording. Refresh reads the latest events. **First**, **Previous** and **Next** browse the retained window. Select a row to inspect its identifiers, timing, label and value. Save a stopped capture to a new local JSON file before clearing or replacing the document. Clear affects all readers of the recorder. Stopping preserves the ring. Clearing while stopped also releases its storage. The existing [script diagnostics](ScriptDiagnostics.md), CSV export and per-tick profiling remain separate.

The Studio inspector and the two MCP tools use the same [paged API](../Tools/Authoring/TraceTools.cs). Hosts must enable diagnostics. For the headless stdio host, start the trusted script session with `--scripts`, `--stdio` and `--diagnostics`. Host permissions for Play and changes still apply. The tools neither open files nor start external processes.

| Action | MCP call and arguments | Expected behavior |
| --- | --- | --- |
| Obtain status | `play_trace` with `{"limit":0}` | Read top-level `version`, `next`, `tail`, `more` and `capture`. Play does not advance. |
| Start | `play_set_trace` with `{"version":"<returned version>","enabled":true}` | Supply the exact top-level token. Use the newly returned version for the next change. |
| Inspect | `play_trace` with `{"limit":64}` | Read oldest retained events. Default 32, maximum 64. Use `cursor` equal to the returned `next` to continue. |
| Follow | `play_trace` with `{"cursor":"<previous tail>","limit":64}` | Return events published after the previous snapshot. Check `capture.missed` before interpreting gaps. |
| Stop | `play_set_trace` with `{"version":"<current version>","enabled":false}` | Preserve history. After stopping, page to the tail to get a stable window. |
| Clear | `play_set_trace` with `{"version":"<current version>","enabled":false,"clear":true}` | Discard retained events for everyone. Counters and game state survive. |

Treat the outer tokens as opaque. An inner numeric sequence or version cannot authorize a change. Refresh on a stale-version error and decide whether the action still applies. Discard cursors when the recorder or document changes. The first successful change invalidates concurrent requests using the old version. Each page is copied while protected. A live series of pages may span multiple writes.

## Capture a renderer

The Player, Lightwell and Sponza accept `--trace NEW.json`. The parent must exist. Use new paths for traces, images and CSVs. A Player example using a freshly built Orbit demo follows. The diagnostics switch adds the normal log. The trace switch requests the detailed history. Reserve `--validation` and `--verify` for correctness runs, and document them whenever they are used.

```powershell
.\Cosmic.ps1 Test -Suite Player -Configuration Release
if ($LASTEXITCODE) { throw 'Player checks failed' }
$dir = New-Item -ItemType Directory -Path "out/Benchmarks/Orbit-$([guid]::NewGuid().ToString('N'))"
$player = 'out/Managed/bin/Cosmic.Player/release/Cosmic.Player.exe'
& $player --frames 8 --size 480x270 --raster --verify --validation --diagnostics --trace "$dir/Trace.json" --benchmark-csv "$dir/Frames.csv" --pipeline-cache "$dir/Cache"
if ($LASTEXITCODE) { throw 'Trace failed' }
python -B Tools/Performance/Trace.py "$dir/Trace.json" --summary "$dir/Report.json" --events "$dir/Events.json" --require-complete
```

For other games use a trusted private export, its own replay and `--no-checkpoints`. Isolate the save and application cache destinations. The native samples can combine `--benchmark-csv` and `--trace` in one run. A 365-frame tour exercises both steady rendering and cuts. Always run GPU workloads serially. Use the same hardware, driver, worker count, settings, presentation, input, cache policy and validation state in a pair.

Open `Events.json` in a local viewer that supports trace-event JSON. CPU spans have microsecond timestamps there. GPU durations stay counters in nanoseconds at observation time. Dispatch delay is a counter at dispatch. The converter cannot recover an absolute GPU timeline from a duration. The original Cosmic file preserves exact integer nanoseconds and identifiers. `--require-complete` rejects a paginated, overwritten or cleared history. Omit it to inspect a partial capture and report the gap. File conversion is optional and has no engine dependency on an external profiler.

## Interpret the record

[Core](../Engine/Core/Telemetry.hpp) owns schema 1. Counters are available on a bound session even with capture off. On-demand recording allocates a fixed ring before publishing the new setting. A live Studio or headless session retains up to 8,192 events. A command-line Player or sample trace retains up to 131,072. Oldest events expire first. There is no automatic file rotation or long-running upload. The ring does not grow with capture length. Copying, serializing and viewing history allocate separately.

- A session has a monotonic time origin, a settings version and an increasing event sequence. IDs and cumulative counts are decimal strings for lossless transport. Event ordering follows publication. Compare `atNs` and `durationNs` to place overlapping CPU work. A zero ID means there is no association, or no tick has completed in the new world. A native tick belongs to its world. Player replay ticks accumulate across levels.
- `next` is the last returned sequence, `latest` the producer tail, `retained` the live history length and `missed` the gap since the requested cursor. Lifetime counters are sampled independently of the page. A mode change drops late detailed completions from a previous mode. Preserve the capture session, mode, IDs and loss indicators when sharing evidence.
- `frame`, `render`, `fixed` and `gameplay` are CPU scopes. `batch` covers caller and helpers. `dispatchDelay` measures publication to helper entry. `worker` covers one participating lane, including any empty dispatch. `join` is the caller's wait. Overlapping spans cannot be summed as wall time. Callback timings sit inside dispatch time. `managedAllocation` is measured on the calling thread.
- `rendererSetup` contains `renderStage` measurements. `pipeline` is batch wall time. `pipelineJob` identifies queued graphics or compute work, with shader input bytes in `value`. Jobs overlap. The driver's summed creation feedback can exceed wall time and can include additional pipelines. Initial application-cache state says nothing conclusive about OS or driver caches.
- `gpuFrame` and `gpuPass` carry durations in `value` with unit `ns`. Associate them by submission, frame and world, even when resolved at a later fence. Absent hardware timestamps or memory-budget support leave measurements absent. Never convert an unavailable counter into a measured zero.
- `workingSet` and `privateCommit` cover the Windows process. `allocatorActive` and `allocatorReserved` distinguish live Vulkan allocations and allocator blocks. `driverLocal` and `driverBudget` come from supported driver heap reporting. Renderer memory is sampled from the first traced submission and periodically at 120-submission spacing, with sampling restarted on a new binding or mode. These samples can miss transient peaks.
- `resourceBytes` records the actual size of selected new buffer allocations, including device padding. They are already inside the allocator totals. `allocatorActive/geometryOverlap` samples both libraries immediately before publication. Earlier temporary staging can peak higher. `renderStage/staticUpload` counts the bytes in that specific static transfer. `surfaceUpload` is separate. Neither is the total upload traffic for an entire frame.
- For indexed games follow `assetOpen`, `assetRead`, `levelPrepare`, `levelActivate` and `graphicsInstall`. Payloads, reuse, resident bytes, peak assets and budgeted upload bytes have separate definitions from device allocation. A preloaded crossing may install no graphics. A worker can finish well before publication even if the activation itself stalls.

In [four warmed Starline replay pairs](Benchmarks/Phase2A.TraceCost.json) at 720p, detailed tracing added a median paired 0.0054 ms to the median interval and 0.0650 ms to the p99. Peak working set rose 17.2 MiB. Process lifetime including serialization increased by 85.75 ms. The two initial runs had empty private application caches and are listed separately. Use counters for routine measurement and request a trace to investigate an issue.

The [native recorder tests](../Tests/Telemetry.cpp) cover stale changes, exception paths, allocation failure, concurrent publication and late completions. [Player](../Tests/TelemetryPlay.py), [scene](../Tests/TelemetryScene.py) and [travel](../Tests/TelemetryTravel.py) checks verify attribution against real output. Preserve the frame CSV, reference image or game hashes alongside a diagnostic capture.

## Player startup and presentation

From a trusted export, run the following command with fresh file names.

```powershell
.\Play.exe --visible --frames 480 --trace Launch.json --benchmark-csv Pacing.csv --profile phases --diagnostics --no-checkpoints
(Get-Content Launch.json -Raw | ConvertFrom-Json).measurements
```

The trace retains a small summary outside the event ring. `processToManagedEstimateNs` estimates process creation to managed entry using wall time. The remaining launch offsets start at managed entry. Read the manifest, script, native-call, first-submit and first-window-submit offsets separately. These are milestones within one launch. Do not add them together. Warm caches and the initial application state affect comparisons.

A submission to a non-minimized window establishes when the CPU finished submitting the frame. The driver's report can arrive later. `firstReportedSubmission` identifies the earliest reported submission. `firstVisibleSubmission` and `firstVisiblePixelNs` require explicit visibility feedback. Null means the measurement is unavailable. The raw display timestamps belong to their reported time domain and surface revision. Never subtract a CPU launch offset from them.

Check `presentationRequests`, `presentationReports`, `unreportedPresentations`, `pendingPresentations` and `visibleReports` before using the timeline. Pending requests are part of the unreported count. Retries, holds, dropped ticks, dropped input events, expired tick profiles and expired trace events have separate counters. The [window test](../Tools/TestPlayerWindow.ps1) runs on an isolated desktop. It checks script exit, visible submissions and feedback accounting without claiming a physical display measurement.

## Local failure reports

Use [Monitor.py](../Tools/Performance/Monitor.py) on Windows with a **trusted** local executable. It runs one child, waits for exit and saves `out/Benchmarks/<name>/Report.json`. Use an existing Orbit build from the previous example. Give the source revision of the executable. Omit the optional revision if its provenance is unknown.

```powershell
$name = "Watch-$([guid]::NewGuid().ToString('N'))"
$player = 'out/Managed/bin/Cosmic.Player/release/Cosmic.Player.exe'
python -B Tools/Performance/Monitor.py --trusted-executable $player --configuration Release --name $name -- --frames 8 --size 480x270 --raster --verify
Get-Content "out/Benchmarks/$name/Report.json" -Raw | ConvertFrom-Json
```

The supervisor keeps a 64 KiB local mapping open across child exit. A study can therefore retain evidence when the game cannot flush its ordinary trace. The report includes build hashes, exit status, pinned observations and recent verified activity. Check `journal.available`, `managedEntry`, `submitted`, `skippedBusy`, `skippedGpuPass`, `expired` and `invalidSlots`. A monitored Player attaches at managed entry before inspecting the game. A failure at that point can have no rendering session. The monitor counts intentionally excluded GPU passes separately from contention. A legacy writer may leave the extra fields null. The reader and writer use the [same field list](../Engine/Core/FailureLayout.inc). `last` follows the process. `renderer` follows the last submitted rendering session, which can differ after headless verification. Unmatched starts are leads. A lost event can leave a start without its end. Inspect the process exit and the failed stages together.

The supervisor never makes an outbound request. It stores stage names and numeric context, without free-form exception text, process memory dumps, command arguments, project paths or scene contents. A child can still print normal diagnostics to the terminal. The Windows journal is best-effort. It has no stack unwinder, hang detector or watchdog. Older binaries and crashes before engine initialization can have no journal. The isolated [failure tests](../Tests/FailureReport.py) simulate device loss and an abrupt process exit. They do not induce a physical GPU failure.

## Compare revisions

Choose primary metrics and a practical floor first. Retain the two build identities, hardware and driver, configuration, workload inputs, validation mode, worker settings, resolution, quality, instrumentation, presentation and cache conditions. Keep the system and driver caches intact. Use independent private application caches. The first launch for each side is reported separately. Four warmed pairs alternate the order AB, BA, AB, BA. Compare correctness before timing.

| Tool | Purpose |
| --- | --- |
| [Starline.py](../Tools/Performance/Starline.py) | 1,605-frame replay, 1,596 steady intervals, final image, HUD, audio, process peak and world result. Requires trusted Release exports. |
| [Startup.py](../Tools/Performance/Startup.py) | Six short traced launches of one export. Reports individual jobs and summed driver feedback separately. |
| [Scenes.py](../Tools/Performance/Scenes.py) | 365-frame immediate-presentation tours at 1080p. Runs additional crossing-image checks with validation. `--scene Sponza` accepts `--variant uniform`, `adaptive` or `scaled`. The last preset combines adaptive cuts with 0.75 render scale. |
| [Quality.py](../Tools/Performance/Quality.py) | Run with the uniform, adaptive and scaled Sponza series directories, followed by a new output file. Recheck the images, frame CSVs and logs. Compare only the matching candidate, device, inputs and camera path. |
| [TraceCost.py](../Tools/Performance/TraceCost.py) | Pass `--player` with a trusted Starline Release export directory, `--revision` and a fresh `--name`. Measure counters against full capture at 720p. Both modes verify the replay. Vulkan validation stays off for timing. |
| [Travel.py](../Tools/Performance/Travel.py) | The historical Sunspire east route, indexed on demand. Requires a local read-only replay and reference images under `--history` plus two verified game exports. |
| [Compare.py](../Tools/Performance/Compare.py) | Calibrate with the same executable on both sides. Compare a different build under the frozen policy and confirm a suspected regression in a new series. |
| [Summary.py](../Tools/Performance/Summary.py) | Write a compact, path-independent milestone record for an accepted verdict. Keep raw trials and logs local. |

Use the [quality comparison](Benchmarks/Phase2A.Quality.json) to select a preset for a hardware target. On the test PC, reducing the internal input to 1440 × 810 with adaptive sampling kept all eight Sponza cuts below 16.67 ms at 1080p output. The same cuts exceeded 8.33 ms. The settings produce different images. Each preset checks its own crossing image separately with validation at 480 × 270. A cheaper preset cannot establish a speedup at unchanged quality.

Use an unchanged reference to calibrate. For example, on a machine with both trusted Desktop build trees, run this from a clean working directory. Supply the actual revisions. The `out/Clean` path here is the preserved local 1C reference and is used only for reading the executable and assets. A different machine can use its own known-good tree.

```powershell
$id = [guid]::NewGuid().ToString('N')
$base = 'out/Clean/out/Build/win-x64/Desktop'
$next = 'out/Build/win-x64/Desktop'
$tool = 'Tools/Performance'
$control = "out/Benchmarks/Control-$id"
$pair = "out/Benchmarks/Pair-$id"
$common = @('--scene','Lightwell','--reference',$base,'--reference-revision','da646bd')
python -B "$tool/Scenes.py" @common --name "Control-$id"
if ($LASTEXITCODE) { throw 'Reference trial failed' }
python -B "$tool/Compare.py" calibrate "$control/Series.json" "$tool/SceneLimits.json" "$control/Policy.json"
if ($LASTEXITCODE) { throw 'Calibration failed' }
python -B "$tool/Scenes.py" @common --name "Pair-$id" --candidate $next --candidate-revision (git rev-parse --short HEAD)
if ($LASTEXITCODE) { throw 'Candidate trial failed' }
python -B "$tool/Compare.py" compare "$pair/Series.json" "$control/Policy.json" "$pair/Verdict.json"
```

For each lower-is-better metric, the tolerance is the largest of the absolute floor, the relative fraction times the reference median and twice the median absolute paired difference in the identical-build control. The decision uses the median of candidate minus reference within each pair. A p95 needs at least 20 samples and a p99 needs 100. Small sets retain the individual observations. Deadline misses use the unrounded observations. A result within tolerance can still miss a product target.

| Exit | Decision | Action |
| --- | --- | --- |
| 0 | Within | Keep all target misses visible. Publish only verified summaries. |
| 2 | Repeat | Check loads, caches, inputs, instrumentation and correctness. Run a fresh series against the same builds. |
| 3 | Blocked | A metric exceeded tolerance in both series. Keep both sets of evidence, resolve the regression and verify the change. |
| 4 | Failed | Investigate the crash or wrong result before considering timing. |
| 5 | Inconclusive | Correct missing, malformed or incompatible evidence. A copied run does not qualify as a repeat. |

For a repeat, rerun the candidate command with a new `--name`. Pass the original series and policy to `compare`, choose a new verdict file and add `--repeat <new-series>/Series.json`. The repeat must have independent run IDs. Never loosen a policy after seeing the candidate. A new measurement protocol needs its own calibration. The [comparison controls](../Tests/Performance.py) exercise injected delays, noise, failed output, missing evidence and replayed IDs.

Starline script compilation normally includes a Git revision in `Game.dll`. [MatchStarline.ps1](../Tools/Performance/MatchStarline.ps1) can build a separate local performance fixture after checking the project, the original game and the normal candidate export. Supply `-TrustedReference`, `-TrustedCandidate`, `-TrustedProject` and a fresh `-Name`. It checks IL and signatures, pins the game compilation to the reference game revision, then verifies each script against the original and every other payload file against the candidate. Use its `Player` directory only for timing. Never edit either source manifest or ship the comparison fixture.

## Boundaries and storage

All measurement tools are opt-in. The project schema, game API, save format and Hub upgrade rules remain unchanged. The Vulkan device retains its immutable display transform until renderer teardown. Replacing geometry preserves the transform. Creating a new device reads and validates the file again. A fixed-library managed Player skips building the unused reference integrator. Studio, reloadable previews, streaming players, the native renderer and its reference modes retain their paths.

Use `.\Cosmic.ps1 Storage -Json` to review output before a long run. The build driver warns at a projected 40 GiB and uses a 50 GiB disposable-output budget. Use fresh folders for reports and dedicated caches for timing. Keep [compact milestone evidence](Benchmarks/) in Git. Trace contents, frames, pipeline caches, game exports and test workspaces remain local. Historical builds, the clean reference tree, projects, save data, artwork and staged kits are outside the scope of any automatic cleanup.
