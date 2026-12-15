using System.Buffers;
using System.Security.Cryptography;
using System.Text.Json;
using System.Text.Json.Serialization;

namespace Cosmic;

internal sealed record GameFile(string Path,long Bytes,string Sha256);

// Limits are MiB. Preload is an optional ceiling for keeping all reachable
// level bindings on the device. Zero always selects per-level loading.
[JsonUnmappedMemberHandling(JsonUnmappedMemberHandling.Disallow)]
internal sealed record GameStreaming(
    [property:JsonRequired] uint AssetMiB, [property:JsonRequired] uint UploadMiB,
    [property:JsonRequired] uint GpuMiB, [property:JsonRequired] uint PreloadMiB)
{
    internal static readonly GameStreaming Default=new(512,512,2048,128);

    internal void Validate()
    {
        if (AssetMiB is 0 or >65536 || UploadMiB is 0 or >65536 || GpuMiB is 0 or >65536 || PreloadMiB>65536)
            throw new InvalidDataException("Stream limits must be 1–65536 MiB. Preload can also be zero.");
    }
}

[JsonUnmappedMemberHandling(JsonUnmappedMemberHandling.Disallow)]
internal sealed record GameAnimation(
    [property:JsonRequired] uint Slots, [property:JsonRequired] uint MotionMiB,
    [property:JsonRequired] uint SolverMiB, [property:JsonRequired] uint UploadMiB,
    [property:JsonRequired] uint GpuMiB)
{
    internal static readonly GameAnimation Default=new(0,256,256,512,2048);

    internal void Validate(bool levels)
    {
        if (Slots>4096 || (levels && Slots==0))
            throw new InvalidDataException("Reserve up to 4096 animation slots. A multi-level game needs a positive capacity");
        if (MotionMiB is 0 or >65536 || SolverMiB is 0 or >65536 ||
            UploadMiB is 0 or >65536 || GpuMiB is 0 or >65536)
            throw new InvalidDataException("Motion, solver, upload and GPU limits must be 1–65536 MiB");
    }
}

// The manifest describes a fixed layout. It cannot supply command-line
// arguments, paths to a different project, a loader or a launch program.
// A local checksum can identify a changed file. Only run trusted builds.
internal sealed record BuiltGame(int CosmicBuild,Guid Id,string Name,string Content,bool Physics,
    string Sources,string Scripts,string Native,GameFile[] Files,
    [property:JsonIgnore(Condition=JsonIgnoreCondition.WhenWritingNull)] GameStreaming? Streaming=null,
    [property:JsonIgnore(Condition=JsonIgnoreCondition.WhenWritingNull)] GameAnimation? Animation=null,
    [property:JsonIgnore(Condition=JsonIgnoreCondition.WhenWritingDefault)] bool Audio=false)
{
    internal const int Version=2, IndexedVersion=3, AnimationVersion=4, AudioVersion=5;
    private static int FormatVersion(GameStreaming? streaming,GameAnimation? animation,bool audio) =>
        audio ? AudioVersion : animation!=null ? AnimationVersion : streaming==null ? Version : IndexedVersion;
    internal const string Bank="Assets/Game.caudio";
    internal const string Manifest="Game.cosmicbuild";
    internal const string Scene="Assets/Game.scene.json", Catalog="Assets/Game.assets.json",
        Pack="Assets/Game.cpack", Index="Assets/Game.cindex", Motion="Assets/Game.crig", Entry="Scripts/Game.dll";
    private const int FileLimit=2048, ManifestLimit=1<<20;
    private static readonly JsonSerializerOptions Format=new()
    {
        PropertyNamingPolicy=JsonNamingPolicy.CamelCase, WriteIndented=true, MaxDepth=6,
        AllowDuplicateProperties=false, RespectNullableAnnotations=true,
        RespectRequiredConstructorParameters=true, UnmappedMemberHandling=JsonUnmappedMemberHandling.Disallow
    };

    internal static IEnumerable<string> Runtime(bool physics)
    {
        yield return "Play.exe";
        yield return "Cosmic.Player.dll";
        yield return "Cosmic.Player.deps.json";
        yield return "Cosmic.Player.runtimeconfig.json";
        yield return "Cosmic.dll";
        yield return "CosmicNative.dll";
        yield return "Assets/Display.clut";
        if (physics) yield return "CosmicPhysics.dll";
        foreach (var name in new[] { "Display.md","GLM.txt","SDL3.txt","SPIRV-Reflect.txt",
                 "VulkanMemoryAllocator.txt","yyjson.txt","cgltf.txt","STB.txt","LICENSE_CC0" })
            yield return "licenses/"+name;
        if (physics) yield return "licenses/Jolt.txt";
    }

    private static void DirectoryOnly(string folder)
    {
        if ((File.GetAttributes(folder)&(FileAttributes.ReparsePoint|FileAttributes.Directory))!=FileAttributes.Directory)
            throw new InvalidDataException("A built game requires a regular directory. "+folder);
    }

    internal const string Registry="Assets/"+LevelLibrary.Manifest;
    internal static string LevelPath(uint id)=>"Assets/"+LevelLibrary.Folder+"/"+LevelLibrary.Leaf(id);
    internal LevelLibrary? Levels { get; private set; }

    private static LevelLibrary? CollectLevels(string root,List<string> expected)
    {
        var assets=Path.Combine(root,"Assets");
        var index=LevelLibrary.Discover(assets,packed:true);
        string directory=Path.Combine(assets,LevelLibrary.Folder);
        if (index==null)
        {
            if (Path.Exists(directory)) throw new InvalidDataException("Unexpected levels in this game");
            return null;
        }
        DirectoryOnly(directory);
        expected.Add(Registry);
        var names=new HashSet<string>(StringComparer.Ordinal);
        foreach (var level in index.Levels)
        {
            if (index.Get(level.Id).Sha256==null)
                throw new InvalidDataException("Every exported level needs its own digest");
            names.Add(LevelLibrary.Leaf(level.Id));
            expected.Add(LevelPath(level.Id));
        }
        foreach (string file in Directory.EnumerateFileSystemEntries(directory))
            if (!names.Remove(Path.GetFileName(file))) throw new InvalidDataException("Unexpected entry in game levels");
        if (names.Count!=0) throw new InvalidDataException("Missing game level");
        return index;
    }

    private void CheckLevels(LevelLibrary? levels)
    {
        if (levels==null) return;
        // The small index is checked at startup. Verify the actual level
        // bytes on demand in the same read that supplies the scene parser.
        var records=Files.ToDictionary(f=>f.Path,f=>f,StringComparer.Ordinal);
        if (records[Registry].Sha256!=levels.Digest) throw new InvalidDataException("Game level list changed");
        foreach (var item in levels.Levels)
        {
            var file=records[LevelPath(item.Id)];
            if (file.Bytes is <1 or >Project.MaximumSceneBytes ||
                !string.Equals(file.Sha256,levels.Get(item.Id).Sha256,StringComparison.OrdinalIgnoreCase))
                throw new InvalidDataException("Invalid game level record "+item.Id);
        }
    }

    private static string[] Paths(string root,bool imported,bool physics,GameStreaming? streaming,
                                  GameAnimation? animation,bool audio,out LevelLibrary? levels)
    {
        DirectoryOnly(root);
        DirectoryOnly(Path.Combine(root,"Assets"));
        DirectoryOnly(Path.Combine(root,"licenses"));
        var scripts=Path.Combine(root,"Scripts");
        DirectoryOnly(scripts);
        var expected=new List<string>(Runtime(physics)) { Scene, imported ? Pack : Catalog };
        levels=CollectLevels(root,expected);
        if (audio) expected.Add(Bank);
        if (streaming!=null)
        {
            streaming.Validate();
            if (!imported || levels==null)
                throw new InvalidDataException("Indexed games need a pack and registered levels");
            expected.Add(Index);
        }
        if (animation!=null)
        {
            animation.Validate(levels!=null);
            if (!imported || streaming!=null)
                throw new InvalidDataException("An animated game requires a complete character pack");
            expected.Add(Motion);
        }
        foreach (var file in Directory.EnumerateFiles(scripts,"*.dll",SearchOption.TopDirectoryOnly))
        {
            if (expected.Count>=FileLimit) throw new InvalidDataException("Too many libraries for one game");
            expected.Add("Scripts/"+Path.GetFileName(file));
        }
        if (!expected.Contains(Entry)) throw new InvalidDataException("Missing "+Entry);
        expected.Sort(StringComparer.Ordinal);
        return expected.ToArray();
    }

    private static FileStream Open(string path)
    {
        if ((File.GetAttributes(path)&(FileAttributes.Directory|FileAttributes.ReparsePoint))!=0)
            throw new InvalidDataException("A built game requires a regular file. "+path);
        return new FileStream(path,FileMode.Open,FileAccess.Read,FileShare.Read,4096,FileOptions.SequentialScan);
    }

    // Stream large packs. Cancellation must not have to wait for the full
    // file, even when the working directory is on a slower drive.
    internal static string Hash(Stream stream,CancellationToken cancel,Stream? copy=null)
    {
        using var sha=IncrementalHash.CreateHash(HashAlgorithmName.SHA256);
        byte[] buffer=ArrayPool<byte>.Shared.Rent(128*1024);
        try
        {
            for (;;)
            {
                cancel.ThrowIfCancellationRequested();
                int count=stream.Read(buffer);
                if (count==0) break;
                sha.AppendData(buffer,0,count);
                copy?.Write(buffer,0,count);
            }
            return Convert.ToHexStringLower(sha.GetHashAndReset());
        }
        finally { ArrayPool<byte>.Shared.Return(buffer); }
    }

    internal static BuiltGame Write(string root,Guid id,string name,bool imported,bool physics,
        string sources,ScriptImage image,CancellationToken cancel,GameStreaming? streaming=null,GameAnimation? animation=null,
        bool audio=false)
    {
        var paths=Paths(root,imported,physics,streaming,animation,audio,out var levels);
        var files=new GameFile[paths.Length];
        for (int i=0;i<paths.Length;++i)
        {
            string path=paths[i];
            using var input=Open(Path.Combine(root,path));
            files[i]=new(path,input.Length,Hash(input,cancel));
        }
        var game=new BuiltGame(FormatVersion(streaming,animation,audio),id,name,imported ? "pack" : "gallery",
            physics,sources,image.Digest,image.NativeDigest,files,streaming,animation,audio);
        game.CheckLevels(levels);
        game.Levels=levels;
        using var output=new FileStream(Path.Combine(root,Manifest),FileMode.CreateNew,FileAccess.Write,FileShare.None);
        JsonSerializer.Serialize(output,game,Format);
        if (output.Length>ManifestLimit) throw new InvalidDataException("Game manifest is too large");
        output.Flush(true);
        return game;
    }

    private static bool Digest(string? value)=>value?.Length==64 && value.All(char.IsAsciiHexDigit);

    internal static BuiltGame Read(string root,bool verifyFiles)
    {
        using var stream=Open(Path.Combine(root,Manifest));
        if (stream.Length>ManifestLimit) throw new InvalidDataException("Game manifest is too large");
        var game=JsonSerializer.Deserialize<BuiltGame>(stream,Format);
        if (game==null || game.CosmicBuild!=FormatVersion(game.Streaming,game.Animation,game.Audio) ||
            game.Id==Guid.Empty || string.IsNullOrWhiteSpace(game.Name) ||
            game.Name.Length>80 || game.Name.Trim()!=game.Name || game.Name.Any(char.IsControl) ||
            game.Content is not ("pack" or "gallery") || !Digest(game.Sources) ||
            !Digest(game.Scripts) || !Digest(game.Native))
            throw new InvalidDataException("Invalid or incompatible Cosmic game manifest");

        // Derive the entire file set locally. No path from the JSON is
        // ever passed to the filesystem. Check lengths on ordinary startup
        // and reserve full hashing of large packs for explicit verification.
        game.Levels=game.Verify(root,verifyFiles,default);
        return game;
    }

    // Scratch exports have a strict closure. A launched game may later
    // sit next to a user's recordings, captures and saves, so this check
    // applies only to the private folder immediately before publication.
    private void CheckStaging(string root,CancellationToken cancel)
    {
        var expected=new HashSet<string>(StringComparer.Ordinal) { Manifest };
        foreach (var item in Files)
        {
            expected.Add(item.Path);
            for (int i=item.Path.IndexOf('/');i>0;i=item.Path.IndexOf('/',i+1))
                expected.Add(item.Path[..i]);
        }
        void Visit(string directory,string prefix)
        {
            foreach (var item in Directory.EnumerateFileSystemEntries(directory))
            {
                cancel.ThrowIfCancellationRequested();
                string path=prefix+Path.GetFileName(item);
                var flags=File.GetAttributes(item);
                if ((flags&FileAttributes.ReparsePoint)!=0 || !expected.Remove(path))
                    throw new InvalidDataException("Unexpected file in staged game");
                if ((flags&FileAttributes.Directory)!=0) Visit(item,path+"/");
            }
        }
        Visit(root,"");
        if (expected.Count!=0) throw new InvalidDataException("Missing file in staged game");
    }

    // Before publication compare against the original in-memory
    // records. Never accept a replacement manifest as the source of truth.
    internal void Recheck(string root,string expected,CancellationToken cancel)
    {
        DirectoryOnly(root);
        using var stream=Open(Path.Combine(root,Manifest));
        if (stream.Length>ManifestLimit || Hash(stream,cancel)!=expected)
            throw new InvalidDataException("The game manifest changed before publication");
        Verify(root,true,cancel);
        CheckStaging(root,cancel);
    }

    private LevelLibrary? Verify(string root,bool verifyFiles,CancellationToken cancel)
    {
        string[] paths=Paths(root,Content=="pack",Physics,Streaming,Animation,Audio,out var levels);
        if (Files==null || paths.Length!=Files.Length) throw new InvalidDataException("Game file count changed");
        for (int i=0;i<paths.Length;++i)
        {
            var file=Files[i];
            string path=paths[i];
            if (file==null || file.Path!=path || !Digest(file.Sha256))
                throw new InvalidDataException("Invalid game file record for "+path);
            using var input=Open(Path.Combine(root,path));
            if (input.Length!=file.Bytes || ((verifyFiles || path is Scene or Catalog or Index or Motion) && Hash(input,cancel)!=file.Sha256))
                throw new InvalidDataException("Game file check failed for "+path);
        }
        CheckLevels(levels);
        return levels;
    }
}
