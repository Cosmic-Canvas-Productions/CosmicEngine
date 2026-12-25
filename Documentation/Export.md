# Export a Windows game

Use **Build → Windows build profiles** in a trusted Cosmic project to make a local Windows x64 build. Copy the complete output folder to play it. Launch `Play.exe`. The player runs without Studio or the C# SDK. It needs the .NET 10 x64 runtime, the native Windows runtime dependencies and a compatible Vulkan driver. This is a [framework-dependent .NET application](https://learn.microsoft.com/en-us/dotnet/core/deploying/).

**Only build and run trusted projects.** Compilation can execute project code. Verification loads assemblies. A SHA-256 digest can help identify modifications, but someone who replaces a game can also replace its manifest. Keep builds local while clean-machine testing, dependency review and distribution rights are outstanding.

[Studio build and player instructions](Studio.md#profile-build-and-play-outside-studio)

## From Studio

1. Open a [C# project](Projects.md), for example [Balance](Balance.md). Stop Play, finish outstanding edits in Inspector and save the scene and C# source.
2. Choose **Build → Windows build profiles**. Select a profile and review its scene, audio, level, size and streaming requirements. To catch startup failures, enable **Run the game for one frame before publishing**. This optional check runs trusted code and needs a graphics device. **Save profile** writes changes to the shared project settings.
3. Choose **Review build** and check the profile, scene and sources. A profile can require a saved scene. Resolve any problems before exporting.
4. Choose **Export**. Studio prepares the game under a fresh name, builds the saved scripts, verifies the candidate and publishes the folder. Follow progress in Activity.
5. Open the reported directory and launch `Play.exe`. Keep the whole directory together.

If compilation fails, correct the current source and build again. Export always compiles the saved files even if Studio has an older working assembly in memory. If the scene or sources changed, read the new state, review the edits and retry. A failed operation does not replace an older build. The [exporter](../Tools/Authoring/Projects/GameExport.cs) stages in a sibling directory and uses a final [directory move](https://learn.microsoft.com/en-us/dotnet/api/system.io.directory.move?view=net-10.0). Temporary directories may remain after a process crash or failed cleanup.

## From PowerShell

Extract the [Studio kit](Studio.md#start-in-an-extracted-studio-kit) or [managed starter](../Tools/ManagedKit/README.md) into a writable directory. Run this from the extracted kit with PowerShell 7 and the .NET 10 SDK. It creates a new project and a separate output directory. Both names must be available.

```powershell
.\NewGame.ps1 -Template Balance -Destination .\Counterweight -Name Counterweight
$build = .\ExportGame.ps1 -TrustedProject .\Counterweight -Destination '.\Counterweight Windows'
$build | Select-Object Name, Files, Bytes, Manifest, Directory
& '.\Counterweight Windows\Play.exe' --verify-build
```

The [command-line exporter](../Tools/ManagedKit/ExportGame.ps1) reads the saved default scene and project assets. Use `-Scene` to select another saved scene compatible with the same project. For a live Studio document with unsaved edits, use the Studio command. To launch the exported game, double-click `Play.exe` in the new folder.

## From an MCP client

Choose the export permission only for a trusted local project and a trusted client. This command prints a configuration. Use the resulting argument list to start a shared editor session.

```powershell
.\Project.ps1 -Studio -TrustedProject .\Counterweight -McpConfig -AllowProjectExport
```

1. Call `studio_export_info`. Read `name`, `modified`, `packed`, `revision` and `sources`. A modified scene includes applied changes that are still unsaved.
2. Pass the exact `revision` and `sources` back to `studio_export_game`. If either changed, review the latest state before deciding what to export.
3. The receipt includes a project-relative `directory`, `manifest` SHA-256, byte and file counts, player capabilities and elapsed time. The editor chooses a fresh name in `Builds`. A client cannot supply an export destination, overwrite a build or launch a game with these tools.

Export permission is independent of `-AllowProjectAuthoring` and `-AllowCopies`. It authorizes building saved source. Reading individual files and editing scripts have a [separate permission](Projects.md). When a build fails, check the local console. See [the editor implementation](../Studio/Orbit/Projects/BuildPanel.cs) and [the client checks](../Tests/Managed/StudioChecks/ExportAgent.cs).

## What the folder contains

| Location | Role |
| --- | --- |
| `Play.exe`, player DLLs and runtime JSON | Start the engine and load the game. Keep the executable name and directory layout intact. |
| `Game.cosmicbuild` | Project identity, title, source and script digests, content type, physics capability, required file names, lengths and SHA-256 values. |
| `Assets` | One authored scene, the display transform and either the procedural catalog or the installed [cooked pack](Content.md) for imported content. |
| `Scripts` | The compiled `Game.dll`, referenced local managed assemblies, native sidecars and declared game libraries. |
| `licenses` | Engine dependency notices, including the physics notice when the solver is present. |

A placed [model](Models.md) or [prefab](Prefabs.md) is a scene hierarchy in the export. Scripts, material assignments and local poses travel with the objects. The editor’s model index, prefab files and import inbox stay outside the pack. The full accepted library is included even if a scene does not reference every mesh.

The default game build omits game debug symbols using [C# code generation settings](https://learn.microsoft.com/en-us/dotnet/csharp/language-reference/compiler-options/code-generation). The package omits the editor, compiler, source project, undo history, recovery files and raw source models unless you explicitly add them as game data. Check custom code, asset metadata, dependency notices and any paths embedded in engine binaries before sharing a build.

## Include data, libraries and action requirements

Create `Assets/Game.data.json` in the project for files your scripts read. Both paths are relative to `Assets`. An omitted target keeps the source path. For example, a localization team can deliver one file for a specific locale.

```json
{
  "cosmicData": 1,
  "files": [
    { "source": "Tables/Enemies.json" },
    { "source": "Dialogue/Intro.json", "target": "Locales/en/Intro.json" }
  ]
}
```

Use forward slashes. Optional `bytes` and `sha256` fields pin a source file to a length and digest. The exporter checks both the source and the staged copy. The game checks every declared data file on startup. A declaration accepts up to 2,048 files totalling 8 GiB. Keep game data clear of engine-owned paths, links, parent references, case collisions and overlapping file and directory names. Use the target from your script in Studio and in a published game. The API resolves the declared source while editing and the staged file in a build. It works independently of the working directory. Dispose the returned stream and cache decoded data outside the fixed update loop.

```csharp
public override void OnStart(ScriptContext item)
{
    using var file = item.OpenGameData("Locales/en/Intro.json");
    using var text = new System.IO.StreamReader(file);
    item.Log(text.ReadToEnd());
}
```

For dependencies reached through reflection or by another native module, configure the trusted C# build to put the DLLs beside `Game.dll`. Add assembly declarations in game source.

```csharp
using Cosmic;

[assembly: GameDependency("Dialogue.dll")]
[assembly: GameDependency("SimulationNative.dll", true)]
[assembly: RequiresGameAction(23, "Inventory")]
```

The second argument to `GameDependency` identifies a native file. Declare indirect native dependencies individually. Libraries are copied into the exported `Scripts` directory. Missing declared files stop the build. Include any third-party notices and test the complete dependency chain on a clean target machine.

Published screens are checked against the compiled action map. A script that builds a menu dynamically can declare required actions on its class or assembly. Supply an ID alone or add the expected name to catch a reused ID. The optional profile property `verifyStartup` performs a muted, checkpoint-free frame after the structural check. Test later menus and level transitions separately.

The [script loader](../Engine/Scripting/ScriptImage.cs) resolves dependencies in a dedicated [.NET load context](https://learn.microsoft.com/en-us/dotnet/core/dependency-loading/understanding-assemblyloadcontext). This is an assembly loading mechanism. It provides no isolation from a malicious script.

## Player progress

A game can implement [versioned component checkpoints](Checkpoints.md). The exported DeskFan template saves its motor angle on clean exit and restores it on the next interactive launch. [Balance](Balance.md#progress-between-launches) requests a save at each station. Use `--no-checkpoints` to skip this behavior. An export includes the project ID, authored level and trusted scripts. Player progress belongs in the user profile. The Studio operator’s own local slots stay in the project directory.

## Preview artwork before export

When launching the loose Player with `--library`, add `--diagnostics` to see whether artwork can be reloaded. In the interactive game, press F5 after saving new artwork. For a fixed-frame test, use `--apply-at 2` to make the revision visible on the second frame. Use `--reload-at 2` to begin preparation on that frame and apply it when ready. Either accepts `--reload-from` with a replacement library.

Keep the IDs, material slots, character skeleton, parts and animation clips compatible. The game keeps its level, checkpoints, script state and mixer. Exported games and indexed streams pin their content. Preview the loose library without `--stream-index`, snapshots, film capture or live replay before rebuilding those outputs.

## Verification and replay

If Windows cannot start the executable inside a deeply nested output, use the .NET host from a short working directory. Supply the absolute path to the exported `Cosmic.Player.dll`. For example, `dotnet "D:\Game builds\Release\Cosmic.Player.dll" --verify-build` checks the export. Replace `--verify-build` with `--verify-startup` to run a single frame, or omit the option to play. Keep all adjacent files in place. The exporter chooses the managed host automatically for long staging paths.

`Play.exe --verify-build` checks [the manifest and file hashes](../Engine/Scripting/BuiltGame.cs), loads the scripting API and game assembly, checks script definitions and saved fields, binds the CPU asset provider and compares the authored transforms. It checks solver availability when included. It runs without opening a Vulkan window or starting gameplay callbacks. It cannot certify GPU behavior, gameplay correctness, external dependencies or a machine you have yet to test.

Ordinary startup checks the manifest, file lengths, scene and catalog hashes and the discovered script bundle. It avoids a second full SHA-256 pass over large packs. The game uses a per-project cache under `%LOCALAPPDATA%\Cosmic\Games`. The title comes from the project. Content and script override arguments are disabled on an exported game.

Use `--replay` with a compatible recording and `--verify` for a gameplay check. The [test suite](ScenePhysicsEvidence.md) also exercises corrupted inputs, cancellation, stale scenes, source changes, relocation, local agent permissions and image comparisons for both catalog and glTF games.
