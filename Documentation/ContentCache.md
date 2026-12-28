# Reopening imported projects

Studio keeps the converted meshes, materials, texture data and lightmap charts of an [imported game](Models.md) in `Library\Content.cosmiccache`. Open the project as usual. On a match, Studio can go straight from checking the files to using those conversions. It still reads the source bytes. Projects on slow storage can spend most of their time reading and verifying files.

Keep [the project manifest](Projects.md), `Assets`, source dependencies, scenes, prefabs and scripts together. Leave `Library` out of source control. The [Windows export](Export.md) uses its own pack and has no dependency on this cache.

## Play a trusted source project

When you play a trusted library project with `Project.ps1 -GameDirectory`, the launcher supplies its existing private cache automatically. This applies to the project's default source library. Custom libraries, catalogs, character-specific loaders and exported games keep their own loading paths.

The Player uses a conversion only when the recipe and every dependency match. It reads the current source on a miss, including newly added animations. It never creates, repairs or replaces the editor's conversion file. Use `-Diagnostics` to see the project opening time, conversion state, bytes read and work performed.

Direct Player launches with `--library` do not discover nearby caches. To use one, pass `--content-cache` with the path to a private, trusted directory that contains `Content.cosmiccache`. Do not supply a downloaded cache. This option is separate from `--pipeline-cache`, which controls Vulkan pipeline reuse.

## Try it with the Studio kit

Extract a Studio kit into an empty directory on a local disk. Open PowerShell in that directory. The following commands create a small project from two meshes in the supplied Meridian example. Use a fresh project name on each run.

```powershell
$clock = Join-Path (Get-Location) 'Cache workshop'
$source = '.\Meridian\Assets\Source\Meridian.gltf'
.\NewGame.ps1 -Source $source -Name 'Clock' -Destination $clock `
    -TextureSize 128 -ChartDensity 12 -SceneIndex 0 `
    -Mesh 'Walnut instrument case','Engraved bezel'
$tool = '.\bin\Cosmic.Tools\release\CosmicImport.exe'
$recipe = Join-Path $clock 'Assets\Game.library.json'
$sample = Join-Path $clock 'Trial'
& $tool check $recipe --cache $sample --repeat 2
```

The importer tries to populate the normal project cache as part of project creation. The last line uses a separate trial directory. Expect `cache=empty` and a nonzero `writtenBytes` on the first pass, followed by `cache=hit`, `reusedMeshes=2`, `imagesDecoded=0`, `chartsBaked=0` and `writtenBytes=0`. Both reports should give you the same `blake3` digest. The second pass opens the file again, with no converted library held over from the first pass.

Open **Cache workshop** in Studio. In the [model library](Models.md#use-the-imported-assets) you can place another copy. You can also import more art in this session. A successful import updates the live catalog and source recipe. The next project open can reuse the previous conversions and refresh the disk cache. Editing the scene alone does not require that refresh.

## Read the result

An MCP client can use [`scene_asset_sources`](Managed.md) in a project with an imported library. Inspect `library.cache` on the result. The C# equivalent is `project.Library.Cache`. These are statistics for the revision loaded in memory. An independent open, a reload from a live library and an export can take different paths. The MCP read makes no changes to project files and does not grant the client a directory to write to.

| C# state | Meaning | What to check |
| --- | --- | --- |
| `Disabled` | This load used no private cache. | Normal for a plain source open, the live in-memory path or a runtime pack. |
| `Empty` | There was no entry. | Look for a nonzero byte count written after conversion. |
| `Hit` | The entry passed integrity checks and matched the source files and conversion settings. | Expect reused meshes and materials with no new image decodes or chart baking. |
| `Changed` | A readable entry described a previous source revision. | Check which conversions survived and whether the replacement was written. |
| `Rejected` | The reader could not reuse the entry as the expected revision. | Check for a different build, damaged data or a failed verification. The source loader can still succeed. |
| `Unavailable` | The path or existing file could not be used. | Check folder permissions, links and unrelated files at the reserved name. |

- `Library.BytesRead` covers source reads on the successful load and completed verification reads on a failed fast path. For example, an edit can require reading a file to detect the change and again to convert it. `HashOnlyBytes` identifies input bytes read just to compute a digest. Neither number is an operating system disk counter.
- `AcceptedBytes` counts bytes of a cache image the loader read and validated. It can be nonzero after a change. It excludes failed reads of a damaged entry.
- `WrittenBytes` reports a completed write. `WriteFailed` means the project opened but the cache could not be published. A read error in an actual source file is a separate failure. Repair the input before trying again.

## Use C#

For a tool that owns a trusted project, use `Project.OpenEditable`. Pass the game ID, scene, source recipe and the private directory that will contain the generated file. Pass a trusted script assembly if your project needs one. A plain `new Project(..., libraryFile: ...)` still works independently.

This .NET 10 console example reads the unmodified Clock project from the PowerShell exercise. Reference the kit’s `Cosmic.dll` and copy its matching `CosmicNative.dll` beside your executable. Pass the full **Cache workshop** path as the only argument. The example compares the scene and library across two opens. A healthy cache can save conversion work on the first of them.

```csharp
using Cosmic;
using System.Text.Json;

if (args.Length != 1) throw new ArgumentException("Pass the Clock project folder");
string folder = Path.GetFullPath(args[0]);
string Asset(string file) => Path.Combine(folder, "Assets", file);
using var manifest = JsonDocument.Parse(File.ReadAllBytes(Path.Combine(folder, "Game.cosmicproject")));
Guid game = manifest.RootElement.GetProperty("id").GetGuid();
string scene = Asset("Game.scene.json");
string recipe = Asset("Game.library.json");
string generated = Path.Combine(folder, "Library");

using var cached = Project.OpenEditable(game, scene, recipe, generated);
using var fresh = new Project(game, scene, libraryFile: recipe);
var a = cached.Library;
var b = fresh.Library;
if (a.Digest != b.Digest || a.Models != b.Models || a.Files != b.Files ||
    cached.WorldDigest(cached.State.Revision) != fresh.WorldDigest(fresh.State.Revision))
    throw new Exception("The two opens disagree");

Console.WriteLine($"{a.Cache.State} with {a.ReusedMeshes} reusable meshes and {a.BytesRead} source bytes");
Console.WriteLine($"{a.Cache.AcceptedBytes} cache bytes read, {a.Cache.WrittenBytes} written");
if (a.Cache.WriteFailed) Console.WriteLine("The conversion succeeded but the cache could not be updated");
```

The native entry point is [`Loader::openCached`](../Engine/Content/Library.hpp). It accepts a source recipe, one private directory and an optional stop token. `Library::saveCacheNew` lets an importer prime an empty slot from its freshly converted library. It refuses to overwrite an existing entry. The managed and native runtime versions must [agree](Managed.md).

## Reset or recover

1. Close Studio and tools using that project. Keep the scene, scripts, recipe and source directories intact.
2. If you have positively identified the generated file, move just `Library\Content.cosmiccache` to a separate location outside the project. Leave an unfamiliar file alone. There is no need to change the Vulkan shader cache.
3. Reopen the project. A fresh conversion should reconstruct the result. Check `library.cache` or run the importer against an empty, private test directory. If sources are missing or invalid, restore the matching revision from version control.

## Storage and trust

Use trusted local storage. One project has one replaceable entry. A custom directory needs an existing parent and must be outside the recipe’s directory tree. Keep each project separate. The loader rejects links and junctions in the cache path, a linked entry and unrelated file headers. It publishes only a completed, closed file. Two processes might both convert during a cold start or contend for the same entry. Each still checks its own sources on open.

The private header, build signature and checksum detect incompatible or accidentally damaged data. They do not authenticate the writer. Keep downloaded caches, third-party writers and untrusted shares out of the directory. A damaged private header can make a file indistinguishable from an unrelated file. Cosmic leaves that file alone. A recognized entry with a bad checksum can be rebuilt in place. The cache and a deployed `.cpack` have different readers and are never interchangeable.

See the [measured costs and recovery checks](ContentCacheEvidence.md) for what this saves, what it reads and when conversion is still preferable.
