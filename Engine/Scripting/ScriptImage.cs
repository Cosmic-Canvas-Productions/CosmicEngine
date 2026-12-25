using System.Buffers.Binary;
using System.Reflection;
using System.Reflection.Metadata;
using System.Reflection.Metadata.Ecma335;
using System.Reflection.PortableExecutable;
using System.Runtime.Loader;
using System.Security.Cryptography;
using System.Text;

namespace Cosmic;

// The caller chooses a trusted game. Only read the
// entry DLL, statically referenced and declared sibling DLLs. Snapshot all
// managed bytes before loading code, including lazily used dependencies.
internal sealed partial class ScriptImage
{
    // One fixed game per host process. Both authoring frontends use the
    // player's exact trust boundary even if reload was not requested.
    internal static Assembly LoadTrusted(string path)=>
        new Context(new ScriptImage(Path.GetFullPath(path),default,false),collectible:false).LoadGame();

    internal string Digest { get; }
    internal string NativeDigest { get; }
    internal string Name { get; }
    internal int Assemblies { get; }
    internal bool HasNativeLibraries=>native.Count!=0;
    internal IEnumerable<string> ManagedFileNames=>
        (managed ?? throw new InvalidOperationException("The build has already loaded")).Keys.Select(name=>name+".dll");
    private Dictionary<string,byte[]>? managed;
    private readonly Dictionary<string,(string Path,byte[] Hash)> native = new(StringComparer.OrdinalIgnoreCase);
    private readonly HashSet<string> declared=new(StringComparer.OrdinalIgnoreCase);

    internal ScriptImage(string path, CancellationToken token, bool inspect)
    {
        if (!inspect) managed = new(StringComparer.OrdinalIgnoreCase);
        var names = new HashSet<string>(StringComparer.OrdinalIgnoreCase);
        string folder = Path.GetDirectoryName(path)!;
        long remaining = 256L*1024*1024;
        var pending = new Queue<string>();
        var loaded = new HashSet<string>(StringComparer.OrdinalIgnoreCase);
        var hashes = new SortedDictionary<string,byte[]>(StringComparer.Ordinal);
        var nativeHashes = new SortedDictionary<string,byte[]>(StringComparer.Ordinal);
        var modules = new HashSet<string>(StringComparer.OrdinalIgnoreCase);
        string? root = null;
        pending.Enqueue(path);
        while (pending.TryDequeue(out var file))
        {
            token.ThrowIfCancellationRequested();
            if (!loaded.Add(file)) continue;
            using var inputFile = new FileStream(file,FileMode.Open,FileAccess.Read,FileShare.Read | FileShare.Delete);
            var length = inputFile.Length;
            if (length==0 || length>remaining) throw new BadImageFormatException("Expected a complete script build up to 256 MiB");
            remaining -= length;
            byte[]? bytes = null;
            byte[] hash;
            if (inspect)
            {
                // Polling an unchanged build should not put a whole copy
                // of every assembly on the large object heap.
                hash = SHA256.HashData(inputFile);
                inputFile.Position = 0;
            }
            else
            {
                bytes = GC.AllocateUninitializedArray<byte>((int)length);
                inputFile.ReadExactly(bytes);
                hash = SHA256.HashData(bytes);
            }
            using var pe = bytes == null ? new PEReader(inputFile,PEStreamOptions.LeaveOpen)
                                         : new PEReader(new MemoryStream(bytes,writable:false));
            if (!pe.HasMetadata) throw new BadImageFormatException("The selected file is not a managed assembly");
            var metadata = pe.GetMetadataReader();
            if (!metadata.IsAssembly) throw new BadImageFormatException("Expected a complete game assembly");
            string name = metadata.GetString(metadata.GetAssemblyDefinition().Name);
            if (string.IsNullOrEmpty(name) || name.Equals(typeof(Behaviour).Assembly.GetName().Name,StringComparison.OrdinalIgnoreCase) ||
                !names.Add(name)) throw new BadImageFormatException("Invalid or duplicate script assembly name");
            if (root != null && !name.Equals(Path.GetFileNameWithoutExtension(file),StringComparison.OrdinalIgnoreCase))
                throw new BadImageFormatException("A referenced file has the wrong assembly identity");
            if (bytes != null) managed!.Add(name,bytes);
            root ??= name;
            hashes.Add(name,hash);
            foreach (var handle in metadata.AssemblyReferences)
            {
                string dependency = metadata.GetString(metadata.GetAssemblyReference(handle).Name);
                if (dependency.Equals(typeof(Behaviour).Assembly.GetName().Name,StringComparison.OrdinalIgnoreCase)) continue;
                string sibling = Sibling(folder,dependency+".dll");
                if (File.Exists(sibling)) pending.Enqueue(sibling);
            }
            void IncludeNative(string module,bool required)
            {
                if (modules.Contains(module)) return;
                string fileName = module.EndsWith(".dll",StringComparison.OrdinalIgnoreCase) ? module : module+".dll";
                // Different import spellings can bind one file. Preserve the
                // module names in the build digest and ship each DLL once.
                if (native.TryGetValue(fileName,out var existing))
                {
                    modules.Add(module);
                    nativeHashes.Add(module,existing.Hash);
                    return;
                }
                string sidecar = Sibling(folder,fileName);
                if (!File.Exists(sidecar))
                {
                    if (required) throw new FileNotFoundException("Missing native game dependency "+fileName,sidecar);
                    return;
                }
                if ((File.GetAttributes(sidecar)&FileAttributes.ReparsePoint)!=0)
                    throw new InvalidDataException("A native dependency cannot be a link. "+fileName);
                using var input = File.OpenRead(sidecar);
                var fingerprint = SHA256.HashData(input);
                modules.Add(module);
                nativeHashes.Add(module,fingerprint);
                native.Add(fileName,(sidecar,fingerprint));
            }
            foreach (var (leaf,isNative) in DeclaredLibraries.Read(metadata))
            {
                if (isNative) { IncludeNative(leaf,true); continue; }
                string dependency=Sibling(folder,leaf);
                if (!File.Exists(dependency)) throw new FileNotFoundException("Missing managed game dependency "+leaf,dependency);
                if ((File.GetAttributes(dependency)&FileAttributes.ReparsePoint)!=0)
                    throw new InvalidDataException("A managed dependency cannot be a link. "+leaf);
                if (declared.Add(Path.GetFileNameWithoutExtension(leaf))) pending.Enqueue(dependency);
            }
            for (int i=1; i<=metadata.GetTableRowCount(TableIndex.ModuleRef); ++i)
                IncludeNative(metadata.GetString(metadata.GetModuleReference(MetadataTokens.ModuleReferenceHandle(i)).Name),false);
        }
        token.ThrowIfCancellationRequested();
        foreach (var name in names)
            if (native.ContainsKey(name+".dll"))
                throw new InvalidDataException($"Game dependency '{name}.dll' cannot be both managed and native.");
        Name = root!;
        Assemblies = hashes.Count;
        Digest = Combine(hashes);
        NativeDigest = Combine(nativeHashes,includeNames:true);
    }

    // Archive only the exact dependency closure that we inspected. This
    // happens before the load context consumes the managed bytes.
    internal void WriteBundle(string directory,CancellationToken cancel)
    {
        var files=new HashSet<string>(StringComparer.OrdinalIgnoreCase);
        foreach (var (name,bytes) in managed ?? throw new InvalidOperationException("The build has already loaded"))
        {
            cancel.ThrowIfCancellationRequested();
            string path=Sibling(directory,name+".dll");
            if (!files.Add(path)) throw new InvalidDataException("Duplicate game library");
            using var output=new FileStream(path,FileMode.CreateNew,FileAccess.Write,FileShare.None);
            output.Write(bytes);
            output.Flush(true);
        }
        foreach (var entry in native.Values)
        {
            cancel.ThrowIfCancellationRequested();
            string path=Sibling(directory,Path.GetFileName(entry.Path));
            if (!files.Add(path)) throw new InvalidDataException("Duplicate game library "+Path.GetFileName(path));
            using var input=File.OpenRead(entry.Path);
            if (!SHA256.HashData(input).AsSpan().SequenceEqual(entry.Hash))
                throw new IOException("Native game library changed during the build");
            input.Position=0;
            using var output=new FileStream(path,FileMode.CreateNew,FileAccess.Write,FileShare.None);
            input.CopyTo(output);
            output.Flush(true);
        }
    }

    private static string Sibling(string folder, string file)
    {
        if (file != Path.GetFileName(file) || file.IndexOfAny(Path.GetInvalidFileNameChars()) >= 0 ||
            file is "." or ".." or "") throw new BadImageFormatException("Use simple assembly and native module names");
        return Path.Combine(folder,file);
    }

    private static string Combine(SortedDictionary<string,byte[]> hashes, bool includeNames = false)
    {
        if (!includeNames && hashes.Count == 1) return Convert.ToHexStringLower(hashes.First().Value);
        using var digest = IncrementalHash.CreateHash(HashAlgorithmName.SHA256);
        Span<byte> size = stackalloc byte[4];
        foreach (var (name,hash) in hashes)
        {
            var bytes = Encoding.UTF8.GetBytes(name);
            BinaryPrimitives.WriteInt32LittleEndian(size,bytes.Length);
            digest.AppendData(size);
            digest.AppendData(bytes);
            digest.AppendData(hash);
        }
        return Convert.ToHexStringLower(digest.GetHashAndReset());
    }

    // The host and the game must agree on the identity of Behaviour.
    // Private dependencies live in a game context. Framework
    // assemblies fall back to the default load context.
    internal sealed class Context(ScriptImage image,bool collectible=true) : AssemblyLoadContext(image.Name,isCollectible:collectible)
    {
        // Keep only verified names after loading. Retaining Assembly instances
        // on the load context can prevent collection after a script reload.
        private readonly HashSet<string> components=new(StringComparer.OrdinalIgnoreCase);
        internal IEnumerable<Assembly> ComponentAssemblies=>Assemblies.Where(a=>components.Contains(a.GetName().Name!));

        internal Assembly LoadGame()
        {
            var root = Read(image.managed![image.Name]);
            // Force resolution of static references while the previous
            // game is still usable. No behaviour constructors run here.
            var pending = new Queue<Assembly>();
            var visited = new HashSet<Assembly>();
            pending.Enqueue(root);
            foreach (var name in image.declared)
                pending.Enqueue(LoadFromAssemblyName(new AssemblyName { Name=name }));
            while (pending.TryDequeue(out var target))
            {
                if (!visited.Add(target)) continue;
                foreach (var reference in target.GetReferencedAssemblies())
                {
                    var assembly = LoadFromAssemblyName(reference);
                    if (GetLoadContext(assembly) == this) pending.Enqueue(assembly);
                }
            }
            // Static references are now in the context's own assembly
            // cache. Drop the source bytes even if a script keeps the
            // retired load context alive long after replacement.
            foreach (var member in visited)
                if (GetLoadContext(member)==this && image.managed!.ContainsKey(member.GetName().Name!) &&
                    member.GetReferencedAssemblies().Any(id=>AssemblyName.ReferenceMatchesDefinition(id,typeof(Behaviour).Assembly.GetName())))
                    components.Add(member.GetName().Name!);
            Volatile.Write(ref image.managed,null);
            return root;
        }
        private Assembly Read(byte[] data)
        {
            using var stream = new MemoryStream(data,0,data.Length,writable:false,publiclyVisible:true);
            return LoadFromStream(stream);
        }
        protected override Assembly? Load(AssemblyName requested)
        {
            if (AssemblyName.ReferenceMatchesDefinition(requested,typeof(Behaviour).Assembly.GetName()))
                return typeof(Behaviour).Assembly;
            var pending = Volatile.Read(ref image.managed);
            return pending != null && requested.Name != null && pending.TryGetValue(requested.Name,out var bytes)
                ? Read(bytes) : null;
        }
        protected override nint LoadUnmanagedDll(string name)
        {
            if (!image.native.TryGetValue(name,out var entry) &&
                !image.native.TryGetValue(name+".dll",out entry)) return 0;
            // Native imports can be resolved on first play. On Windows,
            // hold a read-only share through loading to prevent a rebuild
            // swapping the library after this final fingerprint check.
            using var library = File.OpenRead(entry.Path);
            if (!SHA256.HashData(library).AsSpan().SequenceEqual(entry.Hash))
                throw new DllNotFoundException("Native game library changed. Restart the host");
            return LoadUnmanagedDllFromPath(HostPath.Native(entry.Path));
        }
    }
}
