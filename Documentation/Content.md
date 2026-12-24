# Imported content and live reload

Cosmic separates **authoring data** from **render resources**. A scene records objects, their stable mesh and material IDs, transforms, lights, cameras and attached script IDs. A library resolves those mesh and material IDs to geometry, textures and lighting charts. Replacing the art leaves the authored scene intact.

## Create and cook a project

Use `bin\CosmicImport.exe` from the extracted Windows SDK. In a source build the executable is under `out\Build\win-x64\Desktop\Release`. The C# kit keeps it in `bin\Cosmic.Tools\release`. It runs without a window or graphics device.

```powershell
$importer = '.\bin\CosmicImport.exe'
& $importer create .\Art\Desk.glb .\Workshop --size 512 --density 16
& $importer check .\Workshop\Game.library.json --details --repeat 2
& $importer cook .\Workshop\Game.library.json .\Workshop\Game.cpack
& $importer check .\Workshop\Game.cpack
```

Use a new folder for `create` and a new file for `cook`. Validate the exit code after each command in automation. The examples use your own input art.

| Output | Purpose |
| --- | --- |
| `Source/` | Copies of the actual glTF or GLB and the external resources required by the selection. |
| `Game.library.json` | Editable recipe with stable IDs, source selectors, slot order and cook settings. |
| `Game.scene.json` | Initial hierarchy, imported defaults and a fitted preview camera. Subsequent art reloads leave placements and script attachments alone. |
| `Game.cpack` | Optional standalone binary library with checked geometry, images, lighting charts and provenance. Supply the scene and any game scripts separately. |

Select a glTF scene with a zero-based `--scene` index. By default Cosmic uses the authored scene or the first available scene. With no scenes, the importer can open a resource-only model. Repeat `--mesh NAME` to select exact, unique mesh names. A named mesh with no instance in the chosen scene appears at identity. Only the selected instances and their ancestors enter the initial scene.

The importer stages a new project beside its destination and publishes it after all selected dependencies and the initial document pass validation. It does not modify the source. Keep related external resources below the model directory. Use local, forward-slash relative paths in the recipe. Network URLs, parent traversal, Windows device names and linked path components below the chosen project root are rejected. Work from a local folder you control.

### Add a model to an existing scene

Put the model and its buffers and images under the project's asset directory. Point `add` at the current recipe, the model relative to that recipe, and a fresh recipe in the same folder.

```powershell
& $importer add .\Workshop\Game.library.json 'Props/Lamp.gltf' .\Workshop\Room.library.json --mesh 'Lamp' --details
& $importer cook .\Workshop\Room.library.json .\Workshop\Room.cpack
```

Open the same scene with `Room.library.json` or `Room.cpack`. The new recipe inherits the original size, density and approximation policy. It keeps all existing IDs. Mesh and material IDs each advance from the highest ID of that kind. The two sources may share textures or use the same display names. An invalid selection, conflicting IDs, exhausted IDs or a bad dependency prevents publication. Choose a different new filename for another version.

Adding a library source makes its assets available for placement. It does not insert objects. In C# use `new NewObject("Desk lamp", ImportedMesh: id)` with `Project.CreateBatch`. In MCP use `scene_assets` to find the mesh ID, then supply an object such as `{"name":"Desk lamp","importedMesh":"14"}` in `scene_create_batch`. Replace 14 with the actual mesh ID. The engine resolves all default slots within the same revision check and undo operation. Explicit material overrides use `components.mesh`.

### Supported art

The current importer targets rigid meshes from [glTF 2.0](https://registry.khronos.org/glTF/specs/2.0/glTF-2.0.html). The implementation uses [cgltf](https://github.com/jkuhlmann/cgltf), [stb image and resize](https://github.com/nothings/stb) and [BLAKE3](https://github.com/BLAKE3-team/BLAKE3/tree/master/c). The engine build pins its inputs by hash.

- Triangle lists may be indexed or unindexed. Interleaved buffers, sparse accessors and normalized texture coordinates are supported. Missing normals produce independently shaded triangle corners. Degenerate geometry that needs a generated normal is rejected.
- The material path uses metallic-roughness, PNG or JPEG base color, roughness/metallic and tangent-space normal input. It filters base color in sRGB and data channels in linear space. Masked color uses coverage weighting. To avoid colored fringes in lower mip levels, import fills zero-alpha RGB from the closest nonzero-alpha texel along the repeating texture grid. It preserves alpha, visible RGB and the original source images. A completely transparent texture has no donor and stays unchanged. Forking from the cooked material includes this padding. Existing packs keep their pixels until rebuilt. Cosmic converts normal tilt to its own V convention. The standard renderer derives the shading frame. It does not retain an authored glTF tangent stream.
- Use UV set zero for these textures, repeat addressing and linear mipmapped sampling. Images can be external files, embedded views or supported base64 data URLs. All layers share a square resolution. Object names and file paths use UTF-8.
- Opaque surfaces and alpha masks are supported. Explicit `--approximate` on project creation allows reported compromises such as an alpha blend rendered as a decal, omitted vertex colors, emission or baked occlusion, and core material fallbacks. Read every warning before accepting a result. The option never enables unsupported required extensions, compression, skinning, morph targets, material texture transforms or alternate sampling modes.
- The ordinary project importer handles geometry, materials and punctual lights. Animation timelines, glTF cameras and arbitrary scene extras remain outside this path. Use the separate [character importer](Animation.md) for a skinned model and its clips.

### Imported lights

Import the complete active scene to keep its [KHR_lights_punctual](https://github.com/KhronosGroup/glTF/blob/main/extensions/2.0/Khronos/KHR_lights_punctual/README.md) rig. Point and spot nodes become editable local lights. The importer multiplies linear RGB by candela and preserves parent transforms and spot half angles. Local −Z aims the cone. Scaling a parent moves the light without rescaling its range or power. A glTF point has no physical radius, so the renderer uses its minimum of 1 mm. An omitted range maps to 100 km. An explicit range must lie between those limits.

- A new project with active lights starts with automatic exposure, zero sky light and its own directional light as the sun. With just local lights the sun is off. Black surroundings are expected for an isolated stage. Add sky light in **Tools → Scene lighting and exposure** for an outdoor fill. The engine has one sun. Multiple directional lights require `--approximate` to keep just the first in node order.
- A [reusable model](Models.md) carries the local lamps only. Placing it leaves the destination level’s sun, sky and exposure intact. A source with `"localLights": true` includes those nodes in future placements. Existing recipes without the field, named mesh selections and character imports retain their previous mesh selection behavior.
- Allow up to 64 combined local point, spot and emitting mesh lights in the view. Placing several copies counts each lamp separately. Select a light in the hierarchy and adjust its cone, intensity or radius in the Inspector.

### Surface models

The optional `surface` object on a recipe's **material binding** selects how the standard renderer uses its textures. Leaving it out gives a solid surface with full response to wet weather. This works with existing project models. In a source with several materials you can choose separately for each ID.

```json
{"id":"7","name":"Window","select":0,"surface":{"model":"glass","ior":1.52,"opticalDepth":0.12}}
```

| Model | Parameters and defaults | Texture use |
|---|---|---|
| `solid` | `wettable` 1, range 0–1 | Metallic-roughness. Water collects on eligible opaque surfaces only. |
| `glass` | `ior` 1.52, range 1–3. `opticalDepth` 0, range 0–10,000 | One smooth, parallel-sided pane with neutral absorption. The maps stay available for editing. No alpha cutoff. |
| `textile` | `transmission` 1, range 0–1 | Woven sheen and transmission. The metallic channel controls metal thread. |
| `foliage` | `thickness` 1, range 0–1 | Scales the thickness map in the metallic channel. Use the base alpha and cutoff for cutouts. |
| `emitter` | `nits` 1,000, range 0–100,000 | One-sided diffuse area light. The mean linear RGB base color tints a white source of the requested luminance in cd/m². No alpha cutoff. |

Optical depth is the product of absorption per metre and pane thickness in metres. A value of 0.693 attenuates a straight pass to about half its incident energy before interface reflection. Use a single sheet for a window. A closed mesh crosses multiple panes. Decals require the default profile. These settings are Cosmic recipe data and do not silently enable unsupported glTF extensions.

An emitting object occupies one of the 64 local light slots shared with points and spots. The renderer samples its actual world triangles. The source is uniform, so split differently colored sources into separate objects. Multiple emitting sections of one object combine by area. Doubling a panel's width doubles its total flux while maintaining surface brightness. The scene's **Emission** setting scales material luminance. Emission on a moving or skinned mesh rebuilds the triangle distribution when the source changes. Keep animated light meshes simple.

The pack writer retains formats 2 and 3 for default materials. Format 4 carries the model, weight, IOR and optical depth per physical layer. These values participate in layer sharing, reload and validation in both the eager and streamed readers.

### IDs, changes and recovery

A generated recipe uses a unique source name where possible. Unnamed or ambiguous resources use indices. Keep index-selected resources in stable order or update their selectors explicitly. New source names do not change authored IDs automatically. IDs are decimal strings in JSON. Do not recycle an ID for an unrelated asset.

Each mesh records its ordered default material IDs. The importer can match reordered primitives by material ID. Multiple uses of the same material keep occurrence order. Changes to primitive count or slot identity require an explicit recipe migration. Asset references in undo and redo must remain valid when replacing a catalog.

Each source has a BLAKE3 digest of the bytes read. The library fingerprint also includes relative paths and sizes. It describes the inputs, so it is distinct from a checksum of the cooked bytes. File zero is the recipe. The reverse dependency table answers queries about assets using a file. An object's references are a separate query. For example, an image can feed a material used by several meshes, and a scene instance can override a material.

A source reload hashes the selected files again, including files with unchanged lengths and timestamps. The previous accepted source revision allows reuse of geometry, filtered material channels and baked charts. The first open of a pack validates its own binary streams. Reopening a pack of the same size reads a 32-byte footer as a hint. If it matches, the loader hashes the entire body in bounded chunks and checks the footer again. Only an exact match to the previously verified pack allows sharing all its immutable data. Changed packs undergo the full structural checks. Packs are little-endian, versioned and checksummed. Keep the sources and recipe so you can recook when changing engine versions. Checksums detect corruption and do not authenticate a publisher.

Multi-source libraries can share identical converted streams while preserving independent IDs and references. `cookedBytes` counts all logical resources, `payloadBytes` counts each shared payload once, and `geometryStreams` and `pixelStreams` count the physical streams. The pack, CPU library and GPU upload share the same grouping. The pack file also carries metadata. `scene_asset_details` reports the owner ID as `storageOwner`. Always refer to an asset by its own ID in a scene. The owner can change on a later edit. When a shared texture diverges or merges, its layer layout changes and the player replaces the model. When the sharing stays the same, an edit can patch one physical layer for all its users.

On source reload, external images larger than 1 MiB with the same path, index and length can be hashed one chunk at a time. This limits temporary memory while checking the material. The engine reads the full image again only if needed for decoding and checks both digests. `hashOnlyBytes` counts that first pass within `bytesRead`. A changed image can contribute to both passes.

## Native integration

For headless tools link `Cosmic::Content` and include `<Content/Library.hpp>`. Keep one loader for a series of non-overlapping operations. A completed library is immutable and shareable. Accept a candidate only after validating the scene. The loader never changes the current session on its own.

```cpp
cosmic::content::Loader loader(4);
auto live = loader.open("Workshop/Game.library.json");
auto session = cosmic::scene::Session::load("Workshop/Game.scene.json");
session.setCatalog(session.revision(), live->catalog());

// Capture the edit revision on the owner thread.
auto expected = session.revision();
// This call may run on a worker with the captured library and a stop token.
auto candidate = loader.open("Workshop/Game.library.json", live);
// Back on the owner thread, an intervening edit rejects this commit.
session.setCatalog(expected, candidate->catalog());
live.swap(candidate);
```

The example also needs `<Scene/Session.hpp>`. Serialize access to the session. A pending load must have its own lifetime until the worker has finished. Hold a library reference while using its spans or pointers.

For a rendered project link `Cosmic::ContentRenderer` and include `<Content/RenderAssets.hpp>`. Create `RenderAssets` on the owner thread with the session, current edit revision and explicit recipe or pack path. Provide `assets.geometry()` to the standard renderer at startup. Call `assets.releaseUpload()` once the renderer has consumed it. Publish poses with `assets.publish()`, use `assets.target()` for the render scene and retrieve current lights after each publication.

Call `requestReload()` on the owner thread. Repeated requests cancel superseded work. At a fresh logical frame boundary call `poll(renderer)` before publishing. An empty result means no completion is available. The worker never touches gameplay state. A successful geometry replacement uses the poses current at installation. Reacquire borrowed scene references after every change.

To stage a different recipe or pack, use `requestLibrary(file)`. It runs the same layout, revision and upload checks. A successful request, even one whose pixels are unchanged, sets the source for later `requestReload()` calls. Failed, superseded or stale requests leave the accepted source in place. A switch from a pack to a source recipe rebuilds the source resources once. A pack checksum cannot establish that its contents came from the listed source files.

For offline comparisons, submit the request early and call `waitForReload(renderer,timeout)` on the owner thread before the chosen frame. A timeout returns no result and leaves the job pending. The timeout covers preparation. Installation runs on the caller and can take additional time. Check `pending()` and the result state before comparing captures. Use `poll()` in the interactive loop.

| Result | Application response |
| --- | --- |
| `Unchanged` | The accepted metadata may have changed. No GPU transfer was required. |
| `Patched` | Individual color or surface layers changed. Instance handles survive. Render the views again before using their results. |
| `Replaced` | A new model and target are active. Discard old instance handles, delayed picks and borrowed pointers. Plan for a blocking GPU installation. |
| `Stale` | The scene revision, play generation or catalog changed. Request again from the current state if appropriate. |
| `Failed` | Report the captured exception. Keep using the accepted revision. |

Device loss propagates to the host's recovery path. Incompatible live layout changes require reopening the project. During editing, an MCP server can accept a larger valid library via `scene_reload_assets` when every existing and historical reference still resolves. The player and server are independent processes.

A layer patch validates the complete batch and copies all input pixels into one temporary buffer before submitting. Uploads and drawing share a graphics queue. The next frame sees the new pixels. The application can release its input spans on return. A fence protects the temporary allocation until completion. The next frame, an explicit idle wait or shutdown can retire it. Submitting another patch immediately can wait for that one upload. The reported installation time for a patch ends at submission and excludes subsequent GPU execution.

## Read a subset of a model library

Use `<Content/LevelAssets.hpp>` and link `Cosmic::Content`. Run `StreamPack::saveNew(library, pack, index)` in a new staging directory. This writes a standard pack and a separate index. Publish both files together after verification. For a registered game, `saveGame` also accepts the scene file paths, with the start scene first and up to 128 more scenes. It records exact model references. Keep IDs stable across the entire library.

```cpp
using namespace cosmic::content;
constexpr std::uint64_t MiB = 1ull << 20;
auto store = StreamPack::open(pack, index, 512 * MiB);
auto home = store.prepare(firstDocument);
auto destination = store.prepare(nextDocument, home, stopToken);
```

Opening reads the index, catalog and pack identity. Preparing validates the model references and checks every newly read page. It includes overrides, hidden objects and aliases. The store shares its byte limit across live selections, readers and reservations. Keep the owner alive while using borrowed spans. A caller can pass a separate `cosmic::WorkBatch*` to prepare pages concurrently. Lend each batch to only one preparation at a time.

For an indexed game, `plan()` computes the largest individual payload and upload, the worst pairwise overlap and the combined cost. `verifyLevel` checks a scene against its recorded ordinal. `prepareTogether` loads just the union of the recorded references. `preloadedUsage` checks a subset of that union without reading pages. Independent of these checks, verify the original full files before publishing a release. Page checksums alone do not authenticate files.

For graphics, include `<Content/LevelView.hpp>` and link `Cosmic::ContentRenderer`. Build a `LevelUpload` on a worker with a separate byte allowance. Create the renderer from the initial upload's `geometry()`, then bind it to a `LevelView` on the same thread. Publish edits with `publish`. At a frame boundary use `replace` for a new selection. A successful replacement transfers the old state to the consumed upload. Retire that upload off the rendering thread. Replacement can block while the graphics backend initializes the new geometry. A failed allocation keeps the previous view usable. Device loss still requires recovery by the host.

For background uploads, query `Renderer::surfacePlan()` on the render thread before dispatching `LevelUpload::prepareSurface` to a worker. The plan describes the renderer’s capabilities even when the current level lacks charts. `Renderer::usesSurfaceCache()` reports the active level’s choice. Each `LevelView::prepare` call charges the incoming texture slice or the combined vertex, index and surface data for the incoming level. Missing analysis or an oversized transfer returns `GeometryStage::Direct` so the host can defer that work until replacement. A larger slice can also be retried before replacement.

CPU payload accounting covers vertices, indices, sections, surface charts and texture pixels. Contiguous staging arrays, object metadata and device memory have separate lifetimes. `RendererOptions::allocationLimit` bounds tracked renderer allocations. For a fixed preloaded graphics binding, release other references to the selection and call `LevelView::releasePayload()` to drop the remaining CPU arrays. The view then has no `assets()` to pass to another preparation.

## Performance controls and limits

| Control | Current rule |
| --- | --- |
| `--workers` | 1–8 including the caller. The default is four. |
| `--size` | 4–4096 pixels per side. The default is 512. Two uncompressed RGBA layers cost eight bytes per base texel per material before renderer mip generation. |
| `--density` | 0.125–256 chart texels per local unit. The default is 16. Zero disables surface charts. Reduce density or split an oversized primitive. |
| `--repeat` | 1–100 consecutive opens. The loader can reuse the previous source or pack data. `--details` reports individual files, resources, bounds and sizes on the first open. |
| Files | Up to 16,384 files. Recipe up to 8 MiB, source up to 1 GiB, encoded image up to 128 MiB, combined input up to 8 GiB. Additional JSON and parser limits apply. |
| Resource data | Up to 65,536 meshes and 2,048 materials, subject to a combined geometry and base-pixel limit of 2 GiB and a separate 512 MiB chart limit. |
| Work limits | Up to 67,108,864 triangle/texel tests, 255 distinct layers in one chart cell and 16,777,215 samples per primitive. |
| Working memory | Shared image codec scratch up to 1,536 MiB, single codec allocation up to 512 MiB and chart projection scratch up to 1,024 MiB. Parallel jobs that exhaust shared scratch can retry serially. |

The reported image and chart scratch peaks measure their respective allocators. They exclude the input files, parsed document, final library, renderer upload copies, current live revision and device storage. Treat these limits as independent safeguards. They do not predict total process memory or GPU support. Measure a representative scene on the target hardware.

On Windows, `peakWorkingSet` reports the maximum resident bytes of the importer process up to each reading. Other hosts currently return zero. Run `.\Tools\MeasureContent.ps1` from the engine checkout after a Release build. It opens the Meridian recipe with one, four and eight workers in separate processes, checks identical pack SHA-256 values across runs and reports the median and maximum times to open or reload. Each standalone pack measurement starts another process. Use `-Recipe .\Workshop\Game.library.json` for another project. The tool leaves the packs, raw logs, binary identities and CSV results in a new directory. Allow space for one pack per worker count and repetition. Operating system file caching stays enabled.

