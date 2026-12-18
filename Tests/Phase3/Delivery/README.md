# Windows delivery checks

These are supplementary test sources for Cosmic Studio Phase 3. No binaries, game content or execution at extraction time. They run code from a trusted local build, including project scripts. They are separate from the Studio installation and the game's player.

Start with `Documentation/OrbitVerification.md` in a matching trusted checkout on Windows x64. Complete the Release build, Studio suite, integrated Windows verification, `VerifyCreators.ps1` and `StageReview.ps1` first. The examples below assume the guide's `CreatorsCheck` and `ReviewCheck` names. Use new result names each time. Use PowerShell 7.4+ in the checkout root and run one GPU workload at a time. Review all scripts before use.

Keep the relative placement under `out/Phase3`. To repeat from a separate extraction, copy `WindowsAccessibility`, `PreviewMovies` and `GalleryQA.cjs` into that directory only if absent. For a second set of scripts one can use other folder names at the same depth and adjust `$qa` or `$film`. Leave completed runs intact.

## Inspect the ZIPs and run the installed application

The independent client uses .NET Windows UI Automation. Only the test client requires these UI Automation assemblies. It launches the tested program on a newly created Windows desktop without switching desktops. It invokes accessible controls or runs a separate read-only protocol session. The shared session exercises a real conflict on an independent, writable extraction. Each run has its own files. Build the client once per change.

```powershell
$qa = '.\out\Phase3\WindowsAccessibility'
$kit = '.\out\Phase3\CreatorsCheck\Installed'
$env:DOTNET_CLI_HOME = "$PWD\out\Cache\Home"
$env:NUGET_PACKAGES = "$PWD\out\Cache\Packages"
$env:DOTNET_CLI_TELEMETRY_OPTOUT = '1'
dotnet build "$qa\Accessibility.csproj" -c Release -m:1 -nr:false
& "$qa\CheckDelivery.ps1" -Review ReviewCheck -Check ZipCheck
& "$qa\Verify.ps1" -Review ReviewCheck -Name ControlsCheck
& "$qa\Verify.ps1" -Review ReviewCheck -Name ClientCheck -ReadOnlyMcp
& "$qa\Verify.ps1" -Review ReviewCheck -Name SharedCheck -Collaboration
& "$qa\Frontend.ps1" -StudioKit $kit -Name SeparateCheck -Launch
& "$qa\Installed.ps1" -Creators CreatorsCheck -Name PackagesCheck
& "$qa\PlayerAudit.ps1" -Creators CreatorsCheck -Name BaseCheck -Review ReviewCheck
```

Read each run under `out/Phase3`. CheckDelivery compares files and paths. Verify checks inspection, Play, Pause, Step, Resume, Stop or the generated MCP configuration and refusals of scene writes, source health inspection and package operations. The collaboration check edits only the review copy in its new test directory. It combines Windows UI Automation, Enter and Escape directed to the test process and the Studio stdio service. One local coordinate should change on disk. A second process checks the saved scene. Frontend uses two disposable copies. One loads a loose sample with only the Avalonia app folder and a private copy of the base .NET runtime. The other intentionally omits the Avalonia Win32 dependency from a verified kit to check that installation validation rejects the change. The installed package exercises use the same test and kit hashes as the creator run.

PlayerAudit requires the Visual Studio C++ tools with dumpbin, and the .NET runtime that matches the installed host. It checks managed references, P/Invoke targets, native imports and runtime manifests for the two independently authored exports. It creates a private copy of just the base runtime in local scratch space. It checks a full replay on the ZIP, including paths of loaded modules, all world matrices, image and stereo audio. The private runtime stays local. A single PC with a compiler and drivers installed cannot prove clean-machine portability.

## Measure the installed editor

Use `$archive` from the same Windows verification as the creator exercises. The Studio test driver uses the editor assemblies extracted from that archive. Keep other GPU clients quiet during the four trials.

```powershell
& "$qa\MeasureInstalled.ps1" -Archive $archive -Name InstalledTiming
& "$qa\AnalyzeInstalled.ps1" -Run '.\out\Phase3\InstalledTiming'
```

See `Runs.json`, `Status.json` and `Comparison.json`. Inspect the individual trials as well as the pooled results. The window timing is not physical scanout.

## Try a project copy from an earlier kit

Optional. Use an earlier trusted `VerifyCreators.ps1` result with a different installation fingerprint, the same Cosmic API and the complete 349-object game. Pass that directory to `-EarlierRun`. The helper edits a new test copy, including a C# speed and a label. It runs the older trusted editor in stdio mode and calls studio_publish_screen and studio_build_scripts to update and compile the generated controller. A changed XML document must be republished before export or upgrade. The source of the migration should be this test copy only.

```powershell
& "$qa\PrepareExample.ps1" -EarlierRun $olderCreators -Name EarlierInput
$target = (Get-Item -LiteralPath $kit).FullName
$src = (Get-Item -LiteralPath '.\out\Phase3\EarlierInput\Example').FullName
$outDir = (New-Item -Path '.\out\Phase3\CopyTest' -ItemType Directory).FullName
$tool = Join-Path $target 'bin\Cosmic.Tools\release\Cosmic.Tools.dll'
dotnet $tool --plan-upgrade $src --kit $target --destination "$outDir\Bellwater" |
    Set-Content -LiteralPath "$outDir\Plan.json" -Encoding utf8
Get-Content -LiteralPath "$outDir\Plan.json"
```

Review the complete plan, file locations, trust, kit IDs, disk costs and preserved files. After choosing to execute that plan, pass the reviewed uppercase plan ID as `$approvedPlanId`. This executes the new project's code and runs its player.

```powershell
& "$qa\UpgradeExample.ps1" -StudioKit $target -Source EarlierInput -Run CopyTest -Approved $approvedPlanId
```

## Inspect recordings

Use the full Starline recording from `Samples/Starline/Verify.ps1`. Run this once per new recording or review. Install the Starline Python dependencies and FFmpeg with ffprobe, H.264 and AAC support.

```powershell
$film = '.\out\Phase3\PreviewMovies'
& "$film\Encode.ps1" -Game Bellwater -Name ReviewCheck
& "$film\Encode.ps1" -Game Starline -Name ReviewCheck -Source StarlineCheck
```

Check each `Candidate/Movie.json`, the frame count and audio timing. The MP4s are convenient viewing copies. Use the original PNGs, WAV and simulation hashes for exact comparisons.

The encoder writes the BT.709 tags into the H.264 stream as well as the container. After both checks above, an optional repeat creates a new verification directory, records Bellwater again from the standalone archive and reuses the full 3,210-frame Starline sequence for encoding. It copies only the Starline checker’s reference frames, manifests and WAV. It compares all 57 sampled distances and four channel correlations with the first checks. Run under the same conditions with a fresh name and allow 1 GiB for these outputs.

```powershell
& "$film\Repeat.ps1" -Review ReviewCheck -Starline StarlineCheck -Run MovieRepeat01
```

The optional `GalleryQA.cjs` uses Node.js and the installed Windows Chrome browser. It opens only the local gallery in a fresh test profile over a private child-process pipe, checks controls and saves screenshots. To verify the current single-editor review from a checkout, use [the gallery instructions](../../../Documentation/StudioReview/README.md#repeat-the-additional-windows-checks) with `--single`. The command below exercises the original review. Extract that evidence archive to the indicated folder first.

```powershell
node .\out\Phase3\GalleryQA.cjs out/Staging/Phase3-Review-Evidence out/Phase3/BrowserCheck
```