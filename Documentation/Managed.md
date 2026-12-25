# C# gameplay and local MCP tools

**Start with [Orbit](../PlayOrbit.cmd).** This Windows x64 preview loads the [Observatory scene](../Samples/Games/Orbit/Observatory.scene.json) and runs three [C# components](../Samples/Games/Orbit/Orbit.cs). The game code supplies no window loop. Cosmic advances the simulation, calls the attached scripts, resolves the hierarchy and publishes one scene for Vulkan.

![The Orbit sample at tick 60, rendered by Cosmic](Orbit.png)

**For a game with imported art**, launch [Meridian](../PlayMeridian.cmd). Use A/D and W/S to align the sun and moon beneath the red marker, then release both controls. Its [components](../Samples/Games/Meridian/Meridian.cs) operate on a [saved scene](../Samples/Games/Meridian/Assets/Game.scene.json) with [local glTF resources](../Samples/Games/Meridian/Assets/Game.library.json). The same engine drives both samples. See the [content guide](Content.md) for your own projects.

**For a new C# build**, use [script replacement](ScriptReload.md) in edit mode. Enable it when launching the server. A new play creates fresh behaviour instances. The host checks both sides of saved undo and redo commands before accepting a new schema. See [the measurements](ScriptReloadEvidence.md).

**For a script failure**, use the [diagnostic guide](ScriptDiagnostics.md). Read the object, component, tick and phase after Cosmic restores the scene. The command line keeps diagnostic output separate from requested JSON. See [measurements](DiagnosticEvidence.md).

**To create a game**, use [Studio](Studio.md) on Windows. The [project tutorial](Projects.md) covers a new scene, C# components, compilation and live values in the inspector. An [MCP client](Studio.md#working-with-an-mcp-client) can open a dedicated shared window. Granting access to source code requires an explicit option and a trusted client.

**For reusable bodies**, run [Marble Rack](BodyPools.md) from the Studio or physics starter kit. Set **Start suspended** to keep an object out of collision detection until its script calls `Resume`. The object and its scripts stay in the scene. The native solver uses [physics ABI 2](../Engine/Physics/Physics.h).

**For rigid bodies**, start with [a falling ball](Physics.md#try-a-falling-ball) or [play Relay](Relay.md). The scene can [define bodies and solver settings](ScenePhysics.md). A script can register a body in `OnStart`. Each fixed tick delivers game commands to the solver, updates the body transforms and then calls `IAfterPhysics` subscribers. Projects without physics can omit the native module. [See the tests and measurements](PhysicsEvidence.md).

**For a game with C++ simulation and C# controls**, see [Switchyard](Switchyard.md). Its [separate game kit](../build/Cosmic-206/Switchyard-Windows-x64.zip) includes the native simulation. The starter can build ordinary C# games without it. A human or an MCP client can inspect the same live component fields during a play session.

## Build and play

### Start from the Windows project

Extract the [local C# starter](../build/Cosmic-206/Cosmic-Managed-Windows-x64.zip) to a writable folder. With the .NET 10 runtime and a compatible Vulkan driver, double-click `Play.cmd` to visit Orbit or `PlayMeridian.cmd` to play the imported puzzle. With the .NET 10 SDK, change `Game\Orbit.cs` and run `.\Project.ps1` from the extracted directory. This builds your game against the bundled Cosmic library and opens it. The scene and catalog in `Game` are editable.

Run `.\Play.cmd --check` from the extracted directory for a 15-frame offscreen run followed by an independent headless replay. Both starter launchers share a disposable `Cache` folder. In a source checkout, [PlayOrbit.cmd](../PlayOrbit.cmd) uses `out\Managed\OrbitCache`. A first run can take longer while the driver compiles the shaders. See [launch measurements](CoreEvidence.md#launch-time).

Run `.\Project.ps1 -BuildOnly` followed by `.\Project.ps1 -McpConfig -Preview -AllowCopies` to print the local server configuration. Use `.\Project.ps1 -McpConfig -WithoutScripts` for inspection without loading your game code. The [starter guide](../Tools/ManagedKit/README.md) covers these switches. This is a local development preview.

### Build from the engine source

For daily work, choose a [focused build](Phase1CBuild.md). Use `.\Cosmic.ps1 Build -Target CLI` for command-line operations, `.\Cosmic.ps1 Build -Target MCP` for the dedicated stdio host, or `.\Cosmic.ps1 Build -Target StudioKit -Configuration Release` for matched Release tools, Studio and Player. The standalone Player target omits the Orbit example. Use `.\Cosmic.ps1 Run -Sample Orbit` to launch that example.

Use the .NET 10 SDK and the [Windows C++ toolchain](../README.md#build-on-windows). Run from the engine directory in PowerShell. For the combined script below, first configure the graphics tree with `cmake --preset desktop` if it does not exist. You can also pass a separate configured path to `-GraphicsBuild`.

```powershell
.\Tools\BuildManaged.ps1 -Player
.\PlayOrbit.cmd
.\PlayMeridian.cmd --check
```

The [build script](../Tools/BuildManaged.ps1) creates a separate CPU-only native bridge, runs native tests, restores locked NuGet dependencies for the MCP tools and runs the script and client checks. With `-Player` it builds the graphical host, stages the scene, catalog and display transform and runs [the Vulkan checks](../Tools/CheckManagedPlayer.ps1). Those checks require the validation layer. Native-only games and the [C++ development kit](LocalSDK.md) have no .NET dependency.

To package a new starter after building the player and [native kit](LocalSDK.md), point [PackageManaged.ps1](../Tools/PackageManaged.ps1) at the extracted SDK for its license files. The script checks the extracted bytes, builds the example games and tests four MCP configurations. It also generates a separate project, attaches a script and exercises save-copy and cooking. The default run checks rendered images and independent replay. `-SkipGpu` omits rendering.

```powershell
$windows = (Get-Item '.\out\Tests\Windows-<id>').FullName   # Select a completed matching run
.\Tools\PackageManaged.ps1 -NativeKit "$windows\Native\Extracted kit"
```

### Imported game projects

The current starter includes `PlayMeridian.cmd`, `NewGame.ps1`, [ExportGame.ps1](Export.md#from-powershell) and the command-line importer. Use [Balance](Balance.md) for a project with an authored physics scene and attached scripts. See [the standalone guide](../Tools/ManagedKit/README.md#start-a-game-from-your-own-art). To run a custom project from this checkout, supply a scene and exactly one resource provider. `--library` accepts a recipe or a cooked pack. `--catalog` uses the Orbit procedural model. Only pass trusted assemblies to `--scripts`.

```powershell
$player = '.\out\Managed\bin\Cosmic.Player\release\Cosmic.Player.exe'
$game = '.\Samples\Games\Meridian'
$scripts = '.\out\Managed\bin\Meridian\release\Meridian.dll'
& $player --scene "$game\Assets\Game.scene.json" --library "$game\Assets\Game.library.json" --scripts $scripts --frames 100 --input "$game\Unlock.input.json" --verify --diagnostics
```

In an interactive imported game, press **F5** after saving compatible changes to the chosen library or its art. The title reports the result. A failed edit leaves the accepted model active. Use `--reload-at 2` for one automated reload during an offscreen run. Allow enough frames for the worker to finish. New asset layouts require reopening the game. Restart after changing C#.

The [input sequence](../Samples/Games/Meridian/Unlock.input.json) is a JSON array of steps. Each entry supplies a positive `ticks` count. Optional `horizontal` and `vertical` axes range from −1 to 1. `held` and `taps` contain logical button names. See the [complete Reset example](../Samples/Games/Meridian/Reset.input.json). Offscreen runs advance four fixed ticks per frame. Any remaining ticks have idle input. A recording exceeding the run length is rejected.

### Replaying an art change

Record the `frame` in the diagnostic line beginning with `Asset reload`. Requesting an asynchronous load on the same frame can still install it at a different time. To reproduce the transition, supply `--apply-at N` and `--reload-from FILE` on a fresh offscreen run. The two libraries can be recipes, packs or one of each. They must have compatible mesh and material IDs, names and bindings. Use immutable copies for a repeatable comparison.

```powershell
.\PlayMeridian.cmd --frames 100 --input .\Samples\Games\Meridian\Unlock.input.json --apply-at 7 --reload-from .\Edits\Revised.cpack --capture .\After.png --diagnostics --verify
```

This example starts with the original project and switches to your edited pack before frame 7 is rendered. To keep even the original art offline, invoke `Cosmic.Player.exe` directly with the normal scene, trusted scripts and `--library Original.cpack`. The [player test](../Tests/Managed/Checks/ImportedPlayer.cs) records a live edit, cooks the result and replays the transition with the two packs. Check the initial and accepted library digests, the frame, upload size, world state and final image.

Use a frame between 1 and the number of frames in the run. The player starts preparing a replacement at the beginning of the run and waits at frame N for up to 120 seconds for the worker. GPU installation is separate. `--reload-at N` instead starts asynchronous preparation at N and installs a result when ready. Choose one scheduling option per run. Omitting `--reload-from` reopens the current file. Both `--apply-at` and `--reload-from` require offscreen playback. A failed scheduled reload exits with an error and does not publish the requested image or timing CSV.

Temporal history can make the final images differ when the installation frames differ even if every world matrix matches. Use the same input sequence, camera, rendering options, hardware and driver when comparing captures. Keep the blocking option out of frame-time benchmarks.

### Player worker limits

Add `--workers 1` through `--workers 64` to a Player launch or authored capture. Exported games accept the same option, including `--verify-build --workers 2` and `--verify-startup --workers 2`. The default is four. `--verify` repeats the run with the requested limit. Use `--diagnostics` to see the configured scene and content limits.

The limit includes the calling thread and applies per worker team. Content loading and indexed prefetch use at most eight lanes. Motion and [scene jobs](GameplayScene.md#query-and-compute-in-batches) can use fewer lanes for small workloads or on machines with fewer processors. Rendering, physics, audio and image encoding have separate scheduling policies. `--film-workers` controls image writers independently. Managed hosts set `workerLimit` when opening a project and read `Project.WorkerLimit` to see the configured value.

### Player controls

The [controls and replay guide](Actions.md) covers `[assembly: GameAction(...)]`, rebinding, keyboard, mouse, gamepad, headless commands and MCP. These are the Orbit and Meridian defaults. The first assigned gamepad controls movement with the left stick or D-pad. A game can route up to eight local players.

| Key | Action |
| --- | --- |
| A / D or left / right | Reverse or accelerate the orbit while held |
| W / S or up / down | Lift or lower the ivory moon and its support |
| R, middle mouse or Pad.North | Reset Meridian on the press |
| F5 | Reload the imported library in Meridian |
| F7 or Pause | Pause or resume. Space also works if the game has no binding for it. |
| F6 | Advance one 120 Hz tick while paused |
| Esc | Exit unless the game consumes Escape |

Use `--bindings FILE` to replace physical controls by name. Export profiles can select the monitor, fullscreen mode, initial size, developer keys, Escape behavior and catch-up limit. See [window policy](Actions.md#select-the-window-policy). Choose `--workers N` between 1 and 64 to set the simulation worker budget.

`--record NEW.creplay` saves logical input and game checks. Use `--seed N` to supply a reproducible seed. `--replay FILE` drives the game to the recorded final tick. Keep the matching game build, art and any starting checkpoint. See [replay checks](Actions.md#check-the-same-game-state) for the read-only resume options and custom gameplay checks.

For a repeatable offscreen run, use a new filename. Fifteen frames advance 60 ticks. The final image above uses these settings.

```powershell
$player = '.\out\Managed\bin\Cosmic.Player\release\Cosmic.Player.exe'
& $player --frames 15 --size 1920x1080 --validation --verify --diagnostics --capture out\Orbit.png
& $player --frames 365 --size 1920x1080 --benchmark-csv out\Orbit.csv --verify
```

`--verify` independently replays the selected trusted scripts and input using a headless project. It checks the tick count and a digest over every element of every world matrix. Script side effects can occur twice. `--window-check` uses a hidden window and injects movement, pause, a single step and resume through SDL. Supply at least six frames. `--raster` disables ray tracing. The [measurement guide](CoreEvidence.md) distinguishes offscreen submission from presentation.

## Attach a component

For querying the running world, editing components and managing spawned actors, see [gameplay scene access](GameplayScene.md).

To edit per-object settings without recompiling the script, see [script components](ScriptComponents.md). It includes a working C# example, inspector commands and matching MCP edits. Cosmic only persists fields the script author has exposed with a stable numeric ID.

Put an exported, concrete `Behaviour` with a public parameterless constructor in a .NET 10 class library that references [Cosmic.csproj](../Engine/Scripting/Cosmic.csproj). Give it a unique, nonzero 64-bit asset ID. The following component rotates its object relative to the authored pose.

```csharp
using Cosmic;
using System.Numerics;

[Script(7001)]
public sealed class Spinner : Behaviour
{
    private Matrix4x4 rest;
    public override void OnStart(ScriptContext context) => rest = context.Local;

    public override void FixedUpdate(ScriptContext context)
    {
        float angle = (float)(context.Time.Seconds * 0.6);
        context.Local = Matrix4x4.CreateRotationY(angle) * rest;
    }
}
```

Add `"scripts": ["7001"]` to an object in a copy of the scene or supply the ordered IDs with `scene_scripts`. Run the player with `--scene PATH --scripts PATH_TO_TRUSTED_DLL`. The specified assembly replaces the default Orbit assembly, so it and its [trusted component libraries](ScriptComponents.md#reusable-components-and-typed-settings) must provide all components used by that scene. To experiment in the sample project, add the class to `Samples/Games/Orbit`, rebuild with `-Player` and open your own scene copy. The launcher accepts a scene file dragged onto [PlayOrbit.cmd](../PlayOrbit.cmd).

**Only run assemblies you trust.** With the procedural provider the player loads the bundled Orbit assembly by default. Imported scenes run components from an explicitly supplied game build and its verified dependencies. The headless tools load game code when `--scripts` is supplied. Assemblies run with the privileges of the launching process, with no script sandbox or execution time limit. A scene stores IDs. The host chooses which game to load.

### Execution contract

1. Cosmic validates the document, allocates a separate play world and orders objects by persistent ID. Components on one object follow the serialized attachment order. Each attachment gets its own instance.
2. `OnStart` observes tick zero. Components implementing `IPlayReady` then receive `OnReady` after all starts have succeeded. These two passes share the initial world transforms. Each `FixedUpdate` receives a one-based tick, seconds, fixed delta, two movement axes and the current object ID and world generation. `Local` is writable. Later scripts on the same object see earlier local writes. `World` is the world pose at the beginning of the phase.
3. [ScriptWorld](../Engine/Interop/ScriptWorld.cpp) dispatches one batch per active phase. The [managed dispatcher](../Engine/Scripting/Scripting.cs) catches exceptions before crossing the ABI. Cosmic validates changed locals and commits the complete transform batch. One script failure aborts play and restores the editing world.
4. `OnStop` runs in reverse order for components whose startup completed. Shutdown continues after a cleanup exception. The original failure takes precedence. Dispose a `Project` explicitly to run this shutdown path. A finalizer never invokes user code. Recursive attempts to stop or dispose the same project from inside its callback fail. A behaviour can retain its owner without preventing an abandoned project from being collected.

[NativeBindings.Prepare](../Engine/Scripting/NativeBindings.cs) resolves a type's required native imports at startup on runtimes that support dynamic code. Cosmic uses it after checking the ABI. A [game with native simulation](../Samples/Games/Switchyard/Dispatch.cs) can use it after checking the module version. Keep optional imports in a different type. A missing required entry point fails startup. This moves the one-time cost of binding away from the first fixed tick.

The [C interface](../Engine/Interop/ScriptABI.h) checks a version and structure sizes. [Source-generated P/Invoke](https://learn.microsoft.com/en-us/dotnet/standard/native-interop/pinvoke-source-generation) exchanges blittable records. The scoped `ScriptContext` expires at callback return. GLM column-major matrices map to `System.Numerics.Matrix4x4` row-vector convention using the same bytes. In C# translation is `M41` through `M43`. Transform an object-space point with `Vector3.Transform(point, context.World)`.

For a performance check, run `.\Tools\MeasureScriptSoak.ps1` after the managed build. It compares one and four workers on the fixed 8,192-script fixture, records startup separately and checks the final and restored poses. Use `-Ticks 432000` for [one continuous hour of game time](CoreEvidence.md#one-continuous-simulated-hour) per worker setting. Add `-RequireEveryTick` to fail on any recorded startup or measured tick over the 120 Hz budget.

### Shared state during play

Use `context.Shared<T>()` for a class with a public parameterless constructor. All components in the same play session receive one instance per type. The [Meridian mechanism](../Samples/Games/Meridian/Meridian.cs) uses it to coordinate the two dials, gears, controls and shutter. Starting a new play session constructs fresh state. The dispatcher disposes shared objects that implement `IDisposable` in reverse construction order after component shutdown, including when play aborts. Keep simulation state out of static fields.

### Orbit assets

The [Player host](../Player/Native/Player.cpp) uses the [procedural library](../Engine/Content/ProceduralGallery.cpp) shared with Lightwell. The first camera in document order is active. Each sample mesh uses one material. The player supplies its own daylight rig and supports up to 64 authored point lights. The [project catalog](../Samples/Games/Orbit/Orbit.assets.json) maps stable IDs to provider keys. Use `--catalog FILE` for an alternative mapping of the same provider. A different library needs its own [provider bindings](AssetCatalog.md).

| Kind | Stable IDs |
| --- | --- |
| Meshes | 201 rounded block, 202 sphere, 203 column, 204 ring, 205 button, 206 tiled block |
| Materials | 301 travertine, 302 teak, 303 gilt, 304 turquoise, 305 lapis, 306 porcelain, 307 patina, 308 inlay, 309 basalt, 310 turquoise emitter |
| Scripts | 1001 turntable, 1002 vertical motion, 1003 telescoping post |

### Save and resume

The host can enable [game-triggered checkpoints](Checkpoints.md#save-at-a-milestone) for a specific slot. A request from a script only reaches the serializer after the complete game tick commits. The [Balance example](Balance.md#progress-between-launches) saves at each station.

Use [component checkpoints](Checkpoints.md) to preserve selected script state across sessions. A game identifies itself with a persistent project GUID. Components opt in with `ISaveState`, provide a record version and read or write bounded values. Restore initializes a new play session and applies saved values before `OnStart`. `Time.Tick` is local to the session. `GameTick` includes the restored origin. The [checkpoint guide](Checkpoints.md#headless-tools-and-custom-hosts) covers CLI flags, slot revisions and default limits. For a live agent see [checkpoint tools](Checkpoints.md#share-a-checkpoint-with-an-agent).

For tools that own a trusted source project, [`Project.OpenEditable`](ContentCache.md#use-c) checks a private conversion cache. Read `Library.Cache` or ask MCP for `scene_asset_sources`. A regular `Project` constructor opens the library without any disk cache.

[Imported models](Models.md#read-and-place-from-c) expose `Project.Library.Models`, `ModelAt` and `ReadModelAsync`. The read captures a revision and returns a detached assembly using the accepted mesh IDs. Use the same revision when placing it. Only editable source projects retain these model entries.

With a project identity you can [capture and place prefabs](Prefabs.md#use-from-c). The `Prefab` owns a native allocation. Dispose it after the last inspection, encode or placement. The scene and undo history own their values independently.

## Headless inspection

Omit `-Player` to build and test the tools without Vulkan or SDL. The first build needs GLM, yyjson and NuGet packages. For a local feed use `-PackageSource`. The CLI writes structured JSON to stdout and redirects normal script console output to stderr. Without `--ticks` it reads the authored world. With a tick count from 1 to 65,536, it returns the simulated state before stopping.

```powershell
.\Tools\BuildManaged.ps1
$tool = '.\out\Managed\bin\Cosmic.Tools\release\Cosmic.Tools.exe'
$game = '.\out\Managed\bin\Orbit\release\Orbit.dll'
& $tool --scene .\Samples\Games\Orbit\Orbit.scene.json --scripts $game --ticks 60
```

The small [four-object fixture](../Samples/Games/Orbit/Orbit.scene.json) places the lantern near `(1.414, 1.25, -1.414)` metres at tick 60. The CLI prints at most 128 objects. Use paged MCP inspection for larger scenes.

## Local MCP server

In an imported game the [model tools](Models.md#place-and-import-through-mcp) list accepted assemblies and place them in the current scene. Add `--allow-model-imports` to review and publish files offered under `Incoming`.

Trusted project launches can also [inspect and place project prefabs](Prefabs.md#use-from-mcp). Add `--allow-prefab-writes` to the trusted project stdio launch to grant the separate `prefab_capture` command.

The dedicated `Cosmic.MCP` host accepts a stdio session only. The original `Cosmic.Tools --stdio` path remains supported. Both share the same transport and authoring services. The server uses the [official C# MCP SDK](https://github.com/modelcontextprotocol/csharp-sdk) with a [pinned Core package](https://www.nuget.org/packages/ModelContextProtocol.Core/2.4.1). Launch it as a local stdio process from a compatible client. No network listener or automatic registration is involved. A launch opens one in-memory project. It does not attach to an existing game window. The following example enables the bundled preview player and permits saving copies in the existing `out/Managed` directory.

```json
{
  "mcpServers": {
    "cosmic": {
      "command": "dotnet",
      "args": [
        "D:/CosmicEngineNew/out/Managed/bin/Cosmic.MCP/release/Cosmic.MCP.dll",
        "--stdio",
        "--scene", "D:/CosmicEngineNew/Samples/Games/Orbit/Observatory.scene.json",
        "--catalog", "D:/CosmicEngineNew/Samples/Games/Orbit/Orbit.assets.json",
        "--preview",
        "--preview-cache", "D:/CosmicEngineNew/out/Managed/OrbitCache",
        "--scripts", "D:/CosmicEngineNew/out/Managed/bin/Orbit/release/Orbit.dll",
        "--save-directory", "D:/CosmicEngineNew/out/Managed"
      ]
    }
  }
}
```

The base server offers [28 tools](../Tests/Managed/Checks/McpChecks.cs), including inspection of saved script settings, [physics components](ScenePhysics.md#use-from-mcp) and [scene settings](ScenePhysics.md#scene-physics-settings). Registering scripts from a trusted assembly enables two field editing commands and `play_actions`. The catalog adds two tools. Each of `--preview` and `--save-directory DIR` enables one more, for **35 tools** with the configuration above. With a trusted script assembly, `--diagnostics` adds `play_logs`. Enabling `--reload-scripts` adds `scene_script_status` and `scene_reload_scripts`. It also keeps `play_observe` available because a later assembly can introduce live observations. Supplying a recording with `--replay FILE` adds `play_inputs` and `play_replay`. Omit `--scripts` and its value to inspect the project without loading any gameplay assembly. Without a catalog, asset references are still queryable but mesh and material availability is unchecked.

| Purpose | Tools |
| --- | --- |
| Inspect | `scene_status`, `scene_list`, `scene_get`, `scene_script_types`, `scene_script_fields`, `scene_asset_users`, `scene_environment` |
| With a catalog | `scene_assets`, `scene_reload_assets` |
| With a catalog and preview enabled | `scene_preview` |
| Structure and selection | `scene_create`, `scene_create_batch`, `scene_group`, `scene_duplicate`, `scene_select`, `scene_delete` |
| Edit | `scene_position`, `scene_reparent`, `scene_transform_batch`, `scene_components`, `scene_scripts`, `scene_rename` |
| Lighting | `scene_set_environment`, `scene_set_light_profile` |
| Edit settings with trusted scripts | `scene_set_script_fields`, `scene_set_script_fields_batch` |
| History | `scene_undo`, `scene_redo` |
| Simulation | `play_begin`, `play_step`, `play_end` |
| [Physics](ScenePhysics.md) | `scene_bounds`, `scene_set_bodies`, `scene_physics_settings`, `scene_set_physics_settings`, `play_physics` |
| Live component data | `play_observe` when a trusted assembly declares observed fields |
| Game controls and replay | `play_actions` with registered scripts, `play_inputs` and `play_replay` with a recording |
| Optional persistence | `scene_save_copy` |

**Every mutation requires the most recent revision token.** Store IDs as decimal strings. Read `scene_status` first. After a successful operation, use the revision in its returned state. On a conflict, read the current scene and reconsider the edit. The server serializes each command together with its result. Multiple server processes each have independent state.

Use `scene_assets` to discover meshes, materials and required slot counts. `scene_script_types` lists the code available in the explicitly loaded assembly. `scene_asset_users` returns object IDs for one mesh, material or script, including unresolved references. Continue with `offset` equal to the returned `next` until it reaches zero. Restart pagination if the revision changes. Reloading a catalog reads only the file supplied at startup and checks current objects, undo and redo before replacing it.

### Imported assets through MCP

For Meridian replace the scene in the configuration above, use `--library` with the full path to `Samples/Games/Meridian/Assets/Game.library.json` in place of the catalog, and supply `out/Managed/bin/Meridian/release/Meridian.dll` as the trusted scripts. Use absolute paths throughout. The library adds four inspection tools to the catalog tool set, for 37 tools with registered scripts before optional previews and save-copy, or 39 with both. A recording brings this to 41. If the assembly declares any `[Observe]` fields, add one more tool for `play_observe`. For example, Switchyard with a library, preview and recording but no save directory offers 41 tools.

Use [named buttons](Actions.md#drive-a-game-from-c-or-mcp) with `play_step`. Only the operator can choose a recording when starting the host. [Inspect or follow a recording](Actions.md#give-a-recording-to-an-agent) in ranges, branch from any tick or compare the final matrix fingerprint.

| Tool | Purpose |
| --- | --- |
| `scene_asset_sources` | Read the library fingerprint, dependency filenames, file hashes, loader statistics and memory peaks. File zero is the recipe. |
| `scene_import_warnings` | Review approximations for accepted resources. |
| `scene_source_users` | Find the asset IDs that depend on a file. Then use `scene_asset_users` to find objects. |
| `scene_asset_details` | Get a mesh's local bounds, triangle count, default material IDs and chart texels, or a material's alpha mode. Both report cooked bytes and input files. |

Use `scene_reload_assets` in edit mode after saving art. The preparation runs outside the scene lock. A concurrent mutation invalidates the candidate. A failed import keeps the accepted revision, including the resources available to `scene_preview`. The client cannot choose a new library path through this tool.

When placing imported meshes, a creation row may use `{"name":"Dial","importedMesh":"2"}`. Use the actual ID from `scene_assets`. The host resolves the material slots during the transaction. To override them supply `components.mesh` instead. For .NET callers the equivalent is `new NewObject("Dial", ImportedMesh: id)`.

### Inspecting script settings

Ask `scene_script_fields` for the `script` ID and an optional object `id`. A loaded script returns the numeric field IDs, types, names and available ranges. If no assembly is loaded, use an attached object's ID to read its saved values. A field without an override will take its initializer during play. For a new field ID or type, see [lossless migration](ScriptComponents.md#change-a-saved-field). Schema inspection does not run constructors.

Use the current revision and the full `values` array for `scene_set_script_fields`. Use `scene_set_script_fields_batch` for up to 262,144 attachments within the document and undo budgets. Both commands replace the selected lists. Omitted values revert to the script's defaults. `scene_create_batch` can set fields and create cross-references in one action using `targetIndex`. See [complete examples](ScriptComponents.md).

To inspect a live component, ask for its `observations` in `scene_script_fields`. During play, supply the current revision, object and script to `play_observe`. The response contains the declared readings. It leaves the revision unchanged. For example, the [dispatch controller](Switchyard.md#inspect-a-decision) reports the time to the next switch, remaining decisions and score. Only the script can change these values. See [live component state](ScriptComponents.md#read-live-component-state).

### Creating objects together

To inspect lighting, pass the current revision to `scene_environment`. Read `settings` for the effective values and `saved` to see whether the scene has authored settings. Pass `revision` and a sparse `values` object to `scene_set_environment`. Colors and directions use three numbers. Pass `reset: true` without `values` to remove authored environment settings.

For lamps, `scene_get` includes `components.light.profile`. Pass `revision`, object `id`, `innerRadians`, `outerRadians` and `moving` to `scene_set_light_profile`. Use half angles from zero through π/2, with inner smaller than outer. Two zeros select a point light. Only set `create` to true to add a lamp. Omitting `profile` in a `scene_components` replacement preserves the existing lamp's beam and mobility.

Use `scene_create_batch` to add 1–1,024 objects as a single undo action. Request `scene_status`, then supply its `revision` and an `objects` array. The [starter example](../Tools/ManagedKit/AddMoon.json) is a ready-to-use array for Observatory. It adds a turquoise moon and a gilt ring, both parented to the scripted pivot in the third row.

- Each row needs a `name`. The optional `parent` is an existing object ID string. Use `parentIndex` instead for a zero-based link within the request. Omit both for a root.
- A missing `local` defaults to identity. A supplied matrix uses the same 16-number layout as `scene_get`. The optional `components` object must include `mesh`, `camera` and `light`. Use null for absent parts. Supply `scripts` as an ordered array of decimal ID strings.
- The response contains `state` and `ids` in input order. Use `state.revision` next. One invalid item rejects the entire group. Cycles, references to guessed future IDs, and unknown catalog bindings fail before publication. Undo removes the group and redo restores the same IDs.

A C# authoring tool can use the same operation through [Project.CreateBatch](../Engine/Scripting/Creation.cs). The return value is the first of a consecutive range of IDs.

```csharp
using Cosmic;

static ulong AddPair(Project project, Revision revision) =>
    project.CreateBatch(revision, [
        new("Moon", ParentIndex: 1, Mesh: new(202, [304])),
        new("Pivot", Scripts: [1002])
    ]);
```

Keep the input arrays unchanged until the call returns. Native code borrows three pinned buffers during the call. The native bridge, managed engine and player must agree on [ABI version 37](../Engine/Scripting/Native.cs). Use the complete matching build when updating a project.

### Visual feedback

Use `scene_preview` with the current revision. The response includes the captured state as JSON text and a 640 × 360 PNG from the scene's first camera. It works in edit mode and at an exact play tick. Saving can stay disabled. This mode requires a local Vulkan device, a compatible catalog or imported library and the sibling `Cosmic.Player` build created by `-Player`.

The server freezes the current poses, parent links and accepted resources under the project lock. It omits script attachments. Outside the lock it encodes the frozen scene and checks a per-session cache of up to three validated PNGs, each limited to 4 MiB. A hit requires both an exact document digest and the same accepted resource revision. Every successful catalog or library reload invalidates prior images. The metadata field `cosmic/previewCacheHit` reports reuse. The response always describes the newly requested state, including its selection, revision and tick.

On a miss the server writes the frozen document and catalog or pack, then renders eight offscreen samples in a separate process with script loading disabled. A preview never advances the project's clock. A later edit can finish before the image arrives, so check the returned revision. One preview can run per server. Cancellation or the 60-second child process timeout stops the player. Temporary inputs and output are removed after the request. The tool accepts no file paths, executable names or launch arguments.

An operator can add `--preview-cache DIR` to the server command with `--preview` to reuse local Vulkan pipeline data across player launches. Choose a trusted local folder for that installation. The starter's `-Preview` configuration uses the same `Cache` directory as its game launcher. Only the renderer writes pipeline data there. The image cache stays in memory and expires with the server.

### First edit

A useful first exercise is to duplicate the lapis sphere in Observatory.

1. Call `scene_get` with `id` equal to `"18"`. Inspect its components and copy the revision from `state`.
2. Call `scene_duplicate` with that revision and `id` equal to `"18"`. The returned `selection` is the new object. Its parent remains the drive.
3. Use `scene_transform_batch` to place and scale the duplicate in one action. Supply its new ID, parent `"1"` and local matrix `[0.24,0,0,0, 0,0.24,0,0, 0,0,0.24,0, 1.45,1.9,0,1]`. Each batch accepts 1–1,024 complete `id`, `parent` and `local` replacements.
4. Pass the entire `components` object returned by `scene_get` to `scene_components`, changing the material ID to `"306"`. Fields `mesh`, `camera` and `light` must all be present. Explicit `null` removes the component. Use `scene_scripts` to add or remove a behaviour.
5. Call `scene_preview`, then `play_begin` and `play_step` for 60 ticks with optional `horizontal` and `vertical` values between −1 and 1. Each step call accepts 1–1,200 ticks. Preview that revision, call `play_end` and confirm that the original edit state returned.
6. Call `scene_save_copy` and open the returned filename under the approved directory with `PlayOrbit.cmd`. The server cannot choose another destination or overwrite the source. Unsaved changes disappear when the server exits.

[Managed checks](../Tests/Managed/Checks) exercise actual client and server processes, script failures, stale requests, conflicts and serialization. See [scene semantics](Scenes.md) for identity and history guarantees.

### Exercise a packaged server

The [stress check](../Tests/Managed/Checks/McpStress.cs) runs the extracted starter in a separate process with its trusted `Game.dll`. Save and preview are disabled. Cycles alternate between a single object and the three-object [AddMoon example](../Tools/ManagedKit/AddMoon.json). Two position commands compete for the same revision. The check runs 60 fixed ticks, verifies the winning position and the floating component's effect on the object or its child, then deletes, undoes and redoes that edit. Each cycle starts from 138 objects and uses fresh IDs. The client reloads the catalog every 64 cycles and records server private bytes, working set and handle count.

After building the managed checks, point `$starter` at an unmodified local copy. Give the check a new CSV path. A longer run can use up to 100,000 cycles within its ten-minute timeout. See [the recorded checks](CoreEvidence.md#long-running-mcp-session).

```powershell
$starter = (Get-Item 'D:\My Games\Fresh extracted managed starter').FullName
& "$starter\Project.ps1" -BuildOnly
dotnet .\out\Managed\bin\Cosmic.Checks\release\Cosmic.Checks.dll --mcp-stress $starter 8192 out\mcp-cycles.csv
```

The [imported game stress check](../Tests/Managed/Checks/ImportSoak.cs) keeps a Meridian server open and edits a private project copy. Each cycle creates two objects, undoes the creation, submits competing reloads, solves the game over 400 ticks, ends play and checks redo and subtree deletion. It also alternates source textures and periodically tests a partial save. The output folder contains a CSV of reload times, process memory, handles and command counts. The case uses a trusted script assembly supplied on the command line.

```powershell
& "$starter\Project.ps1" -Meridian -BuildOnly
$checks = '.\out\Managed\bin\Cosmic.Checks\release\Cosmic.Checks.dll'
$scripts = "$starter\Meridian\bin\Release\net10.0\Game.dll"
$tools = "$starter\bin\Cosmic.Tools\release\Cosmic.Tools.dll"
dotnet $checks --import-soak "$starter\Meridian\Assets" $scripts $tools 2048 build
```
