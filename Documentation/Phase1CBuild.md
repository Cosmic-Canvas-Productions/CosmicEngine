# Phase 1C build and storage design

[Decisions](Phase1C.md) · [Verification](Phase1CVerification.md) · [Existing build guide](BuildingFromGit.md)

## Available commands

Run these in PowerShell 7.4 or newer in a trusted checkout. Start with [building from Git](BuildingFromGit.md) for the toolchain. `Doctor` lists tools found on PATH. The selected build is the definitive test of versions, headers and libraries.

| Purpose | Examples |
| --- | --- |
| Inspect without compiling | `.\Cosmic.ps1 Doctor`, `.\Cosmic.ps1 Status -Json`, `.\Cosmic.ps1 Plan -Target StudioKit -Offline` |
| Configure or narrow a native tree | `.\Cosmic.ps1 Configure -Target Renderer`, `cmake --preset samples` or `cmake --preset reference` |
| Build only the requested product and dependencies | `.\Cosmic.ps1 Build -Target Player -Configuration Release -Explain` |
| Launch a trusted development build | `.\Cosmic.ps1 Run -Sample Relay`, `.\Cosmic.ps1 Studio` or `.\Cosmic.ps1 Studio -TrustedProject 'D:\Games\Workshop'` |
| Check a feature | `.\Cosmic.ps1 Test -Suite Player`, `.\Cosmic.ps1 Test -Suite Starline -Offline` |
| Inspect and run affected suites | `.\Cosmic.ps1 Plan -Affected`, then `.\Cosmic.ps1 Test -Affected` |
| Assemble a fresh package | `.\Cosmic.ps1 Package -Target SDK`, `-Target Player` for the managed starter, or `-Target Studio` for the matched Studio ZIP |
| Run integration once | `.\Cosmic.ps1 Verify -Full -Offline -Json`, adding the art and separate reference for visual comparison |
| Review storage | `.\Cosmic.ps1 Storage -Json`, `.\Cosmic.ps1 Clean -Preview` |

### Scope and configuration

- Targets include `Core`, `Scene`, `Headless`, `Runtime`, `Renderer`, `Physics`, `Scripting`, `CLI`, `MCP`, `Player`, `Studio`, `StudioKit` and `SDK`. The sample targets are `Lightwell`, `Sponza`, `Orbit`, `Relay`, `Meridian`, `Switchyard` and `Starline`. Use `Windows` to request the full desktop tree. Sample names are also accepted by `Run -Sample`.
- `Build -Target Studio` builds editor dependencies. `Studio` as a launch command selects the complete kit for export and the Relay game for a default scene. The standalone Player omits bundled Orbit inputs. Use `Run -Sample Orbit` to include them. CLI and MCP share authoring, validation and transport. Only the CLI has one-shot project creation and upgrade commands.
- `Development` maps to optimized `RelWithDebInfo` for native code and optimized `Development` with `COSMIC_DEVELOPMENT` for .NET. Debug and Release are explicit. Packages, full verification and Starline use Release. Check the configuration-specific paths before launching an executable by hand. The existing `.cmd` launchers generally use a prepared Release copy. See [the launch definitions](../Tools/Build/Actions.ps1).
- [Phase 2A](Phase2A.md#quick-cpu-check) adds `Test -Suite Performance` for the CPU-only recorder, comparison and failure checks. It does not start a GPU benchmark.
- `Test -Suite` supports `BuildPolicy`, `Shader`, `Core`, `Performance`, `Headless`, `Physics`, `Renderer`, `Recorder`, `Viewport`, `Lightwell`, `Player`, `Managed`, `MCP`, `Studio` and `Starline`. The focused renderer suite checks graph, scene, standard and performance recording tests. The Lightwell suite runs the simulation. The Studio suite checks handles, launch feedback, recovery including native deep paths, image decoding and clock behavior. The full integration run includes the interactive editor and GPU comparisons. Starline's focused test checks its complete recorded route, world, UI, audio and replay in a small raster viewport.
- `Test -Suite Viewport -Configuration Release` exercises model reads during import, live Scene and Game paints, scene asset selection, streaming transitions, and lighting changes under Vulkan. The separate `renderer.stationary` CTest entry can cause a Vulkan device loss in a 1 MiB reflected-leaf case on the reference driver. The Viewport suite warns about it and keeps its 19 ordinary native checks. Unfiltered desktop CTest and `Verify -Full` still run the failing check. Read the [open failure and reproduction notes](PerformanceArchitectureReport.md#stationary-light-failure-and-follow-up) before running that test on a dedicated device. It uses the desktop build and requires a Vulkan device. Local affected checks select this suite for the standard shader family, material transport and shared viewport resources, as well as editor startup and camera changes covered by the [routing tests](../Tests/BuildPolicy.ps1). See [viewport checks](OrbitVerification.md#viewport-checks) for reproducing a specific project.
- `-Affected` considers staged, unstaged and untracked paths relative to HEAD. [Path rules](../Tools/Build/Graph.ps1) select a focused set and combine shared build prerequisites. A documentation-only change selects no tests. If the change spans a runtime boundary, opt into integration explicitly. After a commit select the intended suites directly.
- `-Explain` shows native configuration differences and commands. `-Json` writes machine-readable plans or results. The latest build record in `out/Reports/LastBuild.json` includes the ID, duration, output growth, forecast, work counters, command list, log and revision when available. Check the process exit code and stderr on failure. A failed operation can have a partial report. Native counts reflect changed build outputs. Managed, shader and cook counters are derived from supported log lines. Nested verification has its own detailed logs and test records. A cache hit is reported separately from a cook or game export.

### Generated files

| Area under `out/` | Purpose |
| --- | --- |
| `Build/win-x64/{Core,Headless,Desktop,Physics,Switchyard}` | Reusable native trees with configuration-specific products |
| `Managed/bin/<project>/<configuration>` and `Managed/obj` | .NET products and intermediates. Each host receives its matching native DLL. |
| `Cache/Dependencies`, `Cache/Packages`, `Cache/Home` | Pinned input archives, extracted NuGet packages and CLI home |
| `Cache/Starline` | Private preparation mirrors and fingerprinted exports |
| `Staging`, `Tests` and `Benchmarks` | Opt-in packages, verification runs and measurement output |
| `Temporary/BuildLogs` and `Reports` | Build transcripts, receipts and last operation summary |

A driver lease serializes builds in this output root. A second request fails without starting a compiler. Direct CMake and IDE requests do not take that lease. Avoid simultaneous writers. Current cleanup can only list previous successful build logs at least seven days old whose receipt, length, modification time and SHA-256 still match and that are available for exclusive read. It never removes anything. The storage forecast covers the selected checkout. Include separate checkouts and recording directories in any drive-wide estimate.

### Dependency inputs and checkpoints

[Inputs.json](../Dependencies/Inputs.json) records the verified source archives and local NuGet feed. Place each approved file under `out/Cache/Dependencies/<key>` with its listed path and SHA-256. The native loader checks cached inputs, serializes acquisition and rejects damage or a missing file in offline mode. Package restore uses the local feed when complete. In online mode a missing feed permits NuGet's normal source. Keep `packages.lock.json` files with their projects. If a binary is damaged, preserve it for inspection and restore a verified input before retrying. Do not copy entire compiler trees between machines.

A clean Git checkout running `Verify -Full -Offline` records private stage checkpoints. Keep the revision, actual source, options, toolchain, reference, package feed and hardware fixed. The driver uses its own `out/Tests/Windows-<id>` folder. Only the original 32-digit hexadecimal run ID is accepted. For example, after a failed reference run use the same paths and the ID from the failed run.

```powershell
$runId = 'replace-with-the-original-run-id'
.\Cosmic.ps1 Verify -Full -Offline -Resume $runId -SponzaSource $art -ReferenceDirectory $reference
```

The [checkpoint verifier](../Tools/Build/Checkpoints.ps1) rehashes the inputs, completed stage evidence, relevant binaries and logs before reusing a result. It rejects changed evidence and completed runs. It moves only the interrupted stage's known outputs and prior report into a new `Attempt-…` folder, retains the original checkpoint there, and runs that stage and its remaining dependents again. If interrupted between stages the most recent stage can run again. A new source revision, different configuration, missing checkpoint or failed verification of earlier outputs calls for a fresh run. The records are local recovery aids. They do not authenticate a publisher.

The renderer can populate `Desktop/Release/PipelineCache` during testing. The build receipt allows a plain directory here with only regular `vk-<vendor>-<device>-64.cache` files and their numbered temporary writes. These disposable blobs have no bearing on whether a build product changed. Unexpected entries and redirected paths stop verification. The same filenames elsewhere still participate in the hash.

### Reference comparisons

Pass a trusted, read-only `-ReferenceDirectory` when comparing Lightwell and Sponza. The driver selects the Sponza graph and matches BC7 compression to the reference assets. The [preflight](../Tools/Build/Reference.ps1) checks the two executables, display lookup table, level and cooked scene inputs. Use `-SponzaSource` to point a clean checkout at the artist's original input directory. A missing reference input or incompatible direct CMake configuration fails before compilation. A reference without BC7 requires a build area free of previous BC7 data.

### Incremental probes

[Incremental.ps1](../Tests/Incremental.ps1) creates a private source subset and checks dependency scope under Development, including a deliberate C++ error, a missing archive and a game-only C# edit. Its output stays under `out/Tests`.

[ReleaseIdentity.ps1](../Tests/ReleaseIdentity.ps1) builds only the C# API in two temporary checkout roots. It checks both the Release assembly and its portable symbols. Supply `-CompareTo .\out\Managed\bin\Cosmic\release\Cosmic.dll` to include an existing build of the same revision. [Shared MSBuild settings](../Tools/Build/Cosmic.Managed.props) normalize the Release source path and disable automatic embedding of untracked files. The same source bytes produce matching scripting fingerprints with the same SDK and compiler settings in either checkout. Development and Debug retain local source paths. Exact installation fingerprints still include binaries, metadata and source provenance.

[ShaderIncremental.ps1](../Tests/ShaderIncremental.ps1) compiles two small variants with the production rules. Each variant keeps its dependency file, recipe and completion stamp separate from its generated header. One integrity scan per requested shader target detects a missing or damaged header or dependency file. An identical Slang result advances the stamp while leaving a native consumer up to date.

[Starline preparation](../Tools/Build/Starline.ps1) separates generated art from script and scene changes. The driver checks the prepared project's inputs before updating its private source mirror. It verifies the complete Player tree before reuse. An incomplete attempt is retained and a later request chooses a fresh sibling. Damaged completed entries stop the operation for review. The strict integrated [sample verification](../Samples/Starline/Verify.ps1) also compares generated scripts, the authored scene, playback, images, exports and optionally the recording.

## Developer workflow

The root `Cosmic.ps1` coordinates PowerShell, CMake, CTest, MSBuild, .NET and Slang. Visual Studio and direct compiler project workflows stay available. Put tracked orchestration under `Tools/Build`. The root ignore rule `/build*/` also catches `BuildScripts` on Windows.

The entry points cover environment checks, configuration, target builds, status, launches, tests, verification, packaging, storage and cleanup preview. A request explains selected dependencies, reuse, invalidation, time and space. A human summary and structured records should give a developer or an authorized agent the same facts. Scope agent requests to validated operations and targets. Reading status never grants build, execution, export or cleanup access.

| Target | Inputs | Keep off the ordinary path |
| --- | --- | --- |
| Core | Clock, scheduler, input, diagnostics and CPU libraries | Graphics SDKs, .NET, sample art |
| Scene and headless services | Scene data, storage, scripting bridge and required importers | Studio, renderer and a GPU |
| Renderer and native runtime | C++ libraries, SDL, Vulkan, Slang and required generated resources | C# build and game-specific cooks |
| Physics | Private Jolt module and ABI | Unrelated engine and sample builds |
| Scripting, CLI and MCP | Public API, shared authoring and selected host | Editor UI and sample checks |
| Player | Native player host, managed player and selected modules | Studio, test games and diagnostics suites |
| Studio | Editor, viewport and authoring | Export checks, sample builds and full packaging |
| Export-ready kit | Matched hosts, API, importer, physics, player, templates and notices | Unrequested verification runs |
| SDK, game, test or package | Declared products and fixtures | Unrelated samples and releases |

The default development configuration is optimized with diagnostics. Keep Debug for debugging and Release for measurements and candidate verification. Build configurations only on demand. Share compatible native build trees. Separate incompatible generators, architectures, SDKs and module options. Keep one MSBuild worker initially due to earlier stalls. Serialize GPU measurements. An installed game never invokes a source build.

## Incremental correctness

CMake and MSBuild own file dependency graphs. Orchestration should not invent another C++ parser. Keep generated outputs current only after successful work. Track changes to build rules, toolchains, settings and dependency locks. Recheck files on disk against expected identities before trusting a bundle. Avoid injecting the Git revision into every development assembly. Record provenance separately and maintain strict API checks when exporting.

| Edit | Expected work |
| --- | --- |
| Unchanged inputs or docs alone | No compiler, linker, shader or cooker work |
| One game C# file | Its game assembly. Keep previous accepted scripts on failure. |
| Editor control | Studio assembly and relevant checks |
| Private native implementation | Its translation unit, library and requested dependent links |
| Public header | Every real consumer |
| Slang source or include | Affected entry points and variants. A byte-identical result should avoid changing headers consumed by C++. |
| Texture or generator | Changed derived outputs and any aggregates requiring regeneration |
| Missing, altered or incompatible output | Repair the affected outputs or reject unsafe reuse |

Preserve the accepted script fingerprint for standard games, including same-length edits that retain timestamps. Custom MSBuild imports can require evaluation on every request. Scope SDK and package settings so engine development configuration does not leak into creator projects. Always compile saved sources for a real export and verify the resulting game.

Pin dependency versions, hashes, sources, licenses, supported configurations and consuming components. Reuse verified archives offline. Respect NuGet locks and the existing SDL revision check. Native binaries depend on the exact toolchain, flags and architecture. Key shaders on includes, entry point, definitions, target, flags and Slang version. Keep driver-specific pipelines separate. Derived assets depend on source bytes, dependencies, importer and cooker versions, options, output format and platform. Reuse at the granularity supported by each existing cooker. Original sources remain authoritative.

## Output ownership

`out/` is the designated development root. Separate native build trees, managed intermediates, dependencies, derived data, test runs, reports, staging and scratch. Reuse the active tree. Publish release candidates separately and keep personal exports outside disposable retention. Project-local `Library`, saved games, authored inputs and unrecognized files do not become engine cleanup targets by location.

The initial **50 GiB soft budget** for new disposable output is a planning allowance. Warn at 40 GiB. Explain forecast peaks, including copies during staging and extraction, before crossing 50 GiB. Check actual free space before large operations. Decline work that cannot fit. Never silently delete data to make room. Revisit estimates after the clean build.

| Planning category | GiB |
| --- | ---: |
| Native intermediates | 15 |
| Managed intermediates | 3 |
| Dependency cache | 5 |
| Derived assets | 10 |
| Compiled shaders | 3 |
| Tests and benchmarks | 6 |
| Staging, recording and temporary files | 7 |
| Logs and reports | 1 |

**Preview only initially.** An eligible item needs a recorded owning operation, original path, fingerprint, size, last use, regenerability and retention class. Check current resolved boundaries, changed files, active leases, unexpected links and directory contents. Skip unknown items. Retain active compiler state, current caches, failed diagnostics, compact reports and explicitly retained takes. Superseded cache entries and verified disposable workspaces may later qualify. Before enabling automatic removal, test preview against malicious paths and protected fixtures and approve the policy. Log actual reclaimed space. Never clean the historical `build/` tree.

## Verification levels

1. Exercise affected targets and focused checks on every meaningful change.
2. Run integration tests when moving a subsystem or crossing a host boundary.
3. At major milestones compare behavior, allocations, startup, CPU and GPU timings and memory under equivalent conditions.
4. Reserve a clean checkout, full Windows verification, exports, compatibility matrix and long recording for final acceptance.

Record first and incremental times, compiler and linker calls, shader and cook activity, cache reuse, peak temporary bytes and retained size. Exercise interrupted and overlapping requests, missing dependencies and tampered outputs. For a resumed stage match the actual binaries, test code, configuration, input digests and relevant environment. Keep the failed attempt visible and rerun invalidated dependents. Measure on the same hardware before committing to numerical speed targets.
