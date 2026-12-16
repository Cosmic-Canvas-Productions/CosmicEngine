# Long sessions and memory checks

Use the [short timing runs](../Tools/MeasureRenderer.ps1) for performance comparisons and the session recorder for stability. The recorder keeps one interval of frame durations, writes a CSV row at each checkpoint and flushes it to disk. A graphics queue drain at each checkpoint makes allocation and camera counts comparable. That drain changes frame pacing. It is measured separately.

## Repeat the garden tour

In PowerShell at the repository root, use a fresh filename and a build with Sponza. This command runs 20 complete camera loops with animated plants, fabric, the atmosphere and a second viewport. The primary view and inset share the [texture budget](TextureStreaming.md). The 30 Hz rate controls the simulation. The actual elapsed time depends on the GPU, disk, validation and other workloads.

```powershell
$csv = "out/tour-$(Get-Date -Format yyyyMMdd-HHmmss).csv"
./out/Build/win-x64/Desktop/Release/CosmicSandbox.exe --validation --size 1280x720 --quality high --offscreen --tour --fps 30 --meter auto --fog .003 --sky atmosphere --fabric both --garden both --breeze 3.8 2.3 --inset --texture-mib 256 --upload-kib 2048 --soak-csv $csv --soak-interval 900 --frames 18000
if ($LASTEXITCODE) { throw 'Renderer failed' }
./Tools/ReadSoak.ps1 $csv -ExpectedFrames 18000 -Cameras 2 -SkipIntervals 1
```

For an hour of simulation, use 108000 frames in both commands. For a real swapchain, drop `--offscreen` and choose a supported presentation mode. For the procedural sample use `--orrery` with a single camera and omit the Sponza options. The session defaults to 18000 frames and one row every 300. Use 1 to 60000 frames per interval and up to 10000000 frames total. Run separately from image capture, per-frame CSVs and `--profile`. The output directory must already exist. Existing files are protected.

## Interpret the log

- **Frame**, **Submissions**, **Seconds** and texture counters are cumulative. The elapsed clock starts after setup and includes checkpoint drains. A secondary camera produces an additional submission per displayed frame. **ActiveViewports** counts secondary cameras. **WindowFrames** and **Cuts** refer to the current interval. The opening frame is excluded from the cut count.
- **FrameP50**, **FrameP95** and **FrameMax** are measured from preparation to presentation or offscreen submission, including the opening frame and camera cuts. Percentiles use the nearest rank. **DrainMs** measures the separate queue drain. **GpuMsPerFrame** adds the measured GPU passes across views and divides by displayed frames. It is blank without device timestamps. Times other than **Seconds** are in milliseconds.
- **ActiveBytes** measures live Vulkan allocator allocations across heaps. **ReservedBytes** measures the allocator's blocks, which can retain free space. **LocalUsage** and **LocalBudget** are driver estimates for device-local heaps, zero when unavailable. These quantities overlap and must not be added together. **ProcessPrivate** is Windows process private commit. **WorkingSet** is resident process memory. Host counters return zero where unavailable.
- The [reader](../Tools/ReadSoak.ps1) rejects inconsistent counts, nonfinite timings, texture failures and validation errors. The frame and camera options also check completeness. Leave off `-ExpectedFrames` to inspect a run in progress. **WorstIntervalP95Ms** is the worst individual interval's 95th percentile. A global percentile cannot be recovered from these rows.
- `-SkipIntervals` applies only to the memory table. Compare the same camera path and workload at each checkpoint. Look at the full range and the first-to-last change. Warm-up, shader caches and background work can increase memory without a leak. Stable live allocations alone cannot prove stability of the host, driver or an editor session.

[The automated smoke test](../Tests/CheckSoak.cmake) checks the last partial interval, camera and transfer accounting, and protection of an earlier CSV. Longer runs should also retain the process exit status and console log for errors reported during teardown.

## Checking CPU memory errors on Windows

Use a separate build to check the engine's C++ code with [MSVC AddressSanitizer](https://learn.microsoft.com/en-us/cpp/sanitizers/asan-building?view=msvc-170). Open an x64 Developer PowerShell for Visual Studio with the AddressSanitizer component installed. The matching [runtime DLL](https://learn.microsoft.com/en-us/cpp/sanitizers/asan-runtime?view=msvc-170) needs to be on the process path for the build tools as well as the tests. These commands use embedded compiler debug information and full linker symbols. Incremental linking is disabled. See the [toolchain limitations](https://learn.microsoft.com/en-us/cpp/sanitizers/asan-known-issues?view=msvc-170).

```powershell
where.exe clang_rt.asan_dynamic-x86_64.dll
if ($LASTEXITCODE) { throw 'Open an x64 developer shell with MSVC AddressSanitizer installed' }
cmake -S . -B out/Build/win-x64/ASan -A x64 -DCOSMIC_SPONZA=OFF -DCOSMIC_COOK_BC7=OFF `
    "-DCMAKE_CXX_FLAGS_RELEASE:STRING=/O2 /Ob2 /DNDEBUG /fsanitize=address /Z7" `
    "-DCMAKE_EXE_LINKER_FLAGS_RELEASE:STRING=/DEBUG:FULL /INCREMENTAL:NO /OPT:REF /OPT:ICF"
if ($LASTEXITCODE) { throw 'Configuration failed' }
cmake --build out/Build/win-x64/ASan --config Release --target CosmicStandardTests CosmicGraphTests CosmicSceneTests --parallel 1
if ($LASTEXITCODE) { throw 'Build failed' }
ctest --test-dir out/Build/win-x64/ASan -C Release -V -R '^renderer[.](standard|graph|scene|spotlights|streaming|picking|pressure|sun[.]storage)$'
if ($LASTEXITCODE) { throw 'Memory checks failed' }
```

Leave SDL's video driver selection at its desktop default. CTest disables video individually in the tests that require a windowless renderer. Picking and allocation pressure include a real swapchain and need a desktop session. The GPU tests also enable Vulkan validation. Test runtime and memory overhead can be substantial. Do not mix these results with release benchmarks.

This configuration instruments C++ including the renderer, engine libraries and fixtures. Driver code, GPU memory accesses and data races need separate investigation.

## Measured run

On 12 December 2026 the full garden ran through **120 loops** with Vulkan validation enabled on an RTX 5070 Ti. The [CSV](../build/long106.csv) and [exit log](../build/long106.log) belong to the same run. To repeat it, build the Sponza assets with `-DCOSMIC_COOK_BC7=ON`, then use these settings.

```powershell
$csv = "out/hour-$(Get-Date -Format yyyyMMdd-HHmmss).csv"
./out/Build/win-x64/Desktop/Release/CosmicSandbox.exe --validation --size 1280x720 --quality high --offscreen --tour --fps 30 --meter auto --fog .003 --sky atmosphere --fabric both --garden both --breeze 3.8 2.3 --inset --texture-mib 96 --texture-format bc7 --cut-sampling adaptive --upload-kib 2048 --soak-csv $csv --soak-interval 900 --frames 108000
if ($LASTEXITCODE) { throw 'Renderer failed' }
./Tools/ReadSoak.ps1 $csv -ExpectedFrames 108000 -Cameras 2 -SkipIntervals 1
```

| Check | Result |
| --- | ---: |
| Simulated time / actual run time after initialization | 60 min / 37 min 4 s |
| Frames / submissions / cuts | 108,000 / 216,000 / 599 |
| Renderer active / reserved at every checkpoint | 1,513.14 / 1,712.03 MiB |
| Live allocations / allocator blocks | 590 / 37 |
| Resident material pairs / total available | 12 / 32 |
| Uploads | 46,635.68 MiB |
| Promotions / evictions / superseded requests | 6,670 / 6,660 / 804 |
| Vulkan validation errors / failed texture loads | 0 / 0 |
| Private commit range, checkpoints 2 to 120 | 2,467.56–2,478.65 MiB |
| Private commit change, checkpoints 2 to 120 | +5.52 MiB |

Other compilations and GPU tests ran during this test. The worst measured frame took 796 ms and the slowest checkpoint drain took 851 ms. These are shared-machine timings. The session ran offscreen, so repeat on an idle machine with a swapchain for a presentation study. It establishes a baseline for allocator lifetimes during repeated camera cuts and transfers. It cannot certify a leak-free application or uninterrupted playback.
