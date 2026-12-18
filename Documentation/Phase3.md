# Cosmic Studio · Phase 3 design notes

**17 December 2026 · Design in progress · Orbit Dark and Inspector 14 selected**

The owner selected **open-source Avalonia**, **a package-driven editor with a protected core**, **shared UI components and documents**, **hybrid layout** and **hybrid authoring with XML layout documents**. A developer should be able to write a C# tool once, use it locally, package it for a team and have it feel like part of Studio. A shared UI component should also work in a game when it uses portable features.

**Handoff status.** The owner wants the next implementation agent to deliver **all of Phase 3, from 3A through 3L**. Use the [full assignment and copyable prompt](Phase3Handoff.md#prompt-to-send). Report progress at each milestone, continue through integration and pause before Phase 4. Use [12 · Orbit Dark](StudioConcepts/MainWorkspace/Round4/12-Orbit-Dark.png) for the workspace and [14 · Component Stack](StudioConcepts/Inspector/14-Component-Stack-Refined.png) for its Inspector. This document records the design. Keep implementation evidence in `Documentation/Phase3Report.md`.

[Decisions](#decisions) · [Starting point](#starting-point) · [Game projects](#game-project-layout) · [Workspace](#workspace-and-visual-direction) · [Packages](#packages-and-extensions) · [Cosmic UI](#cosmic-ui-option-b) · [Performance](#performance-and-verification) · [Milestones](#proposed-milestones) · [Open decisions](#open-decisions)

## Decisions

These are the owner's choices. The remaining sections expand them into **proposals** unless they explicitly describe existing behavior. Keep the distinction when updating this document.

| Decision | Consequence for Studio |
| --- | --- |
| Open-source Avalonia | Use the MIT-licensed framework for the desktop frontend. Avoid mandatory subscriptions, paid controls and proprietary build tools. Windows first, with other desktop platforms in mind. |
| Maximum extensibility with a protected core | Developers can replace most tools through packages and scripts. Cosmic owns the application lifecycle and essential shell. The Play control stays in its designated location, regardless of layout or package. |
| Package-driven development | Provide a Package Manager. Official and third-party tools should use the same public extension mechanisms wherever practical. Future AI navigation is the example of an optional feature package. |
| C# editor scripting | After a successful compile, discover and register windows, inspectors and tools automatically. A developer can start with one project-local editor script. |
| Human and agent parity | Humans and authorized agents use the same underlying project operations. An agent can author a C# extension through authorized source editing. MCP does not need a separate system for constructing widgets or inspectors. |
| Professional workspace | Provide a persistent application menu, a focused default workspace and dockable, movable, floating tools. Settings, Scene and Game views must work across monitors. |
| Owner-led visual design | The owner directs the visual design and reviews generated concepts. Treat layout descriptions as functional requirements. Keep unapproved artwork exploratory. |
| **Cosmic UI Option B** | Share portable controls, reusable components and UI documents between Studio and games. Use Avalonia for desktop tools and Cosmic's native Vulkan path for games. Preview game UI using the game backend. |
| **Layout Option C · Hybrid** | Support anchors, pivots, offsets and absolute positioning alongside Flexbox-style rows and columns and grid layouts. Containers can nest and combine these modes in the same interface. See [hybrid layout](#hybrid-layout). |
| **Authoring Option C · Hybrid** | Support C# alone, human-readable UI documents and a visual designer. The text editor and designer edit the same document. Scripts can add behavior and dynamic elements. See [hybrid authoring](#hybrid-authoring). |
| **Document format Option A · XML** | Use XML for authored layouts and reusable components. The working extension is `.cui`. Keep the schema independent of Avalonia and retain the C#-only path. See [XML layout documents](#xml-layout-documents). |
| **Extension API Option C · Two levels of access** | Use Cosmic controls by default. Allow trusted editor extensions to opt into Avalonia controls within designated content areas. Cosmic retains control of the shell and Play controls. See [editor extension API](#editor-extension-api). |
| **Gameplay C# reload · Decision 3.2** | Default to **A · Defer until Stop**. Compile during Play and keep the running game on its current code. Prepare for **C · Live compatible changes** after Studio matures. See [reload during Play](#reload-during-play). |
| **Package scope · Decision 4.1 · Option C** | Use engine defaults, project dependencies and personal editor tools. Projects must build and export with user packages disabled. Embedded source belongs to the project. See [package scope](#package-scope). |
| **Package sources · Decision 4.2 · Option C** | Support direct installation and browsable catalogs in Phase 3. Developers can host their own registries independently of Cosmic. Stage online distribution separately. See [package sources and registries](#package-sources-and-registries). |
| **Dependency versions · Decision 4.3 · Option A** | One active version of each Cosmic package ID per project. Resolve compatible dependencies together and keep the working set intact on conflict. See [dependency versions and conflicts](#dependency-versions-and-conflicts). |
| **Competing editor tools · Decision 4.4 · Option C** | Allow different implementations of the same panel to run side by side. Support choices per panel, personal preferences and project defaults. Keep output-affecting choices at project level. See [competing editor tools](#competing-editor-tools). |
| **Package customization · Decision 4.5 · Option C** | Offer both an explicit project override that keeps the package ID and an independent fork with a new ID. Track the original release and protect local edits. See [embedded overrides and forks](#embedded-overrides-and-forks). |
| **Package trust · Decision 4.6 · Option C** | Inspect metadata as data. Run explicitly trusted integrations in process and suitable restricted tools in OS-isolated workers. Keep unapproved execution disabled. See [package trust and execution](#package-trust-and-execution). |
| **Game project layout · Decision 5.1 · Option B** | Use dedicated folders for content, gameplay scripts and editor tools. Let authors organize subfolders freely and opt into [feature packages](#game-project-layout) for self-contained systems. |
| **Version control · Decision 5.2 · Option C** | Cosmic owns file classification, portability checks and common version control interfaces. Optional [provider packages](#file-ownership-and-version-control) integrate repositories. Projects also work without a provider. |
| **Storage · Decision 5.3 · Option C** | Start with cleanup previews. Allow a one-time opt-in to bounded automatic cleanup for each managed cache location. Protect authored work, recovery and retained outputs. See [disk management and cleanup](#disk-management-and-cleanup). |
| **Personal preferences · Decision 5.4 · Option B** | Store personal preferences and per-checkout workspaces in a [local Studio profile](#personal-preferences-and-workspace-storage) outside the game. Keep project settings shared and allow deliberate export of portable preferences. |
| **Opening older projects · Decision 5.5 · Option B** | Add [read-only project inspection](#opening-older-projects-and-migration) to the compatibility report. Retain exact kit selection by default and reviewed upgrades to a separate copy. Opening a project never silently migrates it. |
| **Workspace · Decision 6.1 · Option C** | Use a [hybrid toolbar](#workspace-structure-and-command-placement). Keep the application menu and protected Play controls in the main window. Panel tools travel with their panels. Users can pin selected commands beside the protected controls. |
| **Menus and commands · Decision 6.2 · Option C** | Use a [central command registry](#application-menus-and-command-registration) and designated menu groups. Users can promote package submenus and create their own top-level menus from existing commands without code. |
| **Docking · Decision 6.3 · Option B** | Allow tabs, splits and further docking in [floating windows](#docking-and-floating-windows). Support independent Scene views and full-screen Game previews across displays. All windows share one project and simulation. |
| **Workspace presets · Decision 6.4 · Option C** | [Autosave a working layout](#workspace-presets-and-recovery) for each preset in each checkout. Update named presets explicitly. Support layout locking, optional package templates, portable presets, recovery and temporary agent workspaces. |
| **Shortcuts and command discovery · Decision 6.5 · Option C** | Combine [shared and context-specific shortcuts](#shortcuts-and-command-discovery), personal shortcut profiles, a command palette and extensible context menus. Reuse registered commands and protect input focus. Prepare for universal search. |
| **Notifications and activity · Decision 6.6 · Option C** | Combine a quiet status bar, on-demand [Activity panel](#notifications-and-activity) and selective alerts. Keep agent controls and the *Since last review* summary accessible. The default Orbit Dark workspace omits the Activity pane and permanent counters. |
| **Visual direction · Decision 7 · Option C** | Use [Orbit Dark](StudioConcepts/MainWorkspace/Round4/12-Orbit-Dark.png) for the main workspace. Keep hybrid density, neutral charcoal panels, white controls, a full-height Hierarchy and the Round 2 reference assignment workflow. |
| **Default Inspector · Decision 7** | Use [14 · Component Stack, refined](StudioConcepts/Inspector/14-Component-Stack-Refined.png) inside Orbit Dark. Keep search on demand, a selection lock, collapsible components, direct editing, typed references and a single searchable Add Component action. See [scope and alternatives](#inspector-concepts). |

### What Option B means

The same item card should load from the **same component definition** in an inventory editor and in a player's inventory. The architecture decision (B) and layout decision (C) answer different questions. Studio retains Avalonia, the game remains independent of it, and both support hybrid layout.

## Starting point

Use `D:\CosmicEngineNew`. [Phase 1B](Phase1B.md) unified game UI, recording and Starline. [Phase 1C](Phase1CMigrationReport.md) established build, installation and copy-upgrade workflows. [Phase 2](Phase2Report.md) completed local Windows verification at source revision `713bf80`. The [integration report](Phase2G.md) records 14 Windows stages, 152 native tests including 95 GPU cases, 23 Starline stages and 17 paired performance checks. These are historical comparison points, not Phase 3 results.

| Existing capability | Preserve during migration |
| --- | --- |
| [Studio](Studio.md) and [editor evidence](StudioEvidence.md) | The reported WPF host uses an offscreen native renderer and CPU image transfer. Retain the working host as a reference while evaluating the new one. Preserve virtualized hierarchy rows, stale-pick rejection, idle redraw suppression and correct lighting history when changing worlds. |
| [Projects](Projects.md), [drafts and recovery](https://github.com/Cosmic-Canvas-Productions/CosmicEngine/blob/618496d8ef7be5a54ca1d06ffc0bc0d770ba2c1d/Documentation/Studio.md#keep-unfinished-edits) | Preserve unsaved edits, external file conflict checks, undo, recovery, trusted source access and isolated play. A completed gizmo drag produces one edit. Cancel restores the original value. |
| [Scene ownership](Phase2E.md) and [C# persistence](Phase2F.md) | Cosmic owns scene identity, hierarchy, serialization, undo and publication. Games may use packed storage or private ECS modules. Keep transient handles out of saved documents. |
| [Game UI](GameUI.md) and [native canvas](Canvas.md) | Existing `IGameUI` scripts draw from committed simulation state after startup and fixed updates. Studio, player and MCP observe the same frame and gameplay actions. Preserve these scripts, especially [Starline](../Samples/Starline/README.md), during migration. |
| [Engine selection and upgrades](Phase1CCompatibility.md) | Match kit, API and content fingerprints. Different kits can display `0.1.0-dev.1`. Review a separate upgrade copy and retain the original installation, project and saves. |

Keep the engine-owned 120 Hz clock, validated scene commands and existing C++23, Vulkan, Slang and .NET 10 boundaries. Keep the independent Cosmic Hub workspace, Studio 224 installation, existing exports, original Sponza FBX and textures, editable projects, recovery sets and all historical snapshots intact. Some older `build/` folders contain authored material. Follow the [build and storage guide](Phase1CBuild.md) for generated output under `out/`.

## Game project layout

**Decision 5.1 · Option B confirmed 17 December 2026.** New games use dedicated folders for authored content, runtime scripts and editor tools. Authors choose how to organize subfolders. A project can start with ordinary files and adopt feature-oriented packages selectively. Keep existing projects usable in their current layout.

| Area | Default use |
| --- | --- |
| Project root | Preserve `Game.cosmicproject`, the optional `Game.cosmicversion` engine pin and existing C# project inputs. Keep project identity separate from package requirements. |
| `Assets/`, `Scenes/`, `Prefabs/` | Shared authored content, including art, audio, materials, UI documents, scenes and prefabs. Allow teams to organize subfolders by feature. Preserve existing default scene and catalog paths. |
| `Scripts/` | Runtime C# grouped as the author prefers, for example `Scripts/Inventory/`. |
| `Editor/` | Project-local inspectors, windows, commands and their resources. Keep these out of the player. A first custom inspector should need only a C# file. |
| `Packages/`, `ProjectSettings/` | Version-controlled dependencies, lockfile, embedded packages and shared project settings. Use an embedded package for reusable features that combine code, content and tools. |
| Personal state | Keep private layouts and preferences local. Keep trust grants and credentials outside the checkout. Preserve `UserData/` saves and recovery files independently of disposable caches. |
| Generated files and deliverables | Keep rebuildable [content caches](ContentCache.md) and compiler outputs in `Library/`, `bin/` and `obj/`. Treat `Builds/` as retained exports. Exclude these areas from ordinary content discovery. |

**Optional feature packages.** An inventory system can begin with `Scripts/Inventory/`, `Assets/UI/` and `Editor/Inventory/`. When useful, combine its runtime code, editor extensions, content, tests and documentation in an [embedded package](#package-scope) such as `Packages/com.mystudio.inventory/`. Preserve references and keep editor dependencies out of the player. A feature uses the existing package system. No package is required for a first script, custom Inspector or game.

**Project browser proposal.** Offer a physical folder view alongside filters by type, feature or package, favorites and user-defined collections. Organizing a virtual collection should leave file paths unchanged.

**Compatibility.** Follow the [existing project conventions](Projects.md#what-to-keep) for current games, including root C# files, custom build inputs and API references. Keep the [strict format 1 reader](Phase1CCompatibility.md#portable-project-requirements). Inspection must leave projects untouched. If a change requires migration, use the [reviewed copy upgrade](Phase1CCompatibility.md#copy-upgrade-and-recovery) with stable identities and a storage estimate. Do not silently relocate files or reinterpret an existing folder as executable editor code.

**Suggested exercise.** Build an inventory feature with a gameplay script, a shared `.cui` item card, a prefab and a custom Inspector. Locate all four through Studio and MCP. Move the feature into an embedded package in a test copy. Reopen from a fresh checkout, verify references and Inspector discovery, and check that both layouts produce equivalent gameplay without editor dependencies in the player. Compare with an unchanged [Starline](../Samples/Starline/README.md) checkout using its documented preparation process.

### File ownership and version control

**Decision 5.2 · Option C confirmed 17 December 2026.** Cosmic owns file classification, project portability checks and common interfaces for version control. Optional provider packages handle repository-specific operations. Project creation, editing, Play and export must remain available without a repository or provider.

| File role | Default treatment | Examples |
| --- | --- | --- |
| Shared project inputs | Version the files needed to recreate the game, including dependencies and configuration. | Project identity and engine pin when present, authored C# project files and custom build inputs, scripts, editor extensions, source assets, import recipes and IDs, scenes, prefabs, UI documents, shared settings, package manifest, lockfile and embedded source. |
| Rebuildable outputs | Leave out of source control when a documented restore or build can recreate them. | Content caches, compiled shaders, thumbnails, intermediate compiler files and downloaded packages recoverable from a locked origin. |
| Private state | Keep local and preserve independently of rebuildable caches. | Personal panel choices and layouts, play saves, pending recovery files and backups. Credentials and trust grants stay outside the checkout. |
| Published or retained outputs | Store deliberately as deliverables, separately from routine source commits and cache cleanup. | Exported players, recordings, release archives and reference captures. Track selected test fixtures when required by verification. |

**Existing examples.** Keep [`Assets/Game.library.json` and its source files](Models.md#file-ownership-and-recovery) together. The recipe preserves asset references. [`Library/Content.cosmiccache`](ContentCache.md) can be rebuilt. [Starline](../Samples/Starline/README.md#build-from-versioned-source) versions its generators and reference data, then prepares generated art, audio and API assemblies using the matching kit. A supplied binary or custom input with no verified restore path must remain accounted for.

**Project health.** Studio, CLI and authorized MCP clients should report missing inputs, machine-specific paths, unresolved dependencies and required personal tools. When a provider is present, flag generated outputs accidentally tracked and required files omitted from the repository. Respect existing rules. Unknown files require review. A file being ignored grants no authority to delete it.

**Provider proposals.** Prioritize Git and Git LFS, with Perforce and other providers possible later. Offer status, diffs, history, scoped ignore rules and locking where supported. Separate MCP permissions for inspection, staging, commits, branch changes, remote publication and destructive actions. A project health check must leave the repository unchanged.

**Suggested check.** Prepare a second checkout against the matched kit without personal extensions or pre-existing caches. Verify package restoration, asset references, scripts, Play and export. Change the local workspace layout and reopen the project. Shared files should remain unchanged. Omit a required source in a test copy and verify that the report identifies the missing file and its consumer.

### Disk management and cleanup

**Decision 5.3 · Option C confirmed 17 December 2026.** Studio starts with cleanup previews. Once ownership and recovery checks are verified, a developer may opt into bounded automatic cleanup for each managed cache location. Remember that choice locally and allow it to be revoked. Changing the cache location starts the new location in preview mode. This is a future Studio design decision. Existing cleanup tools and historical files remain unchanged.

**Existing boundaries.** The [build driver](Phase1CBuild.md#generated-files) currently previews eligible old build logs only. Its [Phase 1C allowance](Phase1CBuild.md#output-ownership) applied to engine development. Keep the [historical build tree and recovery sets](Phase1C.md#protected-inputs-and-scope) outside cleanup. The current [import cache](ContentCache.md#storage-and-trust) has a separate replaceable entry per project. Sharing derived assets requires a new validated design.

| Area | Proposed handling |
| --- | --- |
| Project working files | Keep mutable indexes, editor state needed for incremental work, compiler intermediates and the existing import cache local. Reuse compatible outputs. Protect active builds and the last working state. |
| Shared cache | Give each user a configurable local location for immutable verified package downloads and, after validation, compatible derived assets and shaders. Count physical storage once across projects. Keep private projects separated where sharing is inappropriate. |
| Temporary work | Record the owner and identity of each import, staging, build or preview job. Release known scratch after completion. Review interrupted work before treating it as disposable. Preserve failure evidence. |
| Protected data | Exclude authored files, source art, embedded packages, installed kits, saves, recovery, snapshots, exports, recordings, release candidates and unknown files. A directory name, age or ignore rule never establishes ownership. |

**Sharing and performance.** Match source bytes, dependencies, import options, tool versions, format and target. Include device and driver compatibility where relevant. Keep stable project references in the project. Publish only verified complete entries, coordinate concurrent readers and writers, and pin dependencies needed for offline use. Avoid repeated whole-drive scans and keep heavy maintenance away from interactive work, Play and profiling.

**Budgets and free space.** Show occupied, shared, pinned and actually reclaimable bytes in a Storage Manager. Preview peak additional space per affected drive before a large import, build, recording or export, including temporary copies and concurrent reservations. Keep a configurable reserve for saves and recovery. Warn early, recheck while writing and pause or decline work that cannot fit. Offer an alternate destination. Do not silently remove other data to finish a job.

**Automatic cleanup after opt-in.** Prefer infrequently used entries that are inexpensive to replace. Recheck ownership, fingerprints, resolved paths, pins, active use and availability of regeneration inputs immediately before removal. Skip changed, linked, unrecognized or irreplaceable files. If eligible entries run out, report the shortfall and stop caching optional results. Log actual reclaimed space. Keep reporting available independently of cleanup permission in Studio, CLI and MCP.

**Illustrative limits only.** A 100 GiB cache might begin trimming at 90 GiB, aim for 75 GiB and maintain 20 GiB of free space on the drive. These figures are examples for testing. Set defaults after measuring real projects, disk pressure and regeneration costs.

**Proposed checks.** Start with previews in disposable fixtures. Test opt-in, revocation and changing the cache location. Simulate a full drive, an interrupted import, two editors sharing a package, an offline project and a changed file between preview and execution. Verify no protected bytes change. Measure cache hits, rebuild time, input latency, peak storage and bytes reclaimed.

### Personal preferences and workspace storage

**Decision 5.4 · Option B confirmed 17 December 2026.** Store personal preferences and workspace state in the developer's local Studio profile outside the project. Identify each checkout by project ID and canonical path. Opening a game or rearranging the workspace must leave shared project files unchanged. Profile paths, formats and settings categories remain implementation proposals.

| Scope | Examples | Behavior |
| --- | --- | --- |
| Personal defaults | Editor theme, editor shortcuts, text size, navigation sensitivity | Apply across projects for this user. Allow deliberate export of selected preferences. |
| Workspace for this checkout | Open tabs, dock positions, floating windows, selected panel implementations, local favorites and Scene camera bookmarks | Restore independently for each copy. Remember [per-panel overrides](#competing-editor-tools) separately from defaults. |
| Shared project settings | Gameplay input bindings, importer selections, build profiles and approved shared tool defaults | Keep in version control. Local presentation preferences cannot change the exported game. Preserve existing scene and asset settings in their owning documents. |
| Machine and security state | Cache locations, cleanup consent, trusted workspaces, credentials and MCP grants | Keep outside project files and portable presets. Importing preferences cannot grant access or enable cleanup. |

**Copies and moves.** [Hub distinguishes copies by project ID and canonical path](Phase1CCompatibility.md#copy-upgrade-and-recovery). Apply the same distinction to Studio workspace lookup. Two checkouts of Starline may share an ID and use different layouts. After a move, offer to reuse a previous layout explicitly. Keep Hub's installation and recent-project records separate from Studio's workspace data.

**Sharing and recovery.** Offer explicit export of selected preferences, shortcuts and layouts with panel types, preferred implementations and relative docking positions. Omit machine paths, absolute monitor coordinates, open document history, credentials, trust grants, MCP permissions and cleanup consent. Import as an optional preset. Keep missing extensions disabled, recover inaccessible windows and let a developer reset one workspace without clearing other projects, drafts or saved games.

**Agent workspaces.** Give an authorized agent a [temporary workspace](#workspace-presets-and-recovery) so inspection and captures leave the developer's saved and working layouts intact. A temporary workspace grants no additional access to the project.

**Proposed interaction.** Let packages contribute searchable settings pages within their permitted scopes.

**Suggested check.** Open two copies of one game, configure different layouts and close both. Reopen with one monitor disconnected. Verify each workspace restores independently, no shared file changes and no permission transfers. Confirm an authorized agent can inspect a panel without overwriting the human's saved layout.

### Opening older projects and migration

**Decision 5.5 · Option B confirmed 17 December 2026.** Studio will offer a compatibility report and read-only inspection when normal opening is blocked or the developer wants to review an unfamiliar project first. Retain the [approved Phase 1C policies](Phase1C.md#decisions). Opening a project never silently upgrades it or changes its engine association.

**Existing evidence.** The [Phase 2G compatibility checks](Phase2G.md#project-and-player-compatibility) tested two kits with the same displayed version and different content identities. The project required migration between them. A separate Starline upgrade preserved all 61 original files and reproduced the 315 transforms, UI and stereo output at tick 6,420. These results cover the tested kits and games. The [existing copy upgrader](Phase1CCompatibility.md#reviewed-execution) updates the scripting API and engine pin for supported content. Rewriting arbitrary scripts, assets, packages or saves requires separate support.

| Situation | Studio and Hub behavior |
| --- | --- |
| Matching installation available | Use the verified pin by default, then apply trust checks. A newer installation alone changes nothing. [Validated patch selection](Phase1CCompatibility.md#project-sidecar) requires explicit opt-in. |
| Legacy project without `Game.cosmicversion` | Inspect actual requirements using a trusted reader. Explain compatible choices without guessing the original version or writing a pin on open. |
| Missing kit, package or feature | Identify the exact missing requirement and the affected operations. Offer to locate the kit or restore a known dependency. Allow unaffected operations where compatibility and trust checks permit them. |
| Persistent conversion required | Show the reviewed upgrade plan and a fresh destination. Keep the source, original association, exports and recovery data intact. |
| Newer or unsupported data | Explain which reader or conversion is missing. Show only recognized metadata. Preserve unknown data and block unsafe writes, downgrades and execution. |

**Read-only inspection.** Show recognized scene hierarchies, asset inventories, project settings, package dependencies, missing references and engine requirements. Explain blockers separately for Edit, Play, Export, Record and MCP. Mark unknown or unavailable information explicitly. Use bounded readers without compiling, loading project extensions, running importers or writing project files. Keep the read-only state visible throughout the view. Report gameplay compatibility only when separately verified. [Hub](Phase1CCompatibility.md#hub-integration-boundary) handles installation selection and launch. The engine's tools own compatibility and conversion.

**Upgrade workflow.** Use the [reviewed copy procedure](Phase1CCompatibility.md#copy-upgrade-and-recovery). Preview exact changes, compatibility gaps, peak space and validation scope. Recheck the reviewed inputs before staging and publication. Preserve project, scene, script and asset identities. Validate the candidate with the target kit and private save slots. Report passed, failed and untested checks separately. Keep [save conversion](Phase2F.md#saved-components) explicit. Publish only a validated copy, then let the user decide whether to adopt it. Reopen the original with its pinned kit for rollback. Edits made in the upgraded copy stay there.

**Suggested checks.** Exercise a legacy unpinned project, two kits sharing a version label, a missing package, a future scene format and a changed source after review. Cancel an upgrade and force validation failure in a disposable copy. Verify original hashes, association, saves and workspace separation. Repeat Starline's reference run for a supported upgrade.

## Workspace and visual direction

### Workspace structure and command placement

**Decision 6.1 · Option C confirmed 17 December 2026.** Combine a persistent application menu and global toolbar with panel-specific controls. Keep Play/Stop, Pause and Step in a protected central group. Developers can pin eligible commands on either side. Panel controls travel with the panel when it floats or moves to another monitor. See [Orbit Dark](#visual-identity-and-concept-preparation) for the selected visual direction.

**Starting layout.** Open with Hierarchy on the left, Scene and Game as central tabs, Inspector on the right, and Project and Console sharing a lower dock. Start with Scene and Project visible. Let users open specialized tools on demand. A new package can register commands without opening panels or occupying the toolbar automatically.

| Area | Proposed interaction |
| --- | --- |
| Application menu | Persistent top bar. See [application menus and command registration](#application-menus-and-command-registration) for proposed headings and extension rules. |
| Main toolbar | Reserve a stable central area for Play/Stop, Pause and Step. Place user-selected shortcuts on either side. Move excess contributions into overflow without shifting Play. Retain keyboard access on narrow windows. |
| Panel tools | Keep transform mode, snapping and camera controls with Scene. Keep aspect ratio, display target and preview scale with Game. Carry each panel's controls and state into its floating window. |
| Status | Show mode, project and save state. Keep read-only and Play states unmistakable. Surface actionable issues when needed. Open [background and agent details](#notifications-and-activity) on demand. |
| Workspace | Drag tabs between groups, split horizontally or vertically, float, redock, maximize, close, reopen and restore. Allow multiple Scene views and independently locked inspectors. Save each panel's [implementation choice](#competing-editor-tools) with its layout. |
| Settings | Preferences and Project Settings open as movable tools that can dock or float. Use modal prompts for decisions that genuinely block an operation. |
| Layouts | Automatically remember each [working layout](#workspace-presets-and-recovery). Save changes to a named preset explicitly. Keep personal window coordinates separate from project data. |
| Recovery | Restore default panels, reset the workspace, disable extensions and reach the Package Manager even after a broken layout or missing package. |

**Command targeting proposal.** A pinned view command names the panel it will affect. Retain that target when the toolbar receives focus. If several views qualify and no target is clear, offer a chooser. Disable unavailable actions with a reason. Menu entries, buttons, shortcuts and authorized MCP requests share command validation. Agents can target a panel by instance ID without moving the user's focus.

**Multiple displays.** Keep one simulation across [fully dockable windows](#docking-and-floating-windows). The protected controls stay in the main window.

**Suggested exercise.** Float Game on a second monitor and change its preview scale there. Open two Scene views and pin a camera command. Verify it affects the intended view only. Resize the main window and enable a package with many actions. Play must stay in its reserved position. Confirm the layout remains recoverable after unplugging the second display.

**Visual concepts.** The owner selected [Orbit Dark](#visual-identity-and-concept-preparation). Use that frame for the shell and refine individual tools in the same visual language. Exact typography, dimensions and control states remain open.

### Application menus and command registration

**Decision 6.2 · Option C confirmed 17 December 2026.** Studio owns a central command registry and the standard application menu. Packages and project scripts can contribute commands to relevant menu groups. Users decide which package submenus to promote to the top bar and can create their own top-level menus without writing code. Installing a package must not add a top-level heading automatically.

**Personal menus.** Let the developer create a menu such as *My Tools*, add existing commands from multiple packages, group and reorder entries, rename the menu or remove it. Store these choices with the [local workspace](#personal-preferences-and-workspace-storage) using stable command IDs. Removing a menu leaves its commands registered. Preserve missing command references for repair without executing a same-named substitute. Menu customization never changes permissions.

| Proposed heading | Purpose | Example contribution |
| --- | --- | --- |
| File | Project and document operations | Export a selected document in another format |
| Edit | Undo, redo, selection, Preferences and Project Settings | Align selected objects |
| Assets | Import, create and process project assets | Generate collision geometry from a mesh |
| Create | Add objects to the current scene | Create a navigation volume |
| Tools | Specialized workflows and package submenus | Navigation → Bake Selected |
| Build | Build profiles, validation and exports | Validate resources for a target platform |
| Window | Open panels, manage layouts and restore the workspace | Open the Navigation panel |
| Help | Documentation, support and diagnostics | Open package documentation |

**Protected operations.** Studio owns the standard menu groups, reserved command IDs and routes to Save, Undo/Redo, Play/Stop, permissions, package repair and layout reset. Contributions can use designated groups and supply compatible document handlers through public interfaces. An extension cannot hide, relabel or replace the host's essential commands through registration. Preserve repair and recovery when all optional packages are disabled.

**Register once.** A project-local C# script or package declares an owner, stable command ID, label, typed arguments, target context, availability, execution handler and any required permissions. Discover registrations after successful compilation and trust checks. Keep placement separate from identity. Menus, context menus, toolbar pins, shortcuts and command search can all reference the same ID. Moving a command or translating its label preserves user bindings.

**Activation and performance.** Validate registrations as a set before publishing them. Reject collisions on reserved or duplicate IDs and name both owners. Distinguish identical labels from different providers. Order contributions by group and stable identity when no explicit order exists. Build the lookup index on registration changes. Refresh availability when relevant state changes. Avoid scanning assemblies or invoking every extension on each frame. Replace retiring registrations together and preserve unavailable user pins for repair.

**Invocation.** Reuse [Studio's validated operations](StudioEvidence.md#who-owns-each-operation). Give a disabled command a reason. Check the caller, target document, selection, view, revision and Play state as applicable when invoked. A scene edit uses its existing undo transaction. Long operations can report progress and support cancellation before publication. Expose a command to MCP only through explicit registration and authorization, with structured arguments and results. A visible menu entry alone grants no agent access.

**Suggested exercise.** Register a navigation test command in Tools and the scene selection menu. Promote its submenu and add the command to a personal top-level menu alongside another package's command. Pin it, change its label, reload the package and verify each entry reaches the same operation exactly once. Reject stale targets and unauthorized MCP calls. Disable the package and check that its actions become unavailable without losing the personal menu or affecting the other package. Restore the package and check for duplicate entries.

### Docking and floating windows

**Decision 6.3 · Option B confirmed 17 December 2026.** Every floating workspace window can host tabs, splits and further docking. A developer can keep independent Scene views on one monitor and a full-screen Game preview on another. Scene, Game, settings and other tools can move between windows without restarting the session. The docking library and viewport presentation technology remain open under item 8.

**Window ownership.** The main window hosts the application menu and protected Play controls. Secondary windows can be moved, resized, snapped, maximized or minimized independently. All share the same project, command registry, undo history and Play session. A floating group keeps its local toolbars. By default, closing a secondary window returns its panels to the main workspace. Closing an individual tab follows the panel's own draft and close rules.

| Action | Proposed result |
| --- | --- |
| Drag a tab or group handle | Preview the drop area before changing the layout. Center adds tabs, edges split the target, outer edges split the window and dropping outside floats the selection. Escape cancels. |
| Move a panel | Keep its identity, implementation, view state, selection lock and drafts. Moving Game during Play preserves the running session. Opening a second instance is a separate action. |
| Maximize a panel | Temporarily fill its own window's workspace. Restore the previous splits and sizes on exit. Allow a full-screen Game preview on one display while the main editor stays usable. |
| Use the keyboard | Offer Move to Window, Move to Display, Split, Float, Dock Back and Bring All Windows Back through commands. Keep an escape route from captured input and full-screen preview. |

**Views and input.** Scene views own independent cameras, grids, display options and gizmo settings. Game views may use different preview sizes, aspect ratios and display targets while observing one simulation. Only the focused Game view receives gameplay input. Release capture and clear held actions on focus loss or display removal. Clicking a field in another panel must never send typing to the game. Keep the simulation running by default with a visible running state and a way to reopen Game if its last tab closes. An optional pause on focus loss remains a proposal.

**Display changes.** Place windows inside the usable screen area, accounting for different scaling factors and monitor positions. On disconnect, recover intact groups on a visible display, preserve the prior arrangement and offer restoration on reconnect. Do not overwrite a newer manual rearrangement. Keep a recovery command available even when a window is off screen.

**Performance and acceptance.** Preserve [independent simulation timing](StudioEvidence.md#editor-frame-pacing). Pace visible views independently, bound queued frames and avoid rendering hidden views. Reuse an identical game frame where practical. In a proposed test, move a running Game view between a 100% scale, 60 Hz display and a 150% scale, 144 Hz display. Dock Console beneath it, resize, maximize and restore, disconnect during input capture and reconnect. Verify accurate picking, no stuck input, no duplicate ticks and no lost drafts. Measure frame pacing, resize stalls, CPU/GPU cost and memory after repeated moves.

### Workspace presets and recovery

**Decision 6.4 · Option C confirmed 17 December 2026.** Studio automatically remembers a separate working layout for each preset in each checkout. Switching workspaces or restarting restores that working layout. Only an explicit save changes a named preset. Support layout locking, optional package templates, portable presets, layout recovery and temporary agent workspaces. Follow the [local profile and export rules](#personal-preferences-and-workspace-storage).

**Working example.** Start with General, choose *Save As* to create *My Level Design*, and dock Game above Console on a second display. Show *My Level Design · Modified*. Switching to Programming and back, or restarting Studio, restores that arrangement. *Update Preset* makes it the new saved version. *Revert to Preset* restores the saved version and offers to undo the layout change without touching scene undo.

| Scope | What it remembers |
| --- | --- |
| Named preset | Panel types, tab order, split ratios, floating groups and whether each panel follows the default implementation or selects a specific provider. Built-in and package templates are read-only. Use *Save As* to create a personal copy. Only *Update Preset* changes a saved personal layout. |
| Working layout | Automatically remember the latest arrangement for this checkout and preset, including local display placement, active tabs and per-view state. Keep the previous display arrangement available after a temporary disconnect. Save after completed interactions, avoiding writes on every drag event or frame. |
| Independent state | Keep documents, drafts, selection, scene undo and the Play session alive across layout changes. Personal menus, shortcuts, toolbar pins and theme survive switching and layout reset. The protected Play controls always stay in place. |

**Customization.** Offer a workspace selector with Save As, Update Preset, Rename, Revert to Preset and Lock Layout. Mark a layout modified only when its saved properties differ. Flying a Scene camera or selecting a tab should never trigger that indicator. Locking prevents accidental moves, resizes and splits while leaving commands and recovery usable. Candidate presets include General, Level Design, Programming, Materials, Animation, UI Design and Performance. The names and exact command placement are proposals.

**Sharing.** Packages may offer optional layouts through the selector. Installing a package never rearranges the user's windows. Preview a portable import before saving a personal copy. Map relative groups onto available screens without installing tools or granting permissions. Updating a preset leaves another checkout's working layout intact.

**Agent workspaces.** An authorized agent can open tools, configure views and take captures in a temporary layout. Discard that layout on completion without changing the developer's focus, personal menus, presets or working layouts. Project edits remain subject to normal permissions, validation and undo.

**Performance proposal.** Save layout metadata after changes settle. Reuse compatible panels when switching, initialize expensive views on demand and suspend rendering for hidden views. Bound local recovery history and measure switch latency, disk writes and memory across repeated switches.

**Recovery in order of impact.**

1. Reopen a closed panel or bring off-screen groups back. For a missing provider, use the [panel fallback rules](#competing-editor-tools) or show a repair placeholder and retain the original choice.
2. Let the user revert just the active layout. Validate the next arrangement before applying it. Preserve drafts or defer the switch. Release input capture if the focused Game view disappears.
3. Keep the last working layout until its replacement has saved and opened successfully. Offer that copy after a failed restore or interrupted write. Never overwrite a saved preset with a recovery layout.
4. Allow the user to reset only this checkout's workspace. If normal startup fails, offer safe mode with the built-in layout and optional extensions disabled.

**Suggested exercise.** Customize a two-monitor layout in one copy of Starline, switch presets during Play and return. Reopen with one display and a panel provider missing. Simulate an interrupted layout save, restore the previous working layout, then reconnect the display. Verify drafts, input focus, panel identities, custom menus and saved presets. Check that the other checkout, project files and permissions are unchanged.

### Shortcuts and command discovery

**Decision 6.5 · Option C confirmed 17 December 2026.** Combine common editor shortcuts with bindings scoped to the focused tool. Personal shortcut profiles, a keyboard-accessible command palette and extensible context menus use the [central command registry](#application-menus-and-command-registration). Keep target validation, permissions and undo consistent across entry points. The keys below are illustrative.

**Who receives a key.** Follow keyboard focus across docked and floating windows. Hover alone never redirects a key. Give each press one owner. A disabled local action must never fall through to an unrelated edit elsewhere.

| Focus or mode | Proposed behavior |
| --- | --- |
| Captured Game view | Route ordinary keys to gameplay. Reserve a visible, host-owned way to release capture, such as Shift+Esc. Clear held input on release. Keep Esc available to the game. |
| Text field, rename operation or dialog | Respect text composition, clipboard operations and local undo. Delete edits the text. A modal dialog keeps input within the dialog. |
| Scene or graph | F could frame the selected objects in the focused Scene view or selected nodes in a graph. A second view on another monitor stays unchanged. |
| Editor workspace | Shared commands such as Save and Open Command Palette work across eligible panels. Resolve document operations against their intended document. Ask for a target if several qualify and the choice is unclear. |

**Shortcut manager.** Create, duplicate, import and export [personal profiles](#personal-preferences-and-workspace-storage). Search by action or record a key combination to see its owners, scopes and conflicts. Support multiple shortcuts per command, rebinding, removal and reset by command or profile. Store bindings by stable command ID. Permit reuse in mutually exclusive contexts. Show overlapping assignments before applying a change. Package suggestions cannot displace existing bindings or claim protected controls. Preserve a missing package's personal bindings for repair. Editor shortcuts and game input bindings stay separate.

**Command palette.** Open in the active window, for example with Ctrl+Shift+P. Retain the originating panel, document and selection while typing. Support fuzzy matching on command names, aliases and package names. Show recent commands, rank relevant actions first and allow a wider search. Show the effective shortcut, provider, target and reason for a disabled action. Let users assign a shortcut, pin a command or add it to a personal menu from the result. Enter invokes the selected command once. Escape returns focus without acting.

**Future search.** Allow the search system to accommodate assets, scene objects, settings, documentation and packages later. The initial palette focuses on commands. The timing and scope of other search categories remain open.

**Context menus.** Open by right-click or keyboard, for example Shift+F10. A selected item represents its selection. An unselected item targets only that item. Empty space offers actions for the containing view. Label bulk actions with their count. Let packages contribute relevant actions to designated groups using the same command IDs, shortcuts and validation. If a target or provider changes while a menu or palette is open, revalidate and reject stale edits. Never redirect an action to a new selection silently.

**Performance and acceptance.** Index bindings by key and context when registrations or preferences change. Filter indexed metadata as the user types. Avoid invoking every package on a keystroke. Measure lookup and search latency with thousands of commands and repeated package reloads. Exercise two floating views, text input with multiple keyboard layouts, game capture, conflicting package shortcuts and a provider reload while a menu is open. Invoke the same edit by shortcut, palette and context menu in separate trials. Verify the same target, permission check and single undo step. An authorized MCP request uses the underlying operation with explicit targets and no simulated keystrokes.

### Notifications and activity

**Decision 6.6 · Option C confirmed 17 December 2026.** Combine a quiet status bar, a dockable Activity panel and selective alerts. Use a shared service for resource-aware scheduling, accurate progress, cancellation and recovery across Studio and packages. Include a dedicated agent view, session controls, bounded history and a *Since last review* summary. Exact names, placement, scheduling limits and retention periods remain open.

**What needs attention.** Give each operation one record that the status bar, panel, notifications and authorized clients can reference. The Console keeps detailed diagnostics. Activity answers who started a task, what it changed and what the user can do next.

| Example | Proposed presentation |
| --- | --- |
| Importing assets, indexing or inspecting the scene | Show a compact count and current stage. Group related work by operation. Avoid a popup per asset or MCP call. |
| Gameplay scripts compiled during Play | Show *Compiled · applies after Stop* in accordance with [Decision 3.2](#reload-during-play). Keep the running game on its current code. |
| A requested export finishes | Offer a brief message with *Open Folder*. Preserve the result in Activity after dismissal. |
| Compiler errors or a failed import | Group repeated errors. Keep an issue visible with a direct route to the source, affected asset or log. |
| A stale edit, missing permission or low disk space | Explain the blocker, keep the affected work from proceeding and offer an appropriate review or recovery action. Other safe work can continue. |

**Interaction.** Orbit Dark leaves the main workspace free of Activity cards, progress rings and permanent task or agent counters. Retain the previously agreed monitoring and permission controls on demand. Let users open, dock or float Activity and filter it by running work, items needing attention, agents and recent history. Allow the agent view to detach. Quiet mode suppresses routine alerts during Play or recording. Keep failures and pending decisions visible without taking keyboard focus or drawing over the Game output. Reserve modal prompts for decisions that genuinely block the current interaction. Dismissing a message never approves a request, cancels work or resolves a failure.

**Progress and cancellation.** Show the initiator, current stage, elapsed time, last update and any reason for waiting. Use completed units when the total is known. For an unknown duration show the stage and elapsed time. The [existing export flow](Export.md#from-studio) has five stages. Display *Verifying candidate · step 4 of 5* without implying 80% of the time has elapsed. Show Cancel during preparation, show *Cancelling* until confirmed and explain when final publication cannot be interrupted. Offer Pause, Resume or Retry only if supported and safe. Recheck inputs and permissions before retrying. Distinguish cancellation, failure, interruption and any already committed effects.

**Background work.** Give each job a stable ID, an owner, a target revision when relevant and a link to its parent task. Bound CPU, GPU, memory, disk and network use across concurrent jobs. Defer lower-priority work during interactive editing or Play and honor [disk reservations](#disk-management-and-cleanup). Stage changes, check for conflicts before publication and protect the previous working result on failure. After a crash reconcile interrupted jobs before offering recovery. Packages can report their own work through the same service. Studio owns attribution, permission prompts and final outcomes.

**Scheduling proposals.** Evaluate Balanced, Interactive, Throughput, Play Mode and Custom profiles under measured workloads. Show an estimated time only when supported by meaningful data. Keep resource limits independent of presentation preferences.

**Agent activity.** Show the [connected MCP session](https://github.com/Cosmic-Canvas-Productions/CosmicEngine/blob/618496d8ef7be5a54ca1d06ffc0bc0d770ba2c1d/Documentation/Studio.md#work-with-an-agent), effective permissions and observed operations. Group routine reads and distinguish proposed, applied, saved, denied and failed changes. Show affected objects or files, before and after values where available, and links to the relevant transaction or result. Label client-supplied descriptions separately from host-verified outcomes. Treat changes made outside Studio as external unless the source can be established.

**Since last review.** When the user returns, summarize completed work, files and objects changed, checks run, unresolved failures, work still running and decisions waiting for them. Link each count to its records. Keep an explicit review marker per checkout. A brief notification or opening a log must never mark pending requests resolved. If history has expired, show the available time range.

**Agent controls.** Let the user stop new requests from one session, cancel eligible jobs, revoke access or disconnect. Keep already applied changes visible. Offer Undo only when the transaction supports it and the current history permits it. Preserve human drafts and intervening edits. Permission requests must identify the caller, action and target. Existing [source editing](Projects.md#edit-code-through-mcp) and [export](Export.md#from-an-mcp-client) permissions remain separate. A notification grants no access.

**Performance and retention.** Coalesce frequent progress updates, preserve final outcomes and unresolved issues, and bound local history by age and size. Keep credentials and raw tool payloads out of summaries. Measure input latency, frame pacing, memory and disk growth under sustained activity. Markdown export of review summaries remains a proposal.

**Suggested exercise.** Compile a script during Play and verify activation stays pending until Stop. In Edit mode, import a large batch and have an agent attempt an edit after the human changes its target. Verify one grouped import and a visible conflict with no lost draft. Cancel an export during preparation, then test final publication and disconnect a client. Compare the return summary with the actual changes and check outcomes.

### Visual identity and concept preparation

**Decision 7 · Option C confirmed 17 December 2026.** The owner selected **Orbit Dark** as the visual reference for Cosmic Studio. Use hybrid density. Keep tree rows, property fields, lists and repeated data compact. Give the primary controls, scene, settings groups and important decisions more room. Exact typography, numeric color values, icon assets and measurements remain open.

**Round 4 · Selected workspace.** Use [12 · Orbit Dark](StudioConcepts/MainWorkspace/Round4/12-Orbit-Dark.png) for the main window and [13 · Audio reference picker](StudioConcepts/MainWorkspace/Round4/13-Orbit-Dark-Audio-Picker.png) as a focus and selection study. [The gallery](StudioConcepts/MainWorkspace/Round4/README.md) records the prompts. Keep the white orbit mark, centered playback controls, full-height Hierarchy, compact component Inspector and material shelf below Scene. Keep Activity out of the default workspace. Use [the selected Inspector](#inspector-concepts) for details inside the right panel wherever the two images differ.

**Round 3 · Reviewed.** The owner preferred [10 · Orbit](StudioConcepts/MainWorkspace/Round3/10-Orbit.png) from the [workspace comparison](StudioConcepts/MainWorkspace/Round3/README.md). The visible Activity area and teal palette were rejected. Round 4 supersedes these treatments.

**Round 2 · Inspector direction retained.** The owner liked the [component Inspector and assignment studies](StudioConcepts/MainWorkspace/Round2/README.md) and found the surrounding editor too similar to Unity. Keep the compact collapsible stack, aligned property rows and direct edits. [05 · Material drop](StudioConcepts/MainWorkspace/Round2/05-Sponza-Material.png), [06 · Select Transform](StudioConcepts/MainWorkspace/Round2/06-Select-Transform.png) and [07 · Add Component](StudioConcepts/MainWorkspace/Round2/07-Add-Component.png) remain interaction references. Develop the surrounding shell independently.

**Inspector behavior.** Drag a compatible object from Hierarchy or an asset from Project into a typed reference field, or use the small circle to search compatible results as in [Unity's reference workflow](https://docs.unity3d.com/6000.0/Documentation/Manual/InspectorReferences.html). Show a clear drop highlight and the assigned name and type. Preserve the prior value on cancellation, an invalid drop or a stale target. Reserve searchable *Add Component* for attaching a component or script. Ordinary reference edits should need no separate Apply or Attach step. Keep draft protection, validation and undo.

**Round 1 · Superseded.** The owner found [the three earlier alternatives](StudioConcepts/MainWorkspace/README.md) too close to the [old Studio layout](Studio.png). Round 2 uses the [Relay](Relay.png) and [evening Sponza](Sponza-Evening.png) renders without carrying over the old editor chrome. Sample properties in the new images illustrate interactions. They do not change game data or define the engine's component catalog.

**Visual language.** Use neutral charcoal surfaces, darker inset fields, slightly lighter component headers, white emphasis and gray secondary text. Mark focused fields with a thin white outline. Show selection with a gray fill and white edge. Keep natural scene and material colors, object outlines and functional axis colors. Distinguish state by shape and text as well as color.

| Area | Orbit Dark workspace reference |
| --- | --- |
| Top | Project identity, application menu, protected central Play/Stop, Pause and Step group, a few optional pins and a workspace selector. Keep room for custom menus and overflow. |
| Left | Hierarchy search, expanded and collapsed branches, icons, indentation and a selected row. |
| Center | Active Scene and inactive Game tabs, the Scene toolbar, the render, selection handles and a small orientation indicator. |
| Right | [Inspector 14](StudioConcepts/Inspector/14-Component-Stack-Refined.png) with header search and lock, object name, collapsible components, direct editors, typed reference slots and a searchable Add Component action. |
| Lower dock and status | Project active below Scene, Console available on demand. Show the current mode, scene and save state. Keep the Hierarchy full height. |

**Optional drawing guide.** At 1920 × 1080 logical units and 100% scale, try a 32-unit menu strip, 44-unit toolbar, 980-unit workspace and 24-unit status bar. Divide the workspace into widths of 280, 1280 and 360. The center can fit 60 units of tabs and tools, a 1280 × 720 image and a 200-unit lower dock. Count dividers inside these measurements. These numbers only help start a drawing. The implemented layout must resize, dock, float and respect display scale.

**Concept handoff.** Keep each generated image at its native size together with its prompt, input references and review status. The owner may annotate a PNG or supply an additional sketch. Record intentional details, placeholders and unresolved choices. Explain behavior when the window narrows, including how Play stays centered on the main window as the Inspector widens and excess pins move into overflow. Treat generated wording, values, shortcut labels and icon counts as illustrative. The approved behavior in these notes takes precedence.

**Screen order.** The workspace and default Inspector are selected. The next proposed visual review is the Project browser, followed by menus and command palette, Play state, docking and floating tools, Preferences and Project Settings, Package Manager, on-demand Activity and agents, Console and diagnostics, then specialized editors. Keep this visual review order separate from the [engineering milestones](#proposed-milestones).

1. Reuse the same frame to show Play and Pause. Keep the controls fixed. Make state legible through text or shape as well as color. Try a narrow window with a long project name and an extra package menu.
2. Draw a close-up of one tab, tree row, icon button and numeric field. Show relevant normal, hover, pressed, selected, focused, disabled and invalid states. Include a keyboard focus ring and a long label. Check the sizes at normal viewing scale.
3. Show a floating tool, docking preview, settings panel and one activity alert or agent review. Use a package tool such as Navigation to prove a new panel can fit the same visual language. Later concepts can cover the content browser, Package Manager, project creation, Console and profiler.

**Handoff for implementation agents.** For each approved reference, record its revision, intended window size, display scale and state. Separate owner-approved details from examples. Extract reusable styles for surfaces, text, borders, selection, focus, warnings, errors and Play state. Record type sizes and weights, spacing, row heights, icon sizes, corner radii and resize rules where they matter. Request original vector icons or font details only when a specific design depends on them. Preserve the owner's editable originals.

**Reuse and review.** Standard [editor controls](#editor-extension-api) should inherit the active Studio theme in built-in panels, C# tools and packages. Keep the game's chosen styling independent. Theme changes cannot relocate the protected controls or hide warnings. In a later implementation review, compare the running workspace with the approved reference at the same scale, then inspect keyboard focus, longer labels, high contrast, narrow windows and 150% scaling. Record intentional variations. An image or style study alone does not approve an implementation or a theme file format.

### Inspector concepts

**Decision 7 · Default Inspector confirmed 17 December 2026.** The owner chose [14 · Component Stack, refined](StudioConcepts/Inspector/14-Component-Stack-Refined.png). Use 12 for the position of the dock and 14 for the controls inside it. The [gallery](StudioConcepts/Inspector/README.md) keeps the alternatives, interaction studies and prompts. This decision establishes Cosmic's built-in Inspector. It preserves [side-by-side package Inspectors](#competing-editor-tools) and the user's choice of provider per panel.

**Reading the reference.** Put search, selection lock and the panel menu in the title strip. Keep the current object's name above one vertically scrolling stack. Use compact collapsible headers, aligned labels and inset editors. Present XYZ values independently. Show an assigned name and type or a clear empty state, with a circular picker at the right. End with one searchable *Add Component* action. Keep search collapsed at rest.

**Scope.** Render fields from supported project and component metadata. The pot, Tag and Layer examples, component names, audio asset, script path and numeric ranges illustrate how to present data. They do not authorize new engine types or scene format changes. The enlarged image is a composition guide. Evaluate actual row heights, focus, clipping and narrow layouts in the docked panel.

| Study | How to use it |
| --- | --- |
| [14 · Component Stack](StudioConcepts/Inspector/14-Component-Stack-Refined.png) | **Selected default.** Use the refined version. The first rendering is kept for provenance. |
| [15 · Property grid](StudioConcepts/Inspector/15-Property-Grid.png) | Alternative only. Persistent filtering, grid lines and a reset arrow on every row remain optional ideas. |
| [16 · Pinned properties](StudioConcepts/Inspector/16-Pinned-Properties.png) | Optional idea. Omit the pinned section from the selected layout. Pinning a property and locking the Inspector to an object are separate actions. |
| [17 · Multi-object editing](StudioConcepts/Inspector/17-Multi-Edit.png) | Interaction study for mixed values. The exact indicators remain open. |
| [18 · Add Component](StudioConcepts/Inspector/18-Add-Component.png) | Interaction study for result origins and search. The exact popup and script creation flow remain open. |

**Migration checks.** Keep [draft and conflict protection](https://github.com/Cosmic-Canvas-Productions/CosmicEngine/blob/618496d8ef7be5a54ca1d06ffc0bc0d770ba2c1d/Documentation/Studio.md#keep-unfinished-edits) when moving from section-level Apply buttons to direct edits. Validate a completed edit against its original target. Commit a drag once, let Escape cancel it and preserve an unfinished field if selection changes. Verify that drag and picker produce the same assignment through the shared edit service. A highlighted search result has no effect until selected. In later multi-edit work, changing a shared Y coordinate should preserve every object's individual X and Z and create one undo step.

### Tool ideas to carry into design reviews

These are candidates for the owner's concepts and later scoping. Several already have partial implementations.

| Tool | Details discussed |
| --- | --- |
| Scene | Fly, orbit, focus, camera bookmarks, perspective and orthographic views. Local and world transforms, pivot modes, grid, vertex and surface snapping, box selection and isolation. Lit, unlit, wireframe, material, lighting, depth and collision diagnostics. Keep viewport quality separate from game settings. |
| Hierarchy and inspector | Search, filtering, visibility, selection locks, grouping, parenting, prefab indicators and multi-edit. Let C# metadata describe field ranges, headers, tooltips, conditional visibility, read-only values and typed references. Expose relevant constraints to agents. |
| Content browser | Thumbnails, folders, favorites, filters, drag-and-drop placement, missing dependency repair and safe movement. For model import, review mesh, material, texture, skeleton, animation, collision, scale, normal and tangent choices. |
| Materials | Live previews on standard shapes and custom meshes, texture slots, instances, node graphs, Slang generation, compiler diagnostics and cost inspection. |
| Animation and physics | Timeline, keyframes, clip and blend preview, skeletons, events, state transitions and root motion. Collider editing, layers, contacts, constraints and runtime body inspection. |
| Programming and diagnostics | Jump from an exception to its source, inspect live properties, advance one tick, review recorded input, compare saves and inspect CPU, GPU and memory traces. Keep the existing Studio and MCP observations consistent. |

## Packages and extensions

### Ownership and replacement

| Layer | Proposed responsibilities |
| --- | --- |
| Protected foundation | Own startup and shutdown, window hosting, the fixed Play controls, command validation, session ownership, document integrity, permissions, extension loading, recovery and a minimal package repair path. Keep enough built-in UI to start safely if every optional package fails. |
| Extension points | Allow menu entries, shortcut bindings, toolbar slots, context actions, status items, viewport overlays, settings pages and lifecycle callbacks. The shell owns placement, overflow, conflict handling and reserved commands. |
| Replaceable tools | Provide Scene and Game panels, inspector, hierarchy, content browser, console, profiler, asset editors and designers through public APIs where feasible. Replacing a panel leaves simulation, serialization, authorization and history with their existing owners. |

For example, a multiplayer package could contribute a pre-play validation step and server setup. Cosmic still owns the Play button, decides whether the transition is valid and reports a failed setup. A replacement inspector should be able to edit a transform through the same validated operation as the stock inspector.

### Package Manager

#### Package scope

**Decision 4.1 · Option C confirmed 17 December 2026.** A package's scope determines who enables it and which projects depend on it. Its source determines where Cosmic obtains it. The same download can serve several projects without coupling their version choices.

| Scope | Example | Who controls it |
| --- | --- | --- |
| Engine | Default inspector and hierarchy supplied with a matched kit | Cosmic supplies compatible defaults. Approved tool replacements use the public extension API. The protected shell and package repair path remain available in safe mode. |
| Project | AI navigation, a custom importer or a studio's shared inspector | The project records requirements and locks the resolved versions. Anything required to open authored data, import, build, run or export belongs here unless the matched kit already supplies it. |
| User | A personal theme, bookmarks panel or log viewer | The developer enables it across compatible projects. Disabling personal extensions must leave project dependencies, imports, build results and runtime behavior intact. |

**Storage and ownership.** A verified cache can serve multiple projects even when each chooses its own versions. Embedding means copying editable package source into the project under version control. It keeps project scope and leaves the shared cache and installed kit untouched. A personal tool that becomes required by the project needs an explicit change to the project dependencies.

**Suggested check.** Open two projects with different locked versions of the same package. Update one, then verify the other still opens with its original version. Reopen with personal extensions disabled and verify that both projects can still build and export. Reuse identical downloaded content across projects.

#### Package sources and registries

**Decision 4.2 · Option C confirmed 17 December 2026.** Deliver registry support in stages. Developers and studios can host their own registries, including private ones, without publishing through Cosmic. Direct installation and offline use remain available.

**Phase 3.** Support the kit's offline catalog, local folders, embedded source, archives, pinned Git revisions and developer-operated directory registries. Provide tools to create and validate packages and catalogs. Use the same package operations in Studio, the CLI and authorized MCP clients. These workflows must work without a Cosmic account or a running Cosmic service.

**Distribution.** Carry the catalog format forward to self-hosted HTTPS registries and the official Cosmic Registry. Plan authenticated private access, publisher identities, signing and community submissions for [Phase 7](Roadmap.md#phase-7-distribution). [Cosmic Hub](Phase1CCompatibility.md#hub-integration-boundary) continues to manage engine installations.

| Source | Proposed workflow |
| --- | --- |
| Bundled packages | Browse the catalog shipped with the selected engine kit offline. Identify the supplying kit and preserve its installed files. |
| Local folder | Link a package while developing it. For a shared project, embed its source or switch to a source other machines can resolve. Flag dependencies on machine-specific paths before sharing. |
| Versioned archive | Install a packaged release from disk. Record its origin and content hash. Support offline transfer and explain which dependencies are still missing. |
| Git repository | Select a repository, package subfolder and revision. Resolve a branch or tag to an exact commit on add or explicit update. Reopening the project uses the locked revision. |
| Registry | Browse a catalog of package IDs, versions, compatibility information and release locations. Start with a directory of metadata and archives that a team can generate and share. Reuse the catalog format for future official and private HTTPS registries. |

**Proposed self-hosting contract.** Document the versioned catalog format and provide a small example that an independent developer can generate, validate and serve with their own infrastructure. Let a team distribute releases from a shared folder first. Preserve package IDs and version history when the team moves to HTTPS. Review the change of origin explicitly.

**Proposed source rules.** Associate package names or prefixes with approved origins. Reserve `com.cosmic.*` for official releases. Clearly identify local modifications. If a private source is unavailable, use matching verified cached content or explain what is missing. Never silently substitute a public package with the same ID. Keep credentials outside manifests and lockfiles. Inspect metadata without loading package code. Review execution permissions separately.

**Suggested checks.** Generate a private directory catalog outside the kit and consume it from a second workspace with no Cosmic service running. Install one package from Git and a second from that catalog. Move the Git tag and verify an ordinary online restore still uses the locked commit. Disconnect and restore both from the verified cache. On a clean machine with the private source unavailable, reject a same-named public substitute and report the missing private version.

#### Dependency versions and conflicts

**Decision 4.3 · Option A confirmed 17 December 2026.** A project activates one version of each Cosmic package ID, including indirect dependencies. [Separate projects](#package-scope) can select different versions from the shared cache. Two distinct package IDs can provide the same [editor functionality](#competing-editor-tools). Private implementation libraries may be considered separately if they can be isolated safely.

- Let packages declare compatible version ranges. The proposed versioning scheme uses major, minor and patch numbers with explicit prerelease enrollment.
- Keep exact versions, approved origins and content identities in the project lockfile for direct and indirect dependencies. Restore the locked set on open, build and export. A newly published version alone never changes a project.
- On an explicit add or update, check the entire dependency chain and the selected kit. Prefer the locked versions wherever compatible. Show every proposed change and its cause before applying the plan. A personal tool cannot force changes to the project's dependencies.
- If requirements conflict, identify both dependency paths and offer compatible alternatives when available. Preserve the active packages, manifest, lockfile and authored data if the change cannot proceed.

**Suggested check.** Dialogue needs Graph Tools 1.x. A new Quests release needs Graph Tools 2.x. Both use the same graph assets. Show a compatible Quests release or a coordinated Dialogue upgrade if available. A project that already uses Graph Tools 1.x must remain usable when the requested combination fails.

#### Competing editor tools

**Decision 4.4 · Option C confirmed 17 December 2026.** Different implementations of the same panel can run simultaneously in docked or floating windows. Each instance has its own identity, implementation choice and view state. Cosmic retains the shared scene, undo history, validation and play session. A second Game panel observes the same simulation.

| What the packages contribute | Studio behavior |
| --- | --- |
| Independent additions | Let inspector sections, menu items and viewport overlays coexist in designated areas. Give each contribution a stable identity. Reject duplicate identities with a diagnostic. |
| Alternative panels | Keep the current Inspector when a second package is installed. Let the developer try the alternative in a new tab, switch this tab or set a default. Each tab uses one implementation. |
| Editors for a particular component | A Light editor and a Camera editor can both register. If two packages offer the Light editor, choose one for Light without replacing the entire Inspector. |
| Operations that affect shared files or build output | Resolve competing importers for the same asset type through a recorded project choice. If the chosen importer is missing, pause the affected operation and offer repair. |
| Protected functionality | Reject attempts to replace the host's Play controls, session ownership, permission checks or recovery path. Keep unrelated valid contributions available where safe. |

**Selection order.** For presentation, use the panel's explicit choice, then the developer's preference for this project, the project's default and finally Cosmic's built-in tool. Installation order and package-declared priority never decide. Personal choices stay in the local workspace. Shared defaults must be available from the kit or project. Importers, build processors and other providers that determine project output follow the project's recorded selection.

**Layout and recovery.** Remember whether a panel follows the default or explicitly selects an implementation. Keep the provider choice separate from an Inspector's selection lock. Preserve unsaved edits or defer switching. When a provider is missing, recover the affected panel with a compatible fallback, retain the saved choice for repair and leave other panels alone. Safe mode must retain a working recovery path.

**Proposed interaction.** Offer controls to switch this panel, open an alternative alongside it, set a personal default or restore the built-in panel. Expose each instance, its active implementation and the reason it was selected to authorized MCP clients.

**Suggested check.** Install two Inspector packages in both orders. Open one of each side by side and lock them to different objects. Switch providers with a draft pending. Preserve the edit or defer the switch. Remove one package and reopen the workspace. Restore affected tabs with the built-in Inspector if needed, retain their saved choices for repair and leave other tabs untouched. Verify both tools use the same scene commands and undo history.

#### Embedded overrides and forks

**Decision 4.5 · Option C confirmed 17 December 2026.** Offer both workflows for packages with editable source. Keep the original kit and shared cached release intact. Make the effect on existing dependencies clear before applying either operation.

| Action | Identity and effect |
| --- | --- |
| Embed and customize | Keep the original ID through an explicit project override. Existing consumers use the local copy. Only that copy is active for this ID. Show that it is locally modified and identify its original source. |
| Fork as new package | Assign a new ID under the developer's namespace and independent version history. Leave existing references on the original unless the author explicitly migrates them. Give new contributions distinct IDs and check for collisions before activation. |

**Update policy.** Track the original source, exact revision and content hash. Version the editable source with the project and identify local modifications separately from the original release. Notify the author when an upstream update is available. Never overwrite customized source on restore, bulk update or kit upgrade. Review and validate an update before switching. Preserve the working copy on cancellation or conflict.

**Proposed review workflow.** Compare the original release, local edits and proposed release in a staging area. A future three-way merge interface could assist with conflicts. If the original is unavailable, keep local work intact and explain which comparison input is missing.

**Suggested check.** Customize an Inspector as an override and verify dependent tools use it. Stage a conflicting upstream edit and cancel without changing the project. In a separate project, fork the Inspector with a distinct ID and open it alongside the original under [Decision 4.4](#competing-editor-tools). Verify the original cached release and installed kit remain unchanged.

#### Package trust and execution

**Decision 4.6 · Option C confirmed 17 December 2026.** Use a hybrid execution model. Inspect packages without executing their code, run trusted integrations in process and isolate suitable external tools with operating-system restrictions. If the required isolation is unavailable or unverified, keep the tool disabled. The specific isolation technology, permission definitions and native plugin ABI remain implementation proposals.

**Execution boundary.** Preserve [metadata-only inspection](Phase1CCompatibility.md#hub-integration-boundary) and the existing [trusted project boundary](Projects.md). Review before build, discovery that loads code, or activation. [MSBuild project logic can execute code](https://learn.microsoft.com/en-us/visualstudio/msbuild/msbuild-security-best-practices?view=vs-2022). [Microsoft's .NET plugin guidance](https://learn.microsoft.com/en-us/dotnet/core/tutorials/creating-app-with-plugin-support) requires isolation outside a trusted process for untrusted code. An in-process C# or native extension has the host's effective privileges. The protected core defines the supported API and recovery behavior. It cannot contain a hostile in-process plugin.

| Route | Examples | Execution policy |
| --- | --- | --- |
| Inspect as data | Package details, dependency graph, static resources | Use bounded, host-owned readers. Do not execute package build hooks, scripts, custom controls, importers or DLLs during inspection. |
| Restricted worker | Model conversion, thumbnail generation, external validators | Give each job approved inputs, temporary output and a narrow request API. Deny direct project writes, network and credentials by default. Validate output before committing it. A separate process running as the same user alone is insufficient. |
| Full trust | In-process C# and Avalonia panels, performance-critical native integrations | Clearly disclose host access before execution. Allow source development in deliberately trusted workspaces. Keep unapproved code disabled whenever a suitable restricted environment is unavailable. |

**Trust changes.** Separate obtaining a package from allowing it to run. Review its origin, resolved code dependencies, build steps, native binaries, execution location and requested actions. A hash identifies content. A [signature](https://learn.microsoft.com/en-us/nuget/reference/signed-packages-reference) can help verify origin and integrity. Neither grants execution. Store decisions outside package-controlled files. Recheck changed executable content, sources, dependencies and expanded privileges before activation. A local override or fork cannot inherit publisher approval. A developer can explicitly trust an editable workspace for frequent source changes while still reviewing new external dependencies and native modules.

**Permissions and agents.** Enforce access at Studio's command boundary for isolated workers and MCP sessions. Distinguish reading selected data, proposing edits, applying persistent changes, altering source, running builds, activating packages, exporting and accessing external services. Check both the caller's grants and the tool's approved operations. Package metadata, a project manifest or an agent request cannot approve itself. Treat permission to write automatically executed source as code execution. Preserve [separate MCP grants](Projects.md#edit-code-through-mcp) and show the proposed change, caller and outcome. In-process declarations describe intended behavior only.

**Native plugins.** Require explicit review of declared native modules, dependencies, editor or player targets, architecture and engine compatibility. Prefer a versioned C interface with clear ownership and lifetime rules. Check compatibility before loading and use [restricted DLL search paths](https://learn.microsoft.com/en-us/windows/win32/dlls/dynamic-link-library-security). Restart the affected host to replace or revoke a loaded native module. Keep editor binaries out of exports. Give an isolated native tool the same restrictions as other workers. This review covers loading managed by Cosmic. Full-trust C# can load other code independently.

**Safe mode and revocation.** Start recovery before optional packages execute. Let the user review grants, revoke trust, disable a suspected package and reopen the project with its authored data intact. Terminate affected workers and restart the host to remove previously trusted in-process code. Preserve missing component information, workspace settings and pending recovery data.

**Proposed delivery order.** Start with inspection, explicit trust, a shared permission service, recovery before package startup and checks on native loading. Evaluate [Windows AppContainer](https://learn.microsoft.com/en-us/windows/win32/secauthz/appcontainer-isolation) with a file converter. Measure responsiveness, worker startup, transfer costs and recovery before expanding to other tools. Leave per-frame rendering and simulation in trusted code.

**Suggested checks.** Inspect an unfamiliar project without running its build or plugins. Introduce a native dependency through an update and confirm it stays inactive pending review. Deny an unauthorized MCP activation. Test filesystem and network restrictions before offering restricted execution. Terminate a failed worker without losing drafts. Reopen in safe mode after a startup failure without reloading the failing package. Never retry a restricted job with full trust automatically.

#### Package workflow proposals

Within the [game project layout](#game-project-layout), proposed names include `Packages/manifest.json` for direct requirements, `Packages/packages-lock.json` for resolved versions and `Packages/<id>` for embedded source.

- Expose the same dependency resolver and change preview to Studio, the CLI and authorized MCP clients. Show package scope, installed and available versions, dependency changes, compatibility, samples, documentation, update status and removal impact.
- Support offline work with verified local content. Respect the existing [project identity](Projects.md#what-to-keep) in `Game.cosmicproject` and the [engine pin](Phase1CCompatibility.md) in `Game.cosmicversion` where present. Keep package resolution separate from kit selection.
- Stage dependency changes, validate before activation and preserve the last working package set for rollback. Report cycles, conflicts, missing dependencies and incompatible editor or runtime versions. Preserve serialized values and references if their provider is missing. Explain how to reinstall it.
- Split runtime content from editor tools, samples, documentation and tests. Verify exported dependencies. A user-only extension should never silently become necessary to build another developer's checkout.

**Example package.** A future `com.cosmic.navigation` could contain runtime agents, native navigation code, editor windows, a custom inspector, scene gizmos, a settings page, samples and tests. Installing it could add an Add Component entry, a Navigation menu, a Bake action and authorized inspection operations. Removing it must preserve authored navigation data. AI navigation itself is a future gameplay feature. Phase 3 can prove this flow with a small test tool.

Other possible optional packages include terrain, cinematics, networking, visual scripting, effects, procedural generation and version control. A project's dependency choices should determine which specialized tools appear. The owner has not chosen the initial package roster.

### Editor extension API

**Decision 3.1 · Option C confirmed 17 December 2026.** Offer a standard Cosmic API and an opt-in Avalonia integration for trusted editor extensions. The names below are provisional.

| Access | Intended use | Compatibility boundary |
| --- | --- | --- |
| Standard · `Cosmic.Editor.UI` | Inspectors, editor windows, property fields, toolbar contributions and tools that use Cosmic controls. | Keep public signatures independent of Avalonia. This is the default for official and third-party packages. |
| Advanced · `Cosmic.Editor.Avalonia` | Host a specialized chart, graph, document editor or existing Avalonia component inside an assigned panel. | Declare the required framework compatibility. Keep the dependency editor-only and check compatibility before activation. |

Studio owns the containing window, docking, reserved commands, fixed Play controls, session transitions and recovery. The advanced API grants a content area. It gives no supported route to replace the host or move Play. Both levels use the same validated edit operations and permission checks. In-process extensions still run with the host's privileges. A portable game UI document must remain usable without loading any Avalonia assemblies.

### C# scripting and MCP

An author saves a C# script in an editor-only location. Cosmic compiles the affected assembly, discovers registrations, validates conflicts and makes the window available in the menu or the inspector available for its component. Discovery should respect the saved layout. A newly installed tool should not force unrelated windows open. The same script should be reusable in a package without rewriting its behavior.

**Candidate public surface.** `Cosmic.Editor` could expose windows, custom inspectors, property drawers, menu commands, scene tools, gizmos, selection, assets, undo transactions, settings providers, importers, build processors and permission-scoped MCP tools. Candidate names such as `EditorWindow`, `CustomEditor` and `MenuItem` are examples.

**Shared operations.** Studio, extensions, keyboard shortcuts and MCP should use the existing command and inspection services. Carry the expected document revision, play session and view identity where relevant. Group related edits into understandable undo steps. Reject stale actions and surface conflicts. Protect unfinished drafts and unsaved human edits. Use explicit permissions for source editing, persistent changes, checkpoints and exports.

**Agent example.** An authorized agent writes the same C# inventory tool a human would write. It reads compiler diagnostics, finds the registered command, opens the window and verifies results through public inspection or a capture. Review and control these operations through [Activity](#notifications-and-activity). Visual layout customization and permission enforcement remain separate concerns.

**Failure and trust.** Separate runtime scripts, editor scripts, package assemblies and the host. On failed compile or reload, retain diagnostics and the last working implementation where safe. Unregister obsolete commands, callbacks and event subscriptions on successful replacement. Test missing packages, duplicate registrations, exceptions on startup and repeated reloads. See [package trust and execution](#package-trust-and-execution) for the proposed isolation policy.

### Discovery, compilation and reload

**Decision 3.2 · Gameplay reload policy confirmed 17 December 2026.** Discover extensions automatically after a successful compile. Use [Option A during Play](#reload-during-play). The registration mechanism, state restoration details and criteria for independent editor tools below are implementation proposals.

1. **Discover.** Let authors declare windows, inspectors and commands in C#. Generate a registration index during compilation and check stable IDs, dependencies, permissions and conflicting registrations before activation. Discover available tools without opening every panel.
2. **Compile.** Group rapid saves, build changed editor assemblies and affected dependents in the background, and discard stale results. Validate eligible XML and style edits separately so layout-only changes can refresh without recompiling C#.
3. **Activate.** Prepare replacements while the working version stays active. Wait for a safe boundary outside active commands, drags and document transactions. Preserve drafts and layout by stable identity. Publish a compatible set together. Report which version remains active if preparation or activation fails.
4. **Retire.** Detach events, commands, controls and background work owned by the retired version. Track retained references over repeated reloads. Offer a controlled restart for changes that cannot safely unload, including some native dependencies.

Use the [Phase 2F script replacement results](Phase2F.md#replacement) and [unload observations](ScriptReloadEvidence.md#repeated-changes-in-one-process) as precedents. Those checks cover existing game scripts. Editor windows, subscriptions, package registrations and unsaved input require their own tests.

#### Reload during Play

**Option A · Defer until Stop is the default.** Compile gameplay C# in the background and report errors during Play. Keep the current gameplay code and its dependencies active through Pause, Step and Resume. After Stop, validate the latest build against the current project before activation. Saving a script never automatically restarts Play under this policy.

**Proposed implementation.** Build into separate outputs and keep compilation and file inspection off the 120 Hz simulation thread. Separate building a candidate from deciding when it can become active. The current [prepare and publish operations](Phase2F.md#replacement) require a stopped project. Run those checks after Stop even when the assembly was built during Play.

| Change | Proposed behavior during Play |
| --- | --- |
| Presentation only | Refresh validated colors and other visual changes between frames. If a change could affect hit testing, focus, bindings or actions, show it in the designer and defer it in Game. |
| Independent editor tool | Replace at a safe editor boundary only if the host can detach the old tool, preserve drafts and verify compatibility with the running version. Queue a new inspector together with any changed gameplay types it requires. |
| Explicitly tunable value | Apply a validated Inspector change to the play world at a fixed tick boundary. Discard it on Stop unless the author explicitly copies it back through an undoable edit. Saved source files persist. |
| Gameplay C#, shared contracts or runtime packages | Show diagnostics immediately. On Stop, check the latest source and dependency revisions before preparing and publishing a compatible set through the stopped project. Offer an explicit **Restart Play** for a fresh run. Never start, stop or restart a session just because a file changed. |
| Native module or host SDK | Explain why a Studio restart is required and let the user choose when. |

Show active and pending versions, errors and required actions in Studio and MCP. Reject stale session requests. A failed build keeps the running version usable. If the latest save fails, never silently activate an older queued build. Freeze game-facing changes during recording, replay and reference measurements.

**Option C · Prepare now, implement after Studio matures.** Keep compatibility checks, activation timing and state transfer separate so a future policy can apply eligible gameplay changes to an existing session. Fall back to A whenever compatibility is uncertain. Phase 3 does not require live gameplay code replacement. Option B (automatic stop and restart) was discussed and remains unselected.

**Later investigation.** Start with explicit application while paused. Prove that instance state, active callbacks, physics and references survive before allowing changes during continuous Play. [Existing script replacement](ScriptReload.md) runs between plays. A [checkpoint](Checkpoints.md) omits live physics and other transient state, so restoring one cannot guarantee an identical continuation.

#### Avalonia Hot Reload and Cosmic reload

**Tooling check · 17 December 2026.** The [Avalonia framework](https://avaloniaui.net/FAQ) is MIT-licensed for commercial use. [Avalonia Hot Reload](https://avaloniaui.net/hot-reload) offers a 30-day trial for live `.axaml` and supported C# edits. The owner works solo and is open to evaluating [Plus Individual at €119 per year](https://avaloniaui.net/solutions/individual) once satisfied with Studio. The [individual terms](https://avaloniaui.net/legal/9A) allow commercial work when the developer is the sole user and pays personally without reimbursement. No purchase or dependency is approved.

- **Developing Studio.** The [free VS Code previewer](https://avaloniaui.net/vscode) displays XAML alongside source. [HotAvalonia](https://github.com/Kira-NT/HotAvalonia) is an MIT-licensed candidate for live XAML edits. Verify compatibility with the chosen Avalonia version before adoption. Keep any [official Hot Reload package](https://docs.avaloniaui.net/tools/hot-reload) and credentials local to opted-in debug builds.
- **Using Studio.** Cosmic owns `.cui` validation and preview, C# discovery, safe replacement and recovery. Verify those workflows in an installed editor without an IDE, Avalonia subscription or developer reload package. Include a failed edit that leaves the last working version usable. [Decision 3.2](#reload-during-play) applies regardless of the developer's tooling.

## Cosmic UI Option B

### One authoring model, two presentation paths

| Surface | Proposed responsibility |
| --- | --- |
| `Cosmic.UI` | Portable component descriptions, element identities, properties, layout rules, events, bindings, reusable templates, styling, themes, animations and serialization. |
| `Cosmic.Editor.UI` | Desktop windows, docking, tools and editor-only controls. Avalonia owns desktop layout, interaction and presentation. |
| `Cosmic.Game.UI` | Game-specific controls and interaction. Native C++ owns game layout, hit testing, prepared drawing data and Vulkan composition. Keep the existing game UI API operational during adoption. |
| Visual UI Designer | The editor shell and property tools use Avalonia. The game preview uses the same native UI renderer as the exported game. The editor extension preview uses Avalonia. |

**Worked example.** A shared item card declares an icon, item name, rarity and durability bar. Its inventory editor host adds an asset picker. Its in-game host adds controller focus and an Equip action. The component and data contract are shared. Platform-specific wrappers stay with their hosts. Export validation should identify the exact document, element and dependency chain if an editor-only control leaks into game content.

**Portable behavior.** Define layout units, sizing, alignment, padding, clipping, focus traversal, event routing and binding semantics once. Test a shared component on both backends. Each displayed surface has one layout authority. Compare behavior and geometry within documented tolerances across different toolkits. Compare game preview with player output under matching fonts, scale, camera and history settings. Avoid promising identical desktop and gameplay text rasterization.

### Hybrid layout

**Decision 1 · Confirmed 17 December 2026.** A parent container determines how its children are arranged. A component can be positioned by its parent using one mode and lay out its own children using another. Authors can combine precise manual placement and responsive automatic layout without maintaining separate UI systems.

| Placement or container | Example |
| --- | --- |
| Anchors, pivots and offsets | Attach a health bar to the upper-left safe area and a minimap to the upper right. |
| Absolute placement | Place floating damage indicators at projected positions in an overlay. |
| Flexbox-style layout | Stack quests vertically or distribute abilities horizontally as content changes. |
| Grid | Arrange inventory cards into rows and columns. Each card can use a vertical layout internally and anchor a badge to its corner. |

**Proposed details for implementation review.** Specify automatic, relative and percentage sizing, minimum and maximum dimensions, padding, margins, alignment, aspect ratio, scaling, safe areas, overflow and clipping. Define how a child opts out of flow, how conflicting constraints resolve and which values are editable for each mode. Flexbox-style behavior does not imply full CSS compatibility.

**Suggested check.** Anchor an inventory panel to the safe area, stack its title and grid vertically, then overlay a quantity badge on each card. Resize between standard and ultrawide displays, change DPI and substitute a longer translated title. Compare geometry, clipping, focus and hit regions across the two hosts. A color change should leave layout untouched. Resizing a grid should only invalidate dependent content.

### Hybrid authoring

**Decision 2 · Authoring model confirmed 17 December 2026.** Artists, programmers and agents can work through different entry points to the same component system. The visual designer and text editor share an XML document for authored layouts.

| Workflow | Expected behavior |
| --- | --- |
| Visual designer | Build an interface by arranging components, editing properties, assigning styles and binding actions. Save the result as a human-readable document that can be reopened in either editor. |
| Text or agent edit | Edit that same document outside the designer. Reload valid changes into the preview. If Studio has unsaved changes, surface the conflict before replacing either version. |
| C# only | Construct a complete interface programmatically without a required layout document. Inspect the live result. Arbitrary C# generation is outside the visual round-trip guarantee. |
| Mixed | Instantiate a document, attach handwritten behavior and populate dynamic content from C#. The designer preserves handwritten source. Runtime-generated children stay transient unless explicitly authored. |

Support reusable templates with instance overrides, separate stylesheets and themes, live preview and hot reload. Discover compatible C# controls for the designer after successful compilation. Keep the same authoring tools available to editor and game UI. Cook game documents into optimized assets before distribution.

**Proposed acceptance exercise.** Create an item card visually, change its label in a text editor, then move the icon in the designer. Reopen the result and confirm both edits survived. Reuse the card twice, override one label and update the template. Verify the override survives. Populate an inventory from C# and check that saving the template captures neither the live inventory nor changes to script source.

### XML layout documents

**Decision 2.1 · Option A confirmed 17 December 2026.** XML is the canonical text representation of an authored UI layout or component. Cosmic owns the markup vocabulary. Studio and the game can consume the same portable definition through their respective backends. XML expresses nested controls directly and supports comments and existing editing tools. Developers can still create an entire interface in C# without a document.

**Proposed document contract for review**

- Give elements stable identifiers independent of display names and tree positions. Preserve references to actions, bindings, animation targets and template overrides across renames and reparenting.
- Preserve child order, comments and unrelated formatting when saving from the designer. Produce focused diffs. Report conflicting edits before overwriting a newer document.
- Treat XML as data. Resolve registered controls and declared action references through Cosmic. Disable external entity resolution, reject executable markup and keep handwritten logic in trusted C# assemblies.
- Validate versions, references and host capabilities before publishing a change. Report the source file, element and location on failure. Keep the previous working preview and the author's draft available.
- Cook validated documents into optimized assets for distribution. Keep XML parsing and stylesheet resolution out of normal gameplay frames.

**Still open.** Finalize the schema, identifier representation, binding syntax, migration rules and supporting formats separately. CSS-inspired stylesheets and JSON theme and animation files are proposals. The XML decision applies to layout and component documents.

### Controls and asset proposals

- **Proposed API mechanics.** Use retained elements for the shared controls. A future immediate-mode panel could serve small diagnostics.
- **Candidate companion assets.** `.cstyle` for presentation, `.ctheme` for shared values and `.cuianim` for animation. The extensions and schemas of these companion assets remain open.
- **Portable controls.** Panels, labels, images, buttons, toggles, sliders, dropdowns, progress bars, text fields, scroll views, lists, trees, grids, tabs and tooltips. Start with a small representative subset.
- **Editor controls.** Object and asset references, component and property fields, masks, vectors, colors, curves, gradients, graphs, dock hosts and scene viewports.
- **Game controls.** HUD counters, health bars, radial indicators, world-space canvases, markers, safe areas, controller navigation and split-screen layouts.
- **Designer.** Element palette and hierarchy, drag-and-drop canvas, anchors, layout handles, inspector, style and theme editing, bindings, event hooks, animations and reusable components. Preview common resolutions, ultrawide, scale, localization and controller focus. Integrate selection and undo with the host.
- **Text.** Preserve DirectWrite behavior on Windows initially. Evaluate portable shaping and font support, including FreeType and HarfBuzz, with Unicode, fallback, bidirectional text, input methods, wrapping, rich text and bounded glyph caches.

Possible package boundaries include shared UI contracts, native runtime support, editor controls, designer, text, animation, localization and debugging. Avoid a dependency cycle where the shell needs the Package Manager to load the UI required to repair the Package Manager.

### Runtime execution

1. **Prepare assets.** Validate documents, styles, bindings, capabilities, references and resource limits during import or cooking. Resolve stable IDs, prepare fonts and textures, compile bindings and package compact runtime data. Keep edit-time sources available for reimport.
2. **Update only affected data.** Cache computed rectangles, text runs, clipping, transforms, visual state and input regions. A color change updates visuals. Moving a panel changes transforms and hit regions. Text changes can invalidate measurement and affected ancestors. A hidden panel should avoid unnecessary work.
3. **Batch managed changes.** Use stable handles, typed property IDs, change notifications, reusable command buffers and bounded storage. Measure interop calls and bytes. Updating an inventory should not require a separate native transition for every property.
4. **Separate presentation and gameplay.** Hover, cursor feedback and cosmetic animation can follow presentation time. Gameplay actions enter the engine's fixed input path. Button, keyboard, controller, replay and MCP must converge on equivalent game actions. Preserve read-only drawing from committed state, pause, single stepping and save/restore.
5. **Compose efficiently.** Render screen-space UI at output resolution after scene processing and upscaling. Batch compatible geometry while preserving clipping, transparency and draw order. Evaluate atlases, persistent buffers, incremental uploads and selective panel caching. Track draw calls, overdraw, cache misses, uploads, CPU costs, GPU costs and peak memory independently.

## Performance and verification

### First technical comparison

Use the reported [WPF viewport behavior](StudioEvidence.md#who-owns-each-operation) as the starting comparison. Establish a current measurement before changing presentation. Evaluate the CPU-copy path, a native Vulkan child surface and GPU texture sharing. Check synchronization, overlay composition, clipping, picking, DPI changes, resize, monitor transfer, focus and device recovery. A GPU-resident path is preferred if it wins measured tests and preserves correctness.

Evaluate [Dock](https://github.com/wieslawsoltes/Dock) for floating windows, persisted layouts and extensibility. It is a candidate. Record the exact dependency versions, licenses, transitive dependencies and required notices before adoption. The [Avalonia MIT license](https://github.com/AvaloniaUI/Avalonia/blob/main/licence.md) covers the framework. [Optional tooling terms](https://avaloniaui.net/FAQ) differ. Keep development, build and redistribution possible without paid tooling or proprietary controls.

### Provisional budgets

These figures came from the discussion. Establish a reproducible workload and a reference machine before treating any figure as an acceptance threshold.

| Workload | Proposed target |
| --- | --- |
| Ordinary editor interaction | 60 FPS while active, with a scalable 60–120 FPS viewport on suitable hardware |
| Selection and inspector refresh | Under 16 ms each on ordinary edits |
| Gizmo updates | Under 8 ms for typical interaction |
| Idle editor | Below 2% CPU on the reference PC, with unchanged views avoiding redraw |
| Warm startup and small project play entry | Under 3 seconds to ready and under 1 second to Play |
| Typical 1080p HUD | Under 0.25 ms of CPU update work and 0.30 ms of GPU rendering, measured separately |
| Complex inventory update | Under 1 ms CPU for a defined update batch |
| Warm steady paths | Zero allocations in designated managed and native hot paths. No relayout for an unchanged HUD, no document parsing in ordinary frames and no rendering for wholly hidden panels |

Use paired runs and fixed inputs. Record hardware, driver, scale, resolution, panel count, visible and total objects, warmup and cache state. Report medians, p99, worst stalls, presentation latency, dropped ticks, memory peaks and growth over repeated sessions. Measure window arrival and actual presentation separately when possible. A 120 Hz simulation does not imply 120 rendered frames per second.

Keep the [Phase 2 performance results](Phase2Report.md#what-changed-for-game-teams) in context. They covered one Windows PC. Sponza camera cuts, cold loads, software tracing, the isolated 206 ms stress tick and historical GPU failures remain relevant. Report target misses separately from regressions.

## Proposed milestones

All twelve stages are in the [next agent's assignment](Phase3Handoff.md#full-phase-3-assignment). Start with a working architecture in 3A and carry the same editor forward through 3L. The sequence and checks below guide implementation. Adapt the order when dependencies or measurements warrant it, record the reason and retain coverage of every stage.

| Stage | Intended result | Suggested proof |
| --- | --- | --- |
| 3A · Architecture | Validate Avalonia, docking, viewport transport, script discovery and the portable UI boundary. Use [the first working increment](Phase3Handoff.md#first-working-increment) to test one real edit in Orbit Dark and Inspector 14. | Float a running Game view across monitors beside Scene. Load an example window and inspector. Run the [hybrid layout check](#hybrid-layout) on both backends. Record timings and limitations. |
| 3B · Packages | Manager, [three scopes](#package-scope), [direct sources and registries](#package-sources-and-registries), creation and validation, [one version per ID](#dependency-versions-and-conflicts), shared cache, lockfile, [overrides and forks](#embedded-overrides-and-forks), removal and recovery. | Generate and consume a directory registry offline. Update one of two projects independently. Build and export with user tools disabled. Reject incompatible indirect dependencies. Test both customization paths and cancel a conflicting update without changing the working set, lockfile or authored data. |
| 3C · C# extensions | Standard Cosmic API, opt-in Avalonia hosting, discovery, assembly lifecycle, [hybrid execution policy](#package-trust-and-execution), diagnostics and safe mode. Separate compilation from activation. | Promote a local tool into a package. Exercise both API levels. Block unapproved build hooks and native dependencies. Verify restricted worker isolation before enabling it. Break and repair a tool in safe mode while keeping Play fixed. |
| 3D · Shell | Apply the [owner's concepts](#visual-identity-and-concept-preparation), [command registry and personal menus](#application-menus-and-command-registration), [hybrid toolbar](#workspace-structure-and-command-placement), theme, [shortcut profiles, palette and context menus](#shortcuts-and-command-discovery), [fully dockable windows](#docking-and-floating-windows), [workspace presets and recovery](#workspace-presets-and-recovery), [local profiles](#personal-preferences-and-workspace-storage), [per-panel selection](#competing-editor-tools) and [Activity](#notifications-and-activity). | Restore a personal menu after reload. Check shortcuts, palette and context menus against the same target. Keep Play fixed under overflow. Split and redock a group with drafts intact. Switch, lock and revert layouts across Play and restart. Recover two checkouts with distinct Inspectors after a failed save, missing display or missing package. Verify grouped progress and alerts preserve input focus and Game output. |
| 3E · Viewports | Scene and Game integration, navigation, picking, camera previews and rendering diagnostics. | Exercise orbit, fly, focus, orthographic views, snapping and edit overlays. Move a full-screen Game preview between displays with different scales and refresh rates. Verify independent Scene cameras, correct picking, input release and one simulation. Measure frame pacing and resize stalls. |
| 3F · Hierarchy and Inspector | Complete [Inspector 14](#inspector-concepts) with virtualized hierarchy search, multi-selection, visibility, locking, typed fields, metadata, property drawers and [reference assignment](StudioConcepts/MainWorkspace/Round2/README.md). | Edit a large scene. Compare drag and picker assignments. Reject incompatible drops and stale edits. Edit one axis across objects, preserve the others and undo once. Check that searching for a component leaves the object unchanged until selection. |
| 3G · Content | Asset browser, thumbnails, dependencies, [background operations](#notifications-and-activity), reimport, missing references and [cache management](#disk-management-and-cleanup). | Move and reimport external art without losing assignments, scripts or scene placement. Cancel a staged import, verify the previous result and measure editor response under concurrent work. Check cleanup previews, opt-in and protection of active or pinned entries. Review general FBX import scope separately. |
| 3H · World authoring | Scene editing, prefabs, levels, camera and placement workflows. | Create and reuse a prefab, edit overrides and reopen a multi-level project with references intact. |
| 3I · Play and debugging | [Option A](#reload-during-play), diagnostics, runtime inspection, checkpoints, replay and explicit application of selected changes. | Save a gameplay edit, pause, step and resume on the original code. Reject a newer broken save without activating an older pending build. Fix it and confirm the next Play uses the latest compatible code. Preserve scene and undo history. |
| 3J · Specialized tools | Material previews and graphs, animation timeline, physics visualization and visual UI design. | Verify [visual and text round trips](#hybrid-authoring), C#-only tools and scripted template instances. Compare authored results with player output. Coordinate advanced runtime features with later phases. |
| 3K · Collaboration | Expand MCP inspection and tool coverage, [temporary workspaces](#workspace-presets-and-recovery), [agent activity and review summaries](#notifications-and-activity), permissions and transaction visibility. | Repeat a human workflow with an agent. Verify temporary inspection preserves focus, presets and working layouts. Reject unapproved package activation. Exercise conflicts, revocation, disconnect and undo. Match the return summary to recorded edits, checks and unresolved requests. Include MCP tests from 3A onward. |
| 3L · Integration | [Project layout](#game-project-layout), [portability](#file-ownership-and-version-control), [read-only inspection and migration](#opening-older-projects-and-migration), settings, build profiles, export, recovery, profiler and final checks. | Verify a game without a repository and restore a fresh checkout with a provider. Test both folder and package workflows. Inspect an incompatible game without executing its code or changing any files. Validate a supported copy upgrade and cancellation. Repeat the end-to-end creator exercises on a matched installation. |

**UI work across milestones.** Establish component identity, lifetime and a portable subset first. Add Avalonia controls, layout rules, themes, custom controls, document serialization, native cooking, visual design, text, animation, localization and inspection incrementally. Let official tools exercise the public API from the start. Keep one portable example working throughout.

**Asset scope.** Preserve glTF/GLB workflows and the original FBX Sponza visual reference. General-purpose FBX import is a high-priority proposal. Include art from external DCC tools and measure reimport fidelity. Additional image and audio formats, DDS/KTX2, OBJ and USD require separate prioritization. Avoid making a self-generated sample the only import test.

### End-to-end creator exercises

- **Human.** Start empty, import external assets, build a level, configure physics, attach C# scripts, create a game interface, add sound, save, reopen, play and export through public tools.
- **Agent.** Repeat the objective through authorized source editing and MCP. Review the changes, undo a grouped operation, recover a conflict and validate the exported game. Neither exercise should require changes to engine source.
- **Compatibility.** Keep Sponza, Lightwell, Orbit, Meridian, Switchyard, Relay, Marble Rack, Balance, Highline, Moonwake, Sunspire and Starline in the applicable checks. Preserve Starline's 6,420-tick reference, input and save behavior, UI, sound, recording and export. Verify a standalone game runs without the desktop or editor package dependencies.

## Open decisions

**Discussion order.** Decisions 1, 2, 2.1, 3.1, 3.2, 4.1–4.6, 5.1–5.5 and 6.1–6.6 are settled at the policy level. Decision 7 now covers hybrid density, Orbit Dark and [Inspector 14](#inspector-concepts). The next visual review is the Project browser. The next technical question is viewport presentation. These are separate from implementation milestones 3A–3L.

| Discussion | Question to resolve |
| --- | --- |
| 7 · Project browser | How should folder navigation, search, asset previews and dragging a reference into Inspector 14 work in the lower dock? |
| 8 · Viewports | Which docking implementation and presentation path meet the performance, licensing and multi-monitor requirements? |
| 9 · Authoring tools | Is full FBX authoring part of 3G? Which asset, material, animation, physics and UI design capabilities ship in Phase 3? |
| 10 · Implementation strategy | What order, migration period, measured workloads, storage limits and acceptance criteria should govern the work? |

### Keeping these notes current

When the owner settles a question, move the outcome to [Decisions](#decisions), record the date and adjust affected milestones. Keep implementation evidence separate from design intent. At each assigned milestone, record the revision and kit identity, focused checks, performance results, regressions, recovery path and unresolved questions. Report progress periodically in chat and Markdown. Use incremental builds, serial GPU measurements and focused checks between milestones. Do not inherit a prior phase's disk ceiling as a new requirement.

**17 December 2026.** The owner selected shared UI components and documents with specialized backends (architecture B), hybrid positioning and automatic layout (layout C), complete visual, text and C# authoring (authoring C), [XML layout documents](#xml-layout-documents) (format A) and [two levels of editor extension access](#editor-extension-api) (extension API C).

**17 December 2026 · Decision 3.2.** [Defer gameplay code activation until Stop](#reload-during-play) by default. Prepare the architecture for compatible live updates after Studio matures.

**17 December 2026 · Decision 4.1.** The owner selected [engine, project and user scopes](#package-scope) with project-owned embedded source.

**17 December 2026 · Decision 4.2.** The owner selected [staged registry support and developer self-hosting](#package-sources-and-registries).

**17 December 2026 · Decision 4.3.** The owner selected [one active version per Cosmic package ID per project](#dependency-versions-and-conflicts).

**17 December 2026 · Decision 4.4.** The owner selected [layered defaults and simultaneous panel implementations](#competing-editor-tools).

**17 December 2026 · Decision 4.5.** The owner selected [project overrides and independent forks](#embedded-overrides-and-forks) with explicit review of upstream changes.

**17 December 2026 · Decision 4.6.** The owner selected [hybrid package trust and execution](#package-trust-and-execution).

**17 December 2026 · Decision 5.1.** The owner selected [dedicated project folders and optional feature packages](#game-project-layout).

**17 December 2026 · Decision 5.2.** The owner selected [provider-based version control](#file-ownership-and-version-control) with core file classification and portability checks.

**17 December 2026 · Decision 5.3.** The owner selected [preview-first cleanup with opt-in automation per cache location](#disk-management-and-cleanup).

**17 December 2026 · Decision 5.4.** The owner selected [local Studio profiles outside the game](#personal-preferences-and-workspace-storage).

**17 December 2026 · Decision 5.5.** The owner selected [read-only inspection with compatibility reporting and reviewed copy upgrades](#opening-older-projects-and-migration).

**17 December 2026 · Decision 6.1.** The owner selected [a global toolbar, local panel tools and optional pins](#workspace-structure-and-command-placement).

**17 December 2026 · Decision 6.2.** The owner selected [controlled menu extension, a central command registry and personal top-level menus](#application-menus-and-command-registration).

**17 December 2026 · Decision 6.3.** The owner selected [fully dockable secondary windows](#docking-and-floating-windows), independent Scene views and full-screen Game previews across displays.

**17 December 2026 · Decision 6.4.** The owner selected [automatic working layouts and explicitly saved presets](#workspace-presets-and-recovery), layout locking, package templates, portable sharing, recovery and temporary agent workspaces.

**17 December 2026 · Decision 6.5.** The owner selected [shared and contextual shortcuts, personal profiles, a command palette and extensible context menus](#shortcuts-and-command-discovery), with room for broader search later.

**17 December 2026 · Decision 6.6.** The owner selected [selective alerts and centralized Activity](#notifications-and-activity), including background scheduling, progress, agent controls and a summary since the last review.

**17 December 2026 · Decision 7.** The owner selected [hybrid density and a main-workspace-first concept review](#visual-identity-and-concept-preparation). Review the overall editor before proceeding screen by screen.

**17 December 2026 · Visual review.** The owner found Round 1 too similar to the previous Studio layout and asked for a Unity-style Inspector and assignments. [Round 2](StudioConcepts/MainWorkspace/Round2/README.md) explored two full workspaces, dragging a material, choosing an existing reference and finding a component.

**17 December 2026 · Visual review, second pass.** Retain Round 2's Inspector workflow. [Round 3](StudioConcepts/MainWorkspace/Round3/README.md) explored a distinct identity inspired by Cursor/Grok Build and Unreal Editor.

**17 December 2026 · Workspace selection.** The owner chose [Orbit Dark](StudioConcepts/MainWorkspace/Round4/README.md) with white controls on charcoal, a full-height Hierarchy and no default Activity pane.

**17 December 2026 · Inspector selection.** The owner chose [14 · Component Stack](StudioConcepts/Inspector/14-Component-Stack-Refined.png) as the built-in Inspector. Studies 15–18 remain alternatives or interaction references. The [implementation handoff](Phase3Handoff.md) is prepared for a separate agent. No code or builds were part of this design update.

**17 December 2026 · Assignment scope.** The owner expanded the [next-agent handoff](Phase3Handoff.md) to all twelve milestones. After 3A, continue directly to 3B and through 3L. Deliver the integrated editor, creator workflows, standalone export and verification report before the Phase 4 review.

[Overall progress](OverallProgress.md) · [Roadmap](Roadmap.md#phase-3-cosmic-studio) · [General handoff](NewChatHandoff.md) · [Project compatibility](Phase1CCompatibility.md) · [Studio checks](StudioEvidence.md)
