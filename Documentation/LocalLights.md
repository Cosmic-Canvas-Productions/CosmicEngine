# Local lights in a game

The standard renderer handles [mesh emitters](Transport.md#mesh-lights), spherical, point, spot and directional sources. The default `LocalLights::Mixed` pipeline can combine them. Each page of the light grid stores up to 64 sources. The engine adds pages automatically and preserves the source order across pages. `RendererInfo::maxLightSources` reports the limit imposed by device storage ranges for the selected renderer. Select `LocalLights::Meshes` or `LocalLights::Spheres` on the geometry for a project that only uses that family. The renderer rejects a light of the wrong family before submission.

![The courtyard with uplights on the columns and two beams across the garden](Sponza-Evening.png)

## Try it in Sponza

Launch [the evening study](../Evening.cmd) after a [Release build](../README.md#build-on-windows). Use right mouse to look around and WASD with Q and E to move. K turns the camera-mounted light on and off in a `--spot` or `--flashlight` scene. The inset sees the same lighting as the primary camera. The light stays attached to the primary camera.

```powershell
$app = ".\out\Build\win-x64\Desktop\Release\CosmicSandbox.exe"
& $app --lighting night --lamp-scale .25 --fog .004 --flashlight 1700 --wet .72 --puddles .88
& $app --lighting blue --fog .006 --spot 1820 -12.7 3.92 1.28 -14.97 2.43 0 10 23 2880
```

Each `--spot` takes luminous flux in lumens, the three world coordinates of the source, the three coordinates of the point it faces, inner and outer **half** angles in degrees, then color temperature in kelvin. Repeat it to add more sources. The showcase sets the range to 30 m and the emitter radius to 44 mm. With fixed spots alone it starts switched off at a setting of 1700 lumens. The flashlight uses 10° and 24°, 4400 K, 28 m and 23 mm. The `--lamp-scale` setting applies only to the original fixtures.

## C++ example

```cpp
#include <Renderer/Lighting.hpp>

const glm::vec3 origin{1, 3.1f, 0}, target{0, .8f, -2};
const cosmic::SpotCone beam{target-origin, glm::radians(10.f), glm::radians(24.f)};
std::array lamps{
    cosmic::spotLight(origin, beam, 1700.f, cosmic::blackbody(4400), 25.f, .025f)
};
view.lighting.points = lamps;
renderer.render(view, *world);
```

Keep the light and triangle spans alive through the call. To combine with `MeshLights`, append the analytic sources to its `sources` vector before calling `bind`. Rebuild the mesh sources after editing the emitting objects. Use the same light list for each view in a camera group.

For a light specified directly in candela, set the `intensity` and `spot` members of a spherical `PointLight`. Its peak intensity is linear Rec.709 RGB. `SpotCone::direction` points outward. The C++ API uses radians. The inner angle must be nonnegative and strictly smaller than the outer angle, which can reach π/2. Omitting both angles gives ordinary spherical emission. `spotLight` requires a nonempty cone and normalizes the light color to unit luminance before multiplying by the peak intensity.

## Moving a light

Set `lamps[0].moving = true` **before the first frame**, then update its position or aim between frames. Keep the order and identity of the sources stable. This works for spherical and conical analytic sources. The camera light in [the sample](../Samples/Renderer/Main.cpp) uses this path. A moving source has a fixed position in the sampling sequence, including when it leaves the receiver's range.

Rigs that span more than one page reuse history when the sources stay fixed. Moving any of their sources restarts indirect lighting. For a single page of finite sources, the renderer tracks steps up to the smaller of 0.75 m and one eighth of the range. For a cone, the distance between consecutive unit direction vectors must be at most 0.16 and at most 0.4 times the outer half angle in radians. A larger step, a change to the source radius, power or shape, or adding or removing a source restarts indirect lighting. A change to a fixed source also restarts it. `View::resetTransport` forces a restart. The progressive path tracer always invalidates its accumulation when the light moves.

The [surface cache](../Engine/Renderer/Vulkan/SurfaceCache.cpp) tests the previous **and** current light volumes. A receiver leaving the beam needs to lose its old light. If the light is the only change and the camera and cache agree on the old lighting, the GPU tests each fixed receiver against both beams. It can reuse the complete surface map. A cut or a different camera history disables that refinement. If geometry moves too, the CPU selects candidate groups and the GPU can refine the set when replaying visibility. Deformation and changes in material residency require their own updates.

Put the stationary lamps first, then append lights marked `moving`. The renderer preserves source order. It can save the irradiance and random stream immediately before the first moving light in a 16-byte record per receiver. When only local lights move, it resumes from that point, including any fixed lamps later in the list. `sceneStats().reusedLightCount` reports how many leading lamps it skipped. A change to the sun, geometry or resident textures records fresh values on the affected receivers.

In scenes with deformable meshes the renderer gives priority to visibility links. With up to 31 lamps and only moving analytic lights after the fixed ones, it can also save the leading sum. This requires enough remaining chart space and no application allocation ceiling. The [first held frame](Transport.md#local-emitters-on-moving-charts) finishes the last pose. Later beam updates can reuse the fixed lights until something else changes. The [lighting tests](../Tests/Pressure.cpp) cover both tracing paths, mixed light order, allocation limits and animation restart.

The renderer uses this optional array only when it fits alongside all existing surface records. If the application allocation ceiling refuses it, the light update proceeds without it. The [64-light test](../Tests/Spotlights.cpp) checks identical direct illumination with both configurations. See the [measured cost](RendererEvidence.md#software-ray-tracing) on the Sponza night tour.

Software ray tracing uses a [separate compute pass](../Engine/Renderer/Standard/SelectReceivers.slang) to append affected samples for a pure light update. Each camera slot reserves at most one 32-bit code per texel and a 16-byte count entry when it needs this pass. A second view reading the same result needs no extra queue. If the storage range is too small, the renderer uses CPU group selection. [Software validation and timings](RendererEvidence.md#software-ray-tracing) cover the moving flashlight.

`renderer.sceneStats().relitLights` counts sources tracked during this cache update. `receiverLightCulling` indicates that the GPU can skip unaffected samples. `capturedTexels` counts candidates scheduled before the GPU test. When only a lamp moves, this can equal the full population while very few samples need shading. The renderer limits the memory of bounced light, reduces direct history in the affected footprints and updates every volumetric probe. Several large lights or animated foliage can still be expensive.

## Photometry

The profile uses the [Khronos inner and outer cone convention and squared cosine ramp](https://github.com/KhronosGroup/glTF/blob/main/extensions/2.0/Khronos/KHR_lights_punctual/README.md#inner-and-outer-cone-angles). Let `a = 1 − cos(inner)`, `b = 1 − cos(outer)` and `h = 1 − cos(angle to axis)`. The emitted intensity relative to the peak is `saturate((b − h) / (b − a))²`. Cosmic evaluates `h` as half the squared chord of the two unit vectors to retain precision for narrow beams.

Integrating over solid angle gives `2π (a + (b − a) / 3)` steradians. Dividing the input lumens by that integral gives peak candela. Narrowing a beam of fixed flux raises the peak. For nonzero source radii the range fade starts at 80% of the specified distance and reaches zero at the limit. A point or spot with zero radius follows inverse-square decay. A finite cutoff adds a factor of `max(0, 1 − (distance/range)⁴)`. Range zero disables the cutoff. The flux calculation precedes that fade.

The finite emitter has directional radiance `I f(direction) / (π r²)`. [Surface lighting](../Engine/Renderer/Standard/SurfaceLighting.slang), [volume scattering](../Engine/Renderer/Scattering.slang), direct raster illumination and both path-tracing backends evaluate the profile for the sampled direction. Source selection [allows for the edge of the disk](../Engine/Renderer/Emitters.slang) even when its center is outside the cone. The emitter has no visible mesh. Add a fixture separately if the player can see it. The raster fallback estimates local occlusion from probes when voxel lighting is enabled. The spot profile is rotationally symmetric. Arbitrary measured photometric distributions remain future work.

## Shadows from spherical lamps

The radius of a `PointLight` controls the angular size of the source. When the entire lamp is above a diffuse surface, changing the radius at fixed candela leaves its unoccluded irradiance unchanged. The shadow softens as the lamp grows. A light whose center is below the horizon can still illuminate a surface through its upper rim.

For a fully visible sphere, [the real-time sampler](../Engine/Renderer/Emitters.slang) projects the lamp's silhouette onto the receiver, draws a point uniformly in this ellipse, and lifts it to the unit hemisphere. This gives each ray the correct cosine weight. Each shadow ray ends on the near side of the sphere in its own direction. A blocker next to the rim can lie beyond the nearest point of the lamp. Partly visible lamps and spotlights integrate individual directions.

[The aperture test](../Tests/Spotlights.cpp) compares a square opening across a large sphere with an independent screen integral. It also checks the light at grazing angles and an unobstructed tilted card under two source radii in both ray backends.

## Spherical reflections

The radius controls both shadow softness and the size of the reflected source. At distance `d` a sphere of radius `r` subtends a disk with half angle `asin(r/d)`. In real time the [GGX response](../Engine/Renderer/Microfacet.slang) averages the sharp reflection over this disk, with an elongated footprint at grazing angles. A polished material reflects the finite radiance of the source. Broad lobes retain the projected illuminance calibration. This also applies to the water coat.

On the traced real-time path, a separate sampled segment still tests visibility and fog. A partial blocker can dim the whole reflection instead of cutting its exact shape. Sources crossing the geometric or shading horizon, spotlights and thin sheets retain directional sampling on that path. Raster integrates the visible rim for a sphere crossing a horizon. Its voxel shadows still use probe interpolation and a center segment for small lamps. Use a path-traced still to inspect partial visibility, large nearby sources or grazing reflections.

The [highlight test](../Tests/NormalFrames.cpp) integrates 16,384 directions per reference point across two axes of the reflection. The raster and automatic paths cover metal and wet surfaces at three view angles and three angular radii. It checks the center peak separately from integrated absolute error across the profile.

The [path tracer](../Engine/Renderer/Transport.slang) evaluates individual directions explicitly. An analytic lamp has no triangles, so an ordinary continuation ray can never hit its surface. When the source spans a sharp reflection, the direct estimator pairs a uniform direction on the lamp with a second direction sampled from the distribution of visible GGX normals. Both proposals trace their own visibility, attenuation and beam profile. A direction outside the light contributes zero. If the lamp covers solid angle Ω and the reflection density at a direction is p, their weights relative to the old uniform estimator are `1/(1+(Ωp)²)` and `Ωp/(1+(Ωp)²)`. This works even at the last bounce. The test also measures a 49-pixel patch at 8 and 128 samples per pixel to catch noise and bias independently.

## Daylight sampling

The surface cache's direct pass normally traces one connection from each of two groups of lights in High. With adaptive sampling, after the first seven phases, it can use one connection if the estimated combined importance is below both 0.025% of solar illuminance and `0.003 π / exposure`. A tracked light that moved since the previous view or a nearby mesh emitter keeps both groups. With the sun off, the threshold is zero.

[Source selection](../Engine/Renderer/LightSampling.slang) still visits both groups. If their weights sum to A and B, choose the first with probability A / (A + B). A light with weight w in that group is selected with total probability w / (A + B). Its contribution is scaled by (A + B) / w. This saves a visibility ray where two lamps would otherwise be sampled. It can add noise to a dim reflection. Use `--sampling fixed` in the sandbox to compare against fixed direct and indirect budgets.

## Verification

The scene, spotlight, panel and normal tests run without Sponza. The moving-light and HDR sequence tests use the supplied FBX.

```powershell
ctest --test-dir out/Build/win-x64/Desktop -C Release -R '^renderer\.(scene|spotlights|stationary|emitters\.near|normals|mobile\..*|software\..*|temporal\.hdr)$' -V
```

* [Numerical integration](../Tests/RenderScene.cpp) spans beams from 0.00055° to 90° outer half angle. The largest relative flux error was 2.31 × 10⁻⁷ or less in the Release test.
* [Offscreen tests](../Tests/Spotlights.cpp) compare the same card under a cone and an isotropic light of equal peak intensity. An independent double-precision angular model predicts the ratio. Across forward, G-buffer, hardware visibility with cached GI, software visibility and both 48-sample reference renders, the largest normalized error was 0.038%. The test found no energy beyond its outer margin or behind the source. It uses a 1 mm radius to approximate a point. The reference tests stop at the first scattering event.
* [Local and full refreshes](../Tests/CompareRefresh.cmake) compare every linear HDR frame of four moving-light sequences. They include software traversal, fog, rigid motion and fabric motion. [The synthetic card](../Tests/Spotlights.cpp) checks continuity while moving and after a hold, a turn away and a switch to progressive path tracing.
* [The moving-beam check](../Tests/CompareFlashlight.cmake) compares a 48-frame interactive sequence against the last camera held still for 512 samples. A wider study used the same conditions at ten points across all five shots in the tour. The metric averages `abs(log2((Y + 0.002) / (Yref + 0.002)))` in scene-linear luminance. The baseline is the earlier renderer that reset transport at every step. The five additional frames were held out until after filter tuning.

| Tour frame numbers at 30 Hz | Mean error in stops, reset → tracked | Pixels over one stop away |
| --- | ---: | ---: |
| 80, 260, 440, 620, 800 | 0.2400 → 0.1590 | 1.76% → 1.02% |
| 150, 305, 488, 675, 844 | 0.2247 → 0.1567 | 1.41% → 0.89% |

These first measurements used 641 × 361, High, 2,650 lumens and wet stone at night. Lower log error hid lost energy in highlights. The mean of the ten ratios of total image luminance to the reference fell from 0.996 to 0.911. With the [near-light and history changes](#bright-sources-in-motion) that ratio recovered to 0.974. The mean log error fell from 0.158 to 0.155 stops and normalized absolute luminance error fell from 14.0% to 10.5%. All measurements above predate the change to tangent-space conventions.

## Bright sources in motion

A wall approaching an emitter can see a large solid angle through a tiny area. A uniform area sample can miss that patch or give it an enormous weight. Within 1.25 source radii of a bound mesh, [the ray paths](../Engine/Renderer/NearEmitters.slang) instead integrate incident directions. They use the actual first opaque hit, reject the back of the light, transmit through panes and apply the finite range and medium. The scattering distribution can cover multiple fixtures with a single set of directions. Diffuse receivers use cosine sampling. At nonterminal path vertices the reference renderer still combines area and scattering proposals with multiple importance sampling.

For one nearby source of up to twelve triangles the interactive ray paths can [sample the visible angular extent of the fixture](../Engine/Renderer/AngularEmitter.slang). A receiver facing a strip light often sees only a tiny fraction of the sphere that bounds it. The renderer chooses a triangle by its front-facing solid angle, then draws a uniform direction on its spherical triangle. A visibility ray to that specific patch checks other parts of the fixture, opaque blockers and transparent panes. For glossy materials and water the renderer balances those samples against samples from the scattering distribution. Direct cache capture uses this angular proposal independently for each eligible source. Large apparent angles (two steradians or more) keep the directional estimator, which is stable right up to a panel seam.

`Geometry::angularEmitters` is a pipeline hint. Set it to false if there are no compact lights to save registers. A small fixture added later still receives directional sampling. The standard model constructor infers this hint from the available material and mesh sections. In Sponza the glass and bulb share one light, so their combined triangle count determines eligibility. Reference lighting retains independent area and scattering estimators.

In the raster fallback, [spherical integration](../Engine/Renderer/EmitterProjection.slang) handles broad response near smaller meshes. A narrow reflection can fit between quadrature points. The glossy term therefore also samples visible microfacet normals. For larger sources, a [hierarchy over the emitting triangles](../Engine/Renderer/EmitterProjection.cpp) accelerates ray intersections with the lamp itself.

With the voxel field enabled, raster surfaces and fog also use [world-space lamp visibility](../Engine/Renderer/Standard/LampVisibility.slang). Each probe tests the segment to each nearby source, including lamps outside the camera frustum. The result is a pair of 32-bit masks. The renderer rejects lights hidden at every contributing probe, then weights the remaining lights by visibility at the surrounding probes. A mesh emitter gets one cell of extra space at the end of the segment to reduce self-shadowing. The `--debug lamps` diagnostic keeps the unoccluded integration experiment available.

Where the masks disagree, raster surfaces can refine up to four point or spot shadows per pixel. Each refinement follows one segment toward a small lamp through the denser 128³ occupancy grid. The correction fades near full visibility, full shadow and large source radii. Fog and mesh emitters keep probe interpolation. Sub-voxel blockers, narrow gaps and the exact penumbra of an area light still benefit from traced visibility.

The [shadow test](../Tests/Pressure.cpp) places a black screen behind the camera halfway to a 1 mm source. It moves the edge to five positions and checks the projected visibility against the same receiver without a blocker. An edge width of one pixel corresponds to a single half-lit pixel per scanline, using the sum of `4v(1−v)` for normalized visibility `v`.

* The [panel test](../Tests/NearEmitters.cpp) compares a wall from 1 to 191 mm from a rectangular emitter against its analytic projected irradiance. A tilted smooth conductor should reflect unit radiance toward the camera. It exercises front and back faces, zero power, source 64, two traversal backends and raster panels of 128 and 1,152 triangles. A second check narrows the source to 23.4 mm, measuring 9,728 wall pixels individually for both windings. In the [run after the normal fix](../build/mirror112.log), integrated energy stayed within 0.8% of the targets.
* During motion, [temporal AA](../Engine/Renderer/TemporalAA.slang) gives less weight to bilinear history taps that disagree with the current highlight. The [HDR sequence test](../Tests/CompareTemporal.cmake) measures frame-to-frame changes in the error relative to a 4 × 4 box average rendered at four times the width and height. On two clips starting at frames 247 and 791, mean absolute energy error fell from 15.74% to 3.92% and from 11.66% to 4.55%. The [sequence results](../build/video111.log) include a separate software GI failure.
* The [moving-beam comparison](../Tests/TrackingChecks.cpp) now checks the peak and integrated luminance separately. At frame 488 the peak matched the path-traced 32.61 and total energy reached 99.1%. At frame 675 the image also reached 99.2% but a tiny source peaked at 3.14 against 8.45. Subpixel visibility remains a limitation.

## Cost of a moving light

Two 915-frame runs per setting followed the same Sponza tour at 1920 × 1080 High on the RTX 5070 Ti. The second pass reversed the order. The table covers 1,804 steady frames per row. The total is the interval from simulation through the end of immediate presentation. CPU work overlaps GPU execution.

| Mode | CPU surface preparation, median | GPU capture, median | GPU frame, median | Total, median / p95 |
| --- | ---: | ---: | ---: | ---: |
| [Reset each frame](../build/pb108Reset1.csv) | 0.03 ms | 8.87 ms | 19.62 ms | 21.22 / 23.16 ms |
| [Track with a full refresh](../build/pb108Dense1.csv) | 0.19 ms | 8.97 ms | 20.04 ms | 21.78 / 23.67 ms |
| [Cull groups on the CPU and receivers on the GPU](../build/pb108Tracked1.csv) | 1.56 ms | 1.50 ms | 12.75 ms | 15.89 / 18.50 ms |
| [Reuse the complete map](../build/pf110Tracked1.csv) | 0.043 ms | 1.60 ms | 12.56 ms | 14.05 / 16.38 ms |
| [Reset, with fog](../build/pb108FogReset1.csv) | 0.04 ms | 9.05 ms | 21.05 ms | 22.67 / 24.62 ms |
| [Cull groups and receivers, with fog](../build/pb108FogTracked1.csv) | 1.57 ms | 1.64 ms | 13.54 ms | 16.67 / 19.88 ms |
| [Reuse the complete map, with fog](../build/pf110FogTracked1.csv) | 0.047 ms | 1.64 ms | 13.96 ms | 15.57 / 17.82 ms |

The test used `--benchmark --present immediate --tour --fps 30 --quality high --size 1920x1080 --frames 915 --first-frame 17 --lighting night --lamp-scale .12 --flashlight 2650 --wet .72 --puddles .88 --ev100 4.82` and a shared pipeline cache. The fog rows add `--fog .006`. The full refresh uses `--cache-update full`. These runs measure the moving-light changes before the near-field correction. With the correction, [one subsequent run](../build/pf111Tracked1.csv) measured a 13.93 ms GPU median and an 18.63 ms frame p95. A second run overlapped a build and is excluded from that comparison.
