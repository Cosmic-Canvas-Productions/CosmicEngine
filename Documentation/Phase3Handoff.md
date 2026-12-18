# Cosmic Studio · Phase 3 agent handoff

**17 December 2026 · Full implementation assignment for the next agent · 3A–3L**

[Prompt](#prompt-to-send) · [All twelve milestones](#full-phase-3-assignment) · [Approved references](#approved-references) · [First working increment](#first-working-increment) · [Verification](#verification-and-report) · [Final delivery](#final-delivery) · [Full Phase 3 design](Phase3.md)

The owner assigned the entire phase to the next implementation agent. Send the prompt below to an agent with access to the same working directory. It supersedes the earlier instruction to pause after the architecture study. The review point is the end of 3L, before Phase 4.

## Prompt to send

```text
Implement and verify all of Cosmic Studio Phase 3 in D:\CosmicEngineNew, covering every milestone from 3A through 3L. Read Documentation/Phase3Handoff.md and Documentation/Phase3.md first. Inspect the approved Orbit Dark 12 and refined Component Stack 14 images.

Start with 3A and continue automatically through 3L. Report progress at each milestone and keep working without waiting for routine approval. Keep Documentation/Phase3Report.md current, including evidence, unresolved issues and the next step.

Build the open-source Avalonia editor with a protected core, package and C# extensibility, shared UI authoring and validated human and MCP workflows. Preserve the existing editor, renderer, games, projects and recovery files. Use focused incremental builds, monitor disk growth and measure performance throughout.

Finish with integrated Windows verification, complete creator workflows through Studio and MCP, and a tested standalone export. Deliver the runnable editor and player, launch instructions, screenshots, test results, measurements and remaining limitations. Stop before Phase 4 for our review.
```

## Full Phase 3 assignment

Use the [complete milestone descriptions and checks](Phase3.md#proposed-milestones) together with the [owner's decisions](Phase3.md#decisions). Cover all twelve stages. The table below describes what the next agent should be able to demonstrate as the work progresses. Carry each capability forward into the same editor. Keep the existing WPF host usable during migration.

| Stage | Working result to demonstrate |
| --- | --- |
| 3A · Architecture | Complete the [first real edit](#first-working-increment) and [architecture checks](#remaining-phase-3a-checks). Use measurements to select docking and viewport transport. Record the results and continue into 3B. |
| 3B · Packages | Create, resolve, install, update and remove packages through the [Package Manager](Phase3.md#package-manager). Cover engine, project and user scopes, direct sources, self-hosted registries, lockfiles, caching, overrides, forks and conflict recovery. Export without personal tools. |
| 3C · C# extensions | Discover a local window and Inspector, package them and exercise both extension APIs. Verify reload, diagnostics, fallback, trust decisions, isolation and safe mode. Protect the core and its Play controls. |
| 3D · Shell | Use Orbit Dark with menus, a command registry, palette, shortcuts, docking, floating groups, presets, local profiles, alternate panel providers and on-demand Activity. Recover a layout without losing drafts or moving Play. |
| 3E · Viewports | Operate Scene and Game across displays with independent Scene cameras and one simulation. Verify navigation, overlays, picking, snapping, focus, camera previews and frame pacing. |
| 3F · Hierarchy and Inspector | Use Inspector 14 in a large scene. Verify virtualized search, locking, visibility, metadata-driven fields, property drawers, reference assignment, component attachment and undoable multi-selection edits. |
| 3G · Content | Browse assets, previews and dependencies. Import, move and reimport external art. Show cancellation, missing-reference handling and safe cache management without losing assignments. |
| 3H · World authoring | Place objects and cameras, create and reuse prefabs, edit overrides and reopen a multi-level scene with references intact. |
| 3I · Play and debugging | Inspect live state, pause, step, resume, replay and restore a checkpoint. Preserve edit state and apply selected changes explicitly. Compile during Play and activate compatible gameplay code after Stop. |
| 3J · Specialized tools | Author materials and graphs, edit an animation timeline, visualize physics and build UI with the visual designer, XML and C#. Compare game previews with the exported player. |
| 3K · Collaboration | Complete the same authoring work through authorized MCP operations. Test temporary workspaces, review history, conflicts, grouped undo, permission revocation and disconnect without disturbing a human's draft. |
| 3L · Integration | Verify project creation, portability, read-only inspection, copy upgrades, settings, build profiles, profiling, recovery and export on a matched installation. Complete [final delivery](#final-delivery). |

**How to proceed.** Run focused checks and report each milestone, then continue. Exercise shared UI, package boundaries and MCP throughout development. If a check fails, keep the failure visible, fix its cause and repeat it. Continue independent work while resolving blockers. When resuming a session, read the report and inspect the current checkout before continuing from the first unfinished task.

**Open choices.** Use the [open decisions](Phase3.md#open-decisions) to identify where evidence or owner input is still needed. Choose reversible implementation details consistent with the approved designs and record the rationale. Keep optional proposals such as general-purpose FBX import distinct from confirmed features. Ask for input on genuinely blocking product decisions while advancing unaffected work.

## Approved references

| Open these images before designing controls | What the image decides |
| --- | --- |
| [12 · Orbit Dark](StudioConcepts/MainWorkspace/Round4/12-Orbit-Dark.png) | Main window, charcoal panels, white controls, fixed centered Play/Stop, Pause and Step, full-height Hierarchy, central Scene and Game tabs, lower Project dock, right Inspector and quiet status bar. Keep Activity accessible on demand, with no permanent counters. |
| [14 · Component Stack, refined](StudioConcepts/Inspector/14-Component-Stack-Refined.png) | Inside the Inspector this image takes precedence over 12. Use header search on demand, a selection lock, an editable name, compact collapsible sections, aligned fields, distinct XYZ values, typed reference slots with circular pickers and one searchable Add Component action. |

[Material drop](StudioConcepts/MainWorkspace/Round2/05-Sponza-Material.png), [object picker](StudioConcepts/MainWorkspace/Round2/06-Select-Transform.png) and [audio picker](StudioConcepts/MainWorkspace/Round4/13-Orbit-Dark-Audio-Picker.png) show assignment behavior. Use the Orbit Dark palette. [Studies 15 and 16](StudioConcepts/Inspector/README.md) are alternatives. Omit their permanent grid, row of reset controls and pinned section. Studies 17 and 18 illustrate later interactions. Keep the approved PNGs and prompts intact.

Implement real controls driven by supported data. The images show example fields and assets. Avoid hard-coding the Clay Pot, adding a new scene schema for Tag or Layer, or rendering a screenshot as the UI. Match the visual hierarchy at practical dock widths. Exact fonts, spacings, theme values and popup details remain open. The next proposed **design** review is the Project browser.

## Read and inspect

1. Start with [NewChatHandoff](NewChatHandoff.md), [renderer progress](RendererProgress.md), [rendering architecture](RenderingArchitecture.md) and the [root README](../README.md). Check [Phase 2 results](Phase2G.md) and the [roadmap](Roadmap.md#phase-3-cosmic-studio). At handoff the checkout was on `codex/phase-2` at `f15065e`. The last locally verified source was `713bf80`. Inspect the current branch, working tree and kit fingerprints before editing. Leave other people's changes intact.
2. Use [Phase 3 decisions](Phase3.md#decisions), [workspace](Phase3.md#workspace-and-visual-direction), [Inspector](Phase3.md#inspector-concepts), [package trust](Phase3.md#package-trust-and-execution), [extension API](Phase3.md#editor-extension-api), [shared UI](Phase3.md#cosmic-ui-option-b) and [milestones](Phase3.md#proposed-milestones) as the design record. Distinguish confirmed choices from proposed API names, libraries, timing budgets and milestones.
3. Trace an edit through the [current Studio workflow](https://github.com/Cosmic-Canvas-Productions/CosmicEngine/blob/618496d8ef7be5a54ca1d06ffc0bc0d770ba2c1d/Documentation/Studio.md#edit-a-scene), [draft rules](https://github.com/Cosmic-Canvas-Productions/CosmicEngine/blob/618496d8ef7be5a54ca1d06ffc0bc0d770ba2c1d/Documentation/Studio.md#keep-unfinished-edits), [script fields](ScriptComponents.md#edit-through-mcp) and [viewport ownership](StudioEvidence.md#who-owns-each-operation). Inspect the current code before deciding which services to share.

| Concern | Existing starting points |
| --- | --- |
| Window and Inspector | [Shell](https://github.com/Cosmic-Canvas-Productions/CosmicEngine/blob/618496d8ef7be5a54ca1d06ffc0bc0d770ba2c1d/Studio/Editor/Shell.xaml.cs), [Inspector](https://github.com/Cosmic-Canvas-Productions/CosmicEngine/blob/618496d8ef7be5a54ca1d06ffc0bc0d770ba2c1d/Studio/Editor/Inspector.cs), [drafts](https://github.com/Cosmic-Canvas-Productions/CosmicEngine/blob/618496d8ef7be5a54ca1d06ffc0bc0d770ba2c1d/Studio/Editor/InspectorDrafts.cs), [values](https://github.com/Cosmic-Canvas-Productions/CosmicEngine/blob/618496d8ef7be5a54ca1d06ffc0bc0d770ba2c1d/Studio/Editor/InspectorValue.cs), [hierarchy](https://github.com/Cosmic-Canvas-Productions/CosmicEngine/blob/618496d8ef7be5a54ca1d06ffc0bc0d770ba2c1d/Studio/Editor/Outline.cs) |
| Project commands and Play | [Studio commands](https://github.com/Cosmic-Canvas-Productions/CosmicEngine/blob/618496d8ef7be5a54ca1d06ffc0bc0d770ba2c1d/Studio/Editor/StudioCommands.cs), [Play stream](https://github.com/Cosmic-Canvas-Productions/CosmicEngine/blob/618496d8ef7be5a54ca1d06ffc0bc0d770ba2c1d/Studio/Editor/PlayStream.cs), [script components](ScriptComponents.md) |
| Presentation | [Render worker](https://github.com/Cosmic-Canvas-Productions/CosmicEngine/blob/618496d8ef7be5a54ca1d06ffc0bc0d770ba2c1d/Studio/Editor/RenderWorker.cs), [managed viewport](https://github.com/Cosmic-Canvas-Productions/CosmicEngine/blob/618496d8ef7be5a54ca1d06ffc0bc0d770ba2c1d/Studio/Editor/Viewport.cs), [native viewport](../Studio/Viewport/Viewport.cpp) |
| Regression examples | [Inspector](https://github.com/Cosmic-Canvas-Productions/CosmicEngine/blob/618496d8ef7be5a54ca1d06ffc0bc0d770ba2c1d/Tests/Managed/StudioChecks/InspectorTests.cs), [drafts](https://github.com/Cosmic-Canvas-Productions/CosmicEngine/blob/618496d8ef7be5a54ca1d06ffc0bc0d770ba2c1d/Tests/Managed/StudioChecks/DraftTests.cs), [agents](../Tests/Managed/StudioChecks/AgentTests.cs), [frames](https://github.com/Cosmic-Canvas-Productions/CosmicEngine/blob/618496d8ef7be5a54ca1d06ffc0bc0d770ba2c1d/Tests/Managed/StudioChecks/FrameTests.cs) |

## First working increment

**Demonstrate a complete edit before expanding the shell.** Use a disposable project copy with a matching kit. [Meridian](ScriptComponents.md#try-it-in-the-starter) has a documented C# override. Check the current sample's metadata and choose a supported mesh, material or object reference. Use Relay for physics and Play checks. The Sponza rendering in the concept is a visual reference.

1. Establish the current Windows WPF baseline and a repeatable launch path. Introduce an opt-in open-source Avalonia host. Keep the existing WPF launch and kit working. Factor shared behavior out of UI-specific handlers where necessary. Keep one authoritative document, selection service, undo history and engine-owned 120 Hz simulation per session.
2. Open the copy, select a real object through the virtualized Hierarchy or viewport and show it in Inspector 14. Reject delayed picks from an old world or camera. Support keyboard navigation and a visible focus ring. Keep an Inspector lock independent of global selection.
3. Edit one transform axis and a saved script override. Preserve sibling coordinates and unrelated overrides, including when a command replaces the whole field list. Validate before committing. One completed gesture yields one undo entry. Escape cancels the gesture. Keep incomplete input attached to its original target across selection changes. Surface conflicts with concurrent edits. Save and Play use committed values.
4. Assign the same compatible reference two ways. Drag it from Hierarchy or Project, then undo and choose it through the circular picker. Both routes use the same validated operation. Show the assigned name and type. Preserve the previous assignment on cancellation, an incompatible drop or a stale target. Keep component attachment separate. Searching Add Component changes nothing until a valid result is chosen.
5. Verify undo, redo, save as a separate copy, reopen and inspect the same data through the connected Studio MCP session. Exercise an incoming edit while a draft is pending. Recheck the revision and target, reject a stale write, keep the draft available and leave unrelated fields intact. MCP shares authorized project operations. C# scripts define editor windows and inspectors.

## Remaining Phase 3A checks

| Question | Evidence to collect |
| --- | --- |
| Can Scene and Game move safely? | Float a running Game view beside Scene, move between monitors, resize, change scale, lose focus and redock. Check one simulation, separate view state, correct picking, input release, drafts and fixed main-window controls. Exercise display loss where possible. Record any unavailable hardware coverage. |
| How should frames reach Avalonia? | Compare current CPU image transfer with a native Vulkan child surface and GPU texture sharing on matched inputs. Check synchronization, overlays, clipping, DPI, history, idle redraw, resize and recovery. Document feasibility, measurements and limitations before choosing a path. [Dock](Phase3.md#first-technical-comparison) is one candidate. Record versions, licenses, dependencies and notices for any proposed adoption. Keep the free build path. |
| Can a creator extend Studio safely? | Compile and discover one trusted project-local C# window and a custom Inspector through the ordinary extension route. Show fallback, diagnostics and draft safety on failure. Keep the host, Play controls and permissions protected. Keep unknown code inactive. Defer gameplay code activation during Play until Stop. |
| Can one UI component serve tools and games? | Exercise [one shared component](Phase3.md#one-authoring-model-two-presentation-paths) and the [hybrid layout check](Phase3.md#hybrid-layout) on Avalonia and the native game path. Keep [XML layout documents](Phase3.md#xml-layout-documents) independent of Avalonia and retain C# authoring. Compare layout, clipping, focus and hit regions after a resize. Keep existing game UI working and exported players free of Avalonia and editor dependencies. |

After recording the architecture results, continue directly to the [Package Manager](Phase3.md#package-manager) in 3B and the remaining [Phase 3 milestones](#full-phase-3-assignment). Keep the first working edit as a regression check through 3L.

## Verification and report

- Follow the [build and storage guide](Phase1CBuild.md#available-commands). Inspect `.\Cosmic.ps1 Status`, `.\Cosmic.ps1 Storage -Json` and `.\Cosmic.ps1 Plan -Affected -Offline` before building. Reuse configured outputs. Run focused Studio, MCP and relevant sample checks plus new coverage for the Avalonia host. Existing WPF tests alone cannot prove the new UI. Use one GPU workload at a time. Avoid repeated full builds and keep generated output under `out/`.
- Preserve the original projects, saves, Sponza FBX and textures, Lightwell, Relay, Starline, other samples, earlier builds and snapshots, existing installations and exports, `D:\CosmicRecovery` and the independent Hub workspace. Keep exact kit pins. Use isolated saves and separate upgrade copies. Avoid unrelated renderer work, blanket cleanup and remote publication.
- Compare [performance](Phase3.md#performance-and-verification) with WPF using the same inputs, scene, hardware, driver, scale and warmup. Record selection-to-display and edit times, idle CPU, frame pacing, allocations, memory growth and disk usage. Include medians, p99 and worst stalls where sample counts support them. Separate provisional targets from observed regressions.
- Keep a single dated `Documentation/Phase3Report.md` for 3A–3L. Give each milestone a status, revision and kit identity, implementation summary, reproducible checks, results, measurements, artifact paths, open issues and next action. Link detailed evidence instead of copying long logs. Distinguish passed, failed, blocked and untested cases. Give regular chat updates and share a runnable build as soon as one is ready while continuing through the remaining stages.

## Final delivery

1. **Verify the integrated editor.** Run the [Windows integration checks](Phase1CBuild.md#verification-levels) on the final candidate and the new Avalonia, package, extension, UI, recovery and MCP checks. Exercise the [sample compatibility list](Phase3.md#end-to-end-creator-exercises), including Sponza, Lightwell, Relay and Starline. Verify Starline's 6,420-tick reference, save behavior, UI, sound, recording and export. Preserve the comparison builds.
2. **Demonstrate the full creation workflow twice.** Start from an empty project in Studio. Import external art, build a level, configure physics, attach C# components, add UI and sound, save, reopen, play and export. Repeat through authorized source editing and MCP on a separate project. Exercise conflict recovery and grouped undo. Launch the standalone exports without the editor or its packages and compare the results.
3. **Deliver the working artifacts.** Provide paths and exact launch instructions for the tested editor, editable example and standalone player. Include screenshots of the workspace, Inspector, scaled and floating views, the verification report, performance comparisons, disk usage, known limitations and the path back to the existing WPF host. Update the roadmap, overall progress and general handoff to reflect verified results.
4. **Finish Phase 3 and pause for review.** Reconcile all twelve milestones against their checks. Resolve regressions and report any remaining gaps accurately. An unavailable check stays unverified. After 3L and final delivery, stop before Phase 4.
