# GPU particles

Attach a seeded effect to any scene object, including an empty transform. Each emitter makes camera-facing discs or streaks inside the lit camera image. Use several child objects for layered effects. The same saved component works in Studio, prefabs, levels, exported games and the native renderer.

## Make an effect in Studio

1. Select the object in Edit mode. Choose **Add Component → GPU particles**. Adding it creates the default orange stream. Frame the object in a lit Scene view or a Game camera.
2. Open **Configure…**. Change the spawn box, local velocity, acceleration, color or size. Use **Play**, **Pause** and **Restart** at the top to inspect motion. Enter a **Preview tick** and choose **Seek** to inspect a particular moment, even on a stopped emitter. The preview clock samples the draft at about 20 updates per second.
3. Set **Initial playback** and **Initial age** separately. Those values determine the saved starting state. Scrubbing leaves them alone. **Apply** makes one undoable change. **Cancel** or Escape leaves the previous settings intact. Use the component menu to remove the emitter.
4. Save the scene and enter Play. Check the effect at the game's actual exposure. Play uses the fixed simulation clock. Stopping Play restores the authored component. Export the game normally. The standard renderer contains the shaders and needs no particle texture or extra asset bundle.

For a **one-shot flash**, set Rate to 0, Burst to 40, Lifetime to 24 and Velocity spread to 5. Set both acceleration and base speed to zero. The initial burst expands for 0.2 seconds. Set the initial playback to Stopped and call `RestartParticles()` when the flash should begin.

For **falling streaks**, try half size (4, 0, 4), speed (0, −8, 0), zero acceleration, Rate 500, Lifetime 120, Warmup 120 and Velocity stretch 0.05. Set both radii to 0.005. The streak length at full transverse speed is 0.4 m plus the disc diameter. A one-second warmup starts the continuous stream already populated.

If nothing appears, check playback, delay, duration, age, object visibility and camera clipping. A burst can finish before the saved initial age. Preview in **Lit** with all light sources included. Lighting isolation and diagnostic views omit particles. Set opacity above zero and adjust RGB for the camera exposure. Bright daylight can overwhelm a faint additive sprite.

## Timing, units and defaults

Time uses **120 ticks per second**. A stream emits at age zero and then every `120 / Rate` ticks, retaining fractional birth times. Burst adds its particles once at age zero. A finite stream stops spawning at Duration. A sprite retires exactly at Lifetime. Particles already born can outlive Duration. The emitter remains available for an explicit restart after its last sprite dies.

Construct `new ParticleEmitter()` in C# or `cosmic::ParticleEmitter{}` in C++. A zero-initialized C# `default(ParticleEmitter)` has no lifetime or births and fails validation.

| C# property | Default | Meaning and accepted values |
| --- | --- | --- |
| `Seed` | 1 | Unsigned 32-bit seed, including zero. Give copies different seeds for independent patterns. |
| `Rate`, `Burst` | 60, 0 | Whole births per second and extra births at activation. Each can be 0 to 262,144. At least one must be positive and the combined budget must fit. |
| `Lifetime` | 120 | 1 to 432,000 ticks per particle, up to one hour. |
| `Duration` | 0 | Unsigned 32-bit tick count. Zero means continuous. |
| `Delay`, `Warmup` | 0, 0 | Unsigned 32-bit ticks to wait or simulate in advance. At most one may be positive. |
| `Extent` | (0, 0, 0) | Uniform box half dimensions. Each axis is 0 to 1,000,000 local metres. Zero on all axes emits from a point. |
| `Velocity` | (0, 2, 0) | Local m/s per axis, −100,000 to 100,000. |
| `Acceleration` | (0, −2, 0) | Local m/s² per axis, −100,000 to 100,000. |
| `Spread`, `Drag` | 1, 0 | Random velocity uniform inside a sphere of radius 0 to 100,000 m/s. Linear drag coefficient 0 to 1,000 per second. |
| `Radius`, `EndRadius` | 0.04, 0.01 | Start and end radii in world metres. Each is 0 to 100,000. At least one must be positive. |
| `Color`, `EndColor` | (1800, 680, 80, 1), (800, 60, 8, 0) | Linear RGB from 0 to 100,000 cd/m² per channel, then opacity from 0 to 1. |
| `Additive` | true | Adds light to the image. False gives a tinted particle that also attenuates the background. |
| `Edge` | 0.6 | Soft outer fraction of the radius, 0 to 1. Edges retain screen-space antialiasing. |
| `Fade` | 0.08 | Surface intersection fade in world metres, 0 to 100,000. Zero disables the soft transition. Opaque geometry still occludes the sprite. |
| `Stretch` | 0 | 0 to 10 seconds of projected velocity extending behind each particle. |

All scalar and vector components must be finite. Radius, RGB and opacity interpolate linearly over lifetime. The entire field follows its owner and ancestors, including already emitted particles. Object scale affects the local spawn box, velocity and acceleration. Radius and surface fade stay in world units. The GPU solves constant acceleration with linear drag from the birth time of each particle. A setting change re-evaluates the living field immediately.

`ParticleState` pairs those settings with `Playback` and `Age`. The defaults are Playing and 0 ticks. Paused keeps a visible sample. Stopped hides all particles and requires age zero. Age is an unsigned 64-bit count and saturates at its maximum. The level clock drives playing emitters. A pooled activation starts from its authored age, including emitters on children. Gameplay overrides are disposable when the instance returns to its pool.

## Script an effect

Expose an object reference and assign the target in the Inspector. This example creates or replaces a burst at the first fixed tick and restarts it every second.

```csharp
using Cosmic;

[Script(2801)]
public sealed class Pulse : Behaviour
{
    [Expose(1)] public ObjectReference Target;

    public override void FixedUpdate(ScriptContext item)
    {
        if (item.Time.Tick % ParticleEmitter.TicksPerSecond != 1) return;
        var source = item.Scene.Get(Target.Id);
        if (item.Time.Tick == 1)
            source.SetParticles(new ParticleEmitter {
                Rate = 0, Burst = 36, Lifetime = 48, Spread = 3,
                Velocity = new(0, 0, 0), Acceleration = new(0, 0, 0)
            }, restart: true);
        else
            source.RestartParticles();
    }
}
```

- Find emitters with `item.Scene.Query(SceneParts.Particles)`. Add `| SceneParts.Visible` to require visible objects. Use `source.Particles` to read the nullable committed state at callback entry. Commands stage in order. Read their result in the next callback after publication.
- `SetParticles(emitter)` creates a component or preserves the existing clock and playback while editing settings. Use `restart: true` to start again. `SetParticleState(new ParticleState(emitter, ParticlePlayback.Paused, 60))` seeks and holds at half a second.
- `PauseParticles()` holds the current sample. `PlayParticles()` resumes from pause or starts a stopped effect. `StopParticles()` hides and resets. `RestartParticles()` returns to age zero and plays. These controls require a component. `ClearParticles()` removes it.
- `Project.Find(id).Particles` captures the component at the same instant as its owner's transform and other settings. Use `new NewObject("Beacon") { Particles = new ParticleState(new ParticleEmitter()) }` in `Project.CreateBatch` to create the full object in one transaction. Studio also tracks the component when comparing prefab overrides and restoring a deleted member.
- In an authoring tool use `Project.ReadParticles(revision, id)`, `Project.CheckParticles(revision, id, state)` and `Project.SetParticles(revision, id, emitter, playback, age)`. Check returns the resulting aggregate peak without an edit. Pass a null emitter to Set to remove the component. Use the current revision for each edit.

Scene format 8 and prefab format 5 carry the optional `particles` object. An absent component does not force the new format. Field names follow the table in lower camel case. Vectors are numeric arrays. Playback is `"playing"`, `"paused"` or `"stopped"`. The writer omits zero age and writes a nonzero `age` as a decimal string. Unspecified fields take their defaults. Unknown, repeated or invalid fields fail validation. Builds that support this workflow report the `gpu-particles` capability. Use a matching Player and engine library.

## Submit directly from C++

The renderer accepts a borrowed span of `cosmic::ParticleSource` on each `cosmic::View`. Submit through the scene rendering path with camera depth. Keep the span alive through the submission. Use `RenderAssets::particles()` after publishing a scene, or supply your own array.

```cpp
#include <Renderer/Renderer.hpp>
#include <array>

void draw(cosmic::Renderer& renderer, cosmic::RenderScene& scene,
          cosmic::View view, const glm::mat4& world, uint64_t tick) {
    std::array<cosmic::ParticleSource, 1> effects{};
    auto& effect = effects.front();
    effect.world = world;
    effect.ticks = tick;
    effect.emitter.rate = 240;
    effect.emitter.lifetime = 60;
    effect.emitter.extent = {0.25f, 0, 0.25f};
    view.particles = effects;
    renderer.render(view, scene);
}
```

Use a finite affine transform with each entry bounded in magnitude by 10¹². The optional `objectId` identifies an owner for tools. Setting `visible` to false skips active particles while retaining capacity. Advance `ticks` from game time and reuse the same tick for each camera. Pausing, seeking and recreating a renderer need only the settings, transform and tick. A custom scene shader must provide the standard camera color and axial depth in metres in its alpha channel.

## Capacity and GPU cost

A scene or directly supplied view accepts up to **4,096 emitters** and **262,144 reserved particles**. For one emitter the charge is

```text
span = Duration == 0 ? Lifetime : min(Duration, Lifetime)
Capacity = Burst + ceil(span * Rate / 120)
```

The default costs 60 slots. The flash above costs 40 and the falling streaks cost 500. The Inspector reports the proposed authored peak. A Play or export plan also counts reserved pool copies and all children. A temporary pooled override reserves at least the authored capacity so the original can always be restored. Stopping, hiding, adding a delay or waiting for expiry does not free capacity. Invalid or oversized settings are rejected before publication. Reduce rate, lifetime, burst or pool size and retry.

CPU scheduling determines the live range in constant time per emitter. The CPU uploads one 192-byte record per active emitter. The Vulkan compute shader runs one thread per live particle in groups of 64, looks up the emitter by binary search, and writes one 64-byte sprite. One instanced draw uses four vertices per live sprite. Overdraw scales with projected sprite area and overlap. Active offscreen particles still pay compute and vertex cost. Hidden, delayed and expired sources contribute no sprites. A camera with sources still clears a layer and runs a full-screen resolve even when no sprites are alive.

Each camera has two frame slots. Each slot allocates the following resources on the particle path.

| Resource | Cost per slot |
| --- | --- |
| Emitter storage | 192 bytes times the source count rounded up to a power of two, at most 768 KiB. |
| Sprite storage | 64 bytes times the summed capacity rounded up to a power of two, at most 16 MiB. |
| Two color targets | Both use the camera's output resolution and format. Together they require 16 bytes per pixel with RGBA16F or 32 with RGBA32F before allocation padding or memory reuse. At 1920 × 1080 that is about 31.6 or 63.3 MiB. |

Buffers grow after the slot's fence completes and retain their peak until the camera targets are released. Adding the first or removing the last source changes the render graph and can stall while targets are replaced. Prefer Stop and Restart for effects used often. An empty source span omits all three passes. Inspect `particleEmitters` and `particleSprites` in renderer buffer statistics and the **Particle radiance** and **Scene with particles** targets in memory reports.

## Rendering limits

The effect uses opaque scene depth for clipping and soft intersections. Tinted sprites mix by optical depth within a pixel. Additive sprites contribute emission. This order-independent approximation treats overlapping sprites as a homogeneous mixture. It cannot reproduce exact depth ordering. Very bright, dense fields can lose precision on 16-bit color targets.

Particles are drawn after temporal antialiasing or path accumulation and before camera optics and game UI. They keep the underlying scene depth. Lens effects and depth-based postprocessing therefore see the original depth. Normal camera captures include particles. The raw path reference from `saveReferenceEXR` excludes them. They emit no scene lighting, reflections or shadows.

This component covers local-space procedural billboards. It has no texture atlas, collision response, detached world-space trails, persistent ribbons or per-particle picking. Use gameplay logic or physics for authoritative events. Headless runs validate and advance settings and clocks without dispatching shaders. Repeating the same inputs reproduces birth identities and timing. Pixel values can vary across hardware, formats and drivers.

## Verify the workflow

In a configured Release test build, run `ctest --test-dir <build> -C Release --output-on-failure -R "^content\.particle"`. The schedule check covers fractional emission, long clocks, validation, history and pooled activation. The offscreen Vulkan check measures rendered motion, expiry, depth, camera isolation, deterministic replay, capacity limits and recovery from invalid input.

On Windows, run the matching `Cosmic.OrbitChecks` with `--particles <fresh-output-directory>`. The check creates a new game with no imported models, exercises Inspector edits, prefab recovery and a C# behaviour, exports the game and checks captured Player pixels and headless replay separately.
