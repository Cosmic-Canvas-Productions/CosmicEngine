using System.Globalization;
using System.Text.Json;
using static Cosmic.Tools.Metadata;

namespace Cosmic.Tools;

// On Windows a reader of a child file can briefly prevent renaming a
// directory. Retry only the rename, rechecking ownership and content before
// each attempt. A conflict, validation failure or cancellation is terminal.
internal static class ModelPublication
{
    internal static void Move(string source,string destination,CancellationToken cancel,Action<bool> verify)
    {
        for (int attempt=0;;attempt++)
        {
            cancel.ThrowIfCancellationRequested();
            if (Exists(destination)) throw new IOException("The model destination already exists. "+destination);
            DirectoryPath(source);
            DirectoryPath(Path.GetDirectoryName(destination)!);
            verify(attempt!=0);
            cancel.ThrowIfCancellationRequested();
            try {Directory.Move(source,destination);return;}
            catch (Exception ex) when (attempt<5 && OperatingSystem.IsWindows() &&
                ex is IOException or UnauthorizedAccessException &&
                unchecked((uint)ex.HResult) is 0x80070005 or 0x80070020 or 0x80070021 &&
                !Path.Exists(destination) && Directory.Exists(source))
            {
                if (cancel.WaitHandle.WaitOne(16<<attempt)) cancel.ThrowIfCancellationRequested();
            }
        }
    }
}

// The editable glTF stays within the normal model mount. Its filename carries
// an immutable key so moving the source or restoring a recipe also restores the
// right original. No artist's absolute paths are written to the project.
internal sealed class OriginalModel
{
    private sealed record Entry(string Path,string Sha256);
    private sealed record Manifest(string Source,Entry[] Files);
    private const string Prefix="Original-",Name="Originals.json",DirectoryName="ProjectSettings/Importers";
    private readonly byte[] bytes;
    private readonly Manifest manifest;
    private readonly string folder,key;
    internal string Converted=>Prefix+key+".gltf";
    internal string Original=>Path.GetFullPath(manifest.Source,folder);
    internal int Count=>manifest.Files.Length;
    internal string Relative=>DirectoryName+"/"+Prefix+key;
    internal IEnumerable<string> Files=>manifest.Files.Select(x=>"Source/"+x.Path).Prepend(Name);

    private static uint CurrentVersion()
    {
        using var stream=typeof(OriginalModel).Assembly.GetManifestResourceStream("Cosmic.InterchangeVersion")!;
        return JsonSerializer.Deserialize<uint>(stream);
    }

    internal static readonly uint InterchangeVersion=CurrentVersion();

    // Both current and legacy converters write asset first. Inspect only
    // the header of the editable document, never a lookalike in a node name
    // or nested extras. A missing or rewritten header has unknown provenance.
    private static uint? ConversionVersion(string path)
    {
        using var file=Read(path,long.MaxValue);
        Span<byte> header=stackalloc byte[4096];
        int size=file.ReadAtLeast(header,header.Length,throwOnEndOfStream:false);
        try
        {
            var reader=new Utf8JsonReader(header[..size],isFinalBlock:size<header.Length,state:default);
            if (!reader.Read() || reader.TokenType!=JsonTokenType.StartObject) return null;
            while (reader.Read() && reader.TokenType==JsonTokenType.PropertyName)
            {
                bool asset=reader.ValueTextEquals("asset"u8);
                if (!reader.Read()) return null;
                if (!asset)
                {
                    if (!reader.TrySkip()) return null;
                    continue;
                }
                if (reader.TokenType!=JsonTokenType.StartObject || !JsonDocument.TryParseValue(ref reader,out var doc))
                    return null;
                using (doc)
                {
                    if (!doc.RootElement.TryGetProperty("generator",out var field) || field.ValueKind!=JsonValueKind.String ||
                        doc.RootElement.EnumerateObject().Count(x=>x.NameEquals("generator"))!=1) return null;
                    var generator=field.GetString()!;
                    if (generator=="Cosmic") return 0;
                    const string prefix="Cosmic Interchange ";
                    return generator.StartsWith(prefix,StringComparison.Ordinal) &&
                        uint.TryParse(generator.AsSpan(prefix.Length),NumberStyles.None,CultureInfo.InvariantCulture,out uint version) &&
                        version>0 ? version : null;
                }
            }
        }
        // Fetching a JSON string can fail after tokenization (for example
        // an unpaired escaped surrogate or invalid UTF-8 in an edited file).
        catch (Exception ex) when (ex is JsonException or InvalidOperationException) { return null; }
        return null;
    }

    // This is an advisory for verified archives. Reimport remains explicit
    // because an artist may have customized the editable glTF independently.
    internal string? ConversionAdvice(string path)
    {
        string format=Path.GetExtension(manifest.Source)[1..].ToUpperInvariant();
        uint? version=ConversionVersion(path);
        if (version==InterchangeVersion) return null;
        if (version==null) return $"{format} conversion unknown. Review edited glTF and dependencies before reimport.";
        if (version>InterchangeVersion) return $"{format} conversion v{version} is newer than this kit. Use a matching or newer kit.";
        string prior=version==0 ? "Unversioned" : $"Older v{version}";
        return $"{prior} {format} conversion. Save a project copy, then use Reimport original on the copy. Compare edits and placements before adopting it.";
    }

    internal static string? Key(string source)
    {
        string file=Path.GetFileName(source);
        if (!file.StartsWith(Prefix,StringComparison.Ordinal) || !file.EndsWith(".gltf",StringComparison.Ordinal) ||
            file.Length!=Prefix.Length+64+5) return null;
        string digest=file[Prefix.Length..^5];
        return IsDigest(digest) ? digest : null;
    }

    private OriginalModel(string folder,string file)
    {
        this.folder=Path.GetFullPath(folder);
        DirectoryPath(Path.GetDirectoryName(file)!);
        bytes=Bytes(file,48<<20);
        key=Hash(bytes).ToLowerInvariant();
        manifest=Decode<Manifest>(bytes);
        var names=new HashSet<string>(Paths);
        foreach (var item in manifest.Files)
            Require(item!=null && item.Path.Length<=2048 && !item.Path.Contains('\\') && !item.Path.Contains(':') &&
                item.Path.Split('/').All(LocalName) && names.Add(item.Path) && IsDigest(item.Sha256),
                "Invalid or duplicate original model dependency.");
        Require(LocalName(manifest.Source) && Path.GetExtension(manifest.Source).ToLowerInvariant() is ".obj" or ".fbx" &&
            names.Contains(manifest.Source),"Missing original OBJ or FBX model.");
    }

    internal static OriginalModel Capture(string source,string converted)
    {
        var path=Path.GetFullPath(source);
        var original=new OriginalModel(Path.GetDirectoryName(path)!,Path.Combine(converted,Name));
        Require(Paths.Equals(path,original.Original),"The converter returned another model's source.");
        return original;
    }

    internal static OriginalModel Open(string project,string source)
    {
        string digest=Key(source) ?? throw new InvalidDataException("This source has no original model.");
        string location=Path.Combine(project,DirectoryName,Prefix+digest);
        var result=new OriginalModel(Path.Combine(location,"Source"),Path.Combine(location,Name));
        Require(result.key==digest,"The original model manifest changed.");
        return result;
    }

    private static string DirectoryIn(string parent,string child)
    {
        string path=Path.Combine(DirectoryPath(parent),child);
        Directory.CreateDirectory(path);
        return DirectoryPath(path);
    }

    private static string Importers(string root)=>DirectoryIn(DirectoryIn(root,"ProjectSettings"),"Importers");

    // Read only dependencies actually consumed by the converter. Hash while
    // copying to detect an edit between conversion and publication.
    private void Transfer(string? destination,CancellationToken cancel)
    {
        foreach (var item in manifest.Files)
        {
            cancel.ThrowIfCancellationRequested();
            string path=Path.Combine(folder,item.Path);
            DirectoryPath(Path.GetDirectoryName(path)!);
            using var input=Read(path,long.MaxValue);
            string? output=null;
            if (destination!=null)
            {
                string parent=destination;
                foreach (string part in item.Path.Split('/').SkipLast(1)) parent=DirectoryIn(parent,part);
                output=Path.Combine(parent,Path.GetFileName(item.Path));
            }
            using var copy=output==null ? null : new FileStream(output,FileMode.CreateNew,FileAccess.Write,FileShare.None);
            Require(BuiltGame.Hash(input,cancel,copy).Equals(item.Sha256,StringComparison.OrdinalIgnoreCase),
                "An original model input changed. Import it again. "+item.Path);
            copy?.Flush(true);
        }
    }

    internal void Verify(CancellationToken cancel)=>Transfer(null,cancel);

    // Stage only in a private project draft or source transaction.
    internal void Stage(string root,CancellationToken cancel)
    {
        string location=DirectoryIn(Importers(root),Prefix+key);
        using (var file=new FileStream(Path.Combine(location,Name),FileMode.CreateNew,FileAccess.Write,FileShare.None))
        {
            file.Write(bytes);
            file.Flush(true);
        }
        Transfer(DirectoryIn(location,"Source"),cancel);
    }

    internal void Publish(string stage,string project,CancellationToken cancel)
    {
        string target=Path.Combine(Importers(project),Prefix+key);
        if (Exists(target))
        {
            Open(project,Converted).Verify(cancel);
            cancel.ThrowIfCancellationRequested();
            return;
        }
        ModelPublication.Move(Path.Combine(stage,Relative),target,cancel,_=>Open(stage,Converted).Verify(cancel));
    }
}
