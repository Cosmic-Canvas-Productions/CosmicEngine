# Phase 1C · Standardizing Cosmic development

**Verified locally on 16 December 2026.** The [migration report](Phase1CMigrationReport.md) records the timeline and issues. Start with the [local Windows candidate](../out/Staging/Phase1C-RC/README.md) or the [verification results](Phase1CVerification.md).

**Approved 16 December 2026.** This is the decision record and implementation plan. The [verification ledger](Phase1CVerification.md) identifies the tested revision and residual risks. Start here after a handoff. The source baseline is the local tag `baseline-phase-1b` at `034d9f9`. Keep the integrated [Phase 1B report](Phase1B.md), its [local candidate](../build/Phase1B/RC/README.md) and the original `baseline-284`.

## Decisions

| Area | Agreed direction | Consequence |
| --- | --- | --- |
| Migration | Incremental, by responsibility | Move a coherent unit, update consumers, check it, then proceed. Isolate behavior changes from moves. |
| Targets | Independently selectable | Build dependencies automatically. A core developer can work without graphics, .NET or original art. Studio, Player and the headless tools each own a host. |
| Daily iteration | Incremental on demand | A trusted development launch checks the requested target. Installed kits and games run independently. No background watcher. |
| Storage | Controlled maintenance | Start with measured budgets and preview only. Future deletion requires verified ownership, bounded scope and an approved retention policy. |
| Engine releases | Semantic version, channel, build number and exact content fingerprint | Preserve historical labels. Release versions and roadmap phase numbers evolve independently. |
| Projects | Optional `Game.cosmicversion` beside the strict version 1 manifest | Never inject fields into older projects. A legacy project stays discoverable. |
| Selection | Pin the exact installation by default | Compatible patch selection and local development are explicit choices. Never pick the highest numbered folder. |
| Upgrades | Plan, review, migrate a separate copy and validate | Preserve originals, IDs, exports and recovery data. Test against private saves. Only accept a verified candidate intentionally. |

See the [build and storage design](Phase1CBuild.md) and [compatibility and Hub contract](Phase1CCompatibility.md). Examples in design sections describe the intended behavior. Use the verification ledger for availability.

## Ownership and dependencies

- **Engine** owns the C++23 runtime, simulation, platform, audio, animation, physics boundary, Vulkan renderer, content processing, scene and save formats, interop and public C# API. Preserve the 120 Hz clock. Game scripts depend on the public API.
- **Player** hosts the runtime, loads a selected game and owns offline recording. A demo may include Orbit. A standalone product must not require Orbit. Keep capture off the ordinary play path when disabled.
- **Studio** owns the desktop UI, viewport and editor interactions. The CLI, MCP transport and Studio use the same headless authoring services for commands, access checks, undo, play transitions, stale revisions and recovery. No second scene model.
- **Tools** owns the build entry point's implementation, importing, cooking, package assembly and verification. **Samples** owns games, reference data and game-specific simulation. Templates use the authoritative assets without introducing a runtime dependency on the games. Keep **Tests** selectable independently of sample executables.
- **Hub** selects installations and projects and launches a separate Studio process. Hub has a separate owner. Do not edit `Hub/` or run verification against its original projects.
- Host-specific compile definitions, marshalled layouts and binary identities matter. A shared filename such as `CosmicNative.dll` does not make Player, Studio and headless hosts interchangeable. Keep the public assembly names, script IDs, file formats and old launch paths compatible throughout the moves.

## Finding code after the move

Begin in the owning directory and use [the build guide](Phase1CBuild.md) to select the product. A project may use its old assembly name. For example, [Cosmic.Tools](../Tools/CommandLine/Cosmic.Tools.csproj) is still the CLI, and old stdio clients still work.

| Phase 1B source | Phase 1C location | Responsibility |
| --- | --- | --- |
| `Samples/Orbit/Film.*` | [Player/Recording](../Player/Recording/) | Recording and capture. The water surface shader code stays in the renderer. |
| `Samples/Common/Benchmark.*` | [Engine/Diagnostics](../Engine/Diagnostics/) | Shared frame measurement and diagnostics. |
| `Samples/Common/ManagedScene.hpp` and shared portions of `Samples/Lightwell/Gallery.*` | [Gallery bindings](../Engine/Content/GalleryBindings.hpp) and [procedural gallery](../Engine/Content/ProceduralGallery.cpp) | Content used by multiple clients. Lightwell keeps its board and rules. |
| `Engine/Managed` | [Engine/Interop](../Engine/Interop/) | Native script ABI, session, physics interaction, audio and save bindings. The Player-specific exceptions are below. |
| `Samples/Orbit/Player.cpp` and `Engine/Managed/PlayerScene*`, `PlayerStream*` | [Player/Native](../Player/Native/) | Native game host, scene access and streaming. |
| `Tools/Studio` | [Studio/Viewport](../Studio/Viewport/) | Native viewport, playback and drag previews. |
| `Managed/Cosmic` | [Engine/Scripting](../Engine/Scripting/) | Public C# API. |
| `Managed/Player` and `Managed/Studio` | [Player/Managed](../Player/Managed/) and [Studio/Editor](https://github.com/Cosmic-Canvas-Productions/CosmicEngine/tree/618496d8ef7be5a54ca1d06ffc0bc0d770ba2c1d/Studio/Editor) | Managed Player host and WPF editor. |
| `Managed/Tools` | [Tools/Authoring](../Tools/Authoring/), [Tools/CommandLine](../Tools/CommandLine/), [Tools/MCP](../Tools/MCP/) and [shared transport](../Tools/MCP/Transport/) | Share project operations and permissions. Expose one-shot commands and a dedicated MCP process. |
| `Managed/Tools/Templates` and the project and script inputs in `Tools/ManagedKit` | [Templates](../Templates/) | Template inputs for the selected installation. Kit launch scripts stay with the kit tooling. |
| `Managed/Checks`, `StateChecks`, `StudioChecks` and `TestAssets` | [Tests/Managed](../Tests/Managed/) | Managed checks and shared fixtures. |
| `Managed/Highline`, `MarbleRack`, `Meridian`, `Moonwake`, `Orbit`, `Relay` and `Switchyard` | [Samples/Games](../Samples/Games/) | Sample-specific data and scripts. [Starline](../Samples/Starline/) retains its editable project and recording workflow. |
| `Managed/Directory.Build.props` | [Cosmic.Managed.props](../Tools/Build/Cosmic.Managed.props) | Compiler settings, stable Release paths and output routing. Each owning subtree imports it through a local props file. |

Update source include paths, project references and build scripts using this map. Existing installed projects and exported games keep their own layout. A migration of source directories does not require opening or resaving a game. Use `git diff --name-status -M10% baseline-phase-1b da646bd` to inspect the local move history, including small rewritten project files. Git infers moves by similarity. Use the component split above when one source now has several owners.

## Delivery sequence

| Step | Work | Evidence required |
| --- | --- | --- |
| 1C.0 | Pin baseline, inventory protected files, dependencies and outputs | Verify references, free space and checksums |
| 1C.1–3 | Isolate output, unify commands and separate build, check and package operations | No writes to historical build paths, opt-in tests and packages |
| 1C.4–6 | Independent targets, pinned inputs, incremental behavior and storage reporting | Samples-off hosts, no-op rebuilds, controlled invalidation and cleanup preview |
| 1C.7 | First source relocation, Player recording | `player.film`, short capture, quota failure and disabled playback. The renderer water-film implementation stays separate. |
| 1C.8–9 | Separate shared diagnostics and procedural assets from games, then move Player, scripting, interop, Studio, tools, samples and checks by responsibility | Individual targets, SDK and template consumers, script API identity, human and MCP parity |
| 1C.10 | Version and installation metadata, project inspection, copy upgrades and Hub launch feedback | Legacy and future cases, consent, rejection paths, recovery and a validated copy |
| 1C.11 | Clean source build and integrated verification | Open, edit, save, reopen, play, export and record Starline. Run regression checks and compare timing, memory, output and preserved inputs. |

A failed check is investigated at the smallest affected step. Retain the failure record. Reuse earlier results only when their relevant inputs still match. Leave reference outputs unchanged. No blanket clean, reset, merge or publication. Record which revision produced a package separately from later documentation edits.

## Protected inputs and scope

Protect the **entire** historical `build/` tree in this workspace, including 137 snapshots, `core270`, 284, 285–287, preview kits, Phase 1A and Phase 1B. Preserve user projects, artwork including original Sponza, levels, exports, saves, recovery data, release candidates and Hub. `Recovery/Phase1A` and `D:\CosmicRecovery` share drive D. A local Git tag protects tracked history only.

Keep Lightwell, Sponza, Orbit, Meridian, Switchyard, Relay, Marble Rack, Balance, Highline, Moonwake, Sunspire and Starline. Compare test names, GPU labels and outputs as well as counts. The previous hardware results and open risks are in [Phase 1B](Phase1B.md#measurements).

The ECS evaluation belongs to Phase 2, major rendering work to Phase 5, and public distribution, authenticated release feeds, download management, signing, LTS commitments and new platforms to Phase 7. The launcher implementation stays independent. See the [roadmap](Roadmap.md).
