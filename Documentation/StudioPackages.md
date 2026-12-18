# Studio packages

**Windows · format 1** · [Manager](../Studio/Orbit/Packages/PackagePane.cs) · [Resolver](../Tools/Authoring/Packages/Resolution.cs) · [Execution decisions](../Tools/Authoring/Packages/PackageTrust.cs) · [Worked tests](../Tests/Managed/OrbitChecks/PackageTests.cs)

## Create an offline catalog

In a trusted game, open **Window → Package Manager**. Choose **Create, customize and repair**, enter a lowercase reverse-domain ID and title, choose the runtime option for a gameplay library, then create a new folder. The default editor example contributes a Selection details window. Review its source, set an appropriate license and update the version before sharing. Folder inspection reads data. Packing creates a new archive. Registry creation scans one level of package folders and writes a new directory containing the archives and an index.

Here is the same workflow in PowerShell from the checkout. Use a fresh directory for each run. Both the Tools and Avalonia DLLs accept the subcommand. Use the same CLI for preparation and application of a plan.

```powershell
$cli = "out/Managed/bin/Cosmic.Orbit/release/Cosmic.Studio.dll"
$work = Join-Path $PWD ("out/Phase3/Team-" + [Guid]::NewGuid().ToString("N"))
$null = [IO.Directory]::CreateDirectory($work)
$game = Join-Path $work "Game"
dotnet out/Managed/bin/Cosmic.Tools/release/Cosmic.Tools.dll --create-project $game --name "Test" --template empty
dotnet $cli package create "$work/Selection" org.team.selection "Selection"
dotnet $cli package inspect "$work/Selection"
dotnet $cli package pack "$work/Selection" "$work/Selection.cosmicpkg"
dotnet $cli package catalog "$work/Registry" "$work/Selection.cosmicpkg"
dotnet $cli package validate "$work/Registry"
$common = @("--project",$game,"--profile","$work/Profile")
$add = @("add","--kind","Registry","--id","org.team.selection","--range","0.x","--source","$work/Registry") + $common
$plan = dotnet $cli package @add | ConvertFrom-Json
$plan.changes
$plan.review
```

Check the proposed graph, paths, actions, hashes and warnings. Apply only the reviewed plan.

```powershell
dotnet $cli package @add --apply $plan.token
dotnet $cli package list @common
dotnet $cli package storage @common
dotnet $cli package restore @common
dotnet $cli package review --id org.team.selection @common
```

In Studio open the project with the same profile. Select the package and use **Review execution** for a separate, local trust decision. Editor and gameplay C# run with full process privileges. A trusted workspace includes future C# changes in its Editor directory. An approved package is tied to its exact origin, contents and dependency closure. **Revoke** disables further registrations. Restart to end access from previously loaded code. **Safe mode** skips project compilation and optional tools while keeping the package repair path available.

## Release and source contract

- A package has a UTF-8 `package.json` at its root. See the [bundled example](../Studio/Packages/Kit/com.cosmic.selection/package.json). The required fields are format, id, version, title, license and dependencies. Optional fields include description, engine range, Avalonia version, permissions, native files and build hooks. Undeclared fields, duplicate keys, links, device paths, file aliases and traversal fail validation. A package can contain up to 4,096 regular files, 32 MiB each and 128 MiB total. The metadata limit is 128 KiB.
- Implement tools in `Editor/*.cs` and portable runtime code in `Runtime/*.cs`, including subdirectories. Keep samples, tests, documentation and art outside those code folders. The runtime adapter accepts C# sources, including in packages declared for both purposes. Import art into the project with the content tools. Only reviewed runtime sources are staged for the game compiler. Hooks and prebuilt modules remain inactive. Framework integration requires an explicit `"avalonia": "12.2.2"` declaration and separate full trust.
- A directory registry contains `catalog.json` with integer format 1 and a releases array. Each entry contains the descriptor in package, a single local archive name in archive, and a SHA-256 digest in hash. The digest covers regular files ordered by ordinal relative name with forward slashes. For each file feed two length-prefixed byte strings, the UTF-8 name then the content. Use unsigned little-endian 32-bit lengths. Validation unpacks every archive and compares the descriptor and hash. Host the directory on an approved share. Publish new versions as new immutable entries. Generating the next index in a fresh directory avoids touching releases in use.
- Direct sources are Kit, Folder, Archive, Registry and Git. For Git supply `--source`, `--ref` and optionally `--subfolder`. Local repositories work offline. HTTPS requires explicit `--online` and credentials stay outside the URL. Tags resolve to commits on add or explicit update. Restore requests the locked commit. The matched kit owns `com.cosmic.*`. Project, User and Engine scopes use separate manifests. Engine scope enables the kit's offline catalog. Runtime code belongs to Project scope.
- Version constraints support exact major.minor.patch, `*`, `1.x`, `1.2.x`, caret, tilde and bounded intervals such as `[1.2.0,2.0.0)`. Declare a prerelease explicitly to select one. A direct requirement selects its origin. Indirect requirements inherit a registry or use an explicit manifest origins entry keyed by package ID. A plan must resolve one version and origin per ID across the entire graph. Updating a catalog alone leaves existing locks unchanged.

## Portability and repair

Version `Packages/manifest.json`, `Packages/packages-lock.json` and intentional editable sources together. Use **Restore exact lock** or `restore --sources` on a clean machine after reviewing private locations. Ordinary launch uses only verified cached content, embedded source and the selected kit. Absolute paths need the same accessible source on another machine or an explicit source change. Share a cache only within the same private profile. Project trust, execution decisions and user-only tools remain outside version control.

`update --id ID [--range RANGE]`, `remove --id ID`, `embed --id ID`, `fork --id ID --fork NEW_ID` and `resolve --from FILE` all return plans first. Supply their own reviewed token with `--apply`. A changed plan is rejected. Embedding records the original identity and keeps existing consumers on the ID. Edit the new source, review the changed package via Update, then review execution again. Forking keeps both IDs and prefixes registrations from the new provider. Use `compare --id ID --range EXACT_VERSION` to see per-file hashes for base, local and upstream. Overlaps require a manual merge. Removal and cancellation leave authored files in place. Roll back the previous manifest pair with `rollback` or complete recovery of an interrupted write with `recover`. A newer conflicting file requires manual review.

An MCP session can inspect project packages. A separate `--allow-package-changes --package-registry DIRECTORY` launch grant enables proposals and one-use applications scoped to that registry and the matched kit. The client cannot grant itself activation. HTTPS registry services, signing and automatic merging are outside this release.

## Edit a selection from a C# window

See [Composition.cs](../Templates/Editor/Composition.cs) for an Alignment window, a Jewel inspector and a command. Call `context.Capture()` at the start of an action. Each selected target includes its stable ID, parent, local transform and material slot count. Copy the local matrices, change the intended fields and submit `context.SetTransforms(selection, edits)` once for up to 1,024 selected objects. Studio keeps the hierarchy and records a single undo. Transform changes operate in parent space.

For a material, keep that selection until `PickAsset` completes and pass the chosen material to `AssignMaterial(selection, objectId, slot, asset)`. Slots start at zero. If selection, content or the scene changes while a tool is waiting, Studio can reject the edit. Surface the diagnostic and ask the creator to review a fresh selection. Existing drafts and the undo history stay with Studio.

## Promote editor scripts

In Package Manager expand **Create, customize and repair**, enter your package ID and title, then choose **Package local tools**. Choose the standard API or include Avalonia 12.2.2. Select a destination outside the game's Editor folder. Studio snapshots the local C# sources to a fresh folder as a private 0.1.0 release. Originals stay in place. Review the license and any project-specific script IDs before redistribution. Disable local tools or test in another checkout before approving a package with the same registration IDs.

Local scripts are separately authorized through Tools → Local editor permissions. The standard [SDK](../Studio/Api/Editor.cs) exposes immutable selection captures and revision-checked edits. An [advanced panel](../Studio/Advanced/Panel.cs) supplies Avalonia content to a Studio-owned tab. See [Composition.cs](../Templates/Editor/Composition.cs) and [Advanced.cs](../Templates/Editor/Advanced.cs). Use the lifetime cancellation token and dispose subscriptions on retirement. In-process tools remain fully trusted. Restart after withdrawing access. If an extension interrupts startup, the next launch enters safe mode. Repair the code there, clear the startup warning under Tools and reopen. Pass `--safe-mode` to suppress optional code deliberately.

## Isolated conversion

Add com.cosmic.bitmap from the Kit. Review its Worker grant separately. Choose **Preview bitmap** to convert one 24 or 32 bit uncompressed BMP to an opaque thumbnail. Input is limited to 64 MiB with axes up to 8,192 pixels. Returned RGBA8 data is at most 256 × 256 pixels. The standalone worker ABI is [Job.hpp](../Studio/Restricted/Job.hpp). Use a self-contained win-x64 executable with the Windows subsystem and no console dependency. The converter sees inherited memory sections for the selected bytes and output, plus a minimal profile environment. It gets no host API, project path argument, or build hooks. Its temporary folder can still reveal local path information.

The broker verifies token identity, zero capabilities, effective LPAC restriction, file denial and a local-only network probe before use. Launch is refused if those checks or cleanup fail. Win32k and child process creation are disabled. The job has a 256 MiB process limit, one process, an execution deadline and cancellation. The worker's output is checked for current approval, bounds and protocol before display. This path does not isolate in-process C# extensions. Leave packages from unknown authors inactive.
