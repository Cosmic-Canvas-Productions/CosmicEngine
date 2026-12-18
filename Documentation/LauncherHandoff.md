# Cosmic Hub launcher handoff

[Current kits](StudioInstallation.md) use `bin/Cosmic.Studio/release/Cosmic.Studio.exe` for the Avalonia editor. The `studio-avalonia` capability identifies this layout. `OpenStudio.cmd` opens the project chooser. See the [Hub contract](Phase1CCompatibility.md#hub-integration-boundary) and [protocol 1 commands](Phase1CCompatibility.md#protocol-1-reference) for trusted inspection, exact installation selection, separate upgrade copies and correlated launch status. Keep the 171 and 224 workflows below for historical installations. Never infer a legacy installation from a failed descriptor check.

**Start at `D:\CosmicEngineNew\Hub\START HERE.md`.** The root-level folder holds a ready-to-use Studio 224 installation, four examples, five template pictures and the current guide for the launcher agent. This document keeps the original build 171 compatibility notes for reference.

## Start here, launcher agent

Build a standalone desktop launcher for Cosmic Engine. A creator should be able to register a Studio installation, create a C# game, open it in Cosmic Studio, close Studio and find the project again in Hub. Use the familiar project and installation workflows of Unity Hub with an original Cosmic design. Humans and MCP agents use the same projects.

**Work independently.** Use `D:\CosmicEngineNew\Hub\Launcher` for the new app, tests and build outputs. The installation and examples next to it are dedicated test inputs. Engine work continues outside `Hub`. You can finish the launcher without compiling Cosmic.

Keep project reading, installation discovery, launch and persistence independent of the launcher UI. Studio is a separate process with its own Avalonia shell, Vulkan viewport and engine-managed game loop. Hub does not need a renderer, a native engine binding or a second project compiler.

## Use a fixed build

The rest of this handoff describes archived installations. Follow the kit-specific requirements and launcher behavior below only for those versions.

- Engine root is `D:\CosmicEngineNew`. Copy the [Studio ZIP](../build/Cosmic-171/Cosmic-Studio-Windows-x64.zip) into your own workspace or extract it there. Its [checksum list](../build/Cosmic-171/SHA256SUMS.txt) and [matching source snapshot](../build/snapshots/171-balance-checkpoints/README.md) stay fixed while engine development continues.
- The package is `build\Cosmic-171\Cosmic-Studio-Windows-x64.zip` at the engine root. SHA-256 is `25CFD0F77F3407BE0318B1EA4C287A7C58379FC3C1B35B0023FDCE277522620D`.
- Extract the **whole** archive to a fresh writable directory. Its root contains `OpenStudio.cmd`, `Project.ps1`, `NewGame.ps1`, `Studio.md` and `bin`. Select this root in Hub. The repo's root launcher, running Relay preview, development trees, managed starter kit and exported games are different layouts.
- Studio needs Windows x64, Vulkan 1.3 and the x64 .NET 10 Desktop Runtime. Install the .NET 10 SDK with desktop support for editable C# projects. The local test machine has SDK 10.0.403 and Desktop Runtime 10.0.14. These patch numbers are observations. Use PowerShell 7 for the kit scripts.

### Register an installation

| Relative to the selected kit root | What Hub uses it for |
| --- | --- |
| `bin\Cosmic.Studio\release\Cosmic.Studio.exe` | Interactive editor |
| `bin\Cosmic.Studio\release\Cosmic.Studio.dll` | Managed entry point for the kit's MCP configuration |
| `bin\Cosmic.Studio\release\Cosmic.dll` | Compare with a project's `API\Cosmic.dll` |
| `bin\Cosmic.Tools\release\Cosmic.Tools.dll` | Template creation with `dotnet` |
| `bin\Cosmic.Tools\release\CosmicImport.exe` | Model import through the kit |
| `bin\Cosmic.Studio\release\CosmicNative.dll` and `CosmicPhysics.dll` | Keep native dependencies with their original host |
| `OpenStudio.cmd` | Opens the bundled Relay demo. Give it its own sample action. |

**Version handling matters.** 171 is a local release label. There is no Hub release feed, signed installation registry or engine version field in project format 1. Store each install's path, local label, fingerprint and capabilities in Hub. Let the user select a local folder first. A matching API SHA-256 is a useful hint. It cannot prove scene or native compatibility. The API SHA-256 in kit 171 is `24D7283A5DD5B6A786CF2BDA02D2D570E064DC395894602DE0A8C6A9464DEB15`. Remember the chosen kit per project, flag a changed kit or API mismatch, and let the user choose a compatible install. Never silently replace files, upgrade a project or select the largest numbered build folder.

### Optional second installation with machine-readable discovery

[Studio preview 224](../build/core224/Kit1/Cosmic-Studio-Windows-x64.zip) adds [a small installation descriptor](StudioInstallation.md), [a working example](../build/core224/Kit1/stage/CosmicStudio.json) and the Highline movement course. Keep 171 as the original compatibility case. Register a **private extraction** of 224 separately. Both create the same four-field project manifest. Keep each project's chosen kit with it.

| Pinned value for preview 224 | SHA-256 |
| --- | --- |
| ZIP | `848E4F45652F4B8453560C7822D5866D5509B99C83A3080E07171A6ACB755D05` |
| `CosmicStudio.json` | `E1C3B56DA7D7D89D1D63FCC3A8C4B3236187F61C0C601E79E22FFD3B81987B42` |
| Payload `contentId` | `5C0C96E0CC45561C564DFACB053BC2B785B655FDAC3CA56A30AF0E73A12543F0` |
| Studio `Cosmic.dll` | `B93997AC1B8D96CEB6359B18F6BEDB82D474E41BD25BD0AD9C6A05ED51320AA4` |

Read the descriptor before starting a process. Select the kit by capabilities, since `--list-templates`, `--template highline` and direct `--source` import require a newer kit. The [independent check](../build/core223/logs/testInfo3.log) verified 48 installation files, created all four templates and detected missing physics, importer and texture files. The [example commands](../build/core224/logs/guideKit1.log) produced both a Highline project and an imported library project under Unicode paths. The original build 171 has no descriptor.

### Optional template images

[Download five template images](../build/core239/Cosmic-Template-Previews.zip) or copy the [extracted PNGs](../build/core239/Previews). These are actual 640 × 360 camera views from Cosmic. Use them as static artwork for the project picker. This requires no Vulkan startup and no project execution. The [file list](../build/core239/Previews.csv) gives byte counts and SHA-256 values. The zip SHA-256 is `CDF3601628BA16F8AE802AA15E01EBC353B0212BA08EB47754240ADC94CF66A2`.

Map the stable template ID to `desk-fan.png`, `balance.png`, `highline.png`, `moonwake.png` or `empty.png`. Empty intentionally shows the sky from its one camera. Only display choices supported by the selected installation. For 171 omit Highline and Moonwake. For 224 omit Moonwake. These pictures never represent work that a user saved in an existing project.

## Read projects without executing them

Accept a directory or its `Game.cosmicproject`. Here is a real manifest from a disposable test project. Generate fresh IDs through Cosmic.

```json
{
  "cosmicProject": 1,
  "id": "d6cf80f6-7b91-4dd6-b91d-09c6c3f7a1e4",
  "name": "Hub desk-fan & Ω",
  "content": "catalog"
}
```

[GameWorkspace.Open](../build/snapshots/171-balance-checkpoints/Managed/Tools/Authoring/GameWorkspace.cs) is authoritative. Read at most 16 KiB of UTF-8 JSON with maximum depth 4. Require those four case-sensitive properties exactly once, integer format 1, nonempty GUID, trimmed name of 1–80 UTF-16 code units without control characters and content `catalog` or `library`. Unknown properties are rejected. **Adding a Hub field breaks Studio.**

| Required under the project root | Meaning |
| --- | --- |
| `Game.csproj`, `API\Cosmic.dll`, `Scripts\`, `Scenes\` | Game code, API, source folder and saved scene copies |
| `Assets\Game.scene.json` | Main authored scene |
| `Assets\Game.assets.json` | Required for `catalog` |
| `Assets\Game.library.json` | Required for `library`. Preserve its source files too. |

Studio checks regular files and directories and rejects reparse points on the checked entries and project root. Extra game sources may live at the root. Preserve `Builds`, `UserData`, `Library`, `bin`, `obj` and any other project data. Their absence on a new project is normal. A lone scene, an exported player and the bundled Relay sample are separate formats.

Keep recents, favorite status, last-used install, local thumbnail and last-opened UTC under a versioned Hub-owned store such as `%LOCALAPPDATA%\Cosmic\Hub\`. Save atomically and recover from a damaged file. Use canonical paths plus GUIDs so that copies with the same ID remain distinct. Offer Locate for moved projects. Remove from list should only forget an entry.

## Create and open a project

Run this from your private copy of the Studio kit in PowerShell 7. Use a fresh destination below an existing writable parent. The first three commands generate a local game. The last line **runs trusted code** and opens the editor.

```powershell
$kit = (Get-Location).Path
$game = Join-Path (Split-Path -Parent $kit) 'Hub demo & Ω'
.\NewGame.ps1 -Template DeskFan -Name 'Hub demo' -Destination $game
.\Project.ps1 -Studio -TrustedProject $game
```

For a GUI, use the underlying processes with absolute paths and separate arguments. [NewGame.ps1](../build/snapshots/171-balance-checkpoints/Tools/ManagedKit/NewGame.ps1) maps **Empty**, **DeskFan** and **Balance** to `empty`, `desk-fan` and `balance`. Desk fan is an animated component example. Balance is a playable physics game. Verify `CosmicPhysics.dll` in the Tools directory for Balance.

```powershell
$tool = Join-Path $kit 'bin\Cosmic.Tools\release\Cosmic.Tools.dll'
$target = Join-Path (Split-Path -Parent $kit) 'New Balance'
dotnet $tool --create-project $target --name 'New Balance' --template balance
```

The target directory must **not exist**. Keep display name and folder path separate. Use the same name rules as the manifest. On exit 0, parse stdout as one JSON object with `file` (absolute manifest path), `id` and `name`. Verify the returned file belongs to the requested folder and re-read it before registering. Show stderr on failure. Leave existing paths intact. Creation does not build or run the project.

For glTF or GLB creation use the selected kit's `NewGame.ps1 -Source <file> -Destination <new-folder> -Name <title>`. Check the resulting manifest after success. The 171 import branch prints a human-readable report. The later direct `--create-project ... --source` form **fails on 171**. Keep that feature behind a capability check.

### Launch from a .NET GUI

Only run a trusted kit. Explain that opening a project builds its MSBuild files and runs C# with the user's account privileges. Get explicit user trust before passing `--trust-project`. Discovery, thumbnails and recent-project refresh must never execute project code. Reconfirm if the project identity or location changes.

```csharp
using System.Diagnostics;
using System.IO;

static Process OpenTrustedProject(string kitRoot, string manifestPath, string cachePath)
{
    var kit = Path.GetFullPath(kitRoot);
    var studio = Path.Combine(kit, "bin", "Cosmic.Studio", "release", "Cosmic.Studio.exe");
    var start = new ProcessStartInfo(studio)
    {
        UseShellExecute = false,
        WorkingDirectory = kit
    };
    start.ArgumentList.Add("--project");
    start.ArgumentList.Add(Path.GetFullPath(manifestPath));
    start.ArgumentList.Add("--trust-project");
    start.ArgumentList.Add("--cache");
    start.ArgumentList.Add(Path.GetFullPath(cachePath));
    return Process.Start(start) ?? throw new IOException("Studio did not start.");
}
```

Use a writable graphics cache per installation. The [kit wrapper](../build/snapshots/171-balance-checkpoints/Tools/ManagedKit/Project.ps1) uses `<kit>\StudioCache`. Studio can also choose the project's `Library\Viewport` if you omit `--cache`. Do not pass `--scene`, `--scripts`, `--reload-scripts`, `--catalog`, `--library` or `--save-directory` with `--project`. [Studio's parser](../build/snapshots/171-balance-checkpoints/Managed/Studio/Program.cs) owns the rules.

Keep the UI responsive. Track the returned process and exit code, prevent duplicate launches from double-clicks and let Studio stay open after Hub exits. If capturing diagnostics, drain both streams asynchronously. Initial shader preparation and compilation take time. A started process only confirms launch. Human log text such as `Studio ready` is diagnostic, with no stable readiness protocol. Studio can open a broken script project for repair.

### Optional MCP integration

Generate a configuration on request from the trusted kit. It launches a dedicated Studio session when the client connects.

```powershell
.\Project.ps1 -Studio -TrustedProject $game -McpConfig
```

Show or copy the generated JSON. Keep normal launches free of `--stdio`. The basic MCP session permits scene editing and play. On 171, saving copies, editing code, exporting, and checkpoint access use separate options `-AllowCopies`, `-AllowProjectAuthoring`, `-AllowProjectExport` and `-CheckpointSlot N` with optional `-AllowCheckpointWrites`. Leave each off by default. Later builds add other permissions. Do not silently grant them, edit client configurations or reuse an agent session for normal Open.

## First acceptance run

1. Register a clean kit and find missing runtimes, tools and incomplete installs without executing unknown binaries. List a valid, missing, moved, malformed and future-format project side by side. Last-known entries should still be removable.
2. Create all three templates under paths with spaces, `&` and Unicode. Try an existing directory and verify nothing was overwritten. Confirm two copied projects with the same GUID stay separate.
3. Open Desk fan through Hub, press **F5**, observe the rotor and press **Esc**. Close Studio, restart Hub and reopen the same project with its selected installation. Test a declined trust prompt, a launch failure and rapid repeated clicks.
4. For repeatable offscreen verification of a disposable trusted project, append `--check <new-output-directory>` to Studio's normal project arguments. Check exit code 0 and `Studio.png`. Use a new directory each time. This still compiles and executes code and needs Vulkan.
5. For a CPU-only check run the following from the kit. Expect `Angle` near 45 degrees.

```powershell
.\Project.ps1 -GameDirectory $game -BuildOnly
.\Project.ps1 -GameDirectory $game -Observe -ObjectId 1 -Component 1 -Ticks 120
```

**Verified locally on 171** · The archive digest matched. All three templates produced projects under Unicode paths, and importing the bundled Meridian glTF through the script produced a library project. The Desk fan built with zero warnings and returned 45.000004 degrees. Direct project launch with `--check` exited successfully and wrote a 1660 × 982 Studio image with a 1280 × 720 viewport. The Balance MCP configuration used the project manifest and no extra permission flags.

For product context, see [Creating games](Projects.md), [Studio](Studio.md), [Balance](Balance.md), [export](Export.md) and [overall progress](OverallProgress.md). These guides evolve as engine work lands. When they differ from a pinned kit, follow the files shipped with that kit. For a signed release feed or a launch handshake, document the requested contract in the launcher workspace for the engine agent.

