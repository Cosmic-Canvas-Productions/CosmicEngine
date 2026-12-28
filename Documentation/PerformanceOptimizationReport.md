# Cosmic performance optimization report

The [second performance pass](PerformanceArchitectureReport.md) records the follow-up work targeting native 1080p at 60 Hz.

Started 26 December 2026. The [plan](PerformanceOptimizationPlan.md) defines the nine work phases, quality requirements and proposed performance targets. Phase numbers below refer to that plan. The [engine roadmap](Roadmap.md) uses its own numbering.

## Status

| Phase | Scope | State |
| --- | --- | --- |
| 0 | Reference measurements and comparison checks | Baseline and comparison tools independently checked |
| 1 | Vulkan pipeline creation and retention | Both post-eviction restarts reused 34/34 in under 1 s. New variants remain expensive. |
| 2 | Scene and Game resource lifetime | Warm street return fell from 4.51 s to 271 ms. Two of three returns still exceeded 100 ms. |
| 3 | Transparency, glass and foliage | Matched tinted glass took 45% less GPU time. Neutral glass and foliage remain costly. |
| 4 | Global illumination | All 43 motion images match. Sky and 4K timings remain sensitive to available memory. |
| 5 | Texture streaming and pacing | Passed the 1,049-frame steady window and two additional working budgets. Warmup remains expensive. |
| 6 | Import and asset preparation | Four-format export, legacy FBX recovery and 8K detail passed. Existing conversions need explicit reimport. |
| 7 | CPU and simulation | 24 selections caused no redraws. Simulation held 120 Hz in the measured Play windows. |
| 8 | Independent verification and stress tests | [Local results and open targets](#acceptance-and-remaining-limits) reviewed. 4K timings remain unstable. |

## Phase 0 — Baseline

The working checkout began at `ded188e3f953` with pre-existing edits. The existing Release Studio and Player binaries, native modules, four-model library, saved empty scene, derived content cache and workspace state matched the SHA-256 fingerprints of the 26 December audit. The same build can therefore supply the initial comparison data. A clean checkout of the base revision alone will differ.

Use the [audit reference measurements](PerformanceOptimizationPlan.md#what-the-audit-established) for the initial timings. The reference GPU is an RTX 5070 Ti running driver 616.64. The reference machine uses Windows 11, a Ryzen 7 5700X and 32 GiB of RAM. Keep the existing Release build tree. Run one timed rendering workload at a time. Test editable projects on disposable copies so original assets, profiles and caches survive unchanged.

Report setup separately from continuous performance. Record the cache conditions and distinguish pipeline wall time from overlapping individual jobs. Separate initial lighting updates, active uploads, settled frames and capture readback. For each changed path, compare identical inputs and an unrelated workload. Record image and motion checks, resource costs, independent review, failures and remaining limitations before marking a change verified.

### Measurements before changes

The offscreen Release Player ran the same four-model library with native rendering, High, hardware rays, no checkpoints, muted audio and an isolated pipeline directory. These are means of the final 48 submissions excluding PNG capture. Transfers and lighting updates during these windows are included. The 4K run still had nine promotions during the window. In both timing tables, surface updates include lookup and transport only. Surface capture is separate.

| Input | Resolution | Frames including capture | GPU ms | Lighting and overlays ms | Gather ms | Surface updates ms |
| --- | --- | ---: | ---: | ---: | ---: | ---: |
| Street close | 1280 × 720 | 192 | 51.15 | 23.30 | 13.56 | 8.91 |
| Street close, repeat | 1280 × 720 | 192 | 50.80 | 23.04 | 13.56 | 8.88 |
| Street wide | 1280 × 720 | 650 | 13.79 | 0.70 | 1.20 | 10.73 |
| Bottle | 1280 × 720 | 144 | 83.21 | 78.92 | 1.73 | 0.63 |
| Predominantly unlit import | 1280 × 720 | 144 | 1.46 | 0.05 | 0.14 | 0.00 |
| Street close | 1920 × 1080 | 160 | 94.00 | 44.60 | 28.61 | 10.02 |
| Street close | 3840 × 2160 | 88 | 292.34 | 131.87 | 107.16 | 13.23 |

The street's first pipeline batch took 60.21 s. The repeat took 0.38 s. Both PNGs matched the earlier audited capture exactly. The wide street and bottle matched their corresponding audit captures. The close camera was reconstructed from recorded transforms. Its serialized scene bytes differed from the audit, so the new matching input is the reference for subsequent comparisons.

Studio ran the real Game-first placement checks on the street, bottle and a third import. Street placement took 3.55 s, Game after placement 4.72 s, compatible transfer back to Lit 0.26 s and the return to Depth 3.53 s. The character check recorded 43 reference images covering skinned poses, morphs, visibility, seeking and UV changes. The DDS check matched 89,478,485 texels over 14 authored 8K levels for each of RGBA16, RGBA16F and the two BC5 SNORM interpretations.

### Repeatable checks

- [Frame comparison](../Tools/Performance/CompareFrames.py) compares PNG pixels, including alpha, in a still or a directory of corresponding frames. Keep the expected frame list separately to detect captures missing from both directories. A region supplements the full image check. Exit 4 identifies differences and 5 identifies unusable inputs.
- [Frame pacing](../Tools/Performance/FramePacing.py) reports steady-frame percentiles and separates each frame following a texture promotion. It uses the repository's nearest-rank percentiles. The original audit used linear interpolation. Keep the same estimator on both sides of each new comparison.
- [Pipeline reuse](../Tests/MeasurePipelineReuse.ps1) reads Player feedback, startup spans and captures. The batch elapsed time excludes other device pipelines. Flags permit explicit cold, reuse, continuity and reference image assertions.

Run these examples from the checkout in PowerShell with Python 3.11 or newer. Supply the actual paths of the two captures and the Player benchmark CSV.

```powershell
python -B Tests/Performance.py
python -B Tools/Performance/CompareFrames.py $reference $candidate
python -B Tools/Performance/FramePacing.py $timeline --expected-frames 1250 --start 201 --end 1249 --threshold-ms 25
```

Independent checks passed 26 Python tests, detected all six one-level changes in the tint control and found zero differences in the unchanged street. A separate recomputation checked all 184 archived Player CSVs and reproduced all 49 over-budget frames in the 1,049-frame wide-street window. The pipeline reviewer reproduced the seven-run cache pressure sequence, a cold launch and ten negative checks. These are diagnostics. They establish the baseline and do not demonstrate a performance improvement.

The original Vulkan mip-zero check resolved high-frequency detail on both an 8192 × 8192 map and a 4095 × 1025 map. The original 215-frame tinted glass replay matched the archived image. Increasing the exterior red factor by 0.000001 costs real rendering time and produces a real color change. Keep that control in every glass comparison.

The original binary produced different PNGs at the default and fully resident 1024 MiB working budgets in all six views. For example, 2,926 pixels changed in the wide view. The default run had texture promotions, while the larger pool used a separate shader configuration and different lighting history. Compare each path with its own references, including the original compact native path. Do not attribute a change between different histories to a new shader without a matched control.

## Integration log

The first local Release integration uses `Cosmic.ps1` with `-Offline`. The plan showed no configuration changes with the pinned cache and these settings.

| Phase | Change under test | Verification focus |
| --- | --- | --- |
| 1 | Store independently reusable Vulkan cache entries in one bounded file. Preserve device and driver checks and merge sibling updates. | First use, repeat, pressure, legacy data, partial driver writes, invalid input and image parity. |
| 2 | Coalesce pending edits in a UI turn and check withdrawn requests before expensive preparation. Use the same compatibility rules for transfers and view configuration. | Current revision, placement, shading mode, tab transfer, hidden views, split readers and exact captures. |
| 3 | Resolve coverage before secondary material reads on transparent fragments. Preserve quad gradients, mask behavior and the distinct transmission blend identity. | Hidden versus zero coverage, restored fractional alpha, backfaces, tinted glass, foliage and moving samples. |
| 4–5 | Keep fully resident native layers out of the working pool even under a relaxed budget. Skip feedback and ranking when there are no working candidates. Preserve the existing lighting reset for real raw layer changes. | Compare promotion, feedback, upload and lighting histories. Include mixed layouts, runtime replacement and prefetched libraries. |
| 6 | Version the derived FBX and OBJ output independently of source identity. Show conversion status and preserve explicit, transactional reimport. | Legacy and malformed headers, unchanged original bytes, overrides, placed objects and fresh conversion. |
| 7 | Reuse an idle image only for an exact, certified selection-only revision transition. | Verify UI and tools selections, intervening edits, picks, preview state and Play. |

Reviewers identified a mixed native/working voxel address mismatch, legacy cache saturation, short driver writes and malformed generator strings during integration. Each requires a regression check before acceptance. No performance target is closed by this initial change list.

### First integrated replay

The local Release Studio kit built successfully. The first replay includes native pool compaction and early coverage tests. It precedes the dual-source glass, chart projection and decode changes. The first launch read a 52,919,128-byte legacy cache and wrote a 56,254,780-byte archive. Recompiling two changed pipelines took 53.52 s. The next four launches each reported 34 hits out of 34 with pipeline batch times of 0.26–0.34 s. A reviewer independently reproduced the continuity and hash checks. A single warm sequence does not prove retention under pressure.

The integrated 192-frame close street, 650-frame wide street, 144-frame bottle and 144-frame third import matched the original fully resident images exactly. The 256-frame close street and 650-frame wide street also matched the original 12 MiB compact runs exactly. Each comparison covered all four channels. The regular working budget now produces the full-detail history without duplicate publication.

| Wide street, frames 201–649 inclusive | Median GPU ms | p95 | p99 | Maximum | Over 16.67 ms | Upload MiB | Promotions / evictions |
| --- | ---: | ---: | ---: | ---: | ---: | ---: | ---: |
| Original default | 11.72 | 12.60 | 35.73 | 36.03 | 21 | 390 | 21 / 21 |
| First integration, default | 11.75 | 13.11 | 13.67 | 15.15 | 0 | 0 | 0 / 0 |
| Original 1024 MiB control | 11.73 | 12.77 | 13.59 | 16.41 | 0 | 0 | 0 / 0 |

These are 449 steady frames per run under the nearest-rank estimator. The gain is in the slowest frames. Typical wide-view cost remained roughly unchanged. The integrated close view still used 51.43 ms per GPU frame and the bottle 84.08 ms over frames 48 through the last non-capture frame. Neither reaches 60 Hz. The optimization does not remove genuine lighting updates or lower quality to meet that budget.

### Second integration under test

- The mixed-material voxel pass now resolves logical IDs to permanent working slices. A native layer never consumes the adjacent raw layer's slot. The focused Viewport suite includes software glass, traced prefetch and the mixed material case. The local build-policy check passed.
- Built-in Vulkan glass can use two blend source colors on supporting devices. This carries the three independent destination factors through one draw when refraction direction is shared. Posed and dispersive materials retain channel-specific rendering. Custom stages and devices lacking the required features keep their prior routes. An independent check of all five compiled variants found both output indices on the same color attachment.
- Secondary surface-lighting passes can skip a stationary group already copied forward by the first pass. The selector, warmup, shadow, motion and sample rules are unchanged. Glossy filtering reuses the successful lookup's transformed chart coordinates and matrices. Both changes require still and motion comparisons.
- The native decoder is testing bounded group scheduling and borrowing complete pages from the decoded bytes until the next read. Partial pages and final pages keep independent storage. The existing per-group memory limits and source resolution remain in force.

The first Viewport run passed its Studio checks and 13 of 15 native checks. Two failures prompted changes before the repeat.

- A 136-byte prefetch budget could never issue the first 4096-byte atlas row. Split the transfers at actual used texel boundaries and clear unused GPU padding separately. The test accounts for the mip bytes and page directory. Two reviewers checked transfer ranges independently. The Vulkan replay remains the acceptance check.
- The dispersion probe placed its background at the far clip. The largest displacement was 0.0841 pixels and no channel crossed a sample boundary. With a nearby striped background the independent projection predicts 284 distinct red and blue stripe hits. Check the contrast, the actual difference and exact pose restoration on the GPU. Keep the original three-pass reference.

### Second integration measurements

The Release kit rebuilt in place. The seven Player runs below use the same scene hashes, library, sizes and frame counts as the initial set. The sole repeat uses the same close camera. The last 48 non-capture submissions include warmup when fewer than 48 subsequent frames exist. The changed shaders triggered nine cache misses. Six subsequent launches reused 34 of 34 pipelines with batches of 43–149 ms. Independent checks confirmed the feedback, timing envelopes and uninterrupted archive accounting.

| Input | Resolution | Original default GPU ms | Second integration GPU ms | Lighting and overlays ms | Gather ms | Surface updates ms | Changed pixels versus original resident |
| --- | --- | ---: | ---: | ---: | ---: | ---: | ---: |
| Street close | 1280 × 720 | 51.15 | 52.05 | 23.53 | 13.95 | 9.00 | 0 |
| Street close, repeat | 1280 × 720 | 50.80 | 52.72 | 23.69 | 14.13 | 9.10 | 0 |
| Street wide | 1280 × 720 | 13.79 | 10.77 | 0.71 | 1.20 | 7.96 | 0 |
| Bottle | 1280 × 720 | 83.21 | 85.03 | 80.32 | 1.71 | 0.66 | 0 |
| Predominantly unlit import | 1280 × 720 | 1.46 | 1.61 | 0.05 | 0.15 | 0.00 | 0 |
| Street close | 1920 × 1080 | 94.00 | 94.82 | 45.36 | 29.76 | 8.27 | 0 |
| Street close | 3840 × 2160 | 292.34 | 438.39 | 134.63 | 139.79 | 117.66 | 0 |

The six distinct final PNGs matched the original 1024 MiB controls in all channels. The close repeat and independent 12 MiB wide control also matched. This result does not imply equality with the old streamed history. Reviewers independently reproduced the matching hashes. On the wide street, frames 201–649 had median 11.57 ms, p95 12.98 ms, p99 13.64 ms and maximum 14.34 ms. There were zero promotions, evictions, working uploads or frames over 16.67 ms.

The 4K run needs a separate repeat. The original 1024 MiB control was slower still at 544.11 ms. The second integration's surface lookup averaged 108.59 ms at 4K versus 4.25 ms originally. The first sampled allocation was smaller after the change. These measurements do not identify the cause. The close street, original neutral glass and 1080p runs show no reliable overall improvement in this pass.

The warm close Player reduced native material batches from 50 to 33. Material preparation took 2.79 s versus 3.22 s. Entry to first submission took 6.98 s versus 8.09 s, including changes in cache reuse. The changed-shader run took 76.06 s in pipeline creation alone. Warm reuse, first-use compilation, first submit and delivery to the editor are different measurements.

The linked FBX and OBJ conversion tests passed for the shared source format version, authored optics, linked and embedded images, scalar and high-bit-depth channels, legacy specular inputs and animation priority. A first standalone check lacked the companion FBX input. The repeat used both generated fixtures and completed. A missing, old or malformed converter identity is a reason to offer reimport, never permission to overwrite the artist's original.

### Targeted follow-up

The second Viewport run passed all 15 native checks and the Studio checks. Traced prefetch took 4.63 s and the revised dispersion and native-edit checks took 39.41 s. The same 4K run repeated at 296.22 ms, including 3.67 ms for surface lookup, with identical pixels. Device sampling showed 14,455 MiB peak board usage, 2812 MHz median clock and no sampled thermal or power cap. The large variation remains unexplained. No specific memory or thermal diagnosis follows from these samples.

- **Rejected experiment.** Draw the existing stochastic coverage sample before completing a blended ray intersection's material. This would defer expensive surface and coating maps until the intersection contributes. Independent inspection of the original compiled shader confirmed that only a blend consumed this sample.
- **Rejected experiment.** Let the offscreen Player share transient attachments between frame slots. Studio already uses the option with synchronous readback. The Player retains its original independent slots.
- **Retained diagnostic correction.** Read the retained timing callback after its move into the renderer. The startup analyzer distinguishes parallel lanes from compilation jobs, checks each job inside its batch and rejects incomplete counts. Independent review confirmed 25 jobs on six lanes in a real cold run. The two analyzers reject truncated reports, impossible durations and missing full-trace counters.

The two experiments ran together. The close and wide street succeeded, then the first bottle launch stopped making progress. Windows logged an NVIDIA driver error (event 153) at 17:40:22 UTC and a graphics watchdog report. The board readings fell from 100% to near idle while two host threads kept running. The test Player had to be stopped. No frame or completion trace was produced for that case. The tests do not isolate the cause. Both experimental rendering changes were removed, and their measurements are excluded from the accepted results. Do not retry the combination on a working desktop without a controlled device-loss investigation.

### Release verification after removing the experiments

The 24-frame bottle probe finished in 10.47 s. The full 144-frame run took 19.87 s including startup. Both images matched the earlier controls exactly. The rebuilt Player produced 1,594 submissions in eight runs with no failed trace events. An independent reviewer checked the inputs, the 82,111 events, all eight captures and the GPU time of each CSV frame against its corresponding trace event. The reviewed files included the 24-frame diagnostic run and the seven runs below.

| Input | Resolution | GPU mean ms | GPU p95 ms | Submission interval ms | Pipeline batch ms | First submission s | Application hits |
| --- | --- | ---: | ---: | ---: | ---: | ---: | ---: |
| Street close | 1280 × 720 | 50.83 | 52.00 | 50.91 | 813.17 | 8.40 | 0/34 |
| Street close, repeat | 1280 × 720 | 51.21 | 52.06 | 51.23 | 147.91 | 7.46 | 34/34 |
| Street wide | 1280 × 720 | 10.34 | 10.74 | 10.34 | 223.53 | 7.66 | 34/34 |
| Bottle | 1280 × 720 | 85.59 | 87.32 | 85.68 | 139.30 | 6.97 | 34/34 |
| Predominantly unlit import | 1280 × 720 | 1.51 | 1.68 | 1.52 | 69.31 | 7.56 | 34/34 |
| Street close | 1920 × 1080 | 93.15 | 94.84 | 93.08 | 130.72 | 7.50 | 34/34 |
| Street close | 3840 × 2160 | 607.00 | 721.14 | 608.10 | 194.24 | 7.76 | 34/34 |

These are the last 48 non-capture submissions. This table uses linear interpolation for p95. The wide pacing comparisons use nearest rank. The application cache started empty. The driver had seen the shaders before. The first 813 ms batch cannot stand in for a fresh driver or changed shader. The archive stabilized at 14,545,557 bytes. The warm close launch reduced material preparation from 3.22 to 2.91 s and first submission from 8.09 to 7.46 s. Its last sampled active allocation fell from 3,308 to 3,044 MiB.

All six stills were identical to the original fully resident captures, including 4K. In the 449-frame wide window the final median was 11.26 ms, p95 12.55 ms, p99 13.09 ms and maximum 13.57 ms. No working uploads, evictions, promotions or frames over 16.67 ms occurred.

**Open 4K risk.** Two runs with the same rendering code averaged 296.22 and 607.00 ms. Active allocation was 5,495.49 MiB in each. Initial reported local usage rose from 8,466 to 9,998 MiB while the reported budget fell from 15,308 to 11,637 MiB. Highest observed board use increased from 14,455 to 14,996 MiB. External sampling ended about 18 seconds early on the slower run. Player timing covered every frame. Different passes slowed, including surface lookup, gather and ambient occlusion. There were no sampled thermal or power caps. The evidence supports sensitivity to available memory as a hypothesis. It does not prove paging or exclude a regression. The 4K performance result remains open regardless of exact image parity.

The third local Release Viewport suite passed the Studio checks and all 15 native checks in 231.16 s. The Vulkan log confirms that the dual-source path ran on this device. The separate Performance suite passed in 3.71 s. Independent reviewers checked the reverted files, shader branches, trace counts, percentile calculations and image hashes. A recount corrected the number of 4K promotions above.

### Pressure and restart

The [pressure fixture](../Tests/SeedPipelinePressure.py) put the two live groups and six archived payloads from this driver into a disposable 132,743,567-byte file. It left 1,474,161 bytes available inside the 128 MiB cap. The first launch promoted both live groups. The next launch added a 13,807,092-byte specialization and removed a single cold 20,269,942-byte group. The resulting 126,280,717-byte file survived both restarts unchanged in length. The receipt checks verified group content and order.

| Launch | Application hits | Pipeline batch ms | First submission s | Evictions |
| --- | ---: | ---: | ---: | ---: |
| Street, promote existing groups | 34/34 | 120.00 | 7.14 | 0 |
| Isolated bottle, new specialization | 20/34 | 70,580.80 | 72.30 | 1 |
| Street after eviction | 34/34 | 183.92 | 7.64 | 0 |
| Isolated bottle after eviction | 34/34 | 753.34 | 2.89 | 0 |

Both returning images matched their respective pre-restart captures exactly. The street also matched its reference outside this fixture. The sub-second pipeline target passed on these three compatible launches including both restarts. First-use compilation for different shaders or driver data, simultaneous writers in separate processes and other vendors remain separate risks.

### Extended timing and image checks

The 1,250-frame wide replay covered frames 201–1,249 inclusive. The original default made 49 replacements, transferred 944 MiB, and had 49 GPU frames over 25 ms. All 1,049 corresponding frames in the updated run stayed below 16.67 ms, with a 10.59 ms median, 12.02 ms p95, 12.63 ms p99 and 13.27 ms maximum. The worst submission interval was 13.30 ms. The final image matched both original compact and large-pool controls. Warmup remains separate.

The 12 MiB working pool with a 1 MiB upload allowance and the 128 MiB working pool had 12.92 and 12.51 ms p99 respectively over frames 201–649. Neither issued redundant transfers or showed a late overrun. Close and side street views at 12 MiB matched their respective 256-frame and 288-frame compact references. These limits apply to the working pool. They do not limit native detail or total GPU memory. Mixed raw content can still require real transfers and lighting resets.

**Memory-sensitive results.** The 4K repeat averaged 331.97 ms with p95 365.00 ms at the original 15,308 MiB reported budget. The surface lookup alone averaged 41.32 ms versus 3.67 ms in the 296.22 ms run. All three 4K captures matched. Sky-facing output also matched but the last 48 frames slowed from a mean of 12.29 to 22.75 ms, with a rise in surface lookup from 3.56 to 16.38 ms. Neither improvement in stills nor a reliable speedup follows from eliminating redundant uploads in these two cases.

Independent checks reproduced the 752 pipeline stress frames and 38,043 events. All seven retained original payloads matched their source SHA-256 values after eviction. Separate checks confirmed the longer wide run, both budgets, sky, close, side and 4K results.

### Glass and foliage under matching histories

A direct comparison of the original streamed bottle and the permanent native path changed 41,325 pixels with a transparent inner layer, 25,126 with the slight tint and 25,129 in the neutral control. These differences are real. The first path had five redundant working-layer replacements and the accompanying lighting resets. The new path had none.

To isolate the rendering change, the same Release Player was temporarily rebuilt in place with a copy of the texture source using `compactNative = false` for the diagnostic runs. The tests replayed the original five replacements on frames 17, 34, 51, 68 and 85, including all 160 MiB of uploads. The Player source was restored to its original hash immediately afterwards. The Release Studio kit was rebuilt from the restored source. No diagnostic switch remains.

| Matched history | Frames | Original GPU ms | Updated GPU ms | Changed pixels |
| --- | ---: | ---: | ---: | ---: |
| Transparent inner layer | 144 | 39.91 | 39.47 | 0 |
| Slight exterior tint | 215 | 147.26 | 80.97 | 0 |
| Neutral exterior | 215 | 81.13 | 81.64 | 0 |
| Zero coverage grass, 1024 MiB working budget | 144 | 34.17 | 32.78 | 0 |

All timings use the final 48 submissions excluding capture. Two reviewers checked image and input hashes. One also verified 14 lighting and residency fields throughout each replay. All six one-level changes between the original neutral and tinted bottles survived the matched replay. The 45% reduction in GPU time is specific to the tinted glass case. The ordinary bottle and grass in the original street remain expensive.

In the new production history, neutral and slightly tinted glass averaged 80.64 and 81.39 ms respectively. The tint changed four red values by one level with unchanged alpha. The independent dual-source test also compares against the ordered three-channel path on matched inputs, including pose changes and dispersion.

### Motion, native detail and a separate game

The combined character replay across Vulkan ray queries, software BVH traversal and raster matched all 43 reference images byte for byte. It covers transforms, linked meshes, morphs, visibility, seeking, UV changes, resting poses and repeated frames. A separate loop measured 4,096 pose updates with zero allocations. An independent reviewer matched every filename and SHA-256 digest. The native detail logs also matched byte for byte. The 8192 × 8192 input retained 63 transitions on both axes. The uneven 4095 × 1025 input retained 127 and 32.

The standard renderer checks passed for `volume.bounce`, `volume.pose`, `history`, `motion`, `coverage` and `collapsed` with Vulkan validation and `VK_LAYER_VALIDATE_SYNC=1` requested for the test process. They include moving receivers, held lighting, changed opacity, a mixed native and raw texture directory, and indirect light from outside the camera. The separate compact voxel case now permutes detail slots as well as logical IDs.

Meridian ran the same script assembly, scene and library on the default Vulkan ray-query path and on raster. Each 220-frame run matched its earlier capture and final world hash, reached tick 880 and reported zero retries, dropped ticks and validation errors. The last 48 GPU means were 27.25 and 15.65 ms respectively. The default pipeline batch took 47.17 s. A log filter initially treated the line reporting zero errors as a failure. The corrected check verified the original log before the raster run.

After returning to the production texture policy, the new Player reproduced the two earlier production images for tinted glass and sky. The GPU means were 82.03 and 9.34 ms. The latter had 6,330 MiB reported local use against 15,309.48 MiB budget versus 9,342 against 11,596 MiB during the slow sky run. The same image and 3,044 MiB active allocation produced very different lookup costs.

### Studio placement and switching

The Game-first test used the four-model project copy. Each model populated its hierarchy, passed a depth pick, panned continuously and produced a current Game image with a real world camera. Ready took 6.13 s for the empty project before street placement, 5.88 s before the bottle and 5.17 s before the third import. It says nothing about first use of newly placed content.

| Before the final tab change | Placement s | Game after placement s | Compatible Lit transfer ms | Return to Depth s | Return to Game s |
| --- | ---: | ---: | ---: | ---: | ---: |
| Street, changed shaders | 3.40 | 56.41 | 265 | 4.17 | 5.79 |
| Bottle, changed shaders | 1.35 | 74.27 | 830 | 2.10 | 0.70 |
| Third import, changed shaders | 0.68 | 43.88 | 19 | 1.00 | 0.03 |
| Street after both other imports | 3.11 | 4.40 | 265 | 4.03 | 4.51 |

Intervals include the preceding UI actions in the fixture. The return to Game includes the depth pick. The first street Game publication took 55.40 s versus 3.48 s after the other two imports. The street pipeline group survived both and both corresponding Game images matched. Studio does not report individual startup hits here, so the first publication cannot be attributed entirely to compilation.

The rapid switch exposed two more delays. A borrowed renderer could start a complete eight-sample draw for an edit withdrawn in the same UI turn. The hidden Game display could then expire after four seconds while Depth was still being prepared. Returning to Game allocated a fifth renderer and repeated 3.48 s of publication on the warm street.

The worker now transfers ownership in order, then checks the borrowed edit on the UI thread after the tab change. Exact captures, probes, Play and visible shared readers keep their existing delivery semantics. An unused edit transfer can survive one automatic expiry. Ordinary hidden views and explicit releases retain their original lifetime. Shutdown also drains outstanding reference exports through the cancellation path. Independent review identified that shutdown edge and verified the correction in code. The run did not force a shutdown with an EXR queued.

### Returning to Game after a rapid tab switch

The final Release Viewport run completed the Studio suite and all 15 native checks in 256.32 s. The 41 Studio paint comparisons found zero stale results, including the two intentional delivery failures and retries. The paint check allows a 20-level RGB difference in the composited UI. The PNG comparisons use exact pixels. The separate `volume.bounce` test also passed with permuted detail and logical indices with the same Vulkan layer settings.

| Model | Time to Depth bitmap ms | Depth queue wait ms | Time to Game bitmap ms | Lit submissions across switch | Display allocations before and after Game return |
| --- | ---: | ---: | ---: | --- | --- |
| Street | 3,752 | 0.02 | 271 | 171 → 179 | 4 → 4 |
| Bottle | 1,561 | 0.02 | 695 | 79 → 87 | 3 → 3 |
| Third import | 821 | 0.02 | 25 | 303 → 311 | 3 → 3 |

Independent review verified all three traces. Each return produced a single new Game bitmap with the world camera, eight samples and no additional renderer allocation. The camera, hierarchy, depth pick and return revision checks passed. The previous warm street return took 4,511 ms with a fifth renderer. Before this change the bottle and third model each submitted 16 samples, including eight for a withdrawn request. Their queue waits fell from 683 and 23 ms respectively. Depth still has to publish a different display, which took 3,347 ms on the street.

The street, bottle and third import took 4.57, 1.59 and 0.65 s respectively to present Game after placement with warm pipelines. Interactive pan rates were 60.57, 9.89 and 122.12 completed frames per second. The camera frames the whole street model including a distant airship. The close street is a separate, more expensive workload.

The final bottle and third Game returns matched their initial captures exactly. The interim bottle had an extra batch in its history and differed in 99,302 pixels. The street return matched the interim and repeated warm captures. Compared with the initial streamed image, 964 pixels differed by up to six levels. The original and current depth captures matched on all three models.

### Idle editing and live simulation

On a settled street and bottle, select the first, middle and last mesh, then clear the selection. Repeat with only Game, only Scene and both views visible. Use a fresh project copy or restore the same saved scene and layout before each run. Enable tracing after the initial image, verify the returned ID and changed revision on each `scene_select` and observe 1.2 s after each command. Stop tracing and check counters as well as events.

| Selections | Render calls before | Render calls after | GPU submissions before | GPU submissions after |
| --- | ---: | ---: | ---: | ---: |
| 8 in Game | 8 | 0 | 24 | 0 |
| 8 in Scene | 8 | 0 | 24 | 0 |
| 8 with both visible | 16 | 0 | 48 | 0 |

An independent recount of all 48 original and updated requests found 4.37 s of summed GPU work removed. Lifetime render counters confirmed one initial draw per visible display in the new runs. Request duration includes a status query and did not consistently improve. The saved work applies only to proven selection-only revisions on a settled display.

For Play, start on the populated scene with the Game tab active and statistics enabled. Resume from a paused session, measure from resume and again starting 12 s later, clearing the trace between windows. The close, wide, bottle and higher-limit wide windows are 3.50, 2.20, 4.25 and 1.45 s each. Measure completion intervals on the render thread independently of the fixed simulation clock. The table uses the later windows.

| Studio workload | Previous completions/s | Updated completions/s | GPU mean ms | p95 completion gap ms | Fixed ticks/s |
| --- | ---: | ---: | ---: | ---: | ---: |
| Close street | 20.50 | 20.30 | 48.06 | 50.58 | 120.00 |
| Wide street | 59.70 | 60.07 | 9.23 | 17.48 | 119.99 |
| Bottle | 11.91 | 11.71 | 84.07 | 87.44 | 120.00 |
| Wide street, 120 limit | 77.78 | 84.71 | 10.49 | 12.91 | 120.02 |

Independent review checked all 38,115 events in the eight windows, including 2,746 fixed ticks and 665 GPU frames. Neither sequence had gaps inside a window. Every GPU pass sum agreed with its frame total within 0.001 ms. The cumulative missed counter includes events deliberately cleared between windows. Its delta during each measured interval was zero. Short samples do not demonstrate long-session stability. The close street and bottle still miss the 60 Hz target by a wide margin.

### Studio startup and delivered images

The separate Game check opened the saved camera, verified actual viewport paints and exercised Play, Pause, Step and Stop. Each run recorded eight startup submissions. The last column counts new bitmaps reaching the viewport during the first two seconds of Play. It includes warmup. The previous table measures renderer completions in later windows. Neither measures physical display refresh.

| Scene | Previous Ready s | Ready s | Pipeline s | Material setup s | Bitmaps/s |
| --- | ---: | ---: | ---: | ---: | ---: |
| Close street | 9.16 | 9.90 | 0.113 | 2.779 | 13.67 |
| Bottle | 6.03 | 8.05 | 0.164 | 0.857 | 11.42 |
| Wide street | 9.06 | 8.99 | 0.104 | 2.421 | 45.87 |
| Wide street, 1024 MiB, new compilation | 11.16 warm | 68.85 | 59.433 | 2.768 | 45.66 |

Warm Studio startup missed the 3 s target. Close and bottle were slower in these single observations. The new compilation overlaps 59.28 s for grouped gather and 56.73 s for overlay. The cold and warm starts in that row measure different cache conditions.

The returned Game, fresh Game and 1024 MiB Game edits of the same 260 objects matched byte for byte. This resolves the street comparison against the full-detail reference. The larger-budget Pause differed from its Edit in 10,798 pixels, with a maximum channel change of 50. These are different temporal samples. The paused image matched the live repaint, Step advanced exactly one tick, and the stepped and stopped images matched the original edit. The other three runs matched their edits at all three checkpoints. Independent review confirmed the launch times, image comparisons, result counts and stale-frame checks.

### Conversion, publication and native detail

**Migration.** The stored FBX conversion reported `Cosmic` with no format version. Studio identifies that state and offers explicit reimport. It does not silently replace existing derived files. Reimport on the private copy produced `Cosmic Interchange 1` in a new location. The archived FBX, its linked JPEG and installed model ID all matched the originals. The prior invisible character now appeared with its texture. Game after placement took 53.16 s on the first run, while the subsequent return to Game took 39 ms. The warm populated project reached Ready in 7.32 s, with 94 ms of pipeline work and 60.01 bitmaps/s in Play. Its Game return, fresh Edit and Stop images all matched the earlier known-good conversion exactly.

**Import and export.** The multi-file drop and reimport tests passed for glTF, GLB, FBX and OBJ. They cover direct drops, sidecar changes, two material slots, repeated placements, undo and redo, local overrides, a prefab, cancellation, stale input, sharing conflicts and rollback. The diagnostic about a missing MTL belongs to an intentional failure test. Reopening from source and the packed export preserved the checks on identity and placement. The exported Release Player used Vulkan ray queries. At tick 12 it matched all 24 world matrices, with zero dropped ticks or validation errors. The test image shows the geometry groups. It does not isolate a rendered pixel or animation for each format.

**8K.** The 8192 × 8192 RGBA16 fixture encodes alternating native color texels and two distinct opacities that both round to the same byte. The graph and exports retained the encoded source. An independent reviewer matched each original PNG byte stream inside the corresponding pack and checked the file lengths and SHA-256 values of all 24 manifest entries in each of the three exports.

The ordinary raster, Vulkan ray-query and Adam7 raster captures matched byte for byte. An independent decode found at least 12 alternating bars on 89 color rows and 71 mask rows in each 640 × 360 capture. Each run matched three world matrices with zero dropped ticks and validation errors. This checks a magnified 16 × 16 patch and the 16-bit cutoff on an unlit material. The separate DDS and motion tests cover mip contents and animated subjects. No single fixture demonstrates fidelity for every possible material, animation or model.

### Acceptance and remaining limits

Three independent reviewers covered the implementation and repeated the measurements from the recorded data. The local Release checks included BuildPolicy, Performance, Viewport, the conversion and motion fixtures, the published Player and two graphics paths on a second game. All final checks in this scope passed. The first failing suite and the discarded experiment above remain part of the record. Windows reported no further display driver events between the restore at 17:46:50 UTC and the last check at 18:40 UTC. No driver diagnosis follows from this observation.

| Plan target | Final assessment on the reference machine |
| --- | --- |
| Compatible pipeline creation under 1 s | Passed both verified restarts after eviction. New specializations still took up to 76 s. |
| Studio Ready under 3 s | Missed. The populated warm checks took 7.32–9.90 s. |
| Compatible switches under 100 ms | Partial. Return to Game passed for the third import and recovered FBX. The street and bottle remained above budget. Depth still requires a separate display. |
| Sustained close street and bottle at 60 Hz | Missed. Late Studio completions were 20.30 and 11.71 per second. The improvement on slightly tinted glass does not extend to all transparency. |
| Wide street under 16.67 ms during the steady test | Passed all 1,049 measured GPU frames. Initial warmup and real transfers on mixed content remain separate costs. |
| 120 Hz simulation | Passed the measured windows. Play, Pause, Step and Stop also passed. |
| Image, animation, 8K detail and validation | Matched the accepted references under the recorded conditions. The exported 8K tests and validation runs passed. Earlier streamed and transient images have the differences recorded above. |

**Remaining work.** The current changes retain compatible pipelines, eliminate redundant submissions and preserve detail. They do not implement asynchronous specialization across views, one shared device for every viewport, incremental publication of every changed asset, a general solution to ray and foliage overdraw, or new lighting allocation and sampling algorithms. The next comparison should isolate first-use compilation, source preparation and display publication. For dense scenes, measure overlay work, gather and cache pressure separately. Preserve the same references before changing any sampling strategy.

This pass used one Windows machine and a single GPU driver. It repeated targeted comparisons and stress sequences from the audit. It did not repeat all 184 old Player invocations, run a multi-hour soak, measure physical monitor presentation, exhaustively combine physics and scripts with split-view animation, or reproduce a driver loss in isolation. Keep 4K variability, the unconfirmed source of the driver event and the unmet targets open. No automatic quality change or asset-specific exception was adopted.

The original project's scene, library, workspace and content cache retained their recorded hashes. The original FBX and JPEG also matched their archived copies. Local captures, manifests, traces and build fingerprints were kept outside the repository. Disposable test projects, exports, the test pipeline cache and the four Viewport test folders were removed after review.

## Repeating the checks locally

Use the [build guide](BuildingFromGit.md) and the existing Release tree. This checkout already had the complete offline dependency cache. In a checkout configured online, keep the same setting throughout. No hosted build is needed.

```powershell
.\Cosmic.ps1 Build -Target StudioKit -Configuration Release -Offline
.\Cosmic.ps1 Test -Suite BuildPolicy -Configuration Release -Offline
.\Cosmic.ps1 Test -Suite Viewport -Configuration Release -Offline
.\Cosmic.ps1 Test -Suite Performance -Configuration Release -Offline
```

For a Player capture, use an absolute path for each input and an empty private evidence directory. Keep the same scene, library and cache share across warm repeats. Change the run name each time. The example uses the long wide-view window. For glass use 215 frames with the neutral and tinted libraries separately.

```powershell
$player = Resolve-Path .\out\Managed\bin\Cosmic.Player\release\Cosmic.Player.exe
$run = 'Wide'
foreach ($folder in 'Runs','Images','Summary') {
    New-Item -ItemType Directory -Force -Path (Join-Path $evidence $folder) | Out-Null
}
& $player --scene $scene --library $library --frames 1250 --size 1280x720 `
    --benchmark-csv "$evidence\Runs\$run.csv" --trace "$evidence\Runs\$run.json" `
    --pipeline-cache $cache --no-checkpoints --mute --capture "$evidence\Images\$run.png" `
    *> "$evidence\Runs\$run.log"
if ($LASTEXITCODE) { throw "Player failed in $run" }
python -B Tools\Performance\FramePacing.py "$evidence\Runs\$run.csv" --expected-frames 1250 --start 201 --end 1249 --threshold-ms 16.67
```

For pressure testing, pass a private warm v2 file and an array of independent v1 files from the same GPU and driver to the fixture. The destination directory must be new. Use the resulting directory as the launch cache. The four named runs use the original library, the other library, then those two libraries in that order. Run each verification step immediately after its corresponding launch.

```powershell
python -B Tests\SeedPipelinePressure.py seed $warm $pressure @donors > $receipt
# Run HotPromote with the warm library.
python -B Tests\SeedPipelinePressure.py verify $pressure $receipt promoted
# Run HotEvict with the other library.
python -B Tests\SeedPipelinePressure.py verify $pressure $receipt evicted
# Run HotNear and HotBottle as restarts, then check timings and image hashes.
.\Tests\MeasurePipelineReuse.ps1 $evidence -Name HotPromote,HotEvict,HotNear,HotBottle `
    -RequireContinuity -RequireReuse HotPromote,HotNear,HotBottle `
    -References @{ HotNear='HotPromote'; HotBottle='HotEvict' }
```

The [Studio verification guide](OrbitVerification.md) describes the project-copy workflow, including Game-first placement and Play. Use a separate profile. Original art, compiled games and private captures stay outside version control.

For the rapid-switch check, use a camera-free starting scene, the same Lit settings and statistics enabled on both views. After a successful `--viewport-model-game` run, point `$output` to its evidence directory. Require a surviving compatible handoff even if a replacement would have produced a correct bitmap. This deliberately fails on a reset submission counter.

```powershell
$frames = Get-Content -LiteralPath (Join-Path $output 'Frames.jsonl') | ConvertFrom-Json
$step = @{}
foreach ($key in 'GameAfter','AddedCamera','DepthReturn','GameReturn') {
    $match = @($frames | Where-Object phase -eq $key)
    if ($match.Count -ne 1 -or !$match[0].fresh -or !$match[0].gpu.Submission) {
        throw "Missing or ambiguous frame for $key"
    }
    $step[$key] = $match[0]
}
$a = $step.AddedCamera
$d = $step.DepthReturn
$g = $step.GameReturn
if (!$g.HasCamera -or $g.Count -ne $a.Count -or
    $g.Presentations -ne $step.GameAfter.Presentations + 1 -or
    $g.Transfers -ne $a.Transfers + 1 -or $g.Allocations -ne $d.Allocations -or
    $g.gpu.Submission -ne $a.gpu.Submission + 8) {
    throw 'The handoff failed to deliver exactly one settled batch on the borrowed renderer.'
}
$g | Select-Object frameMs, elapsedMs, drawMs, publishMs, queueMs
```

## External optimization research

Reviewed online on 26 December 2026. These are engineering options for the measured bottlenecks. Only the implementation and replay sections establish changes in Cosmic. No external tools, papers, packages or media were installed or saved for this review.

### Startup and viewport latency

1. **Measure compilation by pipeline.** In the original close run the compute job `groupedGather` took 59.99 s. The graphics jobs `transmissionRGB` and `overlay` took 56.52 and 56.33 s concurrently. Graphics libraries can reuse separately compiled graphics stages on supported devices. Test fast linking and optimized linking separately, including the first draw. Even removing both graphics jobs leaves the compute job on this launch's critical path. [Khronos graphics pipeline libraries](https://docs.vulkan.org/samples/latest/samples/extensions/graphics_pipeline_library/README.html) and [fast-linking capability](https://docs.vulkan.org/refpages/latest/refpages/source/VkPhysicalDeviceGraphicsPipelineLibraryPropertiesEXT.html).
2. **Evaluate exact per-pipeline reuse under pressure.** On supporting drivers, compare `VK_KHR_pipeline_binary` with the bounded archive. Respect the driver's internal-cache preference, use driver-provided identity and creation keys, discard incompatible entries and keep conventional creation available. Measure cache bytes, process restart, compatibility misses and first use on a changed shader. A binary from another driver cannot solve the first ever compile. [Khronos pipeline binary sample](https://docs.vulkan.org/samples/latest/samples/extensions/pipeline_binary/README.html).
3. **Separate waiting from drawing.** Trace waits for target retirement, old swapchains and upload completion. Where ownership permits, retire with the last consuming submission's fence. Include pending readbacks, both visible tabs, device loss and memory high water. Test that the first displayed image belongs to the requested revision. Use device timestamps for pass timing and a common calibrated clock for cross-domain intervals. [Khronos CPU/GPU synchronization](https://docs.vulkan.org/samples/latest/samples/performance/wait_idle/README.html), [timestamp queries](https://docs.vulkan.org/samples/latest/samples/api/timestamp_queries/README.html) and [calibrated timestamps](https://docs.vulkan.org/samples/latest/samples/extensions/calibrated_timestamps/README.html).
4. **Separate UI work from managed-runtime pauses.** Correlate allocation, GC pause and thread-pool queue metrics with input, revision publication, bitmap delivery and fixed ticks. Only change batching or pooling where the measured events coincide. Verify input and simulation latency with both views visible. [Microsoft .NET runtime metrics](https://learn.microsoft.com/en-us/dotnet/core/diagnostics/built-in-metrics-runtime).
5. **Detect compilation before an interactive request blocks.** When supported and enabled, probe the exact creation request with `VK_PIPELINE_CREATE_FAIL_ON_PIPELINE_COMPILE_REQUIRED_BIT`. On `VK_PIPELINE_COMPILE_REQUIRED`, queue real creation once per compatible key. Overlap it with CPU scene preparation and report the wait separately. This cannot hide a minute of work behind three seconds of material decoding. A prewarmed general shader would also need to preserve the same material channels, ray paths, visibility, sample order and output before it could replace a requested specialization. Measure cache-hit overhead too. [Khronos cache control](https://docs.vulkan.org/refpages/latest/refpages/source/VK_EXT_pipeline_creation_cache_control.html) and [NVIDIA Vulkan guidance](https://developer.nvidia.com/blog/vulkan-dos-donts/).

### 4K working memory

1. **Track per-process memory separately from board usage.** Vulkan reports an estimated heap usage and a changing process budget. Record both at the same frames as the renderer's live allocations, reserved blocks and per-pass timings. Compare identical shots under different amounts of available memory. Preserve every texture and the original frame slots while locating the extra allocation. [Khronos memory budget properties](https://docs.vulkan.org/refpages/latest/refpages/source/VkPhysicalDeviceMemoryBudgetPropertiesEXT.html).
2. **Test the paging hypothesis directly.** Correlate slow frames with Windows GPU queue activity. Distinguish paging transfers and preemption from long-running shader work. If the delay tracks residency, first reduce redundant staging and retire resources after their last completed use. If it persists without paging, profile the affected passes at the same memory budget. [Microsoft GPU hardware queue](https://learn.microsoft.com/en-us/windows-hardware/drivers/display/gpu-hardware-queue) and [device paging queues](https://learn.microsoft.com/en-us/windows-hardware/drivers/display/device-paging-queues).

### Glass, foliage and indirect light

1. **Use independent RGB blend factors where the inputs agree.** Vulkan permits a second source color for blending when the device feature is enabled. This is the basis for the dual-source test above. Require identical RGB and alpha against ordered channel draws, including the small-tint control, zero coverage, nested surfaces and dispersion. [Khronos device features](https://docs.vulkan.org/refpages/latest/refpages/source/VkPhysicalDeviceFeatures.html) and [blend factors](https://docs.vulkan.org/refpages/latest/refpages/source/VkBlendFactor.html).
2. **Reduce ray traversal work only with proven coverage.** Profile overlap and candidate counts per mesh. Cosmic already tracks opacity per instance. Measure whether splitting mixed geometry by coverage within a shared acceleration structure would reduce candidate work. Four-state opacity micromaps could reject known holes while leaving uncertain hits for the original coverage test. A proof must hold for every sampled mip, UV transform, filtering footprint, side and animation state. Preserve fractional transparency and tinted shadows. This addresses ray traversal only. It cannot remove the raster cost of overlapping glass. [NVIDIA ray tracing practices](https://developer.nvidia.com/blog/best-practices-using-nvidia-rtx-ray-tracing/), [AMD acceleration structure analysis](https://gpuopen.com/learn/improving-rt-perf-with-rra/) and [Khronos ray traversal](https://docs.vulkan.org/spec/latest/chapters/raytraversal.html).
3. **Improve gather locality without changing samples.** Test short strips of neighboring workgroups before receiver classification. Cosmic already groups receivers by material and budget. Keep every output coordinate, per-pixel sequence, retry and sample count intact. Check queue bounds, odd sizes, cache misses and GPU time at 720p through 4K. Require exact replay. Shader execution reordering results from ray-generation pipelines do not establish a speedup for Cosmic's inline ray queries. [NVIDIA workgroup locality](https://developer.nvidia.com/blog/optimizing-compute-shaders-for-l2-locality-using-thread-group-id-swizzling/) and [execution reordering study](https://developer.nvidia.com/blog/path-tracing-optimization-in-indiana-jones-shader-execution-reordering-and-live-state-reductions).
4. **Keep changes to light sampling experimental.** ReSTIR GI reuses indirect paths across space and time. That changes the estimator. Before considering a production change, compare with a converged independent reference during camera cuts, disocclusion, specular motion and moving emitters. Measure temporal error, memory and latency alongside frame time. No sample reduction or new denoising assumption is justified by the paper alone. [Ouyang et al., ReSTIR GI](https://research.nvidia.com/publication/2021-06_restir-gi-path-resampling-real-time-path-tracing) and [Lin et al., Generalized Resampled Importance Sampling](https://research.nvidia.com/publication/2022-07_generalized-resampled-importance-sampling-foundations-restir).
