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
