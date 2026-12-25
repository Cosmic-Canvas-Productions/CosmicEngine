using System.Buffers.Binary;
using System.Security.Cryptography;
using System.Text;

namespace Cosmic.Tools;

internal sealed record ScriptFile(string Path,long Bytes,string Digest);
internal sealed record CodeIndex(string Digest,IReadOnlyList<ScriptFile> Files,bool Standard);
internal sealed record ScriptText(string Path,string Digest,string Text);
internal sealed record ScriptDraft(string Path,string Digest,string Id,string Type);
internal sealed record ScriptSave(string Path,string Digest,string? Warning);
internal enum GeneratedSource { None, Screen, Timeline }

// Commands accept the exact relative file names listed by Capture. No caller
// can use a relative path to select another directory, manifest or assembly.
internal sealed partial class GameWorkspace
{
    internal const string TimelineMarker="// Cosmic timeline 1";
    internal static GeneratedSource Generator(string text)
    {
        var source=text.AsSpan().TrimStart('\ufeff').TrimStart();
        if (source.StartsWith(ScreenFiles.Marker,StringComparison.Ordinal)) return GeneratedSource.Screen;
        if (source.StartsWith(TimelineMarker+" ",StringComparison.Ordinal)) return GeneratedSource.Timeline;
        return GeneratedSource.None;
    }

    internal static string GeneratedHint(GeneratedSource source)=>source switch
    {
        GeneratedSource.Timeline=>"Generated timeline controller. Open its take in Timeline to publish changes.",
        GeneratedSource.Screen=>"Generated screen. Publish changes in UI Designer or use a separate partial class.",
        _=>throw new ArgumentOutOfRangeException(nameof(source))
    };
    internal const int MaximumScripts=1024, MaximumCodeBytes=1024*1024;
    private const int SourceBudget=32*1024*1024;
    // The local lease serializes updates across Studio windows, including
    // this per-window history of backups that we may safely retire.
    private readonly Dictionary<string,DiskScene> savedScripts=new(StringComparer.Ordinal);

    private static readonly UTF8Encoding Utf8=new(false,true);

    internal FileStream Lease()
    {
        Regular(Root,true);
        return new FileStream(Path.Combine(Root,".authoring.cosmic-lock"),FileMode.CreateNew,
            FileAccess.Write,FileShare.None,1,FileOptions.DeleteOnClose);
    }

    private static readonly Lazy<string> KnownProject=new(()=>
    {
        using var file=Resource("Game.csproj");
        return Convert.ToHexString(SHA256.HashData(file));
    });

    private IEnumerable<string> ScriptFiles(CancellationToken token)
    {
        foreach (string file in Directory.EnumerateFiles(Root,"*.cs"))
        {
            token.ThrowIfCancellationRequested();
            yield return file;
        }
        var pending=new Stack<(string Path,int Depth)>();
        pending.Push((Scripts,1));
        int directories=0;
        while (pending.TryPop(out var entry))
        {
            token.ThrowIfCancellationRequested();
            if (++directories>4096 || entry.Depth>64)
                throw new IOException("Too many script folders or levels");
            Regular(entry.Path,true);
            foreach (string path in Directory.EnumerateFileSystemEntries(entry.Path))
            {
                token.ThrowIfCancellationRequested();
                var flags=File.GetAttributes(path);
                if ((flags&FileAttributes.ReparsePoint)!=0)
                    throw new IOException("Choose local script files and folders");
                if ((flags&FileAttributes.Directory)!=0)
                {
                    if (pending.Count>=4096) throw new IOException("Too many script folders");
                    pending.Push((path,entry.Depth+1));
                }
                else if (Path.GetExtension(path).Equals(".cs",StringComparison.OrdinalIgnoreCase)) yield return path;
            }
        }
    }

    internal CodeIndex Capture(CancellationToken token=default)
    {
        token.ThrowIfCancellationRequested();
        var current=Open(Manifest);
        if (current.Id!=Id || current.Name!=Name || current.Imported!=Imported || current.Animation!=Animation)
            throw new IOException("The project identity changed. Reopen the project");
        using var hash=IncrementalHash.CreateHash(HashAlgorithmName.SHA256);
        // A length prefix prevents a name and a neighboring digest from
        // being mistaken for a different file boundary.
        ScriptFile Include(string relative,byte[] content)
        {
            byte[] name=Utf8.GetBytes(relative);
            Span<byte> size=stackalloc byte[4];
            BinaryPrimitives.WriteInt32LittleEndian(size,name.Length);
            hash.AppendData(size);
            hash.AppendData(name);
            var fingerprint=SHA256.HashData(content);
            hash.AppendData(fingerprint);
            return new(relative,content.Length,Convert.ToHexString(fingerprint));
        }
        Include(FileName,ReadFile(Manifest,16*1024));
        var project=Include("Game.csproj",ReadFile(ProjectFile,MaximumCodeBytes));
        Include("API/Cosmic.dll",ReadFile(Api,16*1024*1024));
        var ui=Path.Combine(Root,"API","Cosmic.UI.dll");
        if (File.Exists(ui)) Include("API/Cosmic.UI.dll",ReadFile(ui,16*1024*1024));
        foreach (var (name,bytes) in RuntimeFiles(token)) Include(name,bytes);
        var paths=new SortedDictionary<string,string>(StringComparer.Ordinal);
        foreach (var full in ScriptFiles(token))
        {
            if (paths.Count>=MaximumScripts)
                throw new InvalidDataException($"Studio supports up to {MaximumScripts} scripts per project");
            string relative=Path.GetRelativePath(Root,full).Replace(Path.DirectorySeparatorChar,'/');
            paths.Add(relative,full);
        }
        var result=new List<ScriptFile>(paths.Count);
        int budget=SourceBudget;
        foreach (var entry in paths)
        {
            token.ThrowIfCancellationRequested();
            var bytes=ReadFile(entry.Value,MaximumCodeBytes);
            if ((budget-=bytes.Length)<0) throw new InvalidDataException("More than 32 MiB of script sources");
            result.Add(Include(entry.Key,bytes));
        }
        return new(Convert.ToHexString(hash.GetHashAndReset()),result,project.Digest==KnownProject.Value);
    }

    private static ScriptFile Script(CodeIndex index,string relative)=>
        index.Files.FirstOrDefault(f=>f.Path==relative) ??
        throw new FileNotFoundException("Choose a C# source file listed for the current project");

    internal ScriptText ReadScript(string relative,CancellationToken cancel=default)
    {
        var entry=Script(Capture(cancel),relative);
        var bytes=ReadFile(Path.Combine(Root,entry.Path),MaximumCodeBytes);
        if (entry.Digest!=Convert.ToHexString(SHA256.HashData(bytes)))
            throw new IOException("The script changed on disk. Read it again");
        var source=bytes.AsSpan();
        if (source.StartsWith(Encoding.UTF8.Preamble)) source=source[Encoding.UTF8.Preamble.Length..];
        if (source.Contains((byte)0)) throw new InvalidDataException("Expected UTF-8 C# source");
        return new(entry.Path,entry.Digest,Utf8.GetString(source));
    }

    internal static void CheckName(string name)
    {
        if (name.Length is <1 or >64 || !char.IsAsciiLetterUpper(name[0]) ||
            name.Any(c=>c!='_' && !char.IsAsciiLetterOrDigit(c)))
            throw new ArgumentException("Start with A–Z and use up to 64 letters, digits or underscores");
        string key=name.ToUpperInvariant();
        if (key is "CON" or "NUL" or "PRN" or "AUX" ||
            (key.Length==4 && key[3] is >= '1' and <= '9' && key[..3] is "COM" or "LPT"))
            throw new ArgumentException("Choose a script name that can be used as a Windows file");
    }

    internal ScriptDraft NewScript(string name,string expected,CancellationToken cancel=default,Action? check=null)
    {
        CheckName(name);
        using var lease=Lease();
        var index=Capture(cancel);
        if (index.Digest!=expected) throw new IOException("Project sources changed. Inspect them again");
        if (index.Files.Count>=MaximumScripts) throw new IOException("Script count limit reached");
        if (index.Files.Any(f=>Path.GetFileNameWithoutExtension(f.Path).Equals(name,StringComparison.OrdinalIgnoreCase)))
            throw new IOException("A script with this name already exists");
        // Persist the ID in source. Neither moving the file nor renaming
        // the class later changes its saved scene attachments.
        var hash=SHA256.HashData(Utf8.GetBytes($"{Id:N}/{name}"));
        string number=(BinaryPrimitives.ReadUInt64LittleEndian(hash)|1UL<<63)
            .ToString(System.Globalization.CultureInfo.InvariantCulture);
        using var resource=Resource("Behaviour.cs");
        using var reader=new StreamReader(resource,Utf8);
        var text=reader.ReadToEnd().Replace("__ScriptId__",number).Replace("__Type__",name);
        var bytes=Utf8.GetBytes(text);
        if (index.Files.Sum(file=>file.Bytes)+bytes.Length>SourceBudget)
            throw new IOException("Adding a script would exceed 32 MiB");
        string path=Path.Combine(Scripts,name+".cs");
        check?.Invoke();
        var created=SceneStorage.Create(path,stream=>stream.Write(bytes),cancel);
        return new("Scripts/"+name+".cs",created.Digest,number,name);
    }

    // Install a generated component in one create. No intermediate script
    // template is ever visible to a build or a file watcher.
    internal ScriptSave Generate(string name,string? expected,string text,CancellationToken cancel,Action check)
    {
        CheckName(name);
        string relative="Scripts/"+name+".cs";
        if (expected!=null) return WriteSource(relative,expected,text,cancel,check,true);
        if (text.Length>MaximumCodeBytes || text.Contains('\0') || Utf8.GetByteCount(text)>MaximumCodeBytes)
            throw new InvalidDataException("A generated component may use up to 1 MiB of UTF-8 C# source");
        using var lease=Lease();
        var index=Capture(cancel);
        var bytes=Utf8.GetBytes(text);
        if (index.Files.Count>=MaximumScripts || index.Files.Sum(f=>f.Bytes)+bytes.Length>SourceBudget)
            throw new InvalidDataException("Project C# source limit reached");
        if (index.Files.Any(f=>Path.GetFileNameWithoutExtension(f.Path).Equals(name,StringComparison.OrdinalIgnoreCase)))
            throw new IOException("A script with this name already exists");
        check();
        var created=SceneStorage.Create(Path.Combine(Scripts,name+".cs"),stream=>stream.Write(bytes),cancel);
        return new(relative,created.Digest,null);
    }

    internal ScriptSave WriteScript(string relative,string expected,string text,CancellationToken cancel=default,Action? check=null)=>
        WriteSource(relative,expected,text,cancel,check,false);

    private ScriptSave WriteSource(string relative,string expected,string text,CancellationToken cancel,Action? check,bool generated)
    {
        if (text.Length>MaximumCodeBytes || text.Contains('\0') || Utf8.GetByteCount(text)>MaximumCodeBytes)
            throw new InvalidDataException("Expected up to 1 MiB of UTF-8 C# source");
        using var lease=Lease();
        var index=Capture(cancel);
        var entry=Script(index,relative);
        var path=Path.Combine(Root,entry.Path);
        var existing=ReadFile(path,MaximumCodeBytes);
        if (expected!=entry.Digest || entry.Digest!=Convert.ToHexString(SHA256.HashData(existing)))
            throw new IOException("The script changed on disk. Read it again");
        var prior=Generator(Utf8.GetString(existing));
        var next=Generator(text);
        if (generated)
        {
            if (prior==GeneratedSource.None || prior!=next)
                throw new InvalidDataException("The generated component no longer matches its publisher.");
        }
        else if (prior!=GeneratedSource.None || next!=GeneratedSource.None)
            throw new InvalidOperationException(GeneratedHint(prior==GeneratedSource.None ? next : prior));
        // Preserve the original BOM and never normalize line endings here.
        int prefix=existing.AsSpan().StartsWith(Encoding.UTF8.Preamble) ? Encoding.UTF8.Preamble.Length : 0;
        int length=prefix+Utf8.GetByteCount(text);
        if (length>MaximumCodeBytes || index.Files.Sum(file=>file.Bytes)-entry.Bytes+length>SourceBudget)
            throw new InvalidDataException("A script may use 1 MiB and the project may use 32 MiB");
        var bytes=GC.AllocateUninitializedArray<byte>(length);
        existing.AsSpan(0,prefix).CopyTo(bytes);
        Utf8.GetBytes(text,bytes.AsSpan(prefix));
        string digest=Convert.ToHexString(SHA256.HashData(bytes));
        check?.Invoke();
        if (entry.Digest==digest) return new(entry.Path,digest,null);
        if (!savedScripts.TryGetValue(entry.Path,out var previous) || previous.Digest!=entry.Digest)
            previous=new(path,entry.Digest);
        var saved=SceneStorage.UpdateScript(previous,bytes,cancel);
        savedScripts[entry.Path]=saved.Scene;
        return new(entry.Path,saved.Scene.Digest,saved.Warning);
    }
}
