# Building Cosmic from Git

Use `main` for the [Windows review](Phase3Report.md). The Avalonia application builds as `Cosmic.Studio` and is the only editor. Use the [Studio checks](OrbitVerification.md) for the current toolchain and external fixtures. The [gallery and measurement snapshot](StudioReview/README.md) work from Git without a build.

From an authenticated machine, choose an unused destination. If you already have a checkout of `main`, you can build in place.

```powershell
git clone --single-branch --branch main https://github.com/Cosmic-Canvas-Productions/CosmicEngine.git D:\CosmicValidation
Set-Location D:\CosmicValidation
git status --short --branch
```

Run the remaining commands from that checkout. Only open trusted game projects and code. New output goes under `out/`. Existing `build/` folders in the development workspace contain unique projects and exports. Keep them intact.

## Milestone tags

`main` is the only branch. Each [tag](https://github.com/Cosmic-Canvas-Productions/CosmicEngine/tags) below preserves a completed milestone, including its verification record. Use the commit in the relevant report when reproducing a specific binary. The report can follow the build by several commits.

| Milestone | Source tag | Commit | What it preserves |
| --- | --- | --- | --- |
| 284 | [`baseline-284`](https://github.com/Cosmic-Canvas-Productions/CosmicEngine/tree/baseline-284) | `4cac64d` | Original Windows source and toolchain |
| 1A | [`baseline-phase-1a`](https://github.com/Cosmic-Canvas-Productions/CosmicEngine/tree/baseline-phase-1a) | `76dfef3` | Clean Windows build and recovery checks |
| 1B | [`baseline-phase-1b`](https://github.com/Cosmic-Canvas-Productions/CosmicEngine/tree/baseline-phase-1b) | `034d9f9` | Starline, game UI and recording |
| 1C | [`baseline-phase-1c`](https://github.com/Cosmic-Canvas-Productions/CosmicEngine/tree/baseline-phase-1c) | `6674e31` | Source migration and installation compatibility |
| 2A | [`baseline-phase-2a`](https://github.com/Cosmic-Canvas-Productions/CosmicEngine/tree/baseline-phase-2a) | `584ccef` | Performance measurements and diagnostics |
| 2 | [`baseline-phase-2`](https://github.com/Cosmic-Canvas-Productions/CosmicEngine/tree/baseline-phase-2) | `f15065e` | Engine foundations and integrated Windows checks |
| 3 | [`baseline-phase-3`](https://github.com/Cosmic-Canvas-Productions/CosmicEngine/tree/baseline-phase-3) | `7ab8867` | Single Avalonia editor, Bellwater export and Windows review |

The [Phase 3 Windows release](https://github.com/Cosmic-Canvas-Productions/CosmicEngine/releases/tag/phase-3-studio-review) uses `phase-3-studio-review` at the same commit as `baseline-phase-3`. The packaged source is `54d6afa`. For the editor, editable Bellwater project and exported game together, download `Phase3-Studio.zip`. The separate editor and player are `Cosmic-Studio-Windows-x64.zip` and `Phase3-Studio-Bellwater.zip`. Compare the chosen archive with `SHA256SUMS.txt` before extracting it.

You can inspect a milestone without switching away from `main`. These commands show the last Phase 2 commit and summarize the changes since then.

```powershell
git fetch --tags origin
git log -1 --oneline baseline-phase-2
git diff --stat baseline-phase-2 main
```

To build an older version, clone its tag into an unused folder. This creates a detached checkout with its own build output. Follow the build instructions for that revision and test with copies of projects and saves.

```powershell
git clone --single-branch --branch baseline-phase-2 https://github.com/Cosmic-Canvas-Productions/CosmicEngine.git D:\CosmicPhase2
git -C D:\CosmicPhase2 rev-parse --short HEAD
```

## Toolchain

| Task | What to install |
| --- | --- |
| Native builds | Git, Visual Studio with Desktop development with C++ and the Windows SDK, CMake 3.28 or newer with a matching Visual Studio generator |
| Graphics, including Lightwell | Vulkan 1.3, a Vulkan SDK with `slangc`, headers and `Source/SPIRV-Reflect`. If the sources are separate, configure with `-DCOSMIC_SPIRV_REFLECT_DIR=...` |
| Studio, player and MCP | The .NET 10 SDK and PowerShell. Use an interactive Windows desktop, Vulkan validation layers and an available GPU for the integration tests |

The reference machine used Visual Studio 2026, CMake 4.4.4, Vulkan SDK 1.4.363.0, .NET SDK 10.0.403 and PowerShell 7.6.9. The commands below assume a Visual Studio generator. If needed, add `-G "Visual Studio 18 2026"` on the first configure with this toolchain.

## 1. Check the core in isolation

The root driver uses PowerShell 7.4 or newer. The core suite exercises clock, input, scheduling, playback, diagnostics and audio. It needs no graphics SDK, .NET SDK, original art or external dependencies.

```powershell
.\Cosmic.ps1 Doctor
.\Cosmic.ps1 Plan -Suite Core
.\Cosmic.ps1 Test -Suite Core -Configuration Release
```

The corresponding low-level commands are `cmake --preset core`, `cmake --build --preset core` and `ctest --test-dir out/Build/win-x64/Core -C Release --output-on-failure --no-tests=error`. Use `Test -Suite Headless` to include the scene, content and native scripting bridge.

## 2. Choose a working target

```powershell
.\Cosmic.ps1 Build -Target Scripting
.\Cosmic.ps1 Build -Target Player
.\Cosmic.ps1 Build -Target Studio
.\Cosmic.ps1 Build -Target MCP
.\Cosmic.ps1 Build -Target StudioKit -Configuration Release
.\Cosmic.ps1 Run -Sample Lightwell -Configuration Release
```

Choose the command you need. StudioKit builds the editor, player and their dependencies. Packaging is separate. Use `.\Cosmic.ps1 Studio` for the project chooser, or `.\Cosmic.ps1 Studio -TrustedProject 'D:\Games\My project'` for a trusted development project. After the Release Studio suite, `.\OpenStudio.ps1 -Sample Relay -Raster` opens Relay without a rebuild. Pinned installations and standalone exports retain their own launch paths. See [project compatibility](Phase1CCompatibility.md).

For a comparison of loose scenes, editable projects, saved documents and independently exported games, see [what the sample games exercise](GameExamples.md).

### Without Sponza

The renderer, Player and Studio can build with samples disabled. For the procedural sandbox and Lightwell from Git alone, use the `samples` preset. Keep one MSBuild worker.

```powershell
cmake --preset samples
cmake --build out/Build/win-x64/Desktop --config Release --parallel 1
ctest --test-dir out/Build/win-x64/Desktop -C Release -L cpu --output-on-failure --no-tests=error
```

The two executables are `out\Build\win-x64\Desktop\Release\CosmicSandbox.exe` and `out\Build\win-x64\Desktop\GalleryDemo\Release\CosmicLightwell.exe`. CMake locates assets relative to its output.

### With the 284 visual reference

Keep the original art outside generated output. The [source inventory](../Tools/Sponza284/Sources.csv) lists 138 files totalling 3,695,166,152 bytes. It covers the FBX, credit file, lighting HDR and 135 PNGs. Obtain the artwork separately from its owner. The [read-only checker](../Tools/TestSponza284.ps1) validates it before use.

```powershell
$art = 'D:\CosmicEngineNew\ArtExamples\main_sponza'
.\Tools\TestSponza284.ps1 -SourceDirectory $art
.\Cosmic.ps1 Build -Target Sponza -SponzaSource $art -Configuration Release
.\Tools\TestSponza284.ps1 -CookedDirectory .\out\Build\win-x64\Desktop\Assets
```

When the art is present at `ArtExamples/main_sponza` in this checkout, `-Sponza` selects the standard location. For direct CMake use `cmake --preset reference -DSPONZA_DIR:PATH="$art"`. The [seven cooked files](../Tools/Sponza284/Cooked.csv) can change with the toolchain. Investigate differences before replacing a reference.

## 3. Test, verify and package

Choose focused checks first. A planned request describes the dependency graph and estimated storage. `-Affected` compares staged, unstaged and untracked paths to HEAD. It is a selection aid. Large integration changes still require explicit cross-host checks.

```powershell
.\Cosmic.ps1 Plan -Affected
.\Cosmic.ps1 Test -Affected
.\Cosmic.ps1 Test -Suite Studio -Configuration Release
.\Cosmic.ps1 Test -Suite Starline
.\Cosmic.ps1 Storage
.\Cosmic.ps1 Clean -Preview
```

### Full editor, player and package verification

Run `.\Cosmic.ps1 Verify -Full` to build and check the native engine, Jolt, the scripting bridge, Switchyard, Studio, CLI, MCP, SDK, extracted kits and exports. Keep the desktop and GPU available. For the 284 reference comparison on the integration machine, use the original art and separate runnable reference as read-only inputs.

```powershell
$reference = 'D:\CosmicEngineNew\build\snapshots\284-sound-and-scenery\Runnable'
$result = .\Cosmic.ps1 Verify -Full -SponzaSource $art -ReferenceDirectory $reference -Offline -Json |
    ConvertFrom-Json
$windows = $result.artifact
Get-Content -LiteralPath "$windows\Verification.md"
```

`-Offline` requires a populated cache. See [dependency inputs and checkpoints](Phase1CBuild.md). Each integration run creates `out/Tests/Windows-<id>`. The report links logs, test results and checksums for five ZIP files. [VerifyWindows.ps1](../Tools/VerifyWindows.ps1) remains available directly for custom configurations.

For the additional Starline checks, use [Verify.ps1](../Samples/Starline/Verify.ps1) with the native SDK and Studio extracted from the **same run**. [The sample guide](../Samples/Starline/README.md#verify-the-sample) covers full recording. Keep the checkout fixed throughout. Release metadata records the Git revision separately from the public scripting API.

Use [PackageCandidate.ps1](../Tools/PackageCandidate.ps1) and [TestCandidate.ps1](../Tools/TestCandidate.ps1) for the combined seven-archive candidate and relocated replay. Keep the package, its evidence and its exact producing revision together. The game SDK can record Git metadata in `Game.dll`. The comparison test checks ordinary export and, when needed, separately reproduces the original revision for byte comparison.

## Inputs and local files

- [Pinned inputs](../Dependencies/Inputs.json) list versions, consumers, licenses and SHA-256 digests. Graphics and scene builds download required archives on first use. Check [graphics](../cmake/Dependencies.cmake), [scene](../cmake/Scene.cmake), [import](../cmake/Content.cmake) and [BC7](../cmake/TextureCooker.cmake) for the download locations and expected hashes. The display table is checked in.
- Full verification also restores NuGet packages and fetches [Jolt](../Engine/Physics/CMakeLists.txt) and [Flecs](../Samples/Switchyard/CMakeLists.txt). The verification script accepts `-PackageSource`, `-JoltSource` and `-FlecsSource` for separately verified local inputs.
- `build/`, `Recovery/`, `Hub/`, `ArtExamples/`, generated caches and playable exports stay outside the Git tree. Historical links to these paths in the [progress report](OverallProgress.md) describe the development machine. A clone has its own build results. `main` tracks the Starline generators, UI and recorder. Preparation recreates the generated assets using the selected kit.
- In the original development workspace, `build/` still contains unique development projects. Preserve it. Use a fresh checkout for experiments and changes to build configuration.

## Clean Windows checks

These earlier measurements describe the baseline. For the Phase 1C results, use the [current ledger](Phase1CVerification.md).

The results from 16 December 2026 cover one Windows x64 machine with an RTX 5070 Ti. The native counts below exclude the separate physics, managed bridge and Switchyard suites.

| Input | Scope and result |
| --- | --- |
| `baseline-284` archive without original art | Eight core tests and 46 CPU tests in the graphics build passed. |
| Fresh checkout of `f93bc66` with the 138 Sponza inputs | All 14 Windows stages passed, including 144 native tests with 94 GPU cases, Studio, player, MCP and five extracted packages. |
| `81a2e6a` after the two corrections below | A fresh checkout without the art and a Git archive with the art configured successfully. They registered 87 and 144 native tests respectively. Full repeat builds were deferred to conserve disk space. |

The full run also passed 16 physics tests, 38 bridge tests and four Switchyard tests. Studio and the extracted kit agreed on 129 images, 39 other files and 300 live steps. All seven cooked files and the three Lightwell and Sponza captures matched their 284 hashes. This comparison checks behavior and selected outputs. Rebuilt executables and ZIP hashes can differ.

### Corrections after the tested revision

- The first clean run, at `e1538e7`, stopped when the Studio clock test produced the expected 180,000 ticks but measured 12,336 allocated bytes. The next full run passed the original test. A separate [measurement method](../Tests/Managed/StudioChecks/Program.cs) now keeps the same 100,000 calls and exact zero-byte assertion together. It passed in 100 fresh processes. Twelve runs with deliberate allocations all failed as expected. The engine clock itself is unchanged.
- The [pinned SDL source](../cmake/Dependencies.cmake) uses `SDL-3.4.22` as its revision. In the full run the original SDL build read Git metadata from the surrounding engine repository, generating an unresolved revision string. Both new configurations generated the pinned version. The [package check](../Tools/PackageRenderer.ps1) now rejects a missing or unresolved revision in the extracted header. If you supply a custom SDL tree with `-DFETCHCONTENT_SOURCE_DIR_SDL3=...`, provide its actual revision via `-DSDL_REVISION=...` when that tree lacks reliable metadata.

### Keeping work separate from build output

Use `out/` for new generated files. Keep authored games, art, one-off generators and reference captures in separately backed up locations. Version an editable project before investing work in it. The original development directory used `build/` for some of this work. Replacing it with a clone alone would lose those projects and records.

## Recover the original source

The annotated tag `baseline-284` points to `4cac64d7af433bd169d4519df81205c269e07144`. It preserves all 1,281 files in the original source inventory plus Git checkout attributes. To inspect it in a separate folder, run this from a parent directory.

```powershell
git clone --branch baseline-284 https://github.com/Cosmic-Canvas-Productions/CosmicEngine.git CosmicEngine284
git -C CosmicEngine284 rev-parse HEAD
```

The tag checkout has a detached HEAD and predates this guide and the Sponza checker. Keep a copy of the current guide for its commands. The private repository protects the tracked source. Back up art, editable projects, local evidence and exports independently.
