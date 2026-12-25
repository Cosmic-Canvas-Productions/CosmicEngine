# Rendering a game

Studio's Game view and Player use the same camera selection, lighting resources and material budgets. The [native API](Renderer.md) also supports direct submission of camera groups, custom shader packs and a replacement display transform.

## Cameras

Use the camera component in the Inspector to edit projection and output. Distances are axial world units. The legacy defaults are perspective, a 0.05 near plane, a 150 far plane and full-screen output. Pick near and far distances appropriate to the level. Raising the near plane improves depth precision on large forward-rendered scenes. Keep far greater than near. Only parallel cameras allow zero near distance.

A positive **Orthographic height** gives a parallel camera that spans that height in world units. Zero selects perspective. **Aspect ratio** zero uses the destination shape. A positive authored aspect preserves the whole image by showing additional space on the unconstrained axis. A newly generated model preview fits the model bounds and derives its clipping distances from the scene scale. Full-scene glTF import keeps orthographic magnitudes, perspective FOV, explicit clip planes and authored aspect. If the glTF perspective camera omits a far plane, the importer fits a finite one to the scene.

| Output | Behaviour |
| --- | --- |
| Primary | Highest priority visible primary wins. The smaller object ID breaks a tie. |
| Automatic | The first visible authored automatic camera supplies the fallback in document order. Pool instances must explicitly opt into gameplay output. |
| Overlay | Drawn over the primary in ascending priority and ID order. The topmost covering view receives a pick. |
| Disabled | Stays in the document and can be previewed. |

The viewport is a normalized rectangle measured from the top left. For two equal players set the primary width to 0.5 and give an overlay X and width of 0.5. For a minimap give the overlay a small corner rectangle and a positive orthographic height. Keep a primary or automatic camera visible. Each view needs at least one output pixel. The host supports up to 255 additional views on one display. GPU memory and rendering work increase with the views actually used.

C# can change a camera while a game runs. The following example assumes a script context named `item` and an exposed object reference named `Main`.

```csharp
var camera = item.Scene.Get(Main.Id);
if (camera.Camera is { } lens)
{
    camera.SetCamera(1f, lens with {
        Output = CameraOutput.Primary, Priority = 20,
        NearClip = .1f, FarClip = 2500f, Width = .5f
    });
}
```

The first argument is vertical FOV in radians. The single-argument overload preserves the current projection and output. Native callers can populate `View` from `CameraPose` with `setCamera`. Camera histories are independent. Lighting, fog and the transport reset belong to the shared scene. Camera changes, lens projection changes, cuts and target changes invalidate incompatible history.

## Lighting and texture budgets

Open **Sun & sky** to edit the following settings.

* **Sky & indirect light** accepts a 2:1 Radiance HDR under the panorama model. Studio bakes diffuse irradiance and glossy reflections and stores an immutable `Skies/<id>.cibl` under the project's asset directory. Rotate the panorama in degrees. Switching to atmosphere keeps the panorama selection. Clear it to restore uniform lighting. For a native project use `BakeEnvironment input.hdr output.cibl` or link `Cosmic::Panorama`. The optional `--separate-sun` limits extreme luminance when an independent directional light represents the disk.
* **Lighting distances** sets camera-local radii for the raster sun map, voxel lighting and cloud shadows. Choose a radius that covers nearby gameplay while retaining detail. The sun fit keeps the depth of distant overhead casters. Snapped map origins reduce updates on small camera movements. Zero fits the sun and voxel fields to the scene and retains the legacy 512 m cloud region. Set secondary ray reach separately. Zero follows the greater of the far clip and 150 m. Fog radius is independent and can reach 1,000,000 m.
* **Texture streaming** controls the full-resolution color and surface mip budget in MiB, the per-frame promotion budget in KiB and the resident mip side in pixels. Zero uses an adaptive 256 MiB detail target, 2048 KiB per frame and a resident side of 128. The adaptive target expands when necessary for exact cutout and mesh light coverage, one active layer and one replacement. An explicit target is strict. A promotion budget must fit at least one full detail row. Resident tails and emission or occlusion arrays use separate storage. Player uses the entry level's policy throughout travel.

An imported mesh can contain multiple emitting materials. A mesh light groups the triangles for one emitting material on one instance and samples the actual source texture and vertex color. Repeated sections using the same material share a light. Explicit local lights and emitting groups share a limit of 64, including reserved and hidden capacity. Ambient self-emission and unlit surfaces can be visible without generating a mesh light.

## Level travel

Indexed levels can call `LevelView::prepare` between frames. Player offers 32 MiB per step. Texture arrays progress by complete rows, and meshes, chart buffers, software traversal data and pose data can cross step boundaries. Exact streamed coverage is populated before publication. Cancelling waits only for the candidate's outstanding copies. Early activation completes its remaining work. Calling `replace` publishes the new binding after validation.

The byte budget limits incoming data. It does not bound pipeline compilation, acceleration structure construction, source decoding, mip generation or GPU allocation time. A transfer needs enough space for its smallest aligned unit and enough device memory for the old and new bindings to overlap. A charted surface cache needs matching worker analysis to prefetch the complete binding. If analysis is unavailable, activation can finish synchronously after the texture transfers.

## Tracing

Choose **Ray tracing** in the Studio view menu, then **Path trace during Play** to trace live gameplay. On Player use `--rays auto|off|hardware|software`. `--raster` is the alternative spelling for off. Add `--path-trace` to request the reference integrator during gameplay or authored capture. Do not combine path tracing with raster-only operation, real-time volume GI or an explicit raster scale. A moving scene can restart progressive accumulation.

An explicit backend needs a compatible device, shaders and scene. Software tracing requires compute and a triangle hierarchy. Automatic render scale returns to native resolution when the selected renderer cannot use temporal AA. An explicit incompatible AA configuration fails with a diagnostic. Vulkan application metadata follows the application's chosen name.

## GPU particles

Attach a seeded local emitter to any object or submit a span through `View::particles`. The [GPU particles guide](Particles.md) covers Studio controls, scripting, native drawing, memory costs, depth and camera integration.

## Write a C# frame pass

Use a C# authoring tool referencing `Cosmic.dll`. This example leaves distant pixels alone and mixes the previous frame into nearby surfaces. The first sample uses the current image.

```csharp
using Cosmic;
using System.IO;

var pass = new FramePassBuilder();
var nearby = pass.Step(pass.Depth, pass.Constant(20f));
var amount = .25f * nearby * pass.HistoryValid;
var color = pass.Lerp(pass.Scene, pass.SampleHistory(pass.UV), amount);
File.WriteAllBytes("Trailing.cfx", pass.Compile(color));
```

In Studio open **Sun & sky → Camera → Frame pass → Import pass…** and select the file. Clear removes the binding. Save the scene and export normally. Studio copies validated programs to `Passes/<id>.cfx` and includes referenced passes and panoramas in the game's checked asset data. Native clients can load with `FrameProgram::load` and install a copy with `Renderer::setFrameProgram`. Pass a null pointer to clear it.

A single expression runs on each camera's linear image after lens processing and before the display transform, camera composition and UI. Linear scene and lens readbacks occur before the expression. Display captures include it. Its RGB result becomes that camera's next history. Alpha retains axial depth. On a cut or reset, history samples fall back to the current source and `HistoryValid` is zero. Intermediate accumulation samples also advance this history.

* `Scene`, `History`, `Sample(uv)` and `SampleHistory(uv)` return four channels. `Depth`, `NearClip` and `FarClip` broadcast world distances. UV has its origin at the top left. `Texel` supplies inverse image size.
* Arithmetic, min, max, dot, absolute value, power, trigonometry, interpolation and threshold operations are available. `Seconds` and `DeltaSeconds` carry the view's timing inputs. The [builder](../Engine/Scripting/FramePassBuilder.cs) lists the available operations.
* Each program has 1–64 nodes. Inputs can only reference earlier operations in the same expression. The compiler shares repeated nodes and writes only dependencies of the chosen result. This format does not load executable code, external shader modules or arbitrary file references.
* This extension provides one programmable per-camera image pass. Replacing the complete render graph or scheduling arbitrary compute work still requires native development.

## Reproduce the checks

Run the following on a Release build containing the native tests. Set the build path to the configured graphics tree.

```powershell
$build = 'out/Build/win-x64/Desktop'
ctest --test-dir $build -C Release --output-on-failure -R '^renderer\.(headless|restart\.headless|scene|graph|standard)$'
ctest --test-dir $build -C Release --output-on-failure -R '^content\.(surface(-rays)?|panorama|residency|prefetch-(large|traced)|stream-(gpu|rays)|reload(-rays|-software)?)$'
```

For the Studio and installed game test, build the desktop hosts and managed tools with the matching Player. Run **Cosmic.OrbitChecks** with `--graphics-assembly <fresh-output-directory> off`, then repeat with separate output directories and `hardware` and `software` on a compatible machine. Set `COSMIC_CHECK_DESKTOP=separate` on Windows to use the private test desktop. The test creates a fresh project with a distant object, scripted camera priorities, two simultaneous projections, an asymmetric HDR and an authored C# depth effect. It checks both picks, the saved camera state, exported assets and display pixels from Studio and the installed game.

For texture reload diagnostics compare both frame slots after warming the same geometry motion with unchanged textures. The `--audit` argument to **CosmicContentRendererTests** logs per-resource frame buffers, including ray geometry, instance and scratch storage. The registered traced variants repeat four full patch and restore cycles and compare each slot to its corresponding motion baseline.
