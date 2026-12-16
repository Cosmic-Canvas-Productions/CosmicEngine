# Building Cosmic from Git

**Phase 1B availability.** This guide's remote `main` example refers to the published Phase 1A baseline. The [Phase 1B candidate](Phase1B.md) is on the local `codex/phase-1b` branch. Use a checkout containing those commits for the [Starline sample](../Samples/Starline/README.md), game UI and offline recording.

Start with a **new Windows x64 checkout**. The C++ engine, renderer, Slang shaders, C# API, editor, MCP tools, test programs and sample sources are in Git. Choose a build below. The CPU build and the procedural graphics build both work without original Sponza artwork.

```powershell
git clone --branch main https://github.com/Cosmic-Canvas-Productions/CosmicEngine.git CosmicEngine
Set-Location CosmicEngine
git status --short --branch
```

Run the remaining commands in PowerShell from that directory. Use an account with access to the private repository. If a command fails, check its output before proceeding. Only open trusted game projects and C# code.

## Toolchain

| Task | What to install |
| --- | --- |
| Native builds | Git, Visual Studio with Desktop development with C++ and the Windows SDK, CMake 3.28 or newer with a matching Visual Studio generator |
| Graphics, including Lightwell | Vulkan 1.3, a Vulkan SDK with `slangc`, headers and `Source/SPIRV-Reflect`. If the sources are separate, configure with `-DCOSMIC_SPIRV_REFLECT_DIR=...` |
| Studio, player and MCP | The .NET 10 SDK and PowerShell. Use an interactive Windows desktop, Vulkan validation layers and an available GPU for the integration tests |

The reference machine used Visual Studio 2026, CMake 4.4.4, Vulkan SDK 1.4.363.0, .NET SDK 10.0.403 and PowerShell 7.6.9. The commands below assume a Visual Studio generator. If needed, add `-G "Visual Studio 18 2026"` on the first configure with this toolchain.

## 1. Check the core in isolation

This runs the clock, input actions, scheduling, playback, diagnostics and audio tests. It has no graphics, external assets or .NET dependency.

```powershell
cmake -S . -B build/core -A x64 -DCOSMIC_CORE_ONLY=ON
cmake --build build/core --config Release --parallel 1
ctest --test-dir build/core -C Release --output-on-failure --no-tests=error
```

## 2. Configure one graphics build

### Without Sponza

For contributors working from Git alone, this selects the procedural sandbox and keeps Lightwell. The full editor and game development path uses the same graphics build directory.

```powershell
cmake -S . -B build -A x64 -DCOSMIC_SPONZA=OFF
```

### With the 284 visual reference

Use a fresh checkout for comparisons. Supply a local copy of the original `ArtExamples/main_sponza` directory. Keep the FBX, credit file, textures and lighting data together. The [source inventory](../Tools/Sponza284/Sources.csv) lists 138 files, 3,695,166,152 bytes in total. It contains paths, sizes and SHA-256 hashes. Obtain the files separately from the project owner.

```text
ArtExamples/main_sponza/
    NewSponza_Main_Yup_003.fbx
    credits_license.txt
    textures/
        kloppenheim_05_4k.hdr
        ... 135 PNG files
```

```powershell
.\Tools\TestSponza284.ps1
cmake -S . -B build -A x64 -DCOSMIC_BUILD_SAMPLES=ON -DCOSMIC_SPONZA=ON -DCOSMIC_COOK_BC7=ON
```

The [read-only checker](../Tools/TestSponza284.ps1) accepts `-SourceDirectory` to check a candidate folder before copying. The build always reads the directory above. Preserve extra originals separately. Only the listed inputs are checked.

## 3. Build and test

For native development, compile the configured targets and run the CPU tests first.

```powershell
cmake --build build --config Release --parallel 1
ctest --test-dir build -C Release -L cpu --output-on-failure --no-tests=error
```

Launch `.\build\Release\CosmicSandbox.exe` or `.\build\GalleryDemo\Release\CosmicLightwell.exe`. For the 284 Sponza configuration, compare the [seven cooked files](../Tools/Sponza284/Cooked.csv) after building. A different toolchain can change output bytes. Investigate any difference before replacing a reference.

```powershell
.\Tools\TestSponza284.ps1 -CookedDirectory .\build\Assets
```

### Full editor, player and package verification

After configuring graphics you can go directly to [VerifyWindows.ps1](../Tools/VerifyWindows.ps1). It builds the native targets too. Run one verification at a time and leave the desktop and GPU available. The switches include Jolt physics, C# scripts, the player, Studio and shared MCP sessions, the Switchyard Flecs pilot, exported games and SDK checks.

```powershell
.\Tools\VerifyWindows.ps1 -Studio -Switchyard -Cycles 4
```

Each run writes a fresh `build/Windows-<timestamp>` folder. Open `Verification.md` there to find logs, native test results, hashes and the five ZIP packages. The [Studio launcher](../OpenStudio.cmd) opens Relay from the source build after verification. Press **F5** for Play. See [projects](Projects.md) and [agent access](Studio.md#work-with-an-agent).

For the additional Starline checks, use [Verify.ps1](../Samples/Starline/Verify.ps1) with the native SDK and Studio extracted from the **same run**. [The sample guide](../Samples/Starline/README.md#verify-the-sample) covers the optional full recording. Keep the Git revision fixed while building the managed player and Studio. A changed revision can change the hash of `Cosmic.dll`.

For a combined local candidate, follow [the reproduction steps](Phase1B.md#reproduce-the-checks). The package script checks seven ZIP files and the relocation test replays a fresh export. The SDK can also put the current Git revision in `Game.dll`. The test checks the ordinary export and, when needed, separately reproduces the original revision metadata for byte comparison.

For the optional image comparison, add `-ReferenceDirectory` with a separate preserved directory containing `CosmicSandbox.exe`, `CosmicLightwell.exe` and their matching `Assets`. Use it with the Sponza configuration. The reference is an input to the comparison only.

## Inputs and local files

- Graphics and scene builds download pinned source dependencies on first use. Check [graphics](../cmake/Dependencies.cmake), [scene](../cmake/Scene.cmake), [import](../cmake/Content.cmake) and [BC7](../cmake/TextureCooker.cmake) for the download locations and expected hashes. The display table is checked in.
- Full verification also restores NuGet packages and fetches [Jolt](../Engine/Physics/CMakeLists.txt) and [Flecs](../Samples/Switchyard/CMakeLists.txt). The verification script accepts `-PackageSource`, `-JoltSource` and `-FlecsSource` for separately verified local inputs.
- `build/`, `Recovery/`, `Hub/`, `ArtExamples/`, generated caches and playable exports stay local. Historical links to these paths in the [progress report](OverallProgress.md) describe the development machine. A clone has its own build results. On the integrated branch, the Starline generators, UI and recorder are tracked. Preparation recreates the generated assets using the selected kit.
- In the original development workspace, `build/` still contains unique development projects. Preserve it. Use a fresh checkout for experiments and changes to build configuration.

## Clean Windows checks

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

Use `build/` only for generated files in a **fresh clone**. Keep authored games, art, one-off generators and reference captures in separately backed up locations. Version an editable project before investing work in it. The original development directory used `build/` for some of this work. Replacing it with a clone alone would lose those projects and records.

## Recover the original source

The annotated tag `baseline-284` points to `4cac64d7af433bd169d4519df81205c269e07144`. It preserves all 1,281 files in the original source inventory plus Git checkout attributes. To inspect it in a separate folder, run this from a parent directory.

```powershell
git clone --branch baseline-284 https://github.com/Cosmic-Canvas-Productions/CosmicEngine.git CosmicEngine284
git -C CosmicEngine284 rev-parse HEAD
```

The tag checkout has a detached HEAD and predates this guide and the Sponza checker. Keep a copy of the current guide for its commands. The private repository protects the tracked source. Back up art, editable projects, local evidence and exports independently.
