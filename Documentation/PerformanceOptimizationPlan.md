# Cosmic performance optimization plan

**Started on 26 December 2026.** Follow the [implementation and verification report](PerformanceOptimizationReport.md) for measured results and remaining work.

The goal is to make Studio responsive and games faster while preserving the authored image, motion and simulation. Start by eliminating redundant work. Consider changes to lighting algorithms only after the baseline can detect regressions in still images and motion.

This plan covers the existing renderer, Studio, Player and asset pipeline. Follow the [renderer architecture](RenderingArchitecture.md), [asset import requirements](AssetImportRequirements.md) and [local build guide](BuildingFromGit.md). Keep all changes general purpose.

## What the audit established

The local Windows Release audit used a Ryzen 7 5700X, 32 GiB of RAM and an RTX 5070 Ti with driver 616.64. It covered 184 offscreen Player runs, 42,740 recorded frames, 20 Studio launch records and 3,036 GPU submissions in continuous Studio tests. The working tree included changes beyond base revision `ded188e3f953`. Re-establish the baseline on the build under test before comparing changes.

| Symptom | Evidence | What it means for the work |
| --- | --- | --- |
| Long Game startup | Studio reached Ready in 66.58 s on first use and 5.66 s on repeat. Pipeline creation took 60.75 s and 0.12 s respectively. | Measure pipeline creation separately from project loading, material preparation and the first correct image. |
| Repeat compilation | A private Player cache exceeded its 128 MiB persistence limit twice. After a partial save, the same bottle took 61.12 s to prepare pipelines, then 0.80 s on the next visit. | Verify retention under pressure. The inspected Studio cache was below this limit. Its prior history is unknown. |
| Slow view changes | A Lit-to-Depth switch took 3.92 s, including 3.78 s in display preparation and synchronization. The final GPU submission took 0.625 ms. A compatible transfer took 0.27 s in a separate tab test. | Track resource lifetime and synchronization across views. Instantiating 259 street objects took under 0.2 ms once warm. |
| Expensive glass | In Studio, lighting and overlays used 78.71 of 83.10 ms. In Player, a tiny tint change switched the transmission path and increased GPU time from about 81 to 146 ms. | Investigate repeated work per layer and color channel. Six pixels changed by one level in that particular capture. The tint still matters. |
| Expensive foliage and indirect light | The close street used 47.55 ms in Studio. Omitting three grass meshes representing 0.24% of its triangles saved 15.4 ms. Omitting every blended draw still left 25.67 ms. | Profile transparency, indirect gather, surface updates and material resolution independently. Geometry omissions were diagnostic controls only. |
| Work outside the camera | Looking at empty sky in the street scene still cost 9.48 ms in Player, including 8.79 ms of surface lighting updates. | Determine which lighting remains valid and which offscreen surfaces contribute to visible light. |
| Periodic stutter | In a fixed-camera Player interval, all 49 of 1,049 GPU frames over 25 ms followed texture layer replacements. They averaged 35.02 ms versus 11.71 ms otherwise. | Measure the lighting work triggered by publishing a texture separately from copying its bytes. |
| Invisible imported character | One saved FBX conversion consumed 20.72 ms for the same sky image as a 0.68 ms mesh-free control. A fresh conversion of the archived source produced a visible character in 1.86 ms. | Verify visible output and migrate older derived data safely. Reimport on a copy preserved the model identity. |

The saved project had an empty scene. The original unsaved viewport state could not be reconstructed. All recorded launches reached Ready, and no permanent Vulkan hang was reproduced. A Ready event alone cannot establish that the correct model is visible.

## Proposed engineering targets

The initial rendering targets apply to the audited machine at native 1280 × 720, High quality, with Vulkan hardware ray queries and surface-based global illumination. A 60 Hz frame has 16.67 ms available for all work. The measured GPU durations imply roughly **2.85×** faster rendering for the close street and **5×** for the bottle just to fit that budget. These are goals whose feasibility remains to be demonstrated.

| Measure | Audit reference | Proposed acceptance target |
| --- | --- | --- |
| Pipeline preparation with compatible cached data | Repeat runs ranged from 0.12 s to 61.12 s after lost reuse | Under 1 s with full reuse, including repeat visits under cache pressure |
| Warm Studio startup | About 5–9 s in the main cases | Under 3 s to Ready, with time to the first correct frame reported separately |
| Compatible viewport switch | 0.27 s for a transfer, several seconds when rebuilding | Under 100 ms to a current bitmap for a compatible switch |
| Close street | 20.5 completed frames/s | At least 60 frames/s of sustained rendering capacity |
| Glass bottle | 11.9 completed frames/s | At least 60 frames/s of sustained rendering capacity |
| Wide street during texture streaming | About 35 ms on affected GPU frames | Keep those GPU frames under 16.67 ms |
| Simulation | About 120 fixed updates/s | Maintain 120 Hz in the reference workload |
| Image and motion quality | Current correct reference output and authored source | Equal or better, with no lost detail or features |
| Native textures | 8K support is required | Preserve full native detail through Studio and exported Player |
| Vulkan validation | Zero errors in the validation runs | Zero validation errors in all exercised paths |

Measure uncapped capacity separately from Studio's capped preview. Record renderer completions, bitmap delivery and physical presentation separately where each is available. Set independent 1080p and 4K targets after measuring those workloads.

## Quality requirements for every phase

- Keep native resolution, ray tracing, global illumination, shadows, reflections, transparency, refraction and authored material behavior. No automatic quality reductions, hidden substitutions or dropped geometry.
- Where a change removes redundant calculations, require identical output under deterministic replay with matching inputs, camera, timing, sample sequence and history.
- For changes to sampling or history, compare against the accepted baseline and an independent high-quality reference. Examine moving sequences, disocclusion, ghosting, flicker, thin highlights, fine texture detail and indirect light. Require independent review before accepting any difference. Unresolved fidelity questions block adoption.
- Inspect affected regions as well as the entire frame. In the wide street check, opaque geometry occupied only 1.21% of the image. A whole-image average can conceal meaningful differences.
- Use the authored source as the reference when the old output is demonstrably wrong. Document intentional corrections separately from performance gains.
- Never special-case an asset, file, scene, hardware identifier or demo. Keep artist workflows intact. Never conceal delay with a misleading loading indicator or report success from average FPS alone.

## Implementation sequence

### Phase 0 — Establish the baseline

1. Capture repeatable stills and camera paths for glass, foliage, reflections, shadows, emission, indirect lighting, static meshes and animated or skinned characters. Include native 8K maps, mixed sizes and high-frequency detail.
2. Record the build and input hashes, hardware, driver, quality settings, resolution, camera, fixed ticks, random seeds, warm-up, sampling window and cache state. Include 720p, 1080p and 4K.
3. Measure cold and warm starts, first correct frame, placement, reimport, tab switches, navigation, settled edits, split views, Play and standalone Player. Include an unrelated game and a second example for each affected feature.
4. Record CPU work and waits, GPU pass times, memory, allocations, uploads, cache hits, evictions, UI scheduling gaps and frame-time median, p95, p99 and maximum. Keep overlapping worker spans separate from elapsed time.

**Exit check.** Another reviewer can reproduce the baseline, explain the measurement boundaries and detect a deliberately introduced difference in a disposable comparison.

### Phase 1 — Vulkan pipeline compilation · Critical

- Review existing cache compatibility, versioning and bounded saves. Retain useful entries across launches within an explicit disk budget. Handle stale, partial and incompatible data safely.
- Deduplicate concurrent requests. Reuse compatible pipelines across views. Prepare variants needed by active content and schedule predictable future variants asynchronously during earlier loading.
- Evaluate pipeline libraries and reusable shader specialization. Track first use of newly visible features so deferred work does not reappear as a gameplay hitch.

**Exit check.** Repeat cold, warm and over-budget sequences with multiple libraries. Verify hit feedback, elapsed preparation, first correct frame, first-use stalls, disk growth and equivalent captures. Confirm reliable recovery after shader or driver changes.

### Phase 2 — Viewport architecture · Critical

- Treat Scene and Game as views of one engine session. Share compatible GPU resources while isolating camera state, render targets, picking, simulation state and per-view history.
- Apply incremental asset changes. Reuse compatible display resources across shading modes. Avoid redundant submissions and stop superseded work before costly synchronization where safe.
- Keep input processing responsive during GPU preparation. Preserve valid temporal history and invalidate it on incompatible changes. Present the correct scene revision and surface accurate progress or failure.

**Exit check.** Exercise rapid tab changes, Lit and Depth, resize, hidden-view release, split views, placement, camera resets and Play transitions. Verify stable resource counts, current images, correct picking and measured switch latency.

### Phase 3 — Transparency, glass and foliage · Critical

- Reject work early only when a fragment provably contributes nothing to any required output. Check coverage, transmission, depth, shadows and other effects independently.
- Profile overdraw, material evaluation, lighting and ray queries for overlapping layers. Reuse calculations only when their inputs and lighting results are equivalent.
- Investigate sharing work across RGB transmission channels while retaining channel-specific results, layer ordering, physical tint, refraction, coatings and double-sided surfaces.

**Exit check.** Compare neutral and subtly tinted glass, nested shells, continuous alpha, cutouts, foliage, backfaces and moving backgrounds. Verify both visible detail and temporal stability. A threshold that discards small color differences fails this phase.

### Phase 4 — Global illumination · Critical

- Track lighting dependencies precisely. Reuse valid lighting and conservatively invalidate affected regions when geometry, materials, lights or indirect contributions change.
- Improve surface-cache allocation under pressure. The audited street requested 13.09 million lighting samples where 8.39 million fit. Test equivalent material orderings, packing, fallback work and memory use.
- Profile indirect gathering and secondary ray traversal. Evaluate adaptive updates and spatial or temporal sample reuse against high-quality references. Preserve offscreen contributions, indirect shadows, dynamic lighting and correct response to movement.

**Exit check.** Test sky-facing and dense views, camera cuts, moving emitters, newly revealed surfaces, changing geometry and scenes beyond cache capacity. Verify lighting convergence, stability and responsiveness without lowering global quality.

### Phase 5 — Texture streaming and frame pacing · Critical

- Separate texture residency changes from unrelated lighting invalidation. Identify which sampled inputs actually changed and propagate all required lighting updates.
- Avoid duplicate transfers when native texture data already satisfies every consumer. Verify older materials, runtime edits, animation and exported assets before removing a path.
- Stabilize residency decisions, reduce eviction cycles and incomplete transfers, and schedule uploads predictably without withholding full-resolution detail.

**Exit check.** Repeat stationary and moving camera runs under several memory and upload budgets. Correlate promotions, evictions, transfers and following-frame GPU work. Check p99, worst frames, time to full detail and image quality around each transition.

### Phase 6 — Asset preparation and importing · High

- Update derived content incrementally. Reuse unchanged decoded textures, geometry and material data. Profile parallel processing of large textures and avoid rebuilding unaffected libraries.
- Track converter versions separately from source integrity. Detect obsolete conversions and migrate safely, preserving original bytes, dependencies, model identities, placements, overrides, UVs, materials, rigs and animation.
- Cover glTF, GLB, FBX and OBJ as first-class formats. Include the older invisible FBX case and unrelated assets. A valid import that loses detail or motion remains a failure.

**Exit check.** Drop, place, reimport, save, reopen, cook, export and run each format. Verify visibility, identity, animation, full-resolution mip availability and source hashes. Check cancellation, failed migration and recovery of the previous working project.

### Phase 7 — CPU, editor and simulation overhead · High

- Profile allocations, synchronization, hierarchy and inspector refreshes, render scheduling and UI waits. Separate CPU work from time waiting on the same GPU submissions.
- Avoid redundant redraws during continuous input, settled edits and selection. Preserve the submissions required for temporal quality, updated state and picking.
- Measure both views together with animated characters, physics and active game scripts. Check input latency and simulation consistency under sustained GPU load.

**Exit check.** Verify fixed-tick progression, edit responsiveness, correct selection, frame delivery and allocation behavior under active gameplay and split-view editing.

### Phase 8 — Independent verification and stress testing

Repeat the full audit with independent reviewers after integration. Include empty projects, large environments, dense vegetation, layered glass, reflective materials, moving and skinned characters, many lights, large texture collections and unrelated games. Exercise rapid imports and reimports, repeated restarts, viewport switching, long gameplay sessions and exported builds.

Compare every target with the Phase 0 baseline. Report regressions, unresolved cases, untested hardware and remaining limits. Fix confirmed defects, rerun affected checks and repeat independent review. Keep unmet targets open.

## Coordination and evidence

Begin with Phases 0–2 to make subsequent measurements reliable. Prioritize transparency and indirect lighting next. Coordinate lighting invalidation and texture streaming across Phases 4 and 5. Keep integration and verification under one build owner.

| Proposed responsibility | Owner |
| --- | --- |
| Renderer architecture, integration, shared build and final verification | Lead |
| Vulkan pipelines and resource management | Agent 1 |
| Lighting, transparency and shader optimization | Agent 2 |
| Streaming, asset preparation and editor responsiveness | Agent 3 |

Use the existing Release build tree and the local build driver. Run one timed GPU workload at a time. Use local verification only, with no CI or paid GitHub features. Assign independent reviewers who did not implement the change. Coordinate shared files before editing.

For each phase, maintain an optimization report with the baseline, hypothesis, implementation, affected inputs, before-and-after measurements, memory and storage costs, visual comparisons, test commands, independent review findings, remaining risks and acceptance decision. Update the [implementation record](GeneralPurposeFixes.md), [roadmap](Roadmap.md) and affected architecture notes as implementation progresses.

Keep private captures, editable projects, source art and raw logs outside the repository. Preserve concise reproducible evidence. A measured speedup qualifies for adoption only after the relevant correctness, fidelity and independent review checks pass.
