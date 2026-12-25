# Cosmic engine core

The [Phase 2 report](Phase2Report.md) links the [scheduler](Phase2B.md), [temporary memory and resource lifetimes](Phase2C.md), [prepared travel](Phase2D.md) and [world storage decision](Phase2E.md). Use [Phase 2F](Phase2F.md) for batch scripting and detached upgrades. [Phase 2G](Phase2G.md) covers the integrated checks.

Cosmic manages execution. [Lightwell](../Samples/Lightwell/Main.cpp) and [Sponza](../Samples/Renderer/Main.cpp) supply native callbacks. [Orbit](Managed.md) and [Meridian](Content.md) load scenes with attached C# components. Their native host and the headless tools reuse the same script driver, transform evaluation and [scene operations](Scenes.md). [Studio](Studio.md) hosts the editor. The optional [Jolt module](Physics.md) runs gameplay physics on the fixed clock. [Game levels](GameLevels.md) share progress and one game tick across scene changes.

## Ownership

| Library | Current role | Dependencies |
| --- | --- | --- |
| `Cosmic::Core` | Fixed time, frame sequencing, optional playback requests, diagnostics, tracked CPU allocation and parallel batches | C++23 and threads |
| `Cosmic::Application` | Main-thread lifecycle, window, events, input and real-time sampling | Core and SDL3 |
| `Cosmic::Scene` | Documents, hierarchy, validation, history and isolated play | Core, GLM and yyjson |
| `Cosmic::Renderer` | Camera groups, GPU work, presentation, capture and device recovery | Existing renderer libraries and platform bindings |
| `Cosmic::SceneRenderer` | Asset resolution, scene extraction, light and camera data, delayed pick validation | Scene and Renderer |
| `Cosmic::Content` | [Import, provenance and cooking](Content.md) for glTF and GLB, immutable libraries and pack files | Scene, surface charts and private codecs |
| `Cosmic::ContentRenderer` | Background preparation, revision checks and installation between logical frames | Content and SceneRenderer |
| Optional .NET host | Script dispatch and headless tool access over a versioned C interface | Scene, .NET 10, official C# MCP SDK for the tools |

The renderer and application can be used independently. One application owns the SDL event queue. Declare it before creating the renderer so the native window survives every device restart. Each game owns its world, rules, key bindings, GPU resources and configuration. C++ scope handles partial construction and reverse-order teardown. The application rejects a second live host and recursive or repeated runs. A session can contain many worlds over time.

Use `WindowMode::Interactive` to show the window once startup succeeds. `Hidden` retains a presentation surface for tests. `Offscreen` skips SDL video, window creation and event polling. The samples keep their existing renderer constructors. See the [renderer integration guide](UsingRenderer.md).

## One logical frame

1. Drain platform events. Handle close requests and coalesce resize notifications. On focus loss release held keys and relative mouse capture. A minimized window waits for events and discards elapsed idle time.
2. On a new frame, dispatch keyboard, pointer and enabled gamepad events in order. Call `begin` once for gameplay input, reloads or mode changes. Process at most one optional playback request.
3. Run zero or more `fixedUpdate` callbacks. A tick number starts at one. Both the callback and the clock expose time at the end of the current tick.
4. Call `update` once. Publish the scene shared by all cameras. A paused simulation can still render and process editor input.
5. Call `render`. Return `Complete` to advance the frame index. Return `Retry` if the surface needs recovery. Return `Subframe` for another successful exposure sample within the same output image. Only the render callback repeats. A render attempt can rebuild view-dependent data, but must never advance gameplay. Keep pending cuts, picks and filenames until accepted.

While a frame is pending, the host still handles close and resize events. It buffers new game input for the next frame. The SDL adapter retains at most 4,096 input events. Overflow clears the pending batch and held state, increments the drop counter and writes a diagnostic. In automated modes, repeated surface failures or a minimized window trigger a configurable timeout. An exception in a game callback ends the session. A successful start gets exactly one stop callback even on failure. If shutdown also fails, the original exception propagates.

The following example uses only the application library. Its render callback stands in for a renderer and completes three frames without a window.

```cpp
#include <Application/Application.hpp>
#include <SDL3/SDL_main.h>

int main(int, char**) {
    cosmic::Application app({
        .mode = cosmic::WindowMode::Offscreen,
        .schedule = {{120, 12}, 4},
        .frameLimit = 3
    });
    cosmic::ApplicationCallbacks game;
    uint64_t ticks = 0;
    game.frame.fixedUpdate = [&](const cosmic::FixedTime& time) { ticks = time.tick; };
    game.frame.render = [](const cosmic::FrameTime&) { return cosmic::FrameResult::Complete; };
    const auto run = app.run(game);
    return run.frames == 3 && ticks == 12 ? 0 : 1;
}
```

## Time policy

[FixedStepClock](../Engine/Core/FixedStepClock.hpp) takes elapsed nanoseconds or exact integer ticks. It stores a whole tick count and a remainder in billionths of a tick. The clock splits whole seconds from fractional time before multiplying by the frequency. This preserves fractional rates such as one tick per 8⅓ ms without rounding the tick period. Simulation seconds derive from ticks divided by frequency. `alpha()` gives the remaining fraction in [0, 1) for interpolation.

- Interactive Lightwell uses 120 Hz with a 12-tick catch-up budget. After a stall, excess whole ticks are reported and discarded. The fractional phase survives. A ten-second stall from rest runs 12 ticks, drops 1,188 and leaves no backlog.
- An active scripted Lightwell frame spans exactly four ticks at 30 Hz. Its still images and the held portions of lifecycle tests remain stationary. `Space` pauses play. `F6` requests one tick while paused. Reset clears time and phase and preserves the pause state. Modal dialogs, reloads and restarts rebase elapsed time.
- Sponza samples the tour using the requested first frame, completed frame count, frame rate and shutter slice. Its free camera and interactive animation use a separate 50 ms upper bound. An exposure can contain several accepted renderer submissions. A failed exposure restarts at slice zero.
- The application measures elapsed time between the starts of logical frames. Render repeats see the original frame and tick batch. In real-time play the next frame accounts for time spent in retries and exposure samples, subject to the same catch-up limit. Call `resetElapsed()` to exclude a blocking operation such as device recreation. Minimize and restore already rebase the clock. A direct `FrameScheduler` caller supplies zero on a pending frame and the full interval on the next fresh frame.
- Without a fixed callback the host leaves simulation time alone. Automated captures derive presentation time from the requested rate.

A nonzero `FixedStepConfig::tickLimit` sets an inclusive last simulation tick. The clock caps scripted and real-time advances before dispatch. Reaching the limit clears the fractional phase and excludes wall time beyond the endpoint from dropped work. A final render can retry or finish multiple subframes. The application exits after the last complete frame. The default limit of zero leaves the clock unbounded.

## Physical controls and game input

The [action map](../Engine/Core/Actions.hpp) combines several physical sources for one button. A source may drive multiple buttons. A press and release between fixed ticks survive as a pulse. Another source that still holds a button prevents an early release. Focus loss and queue overflow clear pending input. A paused frame without a simulation step discards taps and retains the current physical levels.

The [SDL adapter](../Engine/Platform/Controls.hpp) accepts movement, digital actions, a left stick and trigger thresholds. A game enables controller support in `ApplicationConfig` and supplies `ApplicationCallbacks::controls`. The application samples it once per fixed update and never during a render retry. See the [native example](LocalSDK.md) and [C# controls](Actions.md) for usage.

The player can record the logical input at every tick. A C++ player, .NET project and MCP client share a 120 Hz time base. A recording captures the final matrix fingerprint and excludes external effects, random seeds and presentation timing. Recorded inputs can be [inspected and replayed over MCP](Actions.md#give-a-recording-to-an-agent) only when selected by the operator.

## Humans and tools

The main thread owns mutable engine state. Use `Application::control` for local simulation commands at a frame boundary. Native code can call `enablePlayback()` before running and pass the returned shared [Playback](../Engine/Core/Playback.hpp) endpoint to another thread. This is opt-in. The shipped samples start no network service.

A tool requests `Inspect`, `Pause`, `Resume` or `Step`. Each request returns a future. **Never block the frame thread on a playback future.** A completed reply contains an owned snapshot with the control revision, frame and tick counts, simulation seconds and pause state. Pass the last observed revision with a mutation. A local reset or intervening control change invalidates a stale request. Automatic simulation ticks leave the control revision alone.

| Reply | Meaning |
| --- | --- |
| `Completed` | The requested operation and its logical frame finished. |
| `Stale` | The control revision changed. Inspect the returned state before retrying. |
| `Invalid` | The operation did not apply, for example stepping a running world. |
| `Busy` | All 32 waiting slots are occupied. The request never entered the queue. |
| `Closed` | The host exited before completion, or this endpoint belongs to an old session. |
| `Failed` | The frame processing the request failed. The caller must not assume a rollback. |

Only the first three outcomes include a completed snapshot. The frame thread uses a nonblocking lock attempt when requests are waiting. A slow producer can defer delivery by a frame. A paused application still renders. A minimized app services gameplay requests on restore. Shutdown resolves outstanding requests before invoking the stop callback.

The [MCP server](Managed.md#local-mcp-server) controls its own headless project. It validates scene revisions and script ticks, supports creation and transform batches with undo and shares the same scene implementation as the graphical C# player. It does not connect to a window or the native playback queue. An optional preview renders a frozen world in a separate offscreen process with scripting disabled. Save a new scene and open that copy in the player to transfer edits between processes.

A managed script runs during startup, fixed updates and shutdown. Its callback can change a scoped local transform and read a snapshot of the world pose, inputs and clock. The native driver validates and commits all poses together before publishing to the renderer. The [transform comparison](CoreEvidence.md#scene-storage) and [gameplay storage study](GameplayEvidence.md) describe why the compiled scene hierarchy remains independent of a gameplay ECS.

## Game-owned simulation

[Switchyard](Switchyard.md) is a test of a C++ simulation called by multiple C# components. At tick zero the components register their roles. [A second pass](ScriptComponents.md#read-live-component-state) checks the board before gameplay begins. Once per tick the shared service advances the simulation and publishes a fixed-size packet to the scripts. A tool can read declared fields from the completed tick without running callbacks or advancing time. This game uses a private Flecs world. Cosmic and the renderer can build without it. Dynamic cart IDs are separate from the persistent IDs of the display objects.

## Diagnostics and memory

`Application::log()` gives access to a bounded, thread-safe diagnostic history. Producers write into preallocated records. Readers own their copy, can resume after the last sequence, and can detect missed messages. The default ring contains 256 records, each with a 48-byte category and 512-byte message. Truncation preserves UTF-8 code point boundaries and is flagged.

The [script log](ScriptDiagnostics.md) records the active play generation, tick, object ID, component ID and failure phase. A headless project initializes its ring on first play and keeps it through rollback and shutdown of the play world. The native reader returns a cursor and an exact count of overwritten messages. The C# and MCP interfaces expose the same records. See the [failure cases and cost measurements](DiagnosticEvidence.md).

`TrackingResource` wraps a C++ polymorphic memory resource. It checks an optional byte limit before allocation, preserves alignment and accounts for failures. The resource must outlive its clients. Both samples print frame counters and tracked application storage under `--diagnostics`. This accounts for the log ring and input buffer. SDL internals, game allocations, the process heap and GPU allocations have separate ownership. Use renderer memory stats for GPU usage.

## Verification

Run the [CPU-only build](../README.md#engine-core) without a graphics toolchain. With a normal Release build, run these additional checks from the engine root.

```powershell
cmake --build out/Build/win-x64/Desktop --config Release --parallel 1
ctest --test-dir out/Build/win-x64/Desktop -C Release --output-on-failure -R '^(core\.|scene\.|content\.|application\.|performance\.|simulation\.lightwell|renderer\.(player|click|inset\.click|lightwell|smoke|headless\.smoke))'
.\out\Build\win-x64\Desktop\Release\CosmicMeasureCore.exe --window
.\out\Build\win-x64\Desktop\GalleryDemo\Release\CosmicLightwell.exe --runtime-check 4 --diagnostics
```

[MeasureCore](../Tools/MeasureCore.cpp) reports distributions of batch averages, validates callback and key counts and checks for tracked allocations after warm-up. It measures the scheduler in isolation, the offscreen host and optionally a hidden window with one injected keyboard event per frame. Run the full GPU suite serially. Use the [standalone package verification](UsingRenderer.md#precompiled-windows-kit) to test the installed headers and precompiled libraries separately.

## Studio, projects and play

[Cosmic Studio](Studio.md) is a Windows client of the core. It hosts a project and Vulkan in one process. A packaged game uses the player. A tool without graphics can use the scene runtime. The C++ clock, transform graph, game callbacks, input samples and authored scene format are shared.

| Owner | Lifetime and work |
| --- | --- |
| [Project](../Engine/Scripting) | Owns one native session, accepted script bindings, diagnostics and the current play world. A project can load files in edit mode, begin play, step, leave play and open the next document. A window and its authorized client share this object. |
| [Command service](../Tools/CommandLine) | Serializes scene changes, checks revisions and translates the same operations for Studio and MCP. It releases the command gate during long preparation and checks again before accepting a result. |
| [Studio shell](../Studio/Orbit/StudioWindow.cs) | Owns UI controls, camera gestures, selection display, recovery and local dialogs. Stores object IDs and cached row data. A scene replacement invalidates old views. |
| [Play stream](../Studio/Orbit/Foundation/PlayStream.cs) | Owns real-time advancement on a separate thread. [Playback](../Studio/Viewport/Playback.hpp) samples controls and uses the native clock. One engine tick advances scripts, optional [physics](Physics.md) and publication of poses. A paused game can advance by explicit steps. |
| [Viewport](../Studio/Viewport/Viewport.cpp) | Captures a scene under the project gate. It owns GPU work on the render thread, retains shared immutable asset data and presents completed images to the Avalonia views. A camera move and a new scene generation have separate invalidation rules. |
| [Project compiler](../Tools/Authoring/Projects/ProjectCompiler.cs) | Invokes the SDK for a trusted project in an isolated output directory. The host checks a candidate assembly and scene compatibility before replacing active scripts in edit mode. See [project tests](ProjectEvidence.md). |

A control operation can involve more than one identity. The scene revision rejects an edit from another document or tick. The view token checks the camera associated with an image or pick. A short-lived run token lets a client pause the intended real-time play session. A source digest keeps code builds and file writes tied to the reviewed inputs. None of these tokens is a substitute for trusting a project.

### Time ownership

Continuous Studio play uses the same fixed-step clock as the engine and advances at 120 Hz. The play worker can wait for the next exact tick deadline. A graphics request normally follows every other tick. Presentation, dragging, a capture, a missed UI wake and a replay request must never invoke extra fixed updates. [Editor timing](StudioEvidence.md#editor-frame-pacing) measures image delivery to the editor separately from [player timings](StudioEvidence.md#native-games-at-1080p).

An MCP play begins paused so a caller can request a particular tick and inspect it. Real-time resume transfers advancement to the play worker. Pausing takes it back to manual control. Stop destroys the play world and returns to the authored world. A game built from [C# components](ScriptComponents.md) supplies callbacks and settings while the engine owns advancement and teardown.

### Build boundaries

The optional Studio host has a private native interface for the viewport, gestures, clock and hierarchy access. A scene handle belongs to the native module that created it. The Studio build places that combined module in its own application directory. The headless tools and the game player retain their own modules. Keep their files in the packaged layout.

[Windows verification](../build/Windows-284/Verification.md) exercises the extracted SDK, game player, physics, optional gameplay module and Studio workflows. The Avalonia implementation, timer and file dialogs stay outside the portable core. Other platforms still require host work.

## Authoring physics and exporting a game

### Rigid bodies and scene history

The [scene document](../Engine/Scene/Document.hpp) owns a definition for each saved body. A definition has no solver IDs or managed references. Immutable blocks can be shared by the authored document, lookups, history and a save in progress. A missing component costs a null shared pointer in an object. [Body validation](../Engine/Core/BodyRules.hpp) is common to the scene and solver modules. It does not depend on Jolt. Games and editor tools can load the same scenes in a CPU-only configuration.

[Scene commands](../Engine/Scene/Session.cpp) validate complete edits, retain old and new values and then publish. Body roots have unit scale, a proper rotation, a bounded position and no parent. Keep visual scale and shear on children. Creating a parent for a model uses a staged [change to the transform graph](../Engine/Scene/TransformGraph.cpp). The command checks the resulting world transforms for every descendant before changing a link. The object IDs used by scripts, the inspector and an agent remain stable. Transient handles can become stale.

The [visual bounds query](../Engine/Scene/VisualBounds.hpp) encloses transformed mesh boxes in the supplied coordinate frame. It handles arbitrary affine visual transforms. The solver receives the explicit collider chosen by the author. Changing a mesh leaves that choice intact. A proposed fit in Studio is checked again on Apply. Items loaded from a cooked pack use the pack's own extents. A [procedural catalog](AssetCatalog.md#format-2-and-mesh-bounds) can supply and verify the corresponding data for its provider.

The [bounds index](../Engine/Scene/VisualBoundsIndex.hpp) builds only after repeated queries in a large static branch. It partitions immutable geometry across a bounded team, stores interval bounds per block and skips blocks proved unable to change the current result. The final result uses the same outward rounding as the direct query. A small transform edit can refit the affected blocks. Changes to membership, component data or model assets invalidate the index. See the [direct comparisons](ScenePhysicsEvidence.md).

A [schema change](../Engine/Scene/ScriptSchema.cpp) can explicitly map old field IDs and losslessly convert between integer and floating point values. The session stages changes to every saved representation, including the values used to undo and redo edits. Rejected changes leave the previous scene, scripts and history available. The [field guide](ScriptComponents.md#change-a-saved-field) covers the conversion rules.

### One play world

[ScriptWorld](../Engine/Interop/ScriptWorld.cpp) resolves IDs into a compact row table for a play. Authored bodies get writable rows even without a script. The [dispatcher](../Engine/Scripting/Scripting.cs) registers those definitions before any behaviour receives OnStart. Scripts can query them and register additional bodies. Optional [scene settings](ScenePhysics.md#scene-physics-settings) supply the initial solver configuration. A single script can supply its own configuration if the scene omits that block. Duplicate registrations fail before the first tick. The solver starts once all components have had their opportunity to initialize. OnReady can safely resolve bodies from other components.

A fixed tick runs behaviour updates, applies commands, advances [physics](Physics.md#when-callbacks-run), writes resulting body poses, runs contact observers and commits local transforms. Authoring history and solver membership stay separate. A failed component or solver step aborts the play. A saved body without a script can still be identified in diagnostics by its object ID. The [Balance project](Balance.md) demonstrates three moving colliders, a dynamic body, script observations and scorekeeping in this loop.

### A consistent build

The [exporter](../Tools/Authoring/Projects/GameExport.cs) captures one stopped scene and retains its exact asset provider. The document is copied in pages. The command gate checks the chosen scene revision and the exporter checks saved source identities around the build. A change to either input can invalidate the attempt. The approved destination must be new. Cancellation and failure leave earlier builds available. In Studio and MCP the exported scene can include committed edits that have yet to reach the original disk file. A command-line build uses saved data.

[Export game](Export.md) compiles trusted C# code, assembles the referenced managed dependencies, copies runtime files and notices, verifies the staged game in a separate process and publishes the folder. The standard [player](../Player/Managed/GameBuild.cs) reads its build description at launch. Studio, the compiler and MCP are absent from this path. Build identity and integrity checks cannot make untrusted code safe to run.

## Entering play and saving progress

The [scene session](../Engine/Scene/Session.cpp) keeps the authored document while play owns a separate graph. Stable object IDs survive this boundary. A graph handle carries its own generation. It cannot access the other world. The compiled graph supplies the new pose arrays, and the active graph takes over reusable scratch storage for traversal and transform work. The dormant editor regains the storage on stop. Two bits per slot identify actors and components that own object links. [Measurements](PlayMeasurements.md) cover independent updates, integrated motion and the cost of entering play.

[Gameplay persistence](Checkpoints.md) has three layers.

1. [Cosmic::Storage](../Engine/Storage/SaveArchive.hpp) reads and writes indexed records in a caller-supplied span. [Save slots](../Engine/Storage/SaveSlot.hpp) publish numbered local files under a game ID and reject a writer with a stale revision.
2. [The C# runtime](../Engine/Scripting/Checkpoints.cs) matches participating scripts to stable keys, writes their chosen state and restores a new session before startup callbacks. A detached snapshot can outlive the session and its script assembly.
3. [The player](../Player/Managed/PlayerSave.cs), [Studio](../Studio/Orbit/Play/DebuggerPane.cs) and [command tools](../Tools/Authoring/CheckpointTools.cs) decide when to take a snapshot, which slots they may access and when to wait for publication. The authoring document has a separate recovery policy.

The first version restores explicit script values. The level, component bindings and current asset catalog still come from the project. Restarted physics begins with the authored world. A game must define how to rebuild any extra live state it needs. See [measurements and recovery limits](CheckpointEvidence.md).

### Confirming a checkpoint request

[Script ABI 31](../Engine/Interop/ScriptABI.h) supports an optional return value on a successful update. It asks for one notification after the native simulation publishes the tick. Ordinary passes pay no extra callback. The confirmation carries the committed generation and tick and no row pointers. [The runtime](../Engine/Scripting/CheckpointRequests.cs) then captures the current persistent components into a detached snapshot. Only the slot writer outlives that simulation callback. It accepts a single pending write, checks the expected slot revision and returns a receipt. A host can inspect the status after play stops. [Gameplay checkpoints](GameplayCheckpoints.md) covers the related failure tests and actual exported game.

[The startup study](PlayStartupEvidence.md) compares graph order, native binding, C# dispatch and the cost of enabling these callbacks on a project with no active writer.

## Project prefabs

- [Prefab](../Engine/Scene/Prefab.hpp) holds an immutable, local copy of one branch. The [codec](../Engine/Scene/Document.cpp) uses the scene's component readers and writers. The project ID and ordered external inputs travel with the file.
- The [session](../Engine/Scene/Session.cpp) validates one prototype against the current catalog and script rules. It accounts for every copy before committing one history entry. Parent links and script targets are fixed up for each placement. [AssetIds](../Engine/Scene/AssetIds.hpp) and immutable field payloads share unchanged storage across scene, history and prefab values.
- [ABI 32](../Engine/Interop/Runtime.h) introduced capture, encode, decode, inspection and placement. ABI 33 reports a storage estimate for [managed handles](../Engine/Scripting/Prefabs.cs). The code that owns an asset controls its lifetime. Placed objects remain valid after the asset is released.
- [The project library](../Tools/Authoring/Projects/PrefabLibrary.cs) checks the selected asset's content digest. An open session can retain [one decoded entry](../Tools/Authoring/Projects/PrefabCache.cs) up to a 24 MiB charge. That limit covers the idle cache. It excludes concurrent readers, active scene data, allocator overhead and temporary buffers.
- [Studio](../Studio/Orbit/World/PrefabPane.cs) and [MCP](../Tools/Authoring/Projects/PrefabCommands.cs) both use this library. A new or updated file has separate authorization and conflict checks from an undoable scene placement. See the [walkthrough](Prefabs.md) and [measurements](PrefabEvidence.md).

## Importing reusable models

- [Source selection](../Engine/Content/Selection.cpp) resolves the glTF scene, selected mesh names, material slots and hierarchy together. A [recipe](../Engine/Content/Recipe.cpp) with reusable assemblies carries a project ID, per-model ID and name and optionally a glTF scene index. Old recipes stay readable. The runtime pack keeps geometry, materials and dependency metadata. It omits the model placement index.
- [The content loader](../Engine/Content/Library.cpp) stages a new source in private storage, checks the digests of prior inputs and prepares a candidate. The [runtime bridge](../Engine/Interop/Runtime.cpp) verifies the staged files again before accepting a synchronous publication callback. [The session](../Engine/Scene/Session.cpp) checks the expected revision, previous catalog and compatibility with the current scene and undo history. Fallible preparation precedes publication.
- [Project models](../Tools/Authoring/Projects/ProjectModels.cs) install the prepared source directory and atomically replace the recipe under a project lease. Directory creation and recipe replacement are separate operations. The recipe selects the active inputs. Failed replacements can leave an unused model directory for recovery. No scene objects are created by accepting a library change.
- [Studio review](../Studio/Orbit/Content/AssetOperations.cs) retains one prepared model while the user decides. [MCP](../Tools/Authoring/Projects/ModelCommands.cs) releases the staging directory and retains one review receipt. Both clients use the same project operations and revision checks. See [the workflow](Models.md) and [the verification report](ModelEvidence.md).

### Source project cache

The [editable library](ContentCache.md) has a disposable cache separate from runtime packs, scene state, script build output and GPU pipelines. The owner selects a trusted local directory outside the source tree. Read and verify the image before checking the source revision. Recompute file digests, including for files with matching sizes and timestamps. Only a complete match skips source selection. A mismatch goes through source import and can reuse individually matched conversions. Malformed sources still fail. Cache publication is best effort. Preserve a correct load when the cache is absent, occupied or unwritable.

The [cost study](ContentCacheEvidence.md) compares separate importer processes and records source, cache and pack traffic independently.

## Body membership and script rows

Keep three lifetimes distinct. A saved body definition belongs to a scene object. A [registered slot](../Engine/Physics/Physics.h) and handle last for one play. Membership in collision detection and integration can change on each fixed tick. [Suspension](BodyPools.md) leaves the scene object, script and graphics intact. Stop discards the entire simulation. Handles cannot cross a play boundary.

1. The [solver](../Engine/Physics/Physics.cpp) validates the whole command list, including pending membership, before mutating the world. Remove all outgoing bodies, park them, batch incoming bodies into the broad phase and apply subsequent motion commands. Wake sleeping neighbours of removed supports and new overlaps. [Contact tracking](../Engine/Physics/Collision.hpp) accounts for removed pairs even when both partners had stopped moving.
2. Physics ABI 5 supports a full pose sequence or updates to an existing pose table. An activation listener marks slots in a thread-safe bitset. Gather after the solver workers join, including the last pose at sleep and explicit placement changes. A body can be reported even if every pose byte is identical. Preserve the full table for reads from scripts. The [managed world](../Engine/Scripting/PhysicsWorld.cs) maps each slot to its original owner row. Physics owns those local matrices.
3. [Script ABI 51](../Engine/Interop/ScriptABI.h) offers optional write tracking. During startup choose the offered mode your dispatcher supports. `COSMIC_TRACK_BODIES` always checks script owners. `COSMIC_TRACK_POOLS` requires marking the scripted rows of active and changing instances. `COSMIC_TRACK_SCRIPTS` is for a world without initial bodies or a spawn table. Mark each row before granting writable local access or changing visibility. The C# dispatcher manages these contracts internally.
4. [ScriptWorld](../Engine/Interop/ScriptWorld.cpp) tracks inherited world and visibility changes. Every read-only reference is refreshed for each dispatch. Following an independent graph edit, refresh every input to account for possible parent changes. Keep tail bits clear in the final word of the writable prefix. The default C interface scans the complete writable prefix. `COSMIC_START_WRITES` opts into a separate startup mask. `COSMIC_STOP_HEADER` requests the reduced stop callback. Post-commit notification carries no borrowed scene data.
5. The updated host prepares the [journal writer](../Engine/Scripting/Scripting.cs) during startup on a dynamic CLR. See [physics agreement, allocation checks and timing](BodyPoolEvidence.md). Keep cold tests in separate processes so preparation work cannot accidentally move outside the measurement.

Use matching versions of the scene bridge, solver, script assembly API and game hosts. Never retain a row pointer after returning to Cosmic.

## Levels, isolation and continuity

The [level guide](GameLevels.md) walks through a two-room project. A game can register Start and up to 128 other scenes. A visit belongs to one project and one running game. Studio Play begins in the open level. An exported player begins in Start or the level named by a valid checkpoint.

| Lifetime | Owner | Examples |
| --- | --- | --- |
| Project | Editor or tools | Source scenes, level IDs, asset provider, script types and authored settings |
| Game | [GameRun](../Engine/Scripting/GameRun.cs) | Game tick, registered levels, pending destination and script-declared game values |
| Visit | A private play session | Graph generation, object handles, script instances, physics world and shared services |
| Fixed update | The engine | Buttons, borrowed transforms, command buffers and post-commit notification |
| Saved game | Player profile or authorized editor slot | Exact game tick, level identity and explicit versioned state |

A script requests preparation with `TryPrepare`. The host accepts a single pending destination. The worker can prepare the next document while the old scene remains playable. A request to enter from script code waits for the current tick to commit. While waiting for the destination, the host keeps processing events without advancing game time. Activation runs on the owner thread. A preparation or startup failure leaves the old world active. An error retiring the previous world after a successful switch has a different result. Do not retry a gameplay reward solely because cleanup failed.

The new scene starts with neutral input. The first fixed update inherits the last committed held-button state across **live travel**. A checkpoint starts a fresh input session. The [input checks](../build/Windows-279-2/Logs/Managed.log) exercise presses, releases and short pulses across live and replay boundaries.

Use `item.Shared<T>()` for services tied to one visit. Use an unmanaged `[GameState(id)]` value with `ISaveState` for the data that must cross levels. Store stable IDs for persistent references. A graph handle, solver handle or object pool lease expires with its owner. Checkpoints reconstruct state from declared records. A complete running process or physics solver is outside the save format.

The [level manager](../build/Windows-284/Studio/LevelEditor/Select.png) uses revisions, a registry version and the saved file digest to detect competing changes. Studio and MCP operate on the same live document. Saving levels, changing source, exporting and writing checkpoints each require their own permission. `play_game_state` reads only fields explicitly marked for observation.

[Sunspire](../build/core270/Ready1/README.md) connects two collection courses to a home scene. The player can complete either course first, save on an island, restart the process and return to the same objective. This example uses a shared asset library for the whole game.

### Travel budgets and animated objects

[Indexed level packs](../build/core273/README.md) separate an asset's identity from its current residency. Export writes the ordinary pack plus an index with per-level checksums and byte totals. A session can preload the reachable set or install resources on demand within explicit limits. Releasing CPU payloads after an upload still leaves GPU allocations and independent engine, runtime and driver costs. The [timing measurements](../build/core275/README.md) document the on-demand installation delay.

A [character project](CharacterGames.md) combines an editable source library and matching motion data. An assembly can include separate skins, joint-driven props and independently controlled skeletons. The [native rig](Animation.md) samples translations, rotations and scales. C# scripts control clip cursors, interruptible fades, sockets and local joint edits. Studio and MCP read a committed revision. The renderer consumes a snapshot and reuses pose scratch space. Saving an animation preserves the clock anchors and active pose layers. [Level streaming](GameLevels.md) can load the selected geometry and textures for each scene while retaining the shared motion library. Only controlled animated assemblies and any shared rest pose consume pose slots.

## Game audio

[The game guide](AudioGames.md) uses a versioned authoring recipe and an immutable sound bank. C# posts bounded commands during simulation. After a successful transform commit the [mixer](Audio.md) advances by 400 stereo frames at 48 kHz. A failed step never publishes those sounds. A level transition carries music forward. A save contains voice positions, fades and cumulative meter history. A restored session publishes fresh samples at its next committed tick.

Studio and MCP read the same committed mix. The native output device is optional. Offline recordings and verification use the fixed clock independently of the audio driver. The [end-to-end checks](../build/core284/README.md) compare actual sample words, saves, world transforms and separate agent readings.
