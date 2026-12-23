# Versioning, project compatibility and Cosmic Hub

[Approved decisions](Phase1C.md) · [Verification status](Phase1CVerification.md) · [Current installation format](StudioInstallation.md) · [Legacy launch notes](LauncherHandoff.md)

## Identity

Use `major.minor.patch` and a channel. After 1.0, major releases can change compatibility, minor releases add compatible features and patches deliver compatible fixes. During 0.x, require explicit evidence of compatibility. The current line begins at `0.1.0-dev.1`. Development, Preview, Beta, Release Candidate and Stable distinguish readiness. LTS is a future support commitment. Archived retains older kits. Roadmap phases, Git revisions and historical build labels are independent.

Keep a convenient build number, exact revision and working-tree state, platform, configuration and toolchain provenance with a build. The exact installation ID is the digest of its runtime payload, calculated by the [existing descriptor algorithm](StudioInstallation.md#check-the-fingerprint). Repacking the archive or editing examples need not change it. An archive digest, local trust decision and future publisher signature serve different purposes.

| Identity | Example from the verified baseline | Compatibility rule |
| --- | --- | --- |
| Kit | 224 `5C0C96E0CC45…`, 284 `194AD1739B00…`, Phase 1B `D2EB348E0C71…` | Compare all 64 hexadecimal digits and verify the corresponding file set. |
| Project | Starline `fcaa6573-d445-4a5f-8d02-441d3355e19f`, format 1 | Preserve the GUID and require support for its content and features. |
| Scene | Starline format 2 | Read supported formats, retain IDs and write the oldest format that represents the data correctly. |
| Script and native boundaries | Script ABI 50, physics ABI 4 | Check module identity, layout and ABI. Player settings are 120 bytes in 284, 144 with UI and 152 with recording. |
| Export | Starline `Game.cosmicbuild` format 5 | Verify the matched runtime and manifest independently. Existing games keep their own runtime. |

Track prefab, library, cooked asset, animation, audio, managed API, save envelope, component save, replay, MCP schema and Hub protocol versions at their respective boundaries. For each reader document accepted versions, write selection, conversion paths, loss and reversibility. A project API fingerprint is a useful signal. It cannot certify native bindings, scene semantics, script behavior or save compatibility alone.

## Portable project requirements

Preserve the strict `Game.cosmicproject` version 1 parser. It reads a bounded 16 KiB UTF-8 object with maximum depth 4 and rejects duplicate or unknown fields. Legacy catalog and library games use four fields. A character project also requires animation settings, its pack and rig. The [224 reader](../Hub/Reference/Source/GameWorkspace.cs.txt) accepts only catalog and library. The [Starline manifest](../Samples/Starline/Game.cosmicproject) illustrates why the version alone is insufficient.

New version-aware projects may carry `Game.cosmicversion`. Record its own version, matching project GUID, creation and preferred engine versions, exact preferred installation when pinned, policy, supported data requirements and required capabilities. Keep optional capabilities distinguishable. Make the file portable and suitable for source control. Exclude machine paths, local preferences, trust, permissions, executable commands, secrets and cache locations. Never add a file while discovering or merely inspecting an existing project. Treat a missing sidecar as legacy. Report malformed, inconsistent or future metadata for review.

| Policy | Resolution |
| --- | --- |
| Pinned, default | Select the exact verified installation. If absent, offer Locate or a reviewed alternative. Never pick the newest installation implicitly. |
| Compatible patches | Explicit opt-in. Accept only validated compatible patches in the selected release line. A persistent change still requires a reviewed migration. |
| Development | Explicit local checkout association held by Hub. Check current build identity before launch. Keep historical copies pinned separately. |

Inspect metadata without executing project code. Compare actual content, reader support, scene versions, dependencies, API, required modules and operation-specific capabilities. Missing recording support can block recording without blocking editing. Distinguish exact match, compatible, rebuild required, upgrade available, migration required, review required, missing dependency, unsupported and unknown. Report reason, evidence and next action. A newer release can be available while the current kit remains a good match. Definitive script, gameplay, GPU and save checks require a separate trusted validation run.

## Copy upgrade and recovery

1. **Inspect** the source and selected installation. Identify unsupported inputs and unresolved dependencies. Do not execute arbitrary MSBuild or project code in discovery.
2. **Plan** against specific project and installation fingerprints. Show every persistent conversion, possible loss, required generated work, estimated peak storage and separate validation needs.
3. **Review** the plan and destination. Require an intentional upgrade request. Recheck source identity and fingerprints before use and publication. A stale plan cannot authorize a different change.
4. **Stage** in a private sibling with a fresh destination. Reject overlap, links and existing destinations. Preserve custom inputs, unknown files, stable object, script and asset IDs. Isolate regenerated caches, builds and save profiles. Stop if faithful conversion cannot be established.
5. **Convert** using explicit versioned steps with preconditions, output validation and recovery behavior. Refuse unrecognized or lossy changes without a supported path. Never remove unknown project data to make a conversion appear successful.
6. **Validate** the candidate. Check assets, scenes, prefabs, bindings, game API, animation, audio and physics. Run compilation, opening, gameplay, export and replay only with appropriate trust. Record the scope of each check. A successful metadata conversion alone cannot establish gameplay compatibility.
7. **Publish** only to the reviewed fresh destination. Keep the original and its association. A failed or interrupted attempt leaves the original usable. Identify private incomplete candidates and retain diagnostic records. The user may accept the new association separately.

An engine update installs another kit. A rebuild regenerates disposable outputs. A migration changes authored project data. To roll back a migrated project, use the preserved original with its pinned kit. Only offer reverse conversions that can preserve the data.

A move, upgrade, backup or test copy preserves the project ID. A new game or deliberate fork gets a new identity. Hub distinguishes copies by canonical path plus GUID. Exported games with the same GUID can share live save slots. Use private profiles or explicit no-checkpoint mode, including during replay tests. Project `UserData`, recovery data and older exports remain protected. Preserve script and owning object IDs. Component authors own their payload versions and readers. A [scene field migration](ScriptComponents.md#change-a-saved-field) cannot convert arbitrary [game saves](Checkpoints.md). Check old-to-new restore, isolated write, restart and continuity. Check the reverse only when supported.

## Hub integration boundary

Hub owns installation locations, project associations, recents, thumbnails, favorites, downloads and launch UX. Keep its local store outside projects. Removing a recent item forgets the registration. Warn before removing an installation used by a project. Support multiple installations side by side. Keep project creation and migration logic in the engine's tools. Studio owns editing and runs in a separate process that can outlive Hub.

1. Read and verify `CosmicStudio.json` without starting the kit. The legacy 171 layout has no descriptor. Use the known legacy path only for an absent descriptor and a recognized kit. Never reinterpret damaged descriptors as old kits.
2. New kits advertise version and capability data through `bin/Cosmic.Engine.json` inside the existing file fingerprint. Keep the aggregate `contentId` outside that file to avoid a circular hash. Templates come from the selected kit. 224 has four templates. 284 and Phase 1B have five including Moonwake. Authored image capture alone does not establish offline recording support.
3. Inspect projects and report compatibility without loading their code. Retain missing, moved, malformed and future entries for repair. Require independent trust for the selected installation and project before execution. Re-evaluate changed locations and identities.
4. Use absolute paths and separate arguments. Create only into a new location. Verify the resulting file, GUID and name before registration. Open trusted games with `--project`, `--trust-project` and a per-installation cache. Avoid duplicate launches. Process creation alone is insufficient to confirm readiness.
5. For capable installations use a versioned status channel correlated with the launch request. Distinguish startup, readiness, repairable script errors and failure. Show actionable errors for missing prerequisites, formats, project access or graphics. Preserve the existing process and exit-code path for old Studio versions.
6. Generate MCP configurations deliberately. Ordinary Open stays separate from a dedicated `--stdio` session. Expose engine identity, compatibility and available functions separately from granted permissions. Preserve independent rights for code, copies, imports, levels, prefabs, export and saves. Planning grants no migration authority. Never silently write an external client's configuration.

Hub's independent developer can test the protocol using disposable projects, spaces, ampersands and Unicode, declined trust, rapid double clicks, moved folders, duplicate GUIDs, a changed installation, legacy and future readers, cancellation, script failures and malformed requests. Keep the supplied installation and examples unchanged. Online updates, authenticated catalogs, downloads, signed packages, optional platform modules and long-term support belong to the distribution phase.

## Protocol 1 reference

The [CLI](../Tools/CommandLine/CompatibilityCli.cs) in a **trusted** build can inspect another directory as data. Use the trusted reader for registration. Do not execute a discovered binary to decide whether to trust it. Start the target kit's tool only after independently trusting it. A descriptor proves consistency with a file list. Distribution signing is a separate future step.

```powershell
# PowerShell 7 from the source checkout. Substitute the selected absolute paths.
$reader = (Resolve-Path .\out\Managed\bin\Cosmic.Tools\release\Cosmic.Tools.dll).Path
$kit = 'D:\My Engines\Cosmic'
$game = 'D:\Projects\Workshop'
$destination = 'D:\Projects\Workshop upgrade'
dotnet $reader --engine-info --kit $kit
dotnet $reader --inspect-project $game
dotnet $reader --check-compatibility $game --kit $kit --operation edit
dotnet $reader --check-compatibility $game --development --operation play
dotnet $reader --plan-upgrade $game --kit $kit --destination $destination
```

Read one JSON object from standard output. Require `protocol=1`. A completed comparison exits 0 **even when opening is blocked**. Check `result.canOpen`, `reason`, `nextAction`, `missing`, `optionalMissing` and `mayUpgrade`. An invalid request, unreadable metadata, failed validation or unrecognized direct installation query exits 2. Capture stderr separately. Keep the raw reason available for diagnostics. A failed launch or CLI call is never a successful registration.

| Query | Interpretation |
| --- | --- |
| `--engine-info [--kit DIR]` | `verified` for a complete versioned payload, `archived` for a recognized historical identity, `unknown` for an unrecognized older payload, `invalid` for broken input. With no argument, a loose build returns `development` without an installed content ID. |
| `--inspect-project PATH` | Accept a directory or `Game.cosmicproject`. `legacy` and `versioned` mean metadata was readable. No project assembly, MSBuild targets or importers run. |
| `--check-compatibility PATH (--kit DIR \| --development) [--operation OP]` | Choose `edit`, `play`, `export`, `record` or `mcp`. An exact or compatible match permits the next trust decision. Other outcomes include `migration-required`, `rebuild-required`, `review-required`, `unsupported`, `missing-dependency` and `unknown`. An upgrade offer is a separate `mayUpgrade` flag. |
| `--plan-upgrade PATH --kit DIR --destination NEW` | Inspect, inventory and hash. Returns `planned` with the absolute paths, GUID, source digest, target content and descriptor identities, projected bytes, retained locations, changes, validation scope and `planId`. Creates no project. |

Use the [engine profile](../Engine/Version.json) as the common source for the managed reader and installation metadata. Packaging adds the revision, source state, Release configuration, SDK, compiler, CMake version, Slang digest and template list. `--engine-profile` is a packaging input. A development CLI comparison checks the loaded API and source profile. Build the actual requested host separately. A loose checkout lacks a portable kit ID, so projects it creates remain unpinned. For a development association, set `policy` to `development` on a reviewed **copy** with the correct API and keep the checkout path in Hub. No automatic discovery or patch promotion is performed.

### Project sidecar

`Game.cosmicversion` is strict, bounded to 16 KiB, and uses UTF-8 JSON. Keep it with the game in source control. The required fields are `cosmicVersion` (1), `projectId`, `createdWith` (null when the original kit is unknown), `preferredEngine`, `policy` and `requirements`. An engine pin contains `version` and `contentId`. Use the full uppercase SHA-256. A project's requirements contain `projectFormat`, `sceneFormat`, `content`, `apiHash` and separate arrays `required` and `optional`. Feature names are unique lowercase keys. The reader also inspects actual assets, scene versions, dependencies, levels and prefab ownership. Declared requirements are a lower bound. Declare script-only dependencies such as `game-ui` when they cannot be inferred by inspecting files.

A verified kit creates a `pinned` sidecar before publishing a new project. Opening or inspecting an existing legacy game does not add one. Older engines can ignore the file, so keep the Hub preflight in place. `compatible-patches` requires a stable, strictly higher patch with the same major and minor, a major above zero, an exact API hash and an explicit `validatedPatchBases` entry. Build metadata following a plus sign has no effect on patch ordering. A different payload for the same version still requires review. The current development profile has no approved patch bases.

### Reviewed execution

Keep the returned plan available to the reviewer. After approval, pass the **original** plan ID to the trusted destination kit. Never generate a fresh ID automatically on retry.

```powershell
$tool = Join-Path $kit 'bin\Cosmic.Tools\release\Cosmic.Tools.dll'
dotnet $tool --upgrade-copy $game --kit $kit --destination $destination --confirm $reviewedPlanId --trust-project
```

The [copy upgrader](../Tools/Authoring/Compatibility/CopyUpgrade.cs) supports a lossless API and pin transition for readable content. It does not rewrite script sources, asset formats or saves. The [inventory](../Tools/Authoring/Compatibility/ProjectInventory.cs) includes unknown authored files. Root `bin`, `obj`, `Library`, `Builds`, `UserData`, `.git`, `.vs` and `Scenes/.cosmic-recovery` stay at the source. It rejects links, ambiguous paths, unresolved locks and overlapping destinations. The peak estimate is three times the included bytes plus the target payload and 512 MiB. Custom builds can need more space. Trust is essential because project build logic can execute with the operator's privileges.

A private sibling named `.cosmic-upgrade-<id>` holds `Plan.json`, `Project` during staging, a verified export under `Validation` and either validation evidence or `Failure.json`. A sudden interruption can leave only partial evidence. Validation includes prefab decoding and saved project export with the matched Player. Recheck both identities before the final directory move. Require a `published` response, inspect the destination and check its GUID and pin before accepting the association. A validation receipt on its own does not prove publication. Failed attempts stay private for diagnosis. Restart with a reviewed plan. Confirm gameplay, saves and recording independently.

### Studio launch feedback

Only for installations advertising `launch-status`, add `--launch-id GUID --launch-status ABSOLUTE_NEW_FILE.jsonl` to the usual Studio arguments. Supply a fresh nonempty hyphenated GUID and an existing private parent outside both project and installation. The parent must have no redirected components. Protect the file because messages may include local paths or compiler diagnostics. The writer uses exclusive creation, one flushed UTF-8 JSON object per line, and no MCP stdout. Open the reader with `FileAccess.Read` and `FileShare.ReadWrite`. Wait for complete lines. [The live-reader test](../Tests/Managed/StudioChecks/LaunchFeedback.cs) covers the handshake, early close and loss of the reader.

Match `launchId`, `protocol`, process `pid` and increasing `sequence` starting at 1. Each event also contains `utc`, `engine`, `projectId`, `contentId`, `state`, `code` and `message`. IDs can be null during `starting` or outside a project or installed kit. Expect `starting`, then `opening` after options and project checks. `ready` means initial scripts and the first visible frame completed. `repair` means the frame succeeded and the scripts need attention. `failed` can occur before opening. `cancelled` covers closure during startup. Stop on the first terminal event. Treat a malformed request, inaccessible path, missing feedback, mismatched identities or early exit as unconfirmed. Keep a timeout and offer diagnostics. Losing the observer does not terminate Studio.

For an explicitly requested Studio agent, `studio_status.runtime` returns version, channel, content ID, script ABI, MCP schema, capability list, selection and independent `granted` flags. Check live tool discovery as well. The transport does not expose a project upgrader. The [compatibility suite](../Tests/Compatibility.py) exercises registration, upgrades, archived readers, trust failure and startup feedback against fresh copies.

## Current data boundaries

The following table describes this source revision. Archived kits receive only the capabilities supported by their recognized fingerprints. Build and play tests remain necessary for project-specific dependencies.

| Data | Current reader and writer | Migration rule |
| --- | --- | --- |
| [Project](../Tools/Authoring/Projects/GameWorkspace.cs), [sidecar](../Tools/Authoring/Compatibility/ProjectVersion.cs) | Strict manifest 1, optional pin 1 | Preserve the manifest. Add or replace the pin only in a new project or reviewed copy. |
| [Scene and prefab](../Engine/Scene/Document.cpp) | Scene 1–4. Select 1 for base data, 2 for fields, 3 for bodies and 4 for scene physics. Prefab 1 uses canonical 32-digit project and asset UUIDs. | Keep object and asset IDs. A lower scene version cannot carry unsupported fields. Validate each prefab against its owner and native decoder before publication. |
| [Level index](../Engine/Scripting/GameLevels.cs) | Format 1. Up to 128 named levels plus Start. Packed data also carries hashes. | Preserve level IDs, validate each listed file and regenerate export hashes. |
| [Catalog](../Engine/Scene/AssetCatalog.cpp) and [library](../Engine/Content/Recipe.cpp) | Both read 1–2. A catalog with mesh bounds or a library with placement metadata requires 2. | Keep authored recipe, model sources and external resources together. Metadata preflight checks dependencies but does not execute the importer. |
| [Content pack](../Engine/Content/Pack.cpp) | `COSPACK` 1–4. The reader can reconstruct charts for legacy packs. Write 2 for ordinary content, 3 for shared streams, 4 for nondefault [surface models](Content.md#surface-models). An indexed pack requires 2–4. | Rebuild derived data with compatible inputs. Preserve the authored source and original pack. Reject an unknown format. |
| [Character](../Engine/Content/CharacterPack.cpp) | `COSRIG` with revision 1 for a single mesh or 2 for a rig with scenery | Keep rig, content pack and animation settings matched. A reader without scenery support cannot safely discard the extra meshes. |
| [Sound bank](../Engine/Scripting/SoundBank.cs) | `CAUDIO01` with sample rate, voice limits and bank identity | Preserve source audio and bank together. Compare the rendered stereo stream under a known replay. |
| [Published game](../Engine/Scripting/BuiltGame.cs) | `Game.cosmicbuild` 2 for ordinary games, 3 for streaming, 4 for animation and 5 for audio, in order of precedence | Export a fresh matched runtime. Never replace DLLs in an existing game to upgrade it. |
| [Save archive](../Engine/Storage/SaveArchive.cpp) and [checkpoints](Checkpoints.md) | `COSMSAVE` envelope 1 with integrity trailer. Component readers own the payload versions. | No generic component conversion. Validate on a private profile and preserve the original save tree. |
| [Input replay](../Engine/Scripting/InputReplay.cs) | `COSMICR1` at 120 Hz with game action metadata | Check the action set and expected state under the selected build. An input stream alone cannot guarantee identical play. |
| [Engine profile](../Engine/Version.json) and [interop](../Engine/Interop/ScriptABI.h) | Public API file SHA-256, native script ABI 50, physics ABI 4, Player settings 152 bytes, MCP schema 1 and Hub protocol 1 | Load matched modules and test the layout before execution. Readers for earlier settings lengths retain their existing defaults. |

The only automated content transition in this phase retains supported authored formats and replaces the copy's scripting API and pin. Unsupported future data stays available to its original owner. A new converter requires a defined input version, format-specific validation and a recovery plan.
