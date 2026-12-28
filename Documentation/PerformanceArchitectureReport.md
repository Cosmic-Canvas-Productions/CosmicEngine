# Cosmic rendering performance, second pass

Started 26 December 2026 on the existing Release checkout at `ded188e3f953` with 123 changed or new files, including the [first optimization pass](PerformanceOptimizationReport.md). The [original plan](PerformanceOptimizationPlan.md) describes the quality constraints. This pass targets sustained 60 frames/s at native 1920 × 1080 on the reference PC, with additional tests at 720p and 4K. A 60 Hz frame allows 16.67 ms for delivery. Aim for 14 ms of GPU work. Measure simulation and actual bitmap delivery separately.

## Status

**The 60 frames/s goal remains open.** In the [first comparison](#release-comparisons) and the [repeat on the working build](#repeat-on-the-current-working-build), the 1080p High Player averaged 83–87 frames/s for the warm wide street, 13.42–13.65 for the close street and 11.2–11.5 for the bottle. The [lighting breakdown](#where-the-lighting-time-goes) shows that ordered alpha work is expensive in both slow views. The close street also spends about 27 ms on indirect gather. The bottle spends another 42 ms on RGB transmission. The [editor tests](#saved-game-and-selection) measure bitmap delivery independently. A compatible asset can benefit in any project. Frame rate depends on what the camera sees, which features the materials use, and the device.

| Phase | Objective | State |
| --- | --- | --- |
| 0 | Measure the GPU and CPU cost of each workload | Baseline, compiler statistics, grouped GPU markers and serial heap samples captured. |
| 1 | Reduce work for glass and transparency | Bottle GPU mean fell from 168.37 to 89.01 ms in the matched tail. The resolve regression was removed. |
| 2 | Reuse exact indirect lighting data | The 3, 6 and 8 MiB surface-bounce tests matched on both backends. A separate 1 MiB mirror case failed. |
| 3 | Reduce foliage overdraw and repeated material sampling | Sample-mask and shared map checks passed. The warm wide view averaged 83 frames/s with two missed intervals. The close street remains over budget. |
| 4 | Avoid repeated viewport resource preparation | Directory-only Depth passed native edit and rollback checks. The street's Depth renderer dropped from 1,816 to 216 MiB. |
| 5 | Reduce first-use shader compilation | Measured variant sizes, startup scheduling, and conversion cache hits. Cold compilation remains slow. |
| 6 | Control memory pressure | Warm creation order reduced driver-local growth on the reference PC. The allocation and recovery checks passed. |
| 7 | Reduce editor and CPU costs | Saved-tab prewarm and lightweight memory statistics were exercised in Studio. Selection changes issued no new renders. |
| 8 | Independent validation | Three reviewers checked the selectors, fallback behavior, timings and images. The 19 Viewport and seven Renderer checks passed. A [separate low-budget test](#stationary-light-failure-and-follow-up) lost the device. [Live Studio timing and export](#studio-input-timing) still need a clean run. |

Preserve the authored resolution, geometry, material and animation inputs, sample sequence, visibility, ray tracing and lighting. No automatic changes to sample counts, temporal resolution, texture precision, image scale or level of detail. Reject unaccounted differences from the corresponding correct reference. Diagnostic controls are never production quality settings.

## Phase 0 measurements

Local Windows Release Player on the Ryzen 7 5700X, 32 GiB RAM and RTX 5070 Ti, NVIDIA 616.64. The saved project, scene, content cache and workspace fingerprints matched the previous run. Use a disposable project and the same camera transforms, native resolution, default High settings, Vulkan ray queries, grouped surface GI and fixed tick progression. Retain the same library for each timed case. Run sizes below include the capture. The component columns are milliseconds averaged over the last 48 non-capture submissions. Lighting includes ordered overlay draws.

| Camera at 1080p | Frames | GPU ms | Lighting ms | Gather ms | Surface transport ms | Surface lookup ms |
| --- | ---: | ---: | ---: | ---: | ---: | ---: |
| Close street | 192 | 97.81 | 45.82 | 31.22 | 6.08 | 2.59 |
| Close repeat | 192 | 166.65 | 50.84 | 57.91 | 8.05 | 31.25 |
| Bottle | 144 | 168.37 | 158.55 | 2.88 | 0.56 | 0.12 |
| Wide street | 400 | 12.76 | 0.80 | 1.52 | 5.77 | 3.05 |
| Third model | 144 | 2.99 | 0.10 | 0.29 | 0 | 0 |
| Sky | 144 | 10.20 | 0.10 | 0.30 | 5.84 | 3.01 |

The two close captures have identical SHA-256 digests. Both results count. At 720p the close street averaged 52.38 ms and the bottle 85.22 ms. The full library loads the same 186 native texture jobs even with the bottle camera. Identify dynamic asset consumers before considering a narrower binding. Empty application cache and cold driver cache are separate conditions.

The installed driver reports pipeline executable properties and ray queries. The optional [Vulkan executable statistics query](https://docs.vulkan.org/refpages/latest/refpages/source/vkGetPipelineExecutableStatisticsKHR.html) requires creation with statistics capture enabled. Keep those launches separate from all timing comparisons. Driver statistics are compiler output. They cannot establish actual GPU utilization, cache misses, divergence or memory traffic.

## Implementation and review

### First experiments

The shader review found expensive raster work after the last screen derivatives, repeated uncharted hit traversal in surface lighting, and large built-in shader modules specialized late by the driver. Compare the candidate against the untouched binaries using image hashes, timings, startup job records and a separate compatibility case. Reject any improvement that changes the authored result.

### Experiment A

All four 1080p PNGs matched the initial captures exactly. Independent review found a separate grazing-angle case in the new indirect continuation logic. A recorded surface hit must bypass the second horizon test. Rounding at grazing incidence could otherwise leave packed hit coordinates in the output as radiance. This run alone cannot qualify that change.

| Case | GPU mean ms | GPU p95 ms | Lighting ms | Gather ms | Surface lookup ms | Board memory median MiB |
| --- | ---: | ---: | ---: | ---: | ---: | ---: |
| Close street | 94.14 | 96.46 | 43.95 | 29.65 | 3.17 | 13,397 |
| Bottle | 164.86 | 168.11 | 157.21 | 2.79 | 0.11 | 14,567 |
| Wide street | 92.62 | 138.15 | 0.65 | 1.75 | 81.44 | 14,591 |
| Close repeat | 100.85 | 113.14 | 43.98 | 33.68 | 3.74 | 14,676 |

The GPU maintained 2,812–2,827 MHz during the sampled close interval. No measured thermal or power limit event explained the slow frames. Board memory and utilization come from half-second NVIDIA samples during the middle of each run, separate from the per-process Vulkan heap counters. The wide run reported 3,455.52 MiB active, 9,003.73 MiB local and an 11,436.16 MiB budget at the final probe. Memory controller utilization was only 5% at the median. Treat this as a reason to investigate residency and locality. These counters do not prove paging.

The first new shader set took 77.28 s for 25 startup jobs with six workers. The application reported 27 pipeline hits out of 34. The following three runs reused all 34 pipelines. The separate validation and statistics launch reported 255 registers for each overlay fragment program and 96 for each of the grouped and broad gather programs. The driver reported 1,199,488 bytes of overlay binary and 1,316,608 bytes for grouped gather. Its local memory field included a common high value even for the vertex programs. Retain the raw metric without deriving spill bytes from it.

### Experiment B under test

Narrow the built-in shader profiles only when all required feature bits agree. Check copied programs, custom programs, patches and missing features independently. Compare shared clearcoat texture reads against equivalent independent images. Test consecutive unchanged surface lighting work across cadence boundaries and resets. The built-in visibility Depth view now retains the validated material directory without decoding native pixel chains when its profile excludes cutouts. Verify image parity against a private shadow program and check depth after valid and invalid edits.

### Experiment B results

All four 1080p captures matched the baseline exactly, including the repeated close view. The grazing check now preserves a recorded nonzero continuation. A reviewer caught a volume-lighting regression in a proposed reordering of the shader selection. Keep the final lighting selection after voxel initialization. Depth checks inspect only their own inputs.

| Case | GPU mean ms | Lighting ms | Gather ms | Local MiB | Active MiB |
| --- | ---: | ---: | ---: | ---: | ---: |
| Close street | 95.30 | 43.65 | 30.84 | 6,743 | 3,456 |
| Bottle | 161.46 | 154.86 | 2.59 | 8,123 | 2,894 |
| Wide street | 118.15 | 0.85 | 3.33 | 9,765 | 3,456 |
| Close repeat | 93.65 | 43.63 | 29.52 | 6,567 | 3,456 |

The compiler still reported 255 fragment registers. The grouped shader went from 1,316,608 to 1,316,352 bytes of driver binary despite the reduction in SPIR-V size. The first pipeline batch took 96.92 s, with 23 of 34 cache hits. The scheduler used the smaller input size to move the broad gather job behind other jobs. It started at 42.36 s and ran for 54.54 s. Test the original family size for scheduling while recording the actual submitted module. Do not retain extra variants on the basis of SPIR-V size alone.

The initial Studio model workflow, on the separate project copy at native 1280 × 720, took 3,649 ms to place the street in Depth, 4,667 ms to show the first Game result and 3,529 ms to switch back to Depth. The last of these spent 3,318 ms in publication, with 1,816 MiB allocated and 0.62 ms of GPU rendering. The first return to Game took 281 ms, keeping the display count at four. The interactive pan completed 57.01 frames/s.

### Experiment C results

Use a compact sample record inside compatible overlay programs. Primary raster inputs stay the same. A binding that can read additional UV streams or optical layers cannot enter the base-map variant. The straight-segment visibility path also skips a packed metallic sample only when the effective multiplier is positive zero, the source is normalized and no other map in the loop can contribute. Scalar overrides, motion and nonstandard inputs keep their existing handling. These changes do not alter the number or order of rays.

| Case | GPU mean ms | GPU p95 ms | Interval mean ms | Lighting ms | Gather ms |
| --- | ---: | ---: | ---: | ---: | ---: |
| Close street | 80.93 | 82.26 | 80.91 | 33.20 | 28.44 |
| Bottle | 89.73 | 91.67 | 89.75 | 84.25 | 2.29 |
| Wide street, serialized compilation | 12.24 | 12.75 | 12.25 | 0.67 | 1.46 |
| Close repeat | 83.11 | 85.70 | 83.10 | 33.67 | 29.40 |

Across 928 submissions an independent comparison confirmed the same frame and phase, surface iteration, captured texels and 12 residency and transfer counters. The four final PNGs matched the baseline byte for byte. The compiler reported the same 255 registers for both fragments. The reported local memory field for the overlay decreased from 68,719,497,248 to 68,719,488,512. There were no validation errors on the separate diagnostic run. Register count alone did not predict performance.

The close batch launched broad gather within 1 ms instead of 42.36 s after the start. First-use compilation still took 86.97 s. Application hits, driver cache state and source edits differ between runs. This is a scheduling correction, with no isolated timing guarantee.

Three further 400-frame wide runs alternated default, single-worker and default compilation. Their final 48 GPU means were 12.15, 12.91 and 13.14 ms. All matched the original wide image. Over frames 48 through 399 the third run averaged 18.13 ms and did not sustain 60 Hz. The three final local values were 6,733, 7,276 and 8,238 MiB, with the same 3,456 MiB of renderer allocations. Serial compilation did not provide a reliable reduction. Keep normal parallelism. New before/after probes on the close run measured 2,353 and 4,530 MiB immediately around the pipeline batch and 6,006 MiB at the first submission. These are driver estimates of process usage.

### Source launch and independent checks

The source project previously opened all conversions afresh for a loose Player run. The trusted project launcher may now supply its existing [content cache](ContentCache.md) for a matching default library. Loose untrusted data never discovers a neighboring cache. Match recipe, build signature and all dependencies before reuse. A miss or incompatible entry reads the sources and leaves the cache unchanged. The cache for the old build was rejected and the resulting image matched the original. No generated cache belongs in Git.

In a matched eight-frame run, opening the project took 3,192 ms without a cache, with 189 decoded images and 132 baked charts. The two verified hits took 1,837 and 1,784 ms, each reading 1,367,758,675 cache bytes with zero writes, zero image conversions and zero charts baked. These counters describe source conversion. GPU upload and mip preparation are separate. All images and final world digests matched, and the private cache SHA-256 stayed unchanged. Release Headless passed 50 native tests including derived data, malformed and stale caches, animated content, and the additional FBX and OBJ integration checks.

### Next comparisons

Test the first pane intersection before setting up the medium stack, compact sample records in the three visibility resolve variants, and a permutation of intact 16 × 16 receiver groups inside complete 128 × 128 tiles. Measure gather detail in a separate diagnostic capture. Also verify the actual editor startup, resize, camera changes, tab returns and shutdown after overlapping preparation of the saved visible viewport with startup work.

### Experiment D and diagnostic split

The four 1080p captures matched the originals byte for byte. The full timings include the three changes proposed above. The close resolve interval fell from 7.38 and 7.51 ms to 3.34 and 3.28 ms. Keep compact hit coordinates in the visibility resolve, subject to the sparse coordinate tests. Two other changes had no convincing benefit and were removed. The first-contact shortcut left the bottle at 90.48 ms compared with 89.73 ms. The reordered groups averaged 28.83 ms of gather across the two street close-ups compared with 28.92 ms.

| Case | GPU mean ms | Lighting ms | Gather ms | Surface transport ms | Surface lookup ms |
| --- | ---: | ---: | ---: | ---: | ---: |
| Close street | 77.69 | 33.05 | 28.90 | 6.01 | 2.98 |
| Bottle | 90.48 | 85.45 | 2.21 | 0.39 | 0.11 |
| Wide street | 12.33 | 0.67 | 1.50 | 5.86 | 2.81 |
| Close repeat | 77.38 | 33.06 | 28.76 | 5.96 | 2.95 |

The separate 96-frame validation run had zero errors and no dropped ticks. For the last 48 submissions, classifying the first 1920 × 1080 region took 0.067 ms, broad gather 1.371 ms, sharp gather 14.913 ms and the full fallback 12.325 ms. These are intervals between GPU markers and can include barriers or overlapping work. The first region covered the entire raster for this case. Smaller regions on other configurations do not cover the whole frame. The counters do not measure individual ray costs or retry counts.

Local Release Performance and BuildPolicy suites passed. The [Viewport suite](OrbitVerification.md#viewport-checks) now includes the surface bounce test and the three material attribute configurations. With rays off, the new Forward, G-buffer and Visibility fixtures compare sparse UV reconstruction with the matching primary coordinates on both gradient axes. The automatic and software ray checks exercise UV35 materials separately. Further experiments will test smaller internal hit records and isolate pipeline-related memory growth from target allocations.

### Experiment F

Move reconstruction of high UV coordinates to their point of use and keep only tangent and footprint in the restricted base-map path. The first implementation used a helper with an axis parameter. All 736 submissions and three final pictures matched. Close gather decreased to 26.44 ms, surface transport to 4.64 ms and bottle lighting to 81.09 ms. The same code also increased the cost of the close visibility resolve from 3.34 to 11.53 ms and increased its compiler-reported registers from 168 to 255. This version is **rejected**. Test explicit expressions that keep the original raster path intact.

In the serial diagnostic run with 25 jobs, the allocator's reserved total stayed at 2,306,763,488 bytes. Consecutive driver-local readings increased by 874.50 MiB at grouped gather, 935.31 MiB at dual transmission, then 83.63 MiB at the overlay, with no change at the remaining 22 jobs. The net 1,893.44 MiB is an estimate on this driver. It does not prove which internal resources remained live. The 16-frame validation pass reported no errors.

Test cache-first creation of the large ray overlay on devices supporting Vulkan 1.3 [pipeline creation cache control](https://docs.vulkan.org/refpages/latest/refpages/source/VkPhysicalDeviceVulkan13Features.html). The [fail-on-compile creation flag](https://docs.vulkan.org/refpages/latest/refpages/source/VkPipelineCreateFlagBits.html) allows the normal parallel queue to take over on a miss. Never infer a successful lookup from the presence of a file. Verify hits, misses, unsupported devices, scheduler errors and repeated allocation samples.

### Isolating the material resolve

The second compact implementation restored the ordinary raster programs but still spent 11.48 ms in the close visibility resolve. The driver produced the same 869,248-byte fragment and 255-register count as the first attempt. All four final captures and the 928 frame records matched the baseline. Restore the earlier three resolve modules. Keep the smaller records only for surface updates and the four base-map programs. Two reviewers checked the generated headers against the previous runs. This identifies the submitted code, pending end-to-end testing.

For the warm creation trial, start the cache-only request inside the scheduler batch with the same layout, topology, attachment formats, material constants and shader modules. Skip it on unsupported devices, serial diagnostics, active fault probes and empty archives. An actual miss returns the job to its normal scheduling slot. Any other error reaches the caller after workers join. The [Vulkan flag](https://docs.vulkan.org/refpages/latest/refpages/source/VkPipelineCreateFlagBits.html) changes creation behavior only. It never substitutes a simpler shader.

The editor also has a lightweight memory query for the statistics display. It reads live allocator charges and the current frame plan's attachment total. Full memory reports retain the heap and attachment breakdown. Compare both reports through resizes, pressure, effect changes and rollback, and verify Play and two-camera delivery with the same saved profile settings.

### Studio live repaint and navigation

The Release Viewport run used the independent Meridian project on a separate local Windows desktop. All 40 stationary repaint comparisons passed, with 14,987,470 pixels checked across 18 Scene and 22 Game samples. Zero pixels exceeded the [stale image threshold](OrbitVerification.md#viewport-checks). The separate Play check changed 27,663 pixels as the simulation advanced. Camera-range checks passed, including bookmark restoration and invalid-view rejection. The project fixture exercised model imports and rejected malformed data. None of these tests measures delivered 1080p Game throughput.

### How to reproduce a matched Player comparison

Use one Release build, the same saved camera, project library and graphics settings, and a fresh output name per measurement. Compare an early launch and repeats using a single application cache. Keep driver caches untouched. For a trusted source project the optional `--content-cache` argument names its existing `Library` directory. Omit it for an independent uncached source conversion. Record input hashes, conversion counters and pipeline hits for each run. Capture the same numbered frame for both versions.

```powershell
$player = '.\out\Managed\bin\Cosmic.Player\release\Cosmic.Player.exe'
& $player --scene $scene --library $library --frames 192 --size 1920x1080 --mute `
    --pipeline-cache $cache --no-checkpoints --benchmark-csv "$name.csv" `
    --trace "$name.json" --capture "$name.png"
python -B Tools\Performance\CompareFrames.py "$reference.png" "$name.png"
```

Check the log for Vulkan ray queries, the intended target size, the world digest, and absence of retries, dropped ticks and validation errors. Repeat separately with `--validation --pipeline-statistics` for driver and grouped timings. Add `--serial-pipelines` to separate heap estimates by startup job. The normal pacing comparisons exclude these switches. A final PNG comparison covers the capture frame. The 16 checks on every submitted frame cover identity, surface progression and texture residency, including transfers. They are not per-frame pixel comparisons.

To reproduce the late interval and tail columns in the [Release table](#release-comparisons), use the same CSV from a completed run with its normal single capture. This calculation distinguishes the average GPU time across the last 48 rendered frames from the average rate of submission once the first 47 frames have elapsed.

```powershell
$frames = @(Import-Csv -LiteralPath "$name.csv")
if ($frames.Count -lt 49 -or $frames[-1].Phase -ne 'capture' -or
    @($frames | Where-Object Phase -eq 'capture').Count -ne 1) {
    throw 'Expected a full replay with one final capture'
}
$late = @($frames | Where-Object { [int]$_.Frame -ge 48 -and $_.Phase -ne 'capture' })
$intervals = @($late | ForEach-Object { [double]$_.IntervalMs } | Sort-Object)
$gpu = $frames | Where-Object Phase -ne 'capture' | Select-Object -Last 48 | Measure-Object GpuMs -Average
$p = 0.95 * ($intervals.Count - 1)
$i = [int][Math]::Floor($p)
$j = [int][Math]::Ceiling($p)
[pscustomobject]@{
    TailGpuMs = $gpu.Average
    FramesPerSecond = 1000 / ($intervals | Measure-Object -Average).Average
    IntervalP95Ms = $intervals[$i] + ($p - $i) * ($intervals[$j] - $intervals[$i])
    OverBudget = @($intervals | Where-Object { $_ -gt (1000 / 60) }).Count
    Intervals = $intervals.Count
}
```

### Pressure and capture coverage

The first integrated Viewport run passed 18 of 19 tests. The pressure case recovered after all 57 simulated allocation refusals. Lightweight and detailed memory statistics agreed, including changes to active plans. Material attributes, native edits and the renderer graph passed. The surface bounce check stopped at the reference size assertion. It wrote 62 linear images for a 15-frame schedule, so it never reached the transport comparisons. The corrected test selects its original 15 frames with a monotonically increasing index into a static array, reset for each mode and budget. It still renders all 62 frames and checks 94,080 pixels per capture sequence. Two separate reviewers checked the schedule, including changes at frames 24 and 26. Rerun the comparison before accepting this change.

### Experiment H

Restoring the three resolve modules brought the close visibility resolve back from 11.48 ms to 3.43 ms. Keep the compact hit records in the four compatible built-in material programs and the surface update programs. The two close runs and both other 1080p captures matched the initial PNG files byte for byte. All 16 tracked fields matched on all 928 frames. Independent checks reproduced both results.

| View | GPU mean ms | GPU p95 ms | Lighting ms | Gather ms | Surface transport ms | Resolve ms | Late frame rate | Late intervals above 16.67 ms |
| --- | ---: | ---: | ---: | ---: | ---: | ---: | ---: | ---: |
| Close street | 75.35 | 76.56 | 32.78 | 28.59 | 4.66 | 3.43 | 13.18 | 144/144 |
| Bottle | 88.01 | 89.83 | 82.98 | 2.01 | 0.38 | 0.59 | 11.35 | 96/96 |
| Wide street | 12.45 | 14.60 | 0.67 | 1.52 | 4.76 | 0.42 | 84.69 | 0/352 |
| Close repeat | 75.58 | 76.81 | 32.78 | 28.29 | 4.67 | 3.36 | 13.18 | 144/144 |

Times use the last 48 non-capture submissions. Late rates use the reciprocal of the mean Player frame interval from frame 48 through the last non-capture submission. The 96-frame diagnostic run had zero validation errors. The last 48 first-region intervals averaged 0.069 ms for classification, 1.351 ms for broad receivers, 15.630 ms for sharp receivers and 11.209 ms for the full program. Check a compatible sharp program separately.

All four warm batches loaded the same 34 pipelines with six workers. The overlay finished before the other 24 jobs began. Estimated local heap usage increased by 968.125 MiB in every batch. In a separate warm, serial, warm comparison of the same eight-frame replay, the deltas were 968.125, 2,767.938 and 968.125 MiB. Wall times for the pipeline jobs were 180.21, 263.55 and 177.96 ms. Each capture matched the source conversion control. Serial mode changes both ordering and worker count. Before this change the parallel comparison ranged from 1,843 to 2,627 MiB in the two close runs. These are driver observations on this PC. The engine's live allocations and rendering work were unchanged.

### Experiment J

Keep the new built-in sharp gather specialization. It uses the same feature and program checks as broad gather. A custom program with even one differing word stays on its own code. Before the engine narrows the set of materials participating in transport it now checks for unknown directory feature bits. The full profile remains available whenever a feature's scope is unclear. The optimization adds one packaged shader module and no extra runtime pipeline in these measurements.

The sharp module fell from 1,272,312 to 720,032 bytes of SPIR-V. The driver produced 770,048 bytes of executable code compared to 774,656 before, still using 128 registers. The isolated first-region sharp interval fell from 15.63 to 13.63 ms. Two reviewers checked the timings against the source traces. The separate 96-frame validation run had zero errors.

| 1080p view | GPU mean ms | GPU p95 ms | Lighting ms | Gather ms | Resolve ms | Late frame rate | Late interval p95 ms |
| --- | ---: | ---: | ---: | ---: | ---: | ---: | ---: |
| Close street | 73.27 | 74.72 | 32.64 | 26.94 | 3.32 | 13.56 | 76.67 |
| Bottle | 89.12 | 91.92 | 83.39 | 2.06 | 0.59 | 11.25 | 91.93 |
| Wide street | 12.80 | 14.89 | 0.68 | 1.50 | 0.42 | 84.16 | 14.59 |
| Close repeat | 73.53 | 77.62 | 32.91 | 26.65 | 3.39 | 13.32 | 78.66 |

The two close runs each saved about 2 ms over H in the final 48 submissions. Bottle and wide times increased slightly over H, with a change of at most 0.05 ms in their gather pass. All 928 records and four PNG files matched the original. The one new shader took 22.81 seconds for the pipeline batch with 33 of 34 hits. Subsequent 34-hit batches took 0.17–0.21 seconds. The estimated 968.125 MiB increase during pipeline creation repeated in each case.

### Experiment K and the direct comparison

With [Player diagnostics](UsingRenderer.md) enabled on a timestamp-capable queue, read the first grouped region's five or six counters after the final gather marker. A frame slot owns its small readback until its fence signals. The ordinary path has no copy, extra buffer usage, extra barrier or counter allocation. The diagnostic total includes this work. It stays separate from the pacing measurements.

Across the final 48 diagnostic submissions the close view averaged 1,139,920 entries for the narrow base pass and 464,595 retries, or 40.76%. The fraction was 63.84% on the bottle and 22.86% on the wide street. An entry can already be a failure from the broad pass and the narrow pass can hand it straight through. These numbers measure fallback frequency. They cannot establish how many rays the renderer traces twice.

To test the cost, run the standard shader pack once without the optional narrow stage. This exercises the five-word header. Keep the same camera, remaining shaders, ray samples, options, caches and capture indices. Direct full evaluation changed the mean of the close view's first-region gather intervals from 25.80 to 26.26 ms, and the first frame's GPU gather time rose from 88.08 to 111.71 ms. The two lighter views saved under 1 ms in that region. Retain the narrow stage. The source selector was restored to its original digest before rebuilding Studio and Player.

Each version produced 222 matched timing and counter pairs in four runs. The extra 2573 × 1651 case correctly reported the first 2573 × 1616 region on all six submissions. All five shared counters, 16 frame fields and the four captures matched. Both sets of runs had zero Vulkan validation errors. The layered lists were empty in these diagnostic cases, so they cannot verify layered counter values.

### Independent controls and test selection

The next Viewport run again passed 18 of 19. The bounce comparison now reached all three split budgets, each matching the automatic reference with zero maximum error. Its uncharted wall affected 2,708 pixels. The pane control affected only 48 on the left half, below the required count of more than 62. The newly added wall blocked sunlight from reaching the back of the test scene. Even without that wall the original direction from the center of the rear patch crossed a foreground panel.

The test now compares the glass at frames 0 and 24 with the wall hidden, then compares frames 24 and 26 with only the wall changing. The light reaches the back panel above the front panels. Four extra frames preserve an entire 12-step warm-up and eight held updates after the wall appears. Each path still captures the same number of images, checks 94,080 pixels, requires both positive controls and enforces a maximum linear error of 0.001. These edits are confined to [the test](../Tests/Pressure.cpp).

The local [affected suite rules](../Tools/Build/Graph.ps1) now include the standard shader family, material transport and shared renderer resources, the Studio entry point, workspace prewarm and viewport tests. A reviewer found the single-file transport-header gap. The next policy check found an older combination test that expected the three managed suites when the Studio entry point changed. Keep the three-suite case for an inspector change and test the four-suite combination for startup. Both passed in the full [local policy suite](../Tests/BuildPolicy.ps1). Release Performance and all seven focused Renderer cases also passed.

The corrected Release Viewport suite passed 19 of 19. On both Vulkan ray queries and the software BVH the pane changed 1,550 pixels and the uncharted wall changed 2,708 pixels. In each mode all three budgets matched the reference with maximum RGB error 0 over 94,080 pixels per comparison. The final repaint check again counted zero stale pixels out of 14,987,470 and measured 24,440 changed pixels in Play. Independent reviews confirmed the capture schedule, the isolated controls and the results.

## Saved-project checks

Restore the original copy of the user's saved Game and Scene layout before each launch. Enable statistics in the isolated copy. Place each model while viewing Depth, switch to Game, return to Lit, pan, add a camera and repeat the Depth and Game transitions. These use the actual Studio process on a separate local desktop, 1280 × 720, with the original library and project settings. No model-specific instruction is part of the production code.

| Model | First populated Game s | Warm placement in Depth s | Warm populated Game s | Warm return to Depth s | Warm return to Game ms | Pan frames/s |
| --- | ---: | ---: | ---: | ---: | ---: | ---: |
| Street | 59.84 | 0.72 | 3.90 | 1.18 | 210 | 68.29 |
| Bottle | 83.55 | 0.18 | 1.30 | 0.66 | 371 | 18.08 |
| Third import | 48.19 | 0.15 | 0.65 | 0.60 | 25 | 122.45 |

The first column measures the first populated Game frame after placing each asset on the changed build. Warm measurements came from new processes using the same Studio cache after visiting all three models. The street's Depth renderer dropped from 1,816 to 216 MiB of allocated GPU memory. The equivalent initial placement took 0.82 s versus 3.65 s before this pass. The warm switch back to Depth still requires 0.86 s for publication alone. The warm empty-project launches took 4.61–4.75 s to reach Ready.

First use remains expensive. Publication accounted for 58.94, 82.82 and 47.77 s of the three initial populated Game waits. Those measurements include renderer setup and resource publication. They cannot assign all of the delay to driver compilation. Studio selects assets used by the document. The standalone library replay uses a larger material feature set and a separate pipeline cache, so running Player first does not prepare all Studio variants. The three stored scenes, the nine settled Game, Depth and Detail captures and the repeated placement outputs matched their references. Two intermediate time-based street pan captures had different histories and differed from the original run. The pan completed more frames in the same time. Neither is used as evidence of exact temporal matching.

### Saved Game and selection

All three Play, Pause, Step and Stop workflows completed. The nine Edit, Stepped and Stopped images matched the previous run. Two Paused images were taken at different live ticks and differed. The review identified a separate same-tick pause case. In the 720p preview, the first two seconds of Play delivered 20.96, 21.38 and 50.80 bitmaps/s for the close street, bottle and wide street respectively. Earlier values were 13.67, 11.42 and 45.87. The measured median GPU times fell from 70.65, 86.30 and 12.22 ms to 50.10, 45.65 and 9.60 ms. Pipeline preparation took 92, 76 and 89 ms in the three warm launches. Time to Ready remained 8.26, 5.97 and 8.39 s.

The same three object selections and a clear operation in Game, a split workspace and Scene changed the command revision every time. Each of the three observation windows lasted over six seconds. There were zero new renderer calls, GPU submissions or missing trace events. This checks idle editing separately from the live game.

### Pause and warm startup

The live and paused Game views can refer to the same simulation tick. Live rendering uses one sample. The usual paused Lit view resets its lighting history and uses eight samples. [WorldView](../Studio/Orbit/WorldView.cs) now retains whether the displayed frame was a snapshot. When paused it rejects a late live result and requests one snapshot even if the tick already matches. Repeated refreshes and inspection calls can use the completed snapshot. The [saved Game check](../Tests/Managed/OrbitChecks/ViewportModel.cs) now exercises both states explicitly and counts requests and presentations.

The first two saved street runs started seven other jobs while the first gather job ran. Their respective changes in driver-reported local memory during pipeline creation were +2,082 and +2,184 MiB. The bottle prepared a cached overlay first and reported +952 MiB. Test whether giving all compatible ray views the same cache-only probe also reduces the increase for the two views without transmissive materials. The probe targets prepared triangle ray overlays in multiworker batches and requires the Vulkan feature and a nonempty local archive. Raster, single-worker, unsupported and on-demand overlays follow the usual path. It cannot compile a missing pipeline. A miss returns to the normal job queue.

All three saved scenes passed their Play, Pause, Step and Stop checks. Each of the 12 stationary images matched the corresponding Edit image byte for byte, including both formerly different paused images. Actual live and paused ticks differed by five, seven and one. The acceptance test explicitly supplied the same tick to both paths, then checked one request and one presentation across refreshes. The repeat Viewport suite passed 19 of 19 with 57 allocation recovery profiles, zero stale pixels in another 14,987,470-pixel comparison and 27,665 changed pixels during Play.

Keep the wider cache-only probe. The labels and submitted module sizes of the 24 jobs matched for each pair. The close and wide street previously started 11 other jobs before the overlay finished. In the new runs the cached overlay completed first, with no overlay probe miss or failed trace event. Studio does not report driver hit counts across all 24 jobs. Comparisons are single paired launches on this driver.

| Saved Game, 720p | Driver-local growth before / after, MiB | Warm pipeline wall time before / after, ms | Time to Ready before / after, s | Delivered bitmaps/s before / after |
| --- | ---: | ---: | ---: | ---: |
| Close street | 2,082 / 835 | 92.38 / 106.57 | 8.26 / 11.43 | 20.96 / 20.38 |
| Wide street | 2,184 / 835 | 88.88 / 75.96 | 8.39 / 8.01 | 50.80 / 51.91 |
| Bottle | 952 / 952 | 75.83 / 86.06 | 5.97 / 6.02 | 21.38 / 21.78 |

The two identical job sets for the bottle already used the probe. The benefit in the first two rows is memory headroom. There is no consistent launch or frame rate improvement from this change. In particular, 2.53 seconds of the additional close street delay elapsed before the renderer setup began.

Review also found that a failed startup request could block a different renderer chosen while the first one was preparing. [The queue](../Studio/Orbit/RenderQueue.cs) now withdraws incompatible preparation on a view reset. It keeps compatible quality and timing changes, camera-only resets, exact frame requests and live requests. Current failures still reach the error UI. The rebuilt Studio passed the startup cases, all 13 camera checkpoints and 40 stationary repaint comparisons. No stale pixels were detected out of 14,987,470 tested. Play changed 28,036 pixels.

## Release comparisons

The eight offscreen Player runs used the original scenes, world state, simulation length, display dimensions and High settings with Vulkan ray queries. All eight final PNGs were byte-identical to their respective controls. The 16 identity, cache and transfer fields matched on all 1,552 submissions. Each run ended with zero retries and zero dropped simulation ticks. The two close rows use the same scene. The second baseline had a large slowdown. Do not extrapolate its improvement to other workloads.

| Player view | Baseline GPU ms | Current GPU ms | Baseline frames/s | Current frames/s | Interval p95 ms | Over 16.67 ms, late | Over 16.67 ms, all |
| --- | ---: | ---: | ---: | ---: | ---: | ---: | ---: |
| 1080p close street | 97.81 | 73.49 | 10.20 | 13.42 | 77.86 | 144/144 | 189/190 |
| 1080p bottle | 168.37 | 89.01 | 5.98 | 11.24 | 91.44 | 96/96 | 141/142 |
| 1080p wide street | 12.76 | 11.78 | 78.09 | 82.99 | 14.80 | 2/352 | 34/398 |
| 1080p close repeat | 166.65 | 73.27 | 5.92 | 13.47 | 77.71 | 144/144 | 189/190 |
| 1080p third import | 2.99 | 2.43 | 332.00 | 405.82 | 2.86 | 0/96 | 0/142 |
| 1080p sky | 10.20 | 8.97 | 98.01 | 111.39 | 9.68 | 0/96 | 32/142 |
| 720p close street | 52.38 | 39.22 | 18.97 | 24.73 | 44.16 | 144/144 | 189/190 |
| 720p bottle | 85.22 | 47.19 | 11.69 | 21.17 | 48.61 | 96/96 | 141/142 |

GPU means use the last 48 submissions before capture. Rates and interval p95 use all submissions from frame 48 through the last non-capture frame, with inclusive linear interpolation of percentiles. The final column includes warm-up and excludes the initial frame without a predecessor and the capture itself. These are Player submission intervals. Studio bitmap delivery is measured separately. The wide run missed at frames 291 and 293, with host intervals of 17.31 and 17.27 ms. Each reported 10.99 ms of GPU work and no texture promotions. Neither wide run guarantees every frame at 60 Hz.

The final eight launches all had 34/34 application pipeline hits. The local memory change during creation was +968.125 MiB each time. The uncached source run and the seven runs with validated source reuse all prepared the same 186 native texture jobs. This batch compares repeated rendering. It does not measure a paired cold startup.

The close street spent 32.72 ms on lighting including overlays and 27.04 ms on gather. Even with all other costs unchanged, those 59.76 ms would have to fit in about 2.93 ms for a 16.67 ms GPU frame. The bottle spent 83.33 ms on lighting including overlays and has about 10.98 ms available for that pass. These are optimistic budgets, before leaving headroom for delivery. The broad lighting marker also includes sorted alpha blending. Separating its components matters before choosing the next optimization.

### Optical materials in a mixed scene

The old combined-transmission guard disabled combined blending across the entire world whenever any material was animated. The renderer now checks the draw's scene material index against the animated suffix of the table, then uses the logical texture layer for the ordinary dispersion and tint checks. The [transmission test](../Tests/NativeTextureEdits.cpp) places a static rough pane over an animated prism and requires the same result as three separate channel writes before and after the animation changes and when it is restored.

The [optional lighting diagnostics](UsingRenderer.md) split the existing Lit deferred pass by contiguous draw category. They preserve command order and render boundaries, with at most 32 timestamp markers in a frame slot. The diagnostic run is separate from the timing comparisons above. Neither this instrumentation nor the mixed material optimization explains the measured gains in the original scenes.

### Independent inputs and high resolution

Ten other replays matched the corresponding [previous pass](PerformanceOptimizationReport.md). All 10 final PNGs, world digests and 16 recorded fields on 3,040 submissions matched. Together with the eight runs above that gives 18 matched captures and 4,592 aligned submissions. Each frame record checks identity and residency. Pixel comparisons use the designated capture frame. The comparison uses the last 48 non-capture GPU samples and the same late interval definition as above. Except for the 4K row, resolution was 1280 × 720.

| Workload | Frames | Previous GPU ms | Current GPU ms | Current frames/s |
| --- | ---: | ---: | ---: | ---: |
| Transparent inner layer | 144 | 39.22 | 23.91 | 41.80 |
| Zero-coverage grass control, 1,024 MiB | 144 | 32.78 | 25.44 | 39.00 |
| Slight exterior tint | 215 | 81.39 | 44.94 | 22.16 |
| Neutral exterior | 215 | 80.64 | 45.53 | 21.90 |
| Close street, 12 MiB | 256 | 50.78 | 39.89 | 24.49 |
| Side street, 12 MiB | 288 | 45.47 | 33.85 | 28.24 |
| Long wide street | 1,250 | 10.64 | 9.20 | 102.55 |
| Close street at 3840 × 2160 | 88 | 607.00 | 223.82 | 4.47 |
| Meridian with Vulkan ray queries | 220 | 27.25 | 23.02 | 43.11 |
| Meridian with raster rendering | 220 | 15.65 | 11.78 | 84.95 |

The modified grass and transparency controls are test inputs only. Each is compared with its own original. The tint difference survives. Both runs of the separate scripted Meridian game completed 880 ticks at the same final world digest with zero validation errors. The raster case is an independent compatibility control. The default game test retains ray queries. The long wide view completed all 1,202 late intervals within 16.67 ms. The intervals for frames 3 through 34 still missed the deadline. The sky's first GPU frame took 91.21 ms compared with 86.32 ms previously, so the improvements do not extend to every startup frame.

For the 4K comparison, earlier captures with the same prior rendering code ranged from 296.22 to 607.00 ms including a 331.97 ms repeat. The new 88-frame replay used 5,495.49 MiB of renderer allocations. Driver-local use ended at 6,810.77 MiB against a 15,303.14 MiB budget. The new mean beat all three earlier runs. The large variation in the earlier results makes a fixed percentage claim unreliable. The original 4K target, texture sizing, frame scratch policy and presentation settings remain intact.

The revised Release Viewport suite passed 19 of 19. The device selected one dual-source pipeline in the native edits check. All six optical results, including the two mixed states, matched the custom three-channel reference. The native graph and marker assertions passed. The managed tests covered incompatible startup changes, compatible retunes and stale same-tick pause handling in separate workflows.

### Where the lighting time goes

The diagnostic control runs used the same cache, options and inputs as experiment K. The separate Meridian raster control added only `--pipeline-statistics` to the original validated replay. The table shows milliseconds averaged over the last 48 non-capture submissions. These measurements include synchronization and timestamp overhead.

| Case | Entire lighting pass | Full screen and setup | Sorted alpha | RGB transmission | Backdrop copy |
| --- | ---: | ---: | ---: | ---: | ---: |
| 1080p close street | 33.006 | 0.695 | 32.311 | 0 | 0 |
| 1080p bottle | 82.718 | 0.154 | 39.976 | 42.036 | 0.553 |
| 1080p wide street | 0.703 | 0.107 | 0.595 | 0 | 0 |
| 720p Meridian raster | 3.899 | 3.899 | 0 | 0 | 0 |

All 442 lighting intervals, including a six-submission 2573 × 1651 tiled case, agreed with their enclosing CSV durations within 0.0001 ms after rounding. There were 222 matched gather counter records. Raster correctly produced none. The five PNGs, all 16 frame fields and world states matched the earlier controls with zero Vulkan validation errors. The test workloads did not exercise nonzero time in the separate dielectric pane or overflow bins. The CPU tests check both, including the last available query, counter wraps, out-of-order results, reset and exact sums.

This isolates the cost of ordered alpha draws in both expensive views. The bottle also pays nearly as much a second time for physical transmission. Optimizing only the transmission shader could not meet the target. Optimizing only the full-screen lighting triangle would make little difference here. In the street, even eliminating all ordered alpha time would leave the 27 ms gather pass alone above the entire budget.

### Repeat on the current working build

After integration of the lighting markers and animated material selection, the main views ran again with diagnostics disabled. These measurements preceded the removed texture-array experiments. All four use the native image directory and remain on the full update shader. All 824 frame records, all four capture hashes and the final world digests matched the previous Release set. Every batch had a +968.125 MiB change in reported local memory. No gather counters, lighting details or pipeline statistics appeared during the ordinary runs. Each run finished with zero retries and zero dropped simulation ticks.

| View | GPU mean ms, last 48 | Late frames/s | Late interval p95 ms | Over 16.67 ms, late | Over 16.67 ms, all |
| --- | ---: | ---: | ---: | ---: | ---: |
| 1080p close street | 72.96 | 13.65 | 75.81 | 144/144 | 189/190 |
| 1080p bottle | 86.67 | 11.46 | 90.28 | 96/96 | 141/142 |
| 1080p wide street | 12.93 | 86.86 | 14.03 | 0/352 | 32/398 |
| 4K close street | 222.30 | 4.50 | 225.52 | 40/40 | 85/86 |

The wide street's last 48 GPU times rose from 11.78 to 12.93 ms on the repeat. Its longer late window improved. The direction of a small change depends on the interval used. The repeated 4K run reported 6,810.59 MiB local, 5,495.49 MiB allocated and a 15,303.33 MiB budget. Both new 4K runs were similar under comparable memory budgets. Neither recreates the smaller 11,637 MiB budget of the earlier slowest run. Do not infer stability under heavy memory contention.

### Latest Studio workflow

The working editor repeated all 12 selection changes, four each in Game, split and Scene. Each sequence exceeded six seconds with zero new renders, GPU submissions or missed events. The saved 720p street workflow reached Ready in 4.99 s. With a warm cache, placing 259 objects in Depth took 825 ms, down from 3,649 ms. The Depth renderer allocated 216 MiB versus 1,816 MiB. The first populated Game frame took 4.26 s, the return to Depth 1.39 s, and the next switch to Game 208 ms. Panning delivered 68.40 frames/s versus 57.01 originally. The seven stationary captures, including the final detail camera and both return views, were identical to the original images. This does not measure continuous panning of the bottle.

A separate check of all changed engine, tool, Studio and Player sources found no names of the benchmark projects, imported models, user paths or benchmark GPU. The faster paths depend on shader identity, feature flags, the material binding, renderer settings and Vulkan capabilities. For example, directory-only Depth requires visibility IDs, stock resolve, lighting and shadow programs, and no alpha tests, texture feedback, ray tracing or volume lighting. A view that requires texture sampling still prepares the textures. The [native edit tests](../Tests/NativeTextureEdits.cpp) compare both paths after patching and rebuilding.

### Renderer and texture checks

Four additional Release GPU tests passed. `content.native-detail` resolved mip zero at 8192 × 8192 and 4095 × 1025. Both matched the original pattern, with 63 × 63 and 127 × 32 transitions respectively. `content.native-precision` resolved ten visible bits from the 16-bit coverage input in forward, G-buffer and visibility rendering, with zero difference from hidden RGB. These checks cover full texture detail and precision at the sampled positions.

The headless restart test restored both camera handles and produced an identical Game image. Its application pipeline hits went from 0/19 to 19/19. The other headless test exercised resize, selection, renderer replacement and an inset view. The extra camera check also compared ten moving Game frames with and without two additional cameras. All ten matched byte for byte with Vulkan ray queries, and all ten matched in the software traversal run.

The streaming check covered three camera rendering paths and four promotions of opaque and decal textures. No untouched pixels changed in the four comparisons. The sun tests recovered 64 MiB after releasing the map and matched both images. Point and spot shadow errors and transition widths stayed within the regression limits. The optional block-compressed preview build was outside this run.

### Stationary light failure and follow-up

**Open release blocker.** The extra [stationary reflection test](../Tests/Spotlights.cpp) lost the Vulkan device on the reference RTX 5070 Ti with driver 616.64. This happened at 21:37 UTC on 26 December with the measured lighting code, before the experiments below. No evidence establishes which earlier revision introduced the problem.

The scene is 193 × 193. A polished mirror reflects an illuminated transmitting leaf behind the camera. The two orientations each render 24 frames. At 8 MiB all 74,880 surface texels fit. Mean linear luminance was 0.82964 for transmission and 0.0270455 for reflection. At 1 MiB only the mirror's 1,152 texels fit. The renderer must evaluate the uncharted leaf. The third frame's fence wait reported `VK_ERROR_DEVICE_LOST` after two submissions. Windows recorded NVIDIA event 153 at the same time. This test stopped before the software traversal and remaining stationary comparisons. The successful 3, 6 and 8 MiB surface-bounce tests exercise different geometry.

The extra test is available as `renderer.stationary` in the desktop build without the optional sample build. It still checks both orientations, both traversal backends, the conductor, partial polishing and exact frame histories. It now enables diagnostics. The normal Viewport suite keeps its 19 native tests and warns about this separate failing check. Unfiltered Desktop CTest and the full Windows verification run still include it. Running the stationary check can interrupt other applications on the same GPU. No additional device trials were made after the last failure below.

For an isolated reproduction on a dedicated test device, use the Release desktop test executable produced by `.\Cosmic.ps1 Test -Suite Renderer -Configuration Release -Offline` on a checkout with the complete pinned cache. The specific CTest entry is `renderer.stationary` and the executable takes `--check-stationary`. Use the same offline setting as the rest of the checkout. Preserve the OS event, device diagnostics, stage markers and driver information. Compare the 8 MiB result with the 1 MiB case. Do not mark the issue fixed until the original assertion set passes repeatedly on hardware and software traversal and a second independent uncharted scene passes at unchanged quality.

#### Experiments removed from the working renderer

Each row preserved source material, both sides of the leaf, texture detail, ray backend, chart budget, precision and sample counts. The first run had validation but no queue markers. These are the last bottom and top markers from submission 1 with diagnostics enabled.

| Experiment | Bottom of pipe | Top of pipe | Outcome |
| --- | --- | --- | --- |
| Texture-array update specialized for the complete binding | `cosmic.surfaceTransport` | `cosmic.cull` | Device lost |
| Separate front and back evaluations in place of a dynamic loop | `cosmic.surfaceTransport` | `cosmic.cull` | Device lost |
| Separate trace and resolve using unused history after all reserved charts | `cosmic.gather.base` | `cosmic.gather.film` | Device lost |
| Separate dry diffuse and mirror programs with direct and sky queries in independent functions | `cosmic.gather.diffuse` | `cosmic.gather.base` | Device lost |

The driver reported address type 5, an invalid instruction pointer. Checkpoints mark progress at pipeline stages and cannot identify the failing instruction. See [Khronos checkpoint semantics](https://docs.vulkan.org/refpages/latest/refpages/source/VkCheckpointDataNV.html) and [fault address types](https://docs.vulkan.org/refpages/latest/refpages/source/VkDeviceFaultAddressTypeKHR.html). The changing markers implicate work shared by surface and camera lighting on an uncached hit. They do not prove a specific driver or engine defect. Three reviews checked the queue, masks, bounds, barriers and compiled code. No nested ray queries or broken bounds were demonstrated.

The array-only program reduced the hardware update module from 1,516,760 to 342,472 bytes. The third experiment used 5,760 spare records beyond the mirror's 1,152 records. The last experiment split the dry retry into modules of 433,180 and 599,748 bytes. The two-sided loop in the diffuse integrator went from about 5,150 to 555 SPIR-V operations. All experimental shader modules passed local SPIR-V validation, including the 170-module final trial. A planned control with nine hidden charts was never reached. None of those changes fixed the failing test, and all four experiments were removed.

### Studio input timing

The full Studio suite stopped on [ViewTiming](../Tests/Managed/OrbitChecks/ViewTiming.cs) before export. Both screenshots showed the marker on the left. The script moved it on ticks 148, 179, 197, 261, 292 and 321. The test credited a late Game compositor acknowledgment of the first release at tick 149 to the next press. The Scene response at tick 180 arrived before the Game response at tick 192.

The revised test records the next eligible tick while dispatching the key press under the simulation command lock. It releases the lock before key-up. Both views must show and acknowledge a frame in the correct generation at or after that tick. The script position, composition data and threshold of more than 250 changed pixels remain required. Production input and profiling code did not change for this test fix.

An independent replay and a second local replay of 94 saved frames and 248 simulation ticks reproduced the race. At 665.063 ms the original condition accepted Game sequence 20 and Scene sequence 11. The new condition waited for Game sequence 22. It still rejected the frame at 746.9 ms, before composition, then accepted it by 752.9 ms. Wrong generations and future ticks were rejected in both views. Roslyn semantic analysis of 109 source files and the generated interop declarations found no errors. It reported nine CS1701 assembly-version warnings involving AvaloniaEdit and Avalonia. This was an offline check. The normal OrbitChecks build, live Studio timing test and that suite's export step remain unverified after the fix.

### Verification of the retained build

The local Release build of Studio and Player passed, as did the build-policy suite and all seven CPU Renderer checks. The [standard selectors](../Engine/Renderer/Standard.cpp), [surface transport](../Engine/Renderer/Vulkan/SurfaceCache.cpp) and [ray queue](../Engine/Renderer/Vulkan/RayQueue.cpp) retain the earlier measured changes. The rejected low-budget programs are absent from Studio, Player and the native test host. All 164 active Vulkan modules matched the validated baseline byte for byte in these three hosts and in the earlier exported Player. The rebuilt Player executable and managed library matched their confirmation hashes. Of 103,668,224 bytes in the Player native library only four differed, all inside the two PE timestamp fields.

The earlier Release Player suite passed 13 window scenarios, replay with and without supervision, four raster and reference camera pairs, 15 rejected invalid configurations and nine export path lengths. That run and the 18 paired captures plus four confirmation captures preceded the low-budget experiments. The rebuild checks establish binary correspondence. No further live Studio or GPU run followed the last device loss. The 1 MiB case remains a recorded failure.

## What remains

First isolate and fix the [device loss](#stationary-light-failure-and-follow-up) before more performance runs on the affected device. Resolve the [live Studio test and export](#studio-input-timing) next. The warm wide shot reached 60 frames/s on this PC. The close street needs about 81% less GPU time and the bottle about 84% less to reach 14 ms. The measurements point to three performance priorities.

1. **Alpha draws and transmission.** Measure how many fragments reach each expensive lighting calculation after coverage and depth testing. Compare a bounded queue of surviving work with the current draw path. Record texture gradients while neighboring fragments are available. Preserve per-pixel sample sequences, primitive and layer ordering, backdrop boundaries, blend factors and intermediate precision. Route overflow through the existing complete path. Accept a change only after exact comparisons of fully transparent, nearly transparent, tinted, nested and animated surfaces.
2. **Indirect lighting.** Identify the first failed sample on the narrow gather path and the cost of replaying the material. The fallback counts include direct handoffs. They do not measure duplicate tracing. If replays are expensive, pass the exact hit, sample index and random state to the full evaluation and check it against complete recomputation. Keep the current stages until this is faster on both heavy and light inputs. Skipping the sharp stage already lost time in the close view.
3. **Cold startup and memory.** Measure compilation, texture preparation and publication separately after shader changes and on a clean driver cache. Test reusing immutable uploads between compatible views with fence-based retirement and cancellation on edits. Keep the first visible frame at authored quality. Repeat the 4K and constrained cache checks at a smaller available memory budget and on another GPU. The current runs do not establish paging behavior or performance on another driver.

The tested changes keep the same camera inputs, scene composition, ray and texture quality settings. Reaching 60 frames/s on the close views remains an open engineering target.
