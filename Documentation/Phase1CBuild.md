# Phase 1C build and storage design

[Decisions](Phase1C.md) · [Verification](Phase1CVerification.md) · [Existing build guide](BuildingFromGit.md)

## Developer workflow

The root `Cosmic.ps1` coordinates PowerShell, CMake, CTest, MSBuild, .NET and Slang. Visual Studio and direct compiler project workflows stay available. Put tracked orchestration under `Tools/Build`. The root ignore rule `/build*/` also catches `BuildScripts` on Windows.

The intended entry points cover environment checks, configuration, target builds, status, launches, tests, verification, packaging, storage and cleanup preview. A request explains selected dependencies, reuse, invalidation, time and space. A human summary and structured records should give a developer or an authorized agent the same facts. Scope agent requests to validated operations and targets. Reading status never grants build, execution, export or cleanup access.

| Target | Inputs | Keep off the ordinary path |
| --- | --- | --- |
| Core | Clock, scheduler, input, diagnostics and CPU libraries | Graphics SDKs, .NET, sample art |
| Scene and headless services | Scene data, storage, scripting bridge and required importers | WPF, renderer and a GPU |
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
