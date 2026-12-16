# Export a Windows game

Use **File → Export game** in a trusted Cosmic project to make a local Windows x64 build. Copy the complete output folder to play it. Launch `Play.exe`. The player runs without Studio or the C# SDK. It needs the .NET 10 x64 runtime, the native Windows runtime dependencies and a compatible Vulkan driver. This is a [framework-dependent .NET application](https://learn.microsoft.com/en-us/dotnet/core/deploying/).

**Only build and run trusted projects.** Compilation can execute project code. Verification loads assemblies. A SHA-256 digest can help identify modifications, but someone who replaces a game can also replace its manifest. Keep builds local while clean-machine testing, dependency review and distribution rights are outstanding.

![The export dialog in Cosmic Studio](StudioExport.png)

## From Studio

1. Open a [C# project](Projects.md), for example [Balance](Balance.md). Stop play and finish any outstanding edits in the inspector and code editor. Apply the scene changes you want. Save the C# files.
2. Choose **File → Export game** or press **Ctrl+Shift+E**. Check the game name and whether the scene has unsaved edits. Studio exports the current applied scene, including changes you have yet to save. It leaves the scene file and undo history alone.
3. Choose a **new game folder**. The default is under `Builds` in the project. You can specify another existing parent. Select **Export game**.
4. Watch the five stages. Studio captures the scene, copies the player, compiles the saved scripts, verifies the candidate and publishes the folder. Use **Cancel** to interrupt preparation before publication.
5. Choose **Open folder**, then launch `Play.exe`. Close it before replacing or moving its files. To keep an earlier build, give each export a fresh name.

If compilation fails, correct the current source and build again. Export always compiles the saved files even if Studio has an older working assembly in memory. If the scene or sources changed, read the new state, review the edits and retry. A failed operation does not replace an older build. The [exporter](../Tools/CommandLine/Authoring/GameExport.cs) stages in a sibling directory and uses a final [directory move](https://learn.microsoft.com/en-us/dotnet/api/system.io.directory.move?view=net-10.0). Temporary directories may remain after a process crash or failed cleanup.

## From PowerShell

Extract the [Studio kit](../build/Cosmic-206/Cosmic-Studio-Windows-x64.zip) or [managed starter](../build/Cosmic-206/Cosmic-Managed-Windows-x64.zip) into a writable directory. Run this from the extracted kit with PowerShell 7 and the .NET 10 SDK. It creates a new project and a separate output directory. Both names must be available.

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

Export permission is independent of `-AllowProjectAuthoring` and `-AllowCopies`. It authorizes building saved source. Reading individual files and editing scripts have a [separate permission](Projects.md). When a build fails, check the local console. See [the editor implementation](../Studio/Editor/GameExport.cs) and [the client checks](../Tests/Managed/StudioChecks/ExportAgent.cs).

## What the folder contains

| Location | Role |
| --- | --- |
| `Play.exe`, player DLLs and runtime JSON | Start the engine and load the game. Keep the executable name and directory layout intact. |
| `Game.cosmicbuild` | Project identity, title, source and script digests, content type, physics capability, required file names, lengths and SHA-256 values. |
| `Assets` | One authored scene, the display transform and either the procedural catalog or the installed [cooked pack](Content.md) for imported content. |
| `Scripts` | The compiled `Game.dll` and referenced local managed assemblies and native sidecars that the bundler discovers. |
| `licenses` | Engine dependency notices, including the physics notice when the solver is present. |

A placed [model](Models.md) or [prefab](Prefabs.md) is a scene hierarchy in the export. Scripts, material assignments and local poses travel with the objects. The editor’s model index, prefab files and import inbox stay outside the pack. The full accepted library is included even if a scene does not reference every mesh.

The default game build omits game debug symbols using [C# code generation settings](https://learn.microsoft.com/en-us/dotnet/csharp/language-reference/compiler-options/code-generation). The package omits the editor, compiler, source project, undo history, recovery files and raw glTF inputs. Check custom code, asset metadata, dependency notices and any paths embedded in engine binaries before sharing a build. Arbitrary data files, reflection-only dependencies and dynamically located plug-ins need separate handling. A project can depend on external files even if the package check passes.

The [script loader](../Engine/Scripting/ScriptImage.cs) resolves dependencies in a dedicated [.NET load context](https://learn.microsoft.com/en-us/dotnet/core/dependency-loading/understanding-assemblyloadcontext). This is an assembly loading mechanism. It provides no isolation from a malicious script.

## Player progress

A game can implement [versioned component checkpoints](Checkpoints.md). The exported DeskFan template saves its motor angle on clean exit and restores it on the next interactive launch. [Balance](Balance.md#progress-between-launches) requests a save at each station. Use `--no-checkpoints` to skip this behavior. An export includes the project ID, authored level and trusted scripts. Player progress belongs in the user profile. The Studio operator’s own local slots stay in the project directory.

## Verification and replay

`Play.exe --verify-build` checks [the manifest and file hashes](../Engine/Scripting/BuiltGame.cs), loads the scripting API and game assembly, checks script definitions and saved fields, binds the CPU asset provider and compares the authored transforms. It checks solver availability when included. It runs without opening a Vulkan window or starting gameplay callbacks. It cannot certify GPU behavior, gameplay correctness, external dependencies or a machine you have yet to test.

Ordinary startup checks the manifest, file lengths, scene and catalog hashes and the discovered script bundle. It avoids a second full SHA-256 pass over large packs. The game uses a per-project cache under `%LOCALAPPDATA%\Cosmic\Games`. The title comes from the project. Content and script override arguments are disabled on an exported game.

Use `--replay` with a compatible recording and `--verify` for a gameplay check. The [test suite](ScenePhysicsEvidence.md) also exercises corrupted inputs, cancellation, stale scenes, source changes, relocation, local agent permissions and image comparisons for both catalog and glTF games.
