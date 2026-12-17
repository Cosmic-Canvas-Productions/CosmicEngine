# Phase 2C · Temporary storage and memory lifetimes

[Live report](Phase2Report.md) · [CPU teams](Phase2B.md) · [Engine Core](EngineCore.md)

## Ownership

| Resource | Release and failure behavior |
| --- | --- |
| Engine services | A runtime owns the profiler, diagnostics and bounds storage. A ref-counted recorder may outlive that runtime while a loader finishes. It carries measurements and no scene pointers. |
| World | The owner publishes a validated session. Scripts, extraction and any joined work finish before replacing the old world. Prepared worlds keep their own graph, parser and population limits. An unsuccessful activation keeps the current world. |
| Frame | At most 255 extra cameras and one primary. Validation uses a bounded pointer array on the stack. No view pointer escapes. The GPU frame slots have separate fences. |
| Job | A job can use its own `ScratchArena` backed by a shared `TrackingResource`. Release local containers before the job returns and join every borrower before releasing a parent budget. No cross-thread bump allocator. |
| Streaming | The opened pack charges page reservations including concurrent reads. The last lease returns those bytes. Contiguous uploads have a separate limit. Canceled requests release prepared state. |
| Assets | A published library owns shared immutable streams. A live indexed selection may release its CPU payload after a complete preload. Usage and shared payload must not be added together. |
| GPU | The existing device limit checks allocator requirements before committing allocations. A display pipeline stays alive on every submitted camera frame using it. Release after a successful frame fence, completed pick, queue drain or capture fence covering the queue. Failed waits never imply completion. Teardown retains the existing device-loss path. |
| Editor | Commands borrow one small arena under exclusive scene access. Persistent edits copy values to session-owned storage. History keeps its own limit and cannot hold a command view. A failed operation only unwinds its own temporary values. |

## Storage policy

[ScratchArena](../Engine/Core/ScratchArena.hpp) is a single-owner PMR memory resource. It allocates a page lazily. Aligned suballocations advance a cursor. When the last page client releases its block, reset the cursor. Large, unusually aligned or overlapping requests that cannot fit are charged directly to the upstream allocator and freed on deallocation. An idle page yields to a burst that would otherwise exceed the limit. `trim()` cannot release an in-use page. The cap covers actual reserved payload bytes including cache slack. Allocator metadata is outside this count.

Each runtime may retain 64 KiB for command conversion. The separate scratch limit is 64 MiB, equal to the default history budget. It covers the largest legal transform list. The seven lists cover script field values and changes, grouping targets, prefab bindings and placements, bodies and transforms. Vectors transferred into a persistent owner keep their original allocator. Commands still validate input and scene revision before publication.

[The control](../out/Logs/p2cScratch01.log) modeled 2,048 commands staging up to 512 poses and identifiers. Both variants produced hash `4073983340410234880`. The dedicated allocator made 4,096 upstream requests. The arena made one, then zero on a second pass. Its peak was 45,056 live bytes and 65,536 reserved. This justifies retaining a small command page. Undo records, strings, scene edits and caller allocations are separate costs.

## Human and agent inspection

Refresh the existing Studio engine trace panel. The memory summary shows the tracked runtime, undo bytes and limit, asset payload and GPU usage with sample age. Hover over the summary for the scratch peak, requests, actual upstream allocations, trace ring size, device reservations, driver budget where supported and display pipeline references.

Call `play_trace` with `{"limit":0}` for the same read-only `memory` report without returning events. No recording, scripts, file access or simulation advance is needed. The additive page field leaves exported trace schema 1 unchanged. The C interface checks the provided structure size. A larger tool output page still has the same 64-event limit.

- `runtime` covers tracked engine services only. `scratch` separates current, peak, reserved, request and failure counts. `historyBytes` is the active session's logical undo charge. `traceBytes` counts allocated event capacity even after recording stops. Clearing while stopped releases the ring.
- `assetPayloadBytes` represents the current CPU payload. `streaming` reports the indexed store when available. It includes in-progress reservations.
- `gpu` is the latest coherent observation. The graphics owner samples after the first successful submission, on recorder changes and then at 120-submission intervals. The read itself issues no driver calls. Inspect `ageNs`, `world` and `submission` when activity stops or changes world. A missing device or unsupported driver budget remains unavailable. A missing application limit means uncapped. Driver usage can include other allocations.
- Counts overlap and omit third-party allocators. For whole-process trends use the working set, private commit and managed samples in the trace. Compare retained bytes only after a stable warm-up and equivalent work.

## Verification

- [Core](../out/Logs/p2cCore02.log) and [12 repetitions each of scratch and telemetry](../out/Logs/p2cScratch02.log) passed. Coverage includes injected allocation failure, over-alignment, live-page trim refusal, integer limits, sibling cancellation, 4,096 bounded jobs and 10,000 coherent device observations under concurrent reads.
- The [C17 bridge and scene tests](../out/Logs/p2cBridgeEvidence02.log) ran 512 transform edits with undo and redo. One 65,536-byte page served those commands. Across 128 play and stop cycles each stopped reading was 159,744 tracked bytes. A separate runtime created, transformed and undid 4,096 objects four times. Its scratch peak was 327,680 bytes and its reservation returned to zero. Invalid snapshot sizes and an invalid edit preserved state.
- The same run verified exact and insufficient level limits, 65,536 pool copies, 2,097,152 allocation-free visibility edits, a 262,144-object hierarchy and zero native hot allocations through tracked and legacy script updates and retries. The script API remained 50.
- [Offscreen](../out/Logs/p2cGPU01.log) and [ray-enabled](../out/Logs/p2cRays01.log) streaming tests passed with synchronization validation. A deliberate GPU budget failure preserved the live revision and reference pixels. A frame held one display lease on submission and zero after drain. The ray test returned to 43,368,720 allocated GPU bytes.
- [Managed](../out/Logs/p2cManaged02.log), [MCP](../out/Logs/p2cMCP02.log) and [Studio](../out/Logs/p2cStudio02.log) passed, including the status-only baseline and Studio trace panel before and after arming. The full viewport agent and packaged comparison run in Phase 2G.

Reproduce with `.\Cosmic.ps1 Test -Suite Core -Configuration Release -Offline -AllowLarge`, then use `Headless`, `Managed`, `MCP` and `Studio` as the suite in turn. The two GPU modes use the Desktop `CosmicStreamRendererTests` executable, first without arguments and then with `--rays`, synchronization validation enabled and an offscreen target.
