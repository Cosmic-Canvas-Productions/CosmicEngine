# Cosmic Engine development roadmap

**18 December 2026 · [Studio ready for local review](Phase3Report.md) · [Phase 2 verified locally](Phase2Report.md) · [Phase 1C verification](Phase1CVerification.md)**

Cosmic is a general-purpose 3D engine for high-end games. Creators build scenes in Cosmic Studio, attach C# components and let the engine manage execution. People and authorized agents should be able to work on the same project through Studio and the Model Context Protocol (MCP).

The engine targets Windows first, with C++23, Vulkan, Slang and C# scripting. The roadmap describes the proposed order of development. The [overall progress report](OverallProgress.md) records what has shipped internally, what has been measured and which risks remain open.

| Phase | Goal | Status |
| --- | --- | --- |
| [1. Consolidation](#phase-1-consolidation) | Build and export Starline from one engine source tree | 1A complete. [1B verified locally](Phase1B.md). [1C verified locally](Phase1CVerification.md) |
| [2. Engine foundations](#phase-2-engine-foundations) | Keep large projects responsive under load | [2A–2G verified locally](Phase2Report.md) |
| [3. Cosmic Studio](#phase-3-cosmic-studio) | Give people and agents a complete authoring workflow | [3A–3L Windows results](Phase3Report.md) · Awaiting owner review |
| [4. Gameplay systems](#phase-4-gameplay-systems) | Support more complex commercial games | Proposed |
| [5. Rendering](#phase-5-rendering) | Scale visual quality across hardware and scene sizes | [Verified gains](PerformanceOptimizationReport.md#acceptance-and-remaining-limits) and [1080p results and remaining bottlenecks](PerformanceArchitectureReport.md#status). [Low-budget Vulkan device loss](PerformanceArchitectureReport.md#stationary-light-failure-and-follow-up) remains open. |
| [6. Flagship game](#phase-6-flagship-game) | Prove the workflow with a polished playable slice | Proposed |
| [7. Distribution](#phase-7-distribution) | Prepare Cosmic Engine 1.0 for public release | Proposed |

## Starting point

Cosmic can already create, run and export small Windows games. Studio 284 is the verified editor baseline. [Starline](../Samples/Starline/README.md) exercises UI, recording and export on `main`.

| Area | Available today |
| --- | --- |
| Runtime | Engine-owned lifecycle, windowing, input, 120 Hz fixed simulation, pause, stepping and replay |
| Diagnostics | Logs, allocation tracking, timing data and CPU and GPU memory reporting |
| Scenes and assets | Object IDs, hierarchies, prefabs, serialization, asset catalogs, cooked content, saves and level streaming |
| Gameplay | C# components, Jolt physics, character animation, sound, game UI and runtime object reuse |
| Graphics | Vulkan renderer, Sponza scene and Lightwell game |
| Authoring | Studio viewport, hierarchy, inspector, play controls, undo, MCP editing, standalone exports and offline recording |
| Separate development work | Cosmic Hub has its own workspace and development owner |

## Phase 1. Consolidation

### 1A. Repository and preservation — complete

- Published the private Git repository and preserved Studio 284 under the `baseline-284` tag.
- Verified the source checkout and preserved the original artwork, newer development work, projects and playable exports.
- Removed disposable build output and retained all 137 historical snapshot directories.

The [source and build guide](BuildingFromGit.md) covers the verified baseline. Some artwork and local projects still require the recovery set. Both recovery copies currently share drive D, so a drive failure remains a risk.

### 1B. Unify the engine — complete locally

1. Integrated game UI into the runtime, C# API, Studio, player and tests. Retained the existing clock allocation check.
2. Integrated offline recording and kept its checks separate from the water renderer test.
3. Added the editable [Starline sample](../Samples/Starline/README.md), retaining the original scripts, assets, UI, replay and export behavior.
4. Verified each stage and ran Starline through the combined editor and player. Preserved the original projects and players for comparison.

The [integration report](Phase1B.md) records the verified source, package results and rollback procedure. The [original handoff](Phase1BHandoff.md) preserves the plan. The reference workspaces remain intact.

### 1C. Standardize development — complete locally

The [approved sequence](Phase1C.md) covers [builds and storage](Phase1CBuild.md) and the [versioning and Hub contract](Phase1CCompatibility.md). The [verification ledger](Phase1CVerification.md) and [migration report](Phase1CMigrationReport.md) record local results, recovery and remaining risks. The [review candidate](../out/Staging/Phase1C-RC/README.md) is available on the integration machine.

- Define clear boundaries between runtime, editor, tools, samples and tests.
- Standardize dependency versions, incremental builds and the location of generated files.
- Define retention rules for disposable build output. Preview eligible files and keep deletion disabled. Protect authored projects, snapshots, recovery data and release packages.
- Define engine and project versioning, upgrade behavior and compatibility checks.
- Agree on the [Cosmic Hub integration contract](Phase1CCompatibility.md) for identifying engine versions, opening projects and reporting launch failures. Keep Hub development independent.

**Milestone.** From a fresh checkout with documented prerequisites and sample assets, build the integrated engine, open Starline in Studio, edit it and export a working standalone game. Verify the existing scenes and games alongside it.

## Phase 2. Engine foundations

The [engine core](EngineCore.md) passed local verification at `713bf80` on representative projects. All 17 frozen performance checks passed. The [stability results](Phase2G.md) record remaining frame budget misses and hardware limits. The [Phase 2 report](Phase2Report.md) records local evidence, implementation decisions, verified configurations and open risks.

**[Phase 2A · Performance and diagnostics](Phase2A.md)** covers repeatable comparisons, the CPU and GPU trace, allocation and streaming measurements, Studio and MCP inspection, local failure reports and focused fixes. The [verification report](Phase2AReport.md) separates performance regressions from existing deadline misses. Keep the 120 Hz fixed simulation independent of the display rate.

- **[2B · Scheduling](Phase2B.md)** coordinates bounded jobs, priorities, prerequisites, cancellation and shutdown. Tests compare results across worker counts.
- **[2C · Memory](Phase2C.md)** defines owners and lifetimes, scoped scratch allocation, completion-based GPU release, budgets and Studio and MCP observations.
- **[2D · Streaming](Phase2D.md)** prepares requested assets and graphics resources in advance, publishes a validated destination and retires completed work. Activation and total interruption are measured independently.
- **[2E · World storage](Phase2E.md)** keeps stable scene IDs and history in Cosmic. Games can simulate in packed arrays or their own ECS and publish selected poses. See the [gameplay comparisons](GameplayEvidence.md).
- **[2F · Scripting and persistence](Phase2F.md)** adds optional batch dispatch, prepared reload, validated scene writes and explicit save upgrades. Existing projects keep their compatibility contract.
- **[2G · Integration and stability](Phase2G.md)** combines long-running simulation, contested Studio and MCP commands, failed writes, camera cuts, renderer recovery, comparison runs and packaged game checks.

**Milestone.** Large scenes stay within documented memory and timing budgets during cold startup, rapid camera changes, object bursts and level transitions. Failed loads preserve the previous playable scene.

## Phase 3. Cosmic Studio

The [Phase 3 design notes](Phase3.md) separate the owner's decisions from proposed milestones and open questions. The selected direction combines open-source Avalonia, package-driven tools, a protected editor core and shared UI components and documents with separate desktop and game backends.

[Cosmic Studio](Studio.md) uses [12 · Orbit Dark](StudioConcepts/MainWorkspace/Round4/12-Orbit-Dark.png) and [14 · Component Stack](StudioConcepts/Inspector/14-Component-Stack-Refined.png). Avalonia is the sole editor frontend for Windows. [Package and C# tools](StudioPackages.md) run behind the protected shell. The editor includes docked and floating views, project inspection and copy upgrades, component and asset editing, prefabs, levels, material graphs, animation, physics, the UI Designer, debugging, profiling and Windows export.

**Acceptance criteria.** Share the live project, permissions, revision checks, undo history and validation between the desktop and authorized MCP clients. Creators should be able to create, edit, play, save, reopen and export the same game through public tools without changing engine source. Check concurrent changes and interrupted work on both paths.

**Windows result.** The [3A–3L assignment](Phase3Handoff.md#full-phase-3-assignment) reached the [integrated checks](Phase3Report.md) and [creator exercises](../Templates/Bellwater/README.md). Two independent Bellwater projects went from empty to exported game through Studio controls and authorized MCP. The checks include grouped undo, conflicts, interrupted work, reload safety, a real-time replay and the preserved game set. Compare the [single-editor measurements](Benchmarks/Phase3.Single.json) with the [original Phase 3 results](Benchmarks/Phase3.Verification.json) on the same hardware. The review point is before Phase 4.

## Phase 4. Gameplay systems

| Area | Proposed capabilities |
| --- | --- |
| Animation | State machines, blend trees, inverse kinematics, root motion and retargeting |
| Physics | Advanced character controllers, vehicles, constraints and destruction |
| AI | Navigation meshes, pathfinding, behavior trees and perception |
| Audio | Spatial audio, mixing and environmental effects |
| Input | Advanced mapping, controllers and local multiplayer |
| Game UI | Responsive layouts, styling, animation and localization |
| Worlds | Large-world management, streaming and partitioning |
| Networking | Replication, prediction and dedicated servers |

**Milestone.** Playable projects exercise these systems together through the public C# API. Verify their behavior across pause, restart, save, reload, scene changes and standalone export.

## Phase 5. Rendering

Preserve the [existing rendering architecture](RenderingArchitecture.md) during core development. Address measured integration costs and correctness issues as they arise. Schedule major visual features once the engine and authoring tools can support them.

- Advanced global illumination, virtualized geometry and virtual texturing.
- Terrain, vegetation, volumetric clouds, atmosphere and water.
- Hair, skin, character shading and visual effects beyond the existing [GPU particle emitters](Particles.md).
- Temporal reconstruction, upscaling, cinematic cameras and post-processing.

**Milestone.** Demonstrate the visual gains in playable scenes, with image comparisons, frame times, memory costs and scalable quality settings across representative GPUs.

## Phase 6. Flagship game

The proposed flagship is a polished **third-person action-adventure vertical slice** built entirely in Cosmic. It should combine a detailed environment, animated characters, combat, enemy AI, interactive physics, streamed areas, cinematics, menus, inventory, saving, lighting and sound.

Continue building smaller playable examples during earlier phases. Use the flagship to expose problems that isolated tests miss.

**Milestone.** Create the slice through Studio, C# and MCP, then export it and complete a full playthrough on a clean Windows installation.

## Phase 7. Distribution

- Connect Cosmic Hub to engine installation, updates, version selection and project launching.
- Deliver project templates, package and plugin management, a documented public C# API and creator guides.
- Test clean installations, upgrades and exported games on multiple drivers and hardware configurations, including a GPU without hardware ray tracing.
- Review redistribution rights for dependencies and sample assets. Prepare Windows releases first, followed by Linux and other platforms.

**Milestone.** Release Cosmic Engine 1.0 when creators can install it, make a project, upgrade it and distribute a working game using the published tools and documentation.

## Principles for every phase

- Measure performance from the start. Report cold and warm runs, slow frames, peak memory and the hardware used.
- Keep Sponza, Lightwell, Relay, Moonwake, Sunspire and Starline working. Compare visuals, simulation results and exported behavior.
- Maintain one authoritative engine source tree. Use established libraries where they provide measurable engineering value.
- Design creator-facing features for both people and authorized agents.
- Include tests, diagnostics and documentation with major features. Prefer focused checks during development and full verification at integration milestones.
- Keep generated files separate from authored work. Track build storage and clean up disposable outputs after retaining the evidence needed for comparison.
- Prioritize engine architecture, performance and editor usability. Let demonstrated game requirements guide renderer expansion.
