# Cosmic Engine engineering standards

These rules apply to everyone working in this checkout, including AI agents and their subagents. Start with the [build guide](Documentation/BuildingFromGit.md) and check `git status --short --branch`. Preserve work already in progress.

## One working build

- Reuse the checkout's existing `out/` tree across tasks, sessions and agents. Build incrementally with `Cosmic.ps1`. Use the smallest target that covers the change. Use `Release` for the working Studio kit.
- Keep one set of outputs per required target and configuration. The driver's Core, Headless, Desktop, Physics, Switchyard and managed directories are parts of the same workspace. Do not copy them or create a build, checkout or package per agent, fix, review, date or milestone.
- Assign one build owner at a time per checkout. Coordinate edits before verification. A busy `out/Build.lock` means wait and coordinate. Never bypass it with a second build directory, direct CMake or an IDE build. Independent developers use their own checkouts.
- Investigate failures in place. Use `-Explain` to inspect configuration changes. Reserve clean rebuilds for a verified need, such as a toolchain change or incompatible cache, and limit them to affected outputs.
- If a check genuinely requires isolation, such as proving a clean checkout works, record why. Use one temporary location for that check. Keep the results and remove the temporary build when the check ends, including on failure. Never promote it to a parallel development tree.

## Local verification only

Run builds, tests, reviews and release checks locally. Do not add, enable, trigger or require CI, GitHub Actions, hosted or self-hosted runners, or paid GitHub features. Prefer repeatable checks in the repository's local scripts.

Use PowerShell 7.4 or newer from the repository root. Choose the commands relevant to the task.

| Purpose | Command |
| --- | --- |
| Check the toolchain | `.\Cosmic.ps1 Doctor` |
| Plan checks before committing | `.\Cosmic.ps1 Plan -Affected -Configuration Release` |
| Test affected code | `.\Cosmic.ps1 Test -Affected -Configuration Release` |
| Run a specific suite | `.\Cosmic.ps1 Test -Suite Core -Configuration Release` |
| Update the working editor and Player | `.\Cosmic.ps1 Build -Target StudioKit -Configuration Release` |
| Open the existing Release editor | `.\OpenStudio.ps1` |

- Use the same `-Offline` setting for `Plan`, `Build` and `Test` because changing it can reconfigure native targets. Use `-Offline` only with a complete pinned cache. See the [build driver guide](Documentation/Phase1CBuild.md) for other suites, integration checks and packaging.
- Reproduce bugs and add regression coverage. Run the affected tests before committing. Select suites explicitly for committed changes. For changes crossing system boundaries, exercise the full user workflow locally, including export and Player when relevant. Verify setup and dependency changes in a clean local environment.
- For documentation-only changes, check commands, links and formatting. Avoid unnecessary builds.
- Have a second developer or agent independently review significant changes. Verify findings, fix confirmed defects and rerun the affected checks. Report what passed, what failed and what remains untested. Only mark behavior verified when the relevant checks pass.

## General-purpose engine design

- Fix the underlying cause in the system that owns the behavior. Keep public contracts and module responsibilities clear. Preserve compatibility or document and test the migration.
- Keep game-specific behavior in projects, samples and templates. Do not special-case a filename, model, scene, machine path or demo in engine code. Test the original case and a distinct example exercising the same feature.
- Follow the [asset import requirements](Documentation/AssetImportRequirements.md). Preserve source data and fidelity. Do not hide failures by dropping features, reducing quality or requiring artists to rework valid assets.

## Workspace and storage

- Keep new editable projects and source art outside generated output. Some existing projects, profiles, saves and test inputs live under `out/`, including `out/Temporary/` and `out/Phase3/`. Never assume ignored files are disposable or delete the entire output tree.
- Before large operations, review `.\Cosmic.ps1 Storage -Json`. Respect the driver's 40 GiB warning and 50 GiB budget. Investigate growth before considering `-AllowLarge`. `.\Cosmic.ps1 Clean -Preview` only lists eligible logs.
- Each agent cleans up its own temporary builds, packages, exports and test copies. Verify ownership and resolved paths first. Preserve user work, original assets, recovery material, pinned dependencies, active outputs and evidence needed to reproduce failures. Keep concise results and remove redundant generated copies.
- Store approved release artifacts separately from the development build. Record the source revision, configuration and checksum. Use Git history and milestone tags for previous versions.

## Collaboration and handoff

- Protect `main` through the team's review process. Work on focused branches, review changes before integration and keep commits small and descriptive. Never rewrite shared history or commit generated binaries, local state or credentials.
- Check `git diff --check`, `git status --short` and the staged diff before committing. Include new files in the review. Keep unrelated work out of the change.
- Update affected architecture notes, setup instructions and examples alongside the implementation. Keep the [roadmap](Documentation/Roadmap.md) and [implementation record](Documentation/GeneralPurposeFixes.md) current when scope or status changes. Record the local checks, outstanding issues and limitations so another developer can continue from the repository alone.
