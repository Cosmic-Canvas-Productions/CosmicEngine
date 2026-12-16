# Project asset catalogs

[Observatory](../Samples/Games/Orbit/Observatory.scene.json) stores a sphere as mesh `202` with material `305`. The [Orbit catalog](../Samples/Games/Orbit/Orbit.assets.json) calls these resources Sphere and Lapis. It associates them with `gallery/globe` and `gallery/lapis`. The [native player](../Player/Native/Player.cpp) supplies the procedural model's current mesh and material keys. Cosmic resolves them into numeric slots once at binding time.

| Identity | Example | Where it belongs |
| --- | --- | --- |
| Object ID | `"18"` | One authored object in one scene |
| Asset kind and ID | Mesh `"202"` | Scene references and the project catalog |
| Display name | Sphere | Inspector and MCP results |
| Source key | `gallery/globe` | Importer or procedural provider |
| Numeric model slot | `1` for the current sphere | Current render model only |

The same ID can occur in different asset namespaces. The [trusted script assembly](Managed.md#attach-a-component) is the authoritative source of runnable script types. The catalog cannot grant code execution or direct a host to open another file.

## Format 1

This minimal catalog describes a complete two-material model. The real Orbit player needs the full library above.

```json
{
  "cosmicAssets": 1,
  "meshes": [
    { "id": "41", "name": "Table", "source": "studio/table", "slots": 2 }
  ],
  "materials": [
    { "id": "5", "name": "Wood", "source": "studio/wood" },
    { "id": "6", "name": "Steel", "source": "studio/steel" }
  ]
}
```

IDs are nonzero 64-bit unsigned integers stored as canonical decimal strings. The source key is a case-sensitive string of 1–256 ASCII letters, digits, dots, hyphens, underscores or slashes. It is an opaque key. Names contain 1–1,024 UTF-8 bytes and no null characters. IDs and source keys must each be unique within a kind. Mesh slot counts range from 1 to 65,536. An instance supplies one material ID per primitive in provider order.

[AssetCatalog](../Engine/Scene/AssetCatalog.hpp) rejects unknown fields, duplicates and incompatible versions. The current limits are 32 MiB and 262,144 entries across both arrays. `entries()` and `encode()` use kind and ID order. `saveNew` publishes a new file without replacing an existing destination.

## Format 2 and mesh bounds

[Orbit’s catalog](../Samples/Games/Orbit/Orbit.assets.json) uses `"cosmicAssets": 2`. Every mesh requires six finite numbers in `bounds`. Supply the minimum X, Y, Z followed by the maximum X, Y, Z, in mesh space. A flat axis may have identical limits. Materials have no bounds. Here is the unit sphere entry from the procedural gallery.

```json
{"id":"202","name":"Sphere","source":"gallery/globe","slots":1,"bounds":[-0.5,-0.5,-0.5,0.5,0.5,0.5]}
```

Studio uses these extents for [branch framing and box fitting](ScenePhysics.md#scaled-models-and-child-objects). A headless client can request the same information with `scene_bounds`. When binding a format 2 catalog, supply `MeshSlot.bounds` from the provider. The catalog box must enclose the model and agree with its extents within the tolerance in [AssetCatalog.cpp](../Engine/Scene/AssetCatalog.cpp). A format 1 catalog needs no extents. A query involving a mesh with missing bounds fails explicitly.

## Validate and bind

A CPU-only editor can call `session.setCatalog(revision, AssetCatalog::load(file))`. The session then checks mesh availability, material availability and slot counts before accepting an edit. Projects can also open a document without a catalog to inspect or repair references. A graphics provider must resolve all bindings before rendering.

With `Cosmic::SceneRenderer`, create or replace a publication at an edit boundary. The following example describes a provider whose numeric material order differs from the file above. The caller supplies the corresponding render scene.

```cpp
#include <Scene/Publication.hpp>
#include <array>

void bindTable(cosmic::scene::Session& session, cosmic::scene::Revision expected,
               const std::filesystem::path& path,
               std::unique_ptr<cosmic::scene::Publication>& publication) {
    namespace sc = cosmic::scene;
    const std::array meshes{sc::MeshSlot{"studio/table", 2}};
    const std::array<std::string_view, 2> finishes{"studio/steel", "studio/wood"};
    publication = sc::Publication::bind(session, expected, sc::AssetCatalog::load(path),
                                        meshes, finishes);
}
```

- A provider supplies the complete set of keys in the active model's slot order. Take mesh binding counts from the actual model. Reordering the model or changing a display name preserves the IDs used by the scene. When a source key changes, update the provider and catalog together.
- `Publication::bind` checks the table, builds candidate indices and validates the document and retained history before replacing the catalog. A bad key, incorrect slot count, missing reference or stale revision leaves the old catalog and publication usable. Successful replacement advances the edit revision. The prior publication rejects attempts to publish against the replacement catalog.
- Use `publication->publish(session, renderScene)` once after simulation. A compatible change of material can preserve the renderer instance handle. When replacing the actual geometry library, prepare the matching model and renderer resources separately. Catalog replacement by itself never creates, retires or uploads GPU resources.
- `assetUsers` scans the current document for mesh, material or script references and writes object IDs into caller-provided storage. Its cursor skips nonmatching objects. A material repeated across several slots counts once per object. A caller paging across edits must compare session revisions.

## Managed clients and agents

Open a `Project` with `catalogFile` or launch [the MCP server](Managed.md#local-mcp-server) with `--catalog FILE`. Query `scene_assets` before assigning a mesh, then inspect `scene_asset_users` before removing a reference. Use `scene_reload_assets` after changing the manifest on disk. A successful reload changes the revision, even when the file is unchanged. The server reads only the path chosen at launch. Reload is unavailable during play.

Previews freeze the loaded catalog and current simulation poses. They work even when a newer catalog file on disk has failed validation. The separate player validates provider compatibility when opening the preview. A headless catalog check alone cannot confirm a matching model exists.

## Scope

The catalog handles identities, explicit metadata reload, validation, model slot resolution and direct scene references. The [imported library](Content.md) builds a catalog from glTF selections. It owns file digests, dependency indices, mesh-local charts, filtered textures and the reload worker. Use `--library` or `Project(..., libraryFile: path)` to select this provider. A trusted project can [append model sources](Models.md) and place the imported hierarchy with its original material slots. Use [the content cache](ContentCache.md) to carry verified conversions across project opens. The existing [Sponza asset pipeline](../README.md#build-on-windows) remains independent.
