# Renderer development log

23 December 2026 · 04:16–16:16 UTC · Starting revision `1265303`

The goal is better lighting in a playable scene and less GPU work in motion. Keep the existing Vulkan and Slang renderer, use the path tracer as an independent lighting estimate and preserve a comparison mode for performance changes. The longer-term goal from the [architecture draft](RenderingArchitecture.md#02--render-modes-hardware-and-scalability) is native 1440p at 60 Hz. Reconstructed output gets its own results.

## Plan for this session

| UTC window | Work | Evidence to collect |
| --- | --- | --- |
| 04:16–05:30 | Preserve the baseline. Enable surface lighting in mixed character scenes with bounded uploads and a tested opt-out. | A moving character and rigid scenery share a working cache. Check memory limits, resets and independent actor motion. |
| 05:30–07:30 | Improve indirect lighting in shaded interiors and the transition between lighting paths. | Compare linear shaded and sunlit regions with the same camera, exposure and path-traced pose. Check extra GPU and memory cost. |
| 07:30–10:30 | Reduce the cost of updating lighting under deformation, then address expensive first-frame sampling. | Compare animated and frozen Sponza tours, per-pass GPU time, lighting lag, motion and camera cuts. Keep the existing full-quality mode. |
| 10:30–13:00 | Bring more of the showcase's lighting and camera controls into the game workflow. | Validate old content, saved settings and agreement between the editor and Player. |
| 13:00–14:45 | Improve another measured image-quality or performance constraint and revisit weak results. | Use matched captures and repeat timing runs. Record rejected approaches as well as improvements. |
| 14:45–16:16 | Run extended regressions, repeat final comparisons, document usage and commit the tested state. | List tests, failures, remaining risks, scene settings, timings and reproducible commands. |

These are working time allocations. Measurements determine which experiments earn more time. Keep changes in small local commits on the current branch. Use the existing central `out/Build/win-x64/Desktop` tree for targeted incremental Release builds. Keep test evidence in `out/Tests` and leave existing projects, exports and historical builds intact.

## Baseline

The [local review](../out/Tests/RendererReview-1265303/RendererReview.md) recorded 5,840 frames on one RTX 5070 Ti, NVIDIA 616.64. GPU times below exclude startup and separate cuts from steady frames. These are offscreen samples without display latency.

| Animated garden, High | Mean GPU | GPU p95 | Worst GPU cut |
| --- | ---: | ---: | ---: |
| Native 1440p, uniform cuts | 32.75 ms | 35.07 ms | 58.11 ms |
| Native 1440p, adaptive cuts | 33.33 ms | 35.81 ms | 49.42 ms |
| 1707 × 960 to 1440p, adaptive cuts | 22.04 ms | 23.84 ms | 28.48 ms |

Surface capture and transport averaged 8.95 ms native and 8.92 ms reconstructed. The camera gather cost another 10.15 and 4.61 ms respectively. In one fixed-exposure courtyard shot, raster mean luminance on a shaded wall was 13.58 times the reference. The surface cache reached 0.95 times the same reference. Both throughput and indirect light quality need attention.

## Progress

- **04:17 UTC** · Confirmed the repository's central build paths and the existing Sponza-enabled Release configuration. Started from a clean working tree. No new build trees or external publication planned.
- **04:21 UTC** · Rebuilt the starting sandbox in the central tree. Its SHA-256 matched the reviewed executable. The integration target is the existing Avalonia Studio and Player on `main`. Character import now uses the same chart cooker as rigid models. Testing packed scenes, legacy zero-density files and independent actor motion.
- **04:26 UTC** · Character lighting passed all four CPU/GPU CTests and an additional CPU-skinned, hardware-lit run. The new lighting test first caught a growing GPU mapping on motion. Skipping the unused fixed-receiver shadow table in an all-posed scene fixed it. The Mica study repeated each seek exactly and held GPU allocation steady for 67 frames with and without charts. At 896 × 960, enabling the full GI path cost 117,375,472 extra allocated bytes, including only 0.81 MiB for the surface cache itself. Old chart-free packs still use the cheaper path. Compare [with charts](../out/Tests/RendererNight-1265303/MicaLit-study-02/Wave.png) and [without](../out/Tests/RendererNight-1265303/MicaLegacy-study-02/Wave.png). These isolated first frames have temporal AA and optics off.
- **04:28 UTC** · The central offline `StudioKit` Release build passed, using the existing Desktop, Headless, Physics and Managed outputs. The driver needed `-AllowLarge` for pre-existing output over 50 GiB. It reported 248,690 new bytes and zero exports. CLI imports of Aster Station retained 14 scenery objects with 2,871,368 chart bytes at density 16, 816,288 at 7.25 and zero at density 0. The CLI rejected four invalid requests without creating projects. Added `-ChartDensity` for the kit's character workflow. Moving the Studio controls earlier so later renderer changes can be evaluated from the editor. Preserve the existing game scripting assembly identity and scene output when lighting is unauthored.
- **04:32 UTC** · Six native tests passed for document settings, sessions, prefabs, expanded play populations and level preparation. Scene format 5 stores an optional `environment` block. Settings survive a paged save of 4,099 objects, alongside physics. Undo restores the original legacy scene byte for byte. Invalid lighting, a stale revision, writes during play and over-budget edits are rejected. The next step is to bind these values to Studio and Player.
- **04:39 UTC** · Connected both existing hosts to the shared environment function, including a revision-checked transient preview for the render queue. Central `StudioKit` build passed. The game scripting DLL retained SHA-256 `B236CFE12F1A3C2B3EB61B4EB55551967009F0C5EECE45C62D29B3C5CDDE15B5`. The Player executable rendered Meridian at 1280 × 720, 8 frames, hardware ray queries with zero validation errors. The [original](../out/Tests/RendererNight-1265303/player-authored-02/Original.png) and explicit defaults matched byte for byte. [Golden hour](../out/Tests/RendererNight-1265303/player-authored-02/Golden.png) and [dusk](../out/Tests/RendererNight-1265303/player-authored-02/Dusk.png) changed illumination and response. Using `dotnet Cosmic.Player.dll` lost the display table path. Used the normal `Cosmic.Player.exe` instead.
- **04:45 UTC** · Studio now has a dockable [Lighting tab](../out/Tests/RendererNight-1265303/lighting-auto-02/Studio/Reopened.png) with sun aiming, three presets, linear-light tints, exposure, four tone curves and lens controls. Releasing a drag commits one edit. Escape cancels, a stale preview cannot overwrite a newer revision and the unsaved-changes guard remains in force. The Meridian Game view reopened the saved edit and matched Player on all 921,600 RGB pixels in both [raster](../out/Tests/RendererNight-1265303/lighting-raster-02/Match.json) and [hardware GI](../out/Tests/RendererNight-1265303/lighting-auto-02/Match.json) tests. Added these comparisons to the existing Views verification group.
