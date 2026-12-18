# Registering a Cosmic Studio installation

[Cosmic Hub handoff](LauncherHandoff.md) covers the original kit, reading a project, consent and starting Studio. This page covers kits that include `CosmicStudio.json`. Both use project format 1. Keep installation details out of `Game.cosmicproject`.

The [Phase 1C protocol](Phase1CCompatibility.md#protocol-1-reference) covers versioned kits, portable project requirements, copy upgrades and Studio readiness. Versioned packages fingerprint the additional `bin/Cosmic.Engine.json` file using the same descriptor algorithm.

Current kits advertise `studio-avalonia` in their engine capabilities. The only Studio executable is `bin/Cosmic.Studio/release/Cosmic.Studio.exe`. Both the project chooser and MCP use this installation. The .NET 10 runtime suffices for the shell. Use the SDK for C# project builds. [Installation verification](../Tools/Authoring/Compatibility/EngineInstallation.cs) rejects duplicate editors and checks the native libraries, worker guard, bundled packages and shared assemblies. Install a new kit separately and use a reviewed upgrade copy to move a pinned game.

## Discover a kit without starting it

Ask for the extracted kit root. Look for a regular file called `CosmicStudio.json` directly inside it. Read at most 65,536 bytes as strict UTF-8. Reject duplicate properties, malformed JSON, unknown format numbers and inconsistent field types. A published kit uses no byte order mark. The file provides no commands to run.

If the descriptor is **absent**, use the [older kit layout](LauncherHandoff.md#register-an-installation) for a known compatible build such as 171. If the file exists and fails validation, report the problem. Silently treating a damaged newer kit as an older one can pick the wrong tools.

| Property | Meaning in descriptor version 1 |
| --- | --- |
| `cosmicStudio` | Integer 1, the format of this installation file |
| `platform` | `win-x64` |
| `dotnetMajor` | Integer 10. Building a C# project requires an SDK. Studio needs Windows Desktop support. |
| `projectFormats` | Array of project format numbers, currently `[1]` |
| `contentId` | Uppercase SHA-256 of the installed payload list described below |
| `supportsModelImport` | Boolean. True enables the direct project creation command with `--source`. |
| `supportsAuthoredCapture` | Optional Boolean. Authored image capture is separate from offline movie recording. |
| `templates` | Template records for the project picker. Draw them in list order. |
| `files` | Sorted entries with `path`, integer byte length `bytes` and uppercase SHA-256 `sha256` |

This file changes independently of a project. A matching project format alone cannot guarantee native, script or content compatibility. Store the selected installation path, fingerprint and project association in Hub. Compare the installed `bin\Cosmic.Studio\release\Cosmic.dll` with the project's `API\Cosmic.dll` as a compatibility hint. Keep unknown future versions visible for repair.

## Template chooser

Each entry has a stable lowercase `id`, display `name`, plain-text `description`, Boolean `available` and `requiresPhysics`, and the project's expected `content`. Use the ID for creation. Treat the labels as plain text. Reject duplicate IDs. Version 1 accepts IDs matching `^[a-z][a-z0-9-]{0,47}$`. Kit 224 has four choices. The current kit also includes Moonwake.

| ID | Name | Physics | Content |
| --- | --- | --- | --- |
| `desk-fan` | Desk fan | No | catalog |
| `balance` | Balance | Yes | catalog |
| `highline` | Highline | Yes | library |
| `moonwake` | Moonwake | Yes | library |
| `empty` | Empty | No | catalog |

The inventory represents the package at creation. Recheck a changed installation before use. For example, Highline includes an importer, physics and six model source files in the Tools installation. Copying just the editor folder leaves an unusable kit.

## Check the fingerprint

1. Build the expected list from `NewGame.ps1`, `Project.ps1`, `ExportGame.ps1`, `OpenStudio.cmd` and every regular file under `bin`. Walk the chosen installation. Reject reparse points, case aliases and unexpected entries before descending. Avoid opening arbitrary paths from the JSON.
2. Use relative paths with forward slashes and ordinal case-sensitive ordering. Binary paths use only ASCII letters, numbers, `-`, `_`, `.` and `/`. Compare the complete list with the descriptor, including order and case. A kit still needs the [known Studio and Tools files](LauncherHandoff.md#register-an-installation).
3. Confirm byte sizes and SHA-256 values by reading the actual files. For each file in order, feed an uppercase digest, two ASCII spaces, the relative path and one LF into a new SHA-256 accumulator. Use UTF-8 without a BOM. The result in uppercase hex must equal `contentId`. There is a final LF. There are no carriage returns or byte lengths in this stream.

Editable examples, root documentation, caches, the descriptor itself and the archive container stay outside this fingerprint. A modified example game can keep the same installation ID. Verify a downloaded archive separately against a trusted digest. Neither a matching fingerprint nor a self-reported digest authorizes execution. Obtain trust for the kit and for the selected project. Re-evaluate the choice if either moves or changes.

## Start a project from a trusted kit

Use absolute paths and separate arguments as shown in the [launch code](LauncherHandoff.md#launch-from-a-net-gui). Keep the selected kit as the working directory. These examples use PowerShell 7 from that directory with a writable parent. Choose fresh destinations for both.

```powershell
$kit = (Get-Location).Path
$tool = Join-Path $kit 'bin\Cosmic.Tools\release\Cosmic.Tools.dll'
$parent = Split-Path -Parent $kit
dotnet $tool --list-templates
dotnet $tool --create-project (Join-Path $parent 'Course & Ω') --name 'My course' --template highline
$source = Join-Path $kit 'Meridian\Assets\Source\Meridian.gltf'
dotnet $tool --create-project (Join-Path $parent 'Model & Ω') --name 'My model' --source $source --size 128 --density 12
```

The first command prints a JSON array with the same template records. Registration can read the file without running this command. Creation prints one JSON object with `file`, `id` and `name` on success. Direct model import also reports `report` and `importMs`. Require exit code 0, then read the returned manifest from the expected location and verify identity and content. For a graphical launcher, capture both streams asynchronously and keep the interface responsive during import. Never interpret a template name, project name, file path or error as shell input.

Launch the project with `--project` and explicit trust as before. The separate permission for importing more models over MCP is `-AllowModelImports` on a suitable project. Leave it off unless requested. Installing a kit or choosing Highline grants no agent permissions.
