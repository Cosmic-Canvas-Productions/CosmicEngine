using System.Buffers.Binary;
using System.IO.Compression;
using System.Security.Cryptography;
using System.Text;
using System.Text.RegularExpressions;

namespace Cosmic.Tools.Packages;

// A package is a set of regular files. Both archive and directory paths pass
// the same Windows name, size, collision and content-identity checks.
internal sealed partial class PackageTree
{
    internal const int Limit=128*1024*1024;
    internal const string Metadata="package.json";
    private const int FileLimit=32*1024*1024;
    private readonly SortedDictionary<string,byte[]> files=new(StringComparer.Ordinal);
    private readonly HashSet<string> names=new(StringComparer.OrdinalIgnoreCase);
    private int size;
    internal Descriptor Spec {get;private set;}=null!;
    internal string Digest {get;private set;}="";
    internal IEnumerable<string> Paths=>files.Keys;
    internal bool HasRuntime=>files.Keys.Any(n=>n.StartsWith("Runtime/",StringComparison.Ordinal));
    internal bool HasEditor=>files.Keys.Any(n=>n.StartsWith("Editor/",StringComparison.Ordinal) && n.EndsWith(".cs",StringComparison.OrdinalIgnoreCase));
    internal bool Native=>Spec.Native?.Length>0 || Paths.Any(n=>Binary().IsMatch(n) && n!=Spec.Worker?.File);
    internal bool Hooks=>Spec.BuildHooks?.Length>0 || Paths.Any(n=>Hook().IsMatch(n));
    internal IEnumerable<KeyValuePair<string,byte[]>> Runtime=>files.Where(p=>p.Key.StartsWith("Runtime/",StringComparison.Ordinal));
    internal string FileHash(string path)=>files.TryGetValue(path,out var data) ? Data.Hash(data) : "absent";
    internal byte[] FileBytes(string path)=>files[path];
    private PackageTree() {}

    [GeneratedRegex(@"\.(?:dll|exe|sys|com|so|dylib|lib|node|ocx|wasm|pyd)$",RegexOptions.IgnoreCase|RegexOptions.CultureInvariant)]
    private static partial Regex Binary();
    [GeneratedRegex(@"\.(?:props|targets|csproj|vbproj|fsproj|proj|ps1|cmd|bat|sh|vbs|msi)$",RegexOptions.IgnoreCase|RegexOptions.CultureInvariant)]
    private static partial Regex Hook();

    internal static bool SafeName(string name)
    {
        if (string.IsNullOrWhiteSpace(name) || name is "." or ".." || name.EndsWith('.') || name.EndsWith(' ') ||
            name.Length>128 || name.Any(c=>char.IsControl(c) || "<>:\"|?*/\\".Contains(c))) return false;
        string stem=name.Split('.')[0].TrimEnd().ToUpperInvariant();
        return stem is not ("CON" or "AUX" or "NUL" or "PRN" or "CONOUT$" or "CONIN$") &&
            !(stem.Length==4 && (stem.StartsWith("COM",StringComparison.Ordinal) || stem.StartsWith("LPT",StringComparison.Ordinal)) &&
                "0123456789¹²³".Contains(stem[^1]));
    }
    internal static string PathName(string name)
    {
        if (string.IsNullOrEmpty(name) || name.Length>512 || name.Count(c=>c=='/')>20 ||
            name.Split('/').Any(s=>!SafeName(s) || s.Equals(".git",StringComparison.OrdinalIgnoreCase)))
            throw new InvalidDataException("Unsafe package path "+name+".");
        return name;
    }
    private void Add(string name,byte[] bytes)
    {
        PathName(name);
        if (files.Count>=4096 || bytes.Length>FileLimit || size+bytes.Length>Limit ||
            name==Metadata && bytes.Length>128*1024) throw new InvalidDataException("Package exceeds storage limits.");
        if (!names.Add(name)) throw new InvalidDataException("Ambiguous package file "+name+".");
        size+=bytes.Length;
        files.Add(name,bytes);
    }
    private PackageTree Seal()
    {
        if (!files.TryGetValue(Metadata,out var manifest)) throw new InvalidDataException("Missing package.json at the package root.");
        Spec=Data.Decode<Descriptor>(manifest);
        Data.Check(Spec);
        if (Spec.Worker!=null && (!files.ContainsKey(Spec.Worker.File) || HasEditor || HasRuntime || Spec.Dependencies.Count!=0))
            throw new InvalidDataException("A restricted converter needs one standalone executable and no in-process tools.");
        foreach (var item in (Spec.Native ?? []).Concat(Spec.BuildHooks ?? []))
            if (!files.ContainsKey(item)) throw new InvalidDataException("Missing declared file "+item+".");
        using var hash=IncrementalHash.CreateHash(HashAlgorithmName.SHA256);
        void Append(ReadOnlySpan<byte> data)
        {
            Span<byte> length=stackalloc byte[4];
            BinaryPrimitives.WriteInt32LittleEndian(length,data.Length);
            hash.AppendData(length);hash.AppendData(data);
        }
        foreach (var (name,data) in files)
        {
            for (int i=name.IndexOf('/');i>0;i=name.IndexOf('/',i+1))
                if (names.Contains(name[..i])) throw new InvalidDataException("Name is both a file and directory. "+name);
            Append(Encoding.UTF8.GetBytes(name));
            Append(data);
        }
        Digest=Convert.ToHexString(hash.GetHashAndReset());
        return this;
    }
    internal static PackageTree Folder(string root,CancellationToken cancel=default)
    {
        var tree=new PackageTree();
        int dirs=0;
        void Walk(string path,string parent)
        {
            if (++dirs>1024) throw new InvalidDataException("Too many package folders.");
            Data.Regular(path,true);
            foreach (var file in Directory.EnumerateFileSystemEntries(path))
            {
                cancel.ThrowIfCancellationRequested();
                var part=Path.GetFileName(file);
                if (part.Equals(".git",StringComparison.OrdinalIgnoreCase)) continue;
                var name=PathName(parent+part);
                var a=File.GetAttributes(file);
                if (a.HasFlag(FileAttributes.ReparsePoint)) throw new InvalidDataException("Package links are disabled.");
                if (a.HasFlag(FileAttributes.Directory)) Walk(file,name+"/");
                else tree.Add(name,Data.Read(file,FileLimit));
            }
        }
        Walk(root,"");
        return tree.Seal();
    }
    internal static PackageTree Unpack(string archive,CancellationToken cancel=default)
    {
        Data.Regular(archive);
        using var input=new FileStream(archive,FileMode.Open,FileAccess.Read,FileShare.Read);
        if (input.Length>Limit+1024*1024) throw new InvalidDataException("Package archive is too large.");
        using var zip=new ZipArchive(input,ZipArchiveMode.Read,false);
        var tree=new PackageTree();
        if (zip.Entries.Count>5120) throw new InvalidDataException("Too many archive records.");
        foreach (var entry in zip.Entries)
        {
            cancel.ThrowIfCancellationRequested();
            int type=(entry.ExternalAttributes>>16)&0xf000;
            if (type is not (0 or 0x8000 or 0x4000) || (entry.ExternalAttributes&0x400)!=0)
                throw new InvalidDataException("Only regular package files and directories are allowed.");
            if (entry.FullName.EndsWith('/')) {PathName(entry.FullName[..^1]);continue;}
            if (entry.Length>FileLimit || entry.Length+tree.size>Limit) throw new InvalidDataException("Package expansion limit exceeded.");
            using var stream=entry.Open();
            var bytes=new byte[entry.Length];
            stream.ReadExactly(bytes);
            if (stream.ReadByte()!=-1) throw new InvalidDataException("Package size mismatch.");
            tree.Add(entry.FullName,bytes);
        }
        return tree.Seal();
    }
    internal void Archive(string file,CancellationToken cancel=default)
    {
        using var output=new FileStream(file,FileMode.CreateNew,FileAccess.Write,FileShare.None);
        using var zip=new ZipArchive(output,ZipArchiveMode.Create);
        foreach (var (name,content) in files)
        {
            cancel.ThrowIfCancellationRequested();
            var entry=zip.CreateEntry(name,CompressionLevel.Optimal);
            entry.LastWriteTime=new DateTimeOffset(2000,1,1,0,0,0,TimeSpan.Zero);
            using var stream=entry.Open();
            stream.Write(content);
        }
    }
    internal void Materialize(string folder,CancellationToken cancel=default)
    {
        var root=Path.GetFullPath(folder);
        var parent=Path.GetDirectoryName(root) ?? throw new InvalidDataException("Choose a package folder.");
        Directory.CreateDirectory(parent);
        Data.Regular(parent,true);
        if (Path.Exists(root)) throw new IOException("Destination already exists. "+root);
        string stage=Path.Combine(parent,".stage-"+Guid.NewGuid().ToString("N"));
        Directory.CreateDirectory(stage);
        try
        {
            foreach (var (name,bytes) in files)
            {
                cancel.ThrowIfCancellationRequested();
                string path=Path.Combine(stage,name);
                Directory.CreateDirectory(Path.GetDirectoryName(path)!);
                using var output=new FileStream(path,FileMode.CreateNew,FileAccess.Write,FileShare.None);
                output.Write(bytes);
            }
            PublishDirectory(stage,root,cancel,()=>
            {
                if (Folder(stage,cancel).Digest!=Digest) throw new IOException("Package changed during staging.");
            });
        }
        finally { if (Directory.Exists(stage)) Directory.Delete(stage,true); }
    }

    // On Windows a reader of a just-created child can transiently block
    // the rename. Never overwrite an existing destination or retry failed
    // validation. Re-validate the staged tree after each cancellable wait.
    internal static void PublishDirectory(string stage,string target,CancellationToken cancel,Action validate)
    {
        for (int attempt=0;;attempt++)
        {
            cancel.ThrowIfCancellationRequested();
            if (Path.Exists(target)) throw new IOException("Choose a new package destination.");
            Data.Regular(stage,true);
            validate();
            cancel.ThrowIfCancellationRequested();
            try {Directory.Move(stage,target);return;}
            catch (Exception e) when (attempt<6 && OperatingSystem.IsWindows() &&
                e is IOException or UnauthorizedAccessException &&
                unchecked((uint)e.HResult) is 0x80070005 or 0x80070020 or 0x80070021 &&
                !Path.Exists(target) && Directory.Exists(stage))
            {
                if (cancel.WaitHandle.WaitOne(16<<attempt)) cancel.ThrowIfCancellationRequested();
            }
        }
    }

    internal PackageTree Fork(string id)
    {
        Data.Id(id);
        if (Data.Reserved(id) || id==Spec.Id) throw new InvalidDataException("Choose a distinct developer namespace.");
        var copy=new PackageTree();
        foreach (var (name,bytes) in files)
        {
            if (name==Metadata)
                copy.Add(name,Data.Encode(Spec with {Id=id,Version="0.1.0",Title=Spec.Title+" (fork)"}));
            else copy.Add(name,bytes);
        }
        return copy.Seal();
    }
    internal static PackageTree Create(Descriptor descriptor,IEnumerable<KeyValuePair<string,byte[]>> content)
    {
        var tree=new PackageTree();
        tree.Add(Metadata,Data.Encode(descriptor));
        foreach (var (path,bytes) in content) tree.Add(path,bytes);
        return tree.Seal();
    }

    internal Review Inspect(string origin)
    {
        var requested=new List<string>();
        var warnings=new List<string>();
        if (HasEditor) requested.Add("In-process C# editor");
        if (Spec.Avalonia!=null) requested.Add("Avalonia "+Spec.Avalonia);
        if (HasRuntime) requested.Add("Runtime and export");
        if (Spec.Worker is { } worker) requested.Add("Isolated worker · "+worker.Protocol+" · "+worker.File);
        if (Spec.Worker?.Decoder is { } decoder)
            requested.Add($"Read one selected {string.Join(", ",decoder.Extensions)} file up to {decoder.InputBytes:N0} bytes. "+
                $"Return an embedded GLB up to {decoder.OutputBytes:N0} bytes in {decoder.TimeoutMilliseconds:N0} ms.");
        if (Hooks) warnings.Add("Build hooks blocked. "+string.Join(", ",Paths.Where(p=>Hook().IsMatch(p))));
        if (Native) warnings.Add("Native and prebuilt modules inactive. "+string.Join(", ",Paths.Where(p=>Binary().IsMatch(p))));
        if (Spec.Permissions!=null) requested.AddRange(Spec.Permissions);
        return new(Spec.Id,Spec.Title,Spec.Version,Digest,origin,requested.ToArray(),warnings.ToArray(),Paths.ToArray());
    }
}
