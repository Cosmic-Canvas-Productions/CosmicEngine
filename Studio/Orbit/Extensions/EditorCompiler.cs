using System.Buffers.Binary;
using System.Diagnostics;
using System.Reflection;
using System.Runtime.InteropServices;
using System.Runtime.Loader;
using System.Security.Cryptography;
using System.Text;
using Cosmic.Editor.Avalonia;
using Cosmic.Editor.UI;
using Cosmic.Tools;
using Cosmic.Tools.Packages;

namespace Cosmic.Studio;

internal sealed record SourceUnit(string Id,string Root,bool Advanced,string? Approved=null,string? ForkNamespace=null,
    string? Authority=null,string[]? References=null);
internal sealed record EditorSnapshot(SourceUnit Unit,string Digest,SortedDictionary<string,byte[]> Sources);
internal sealed record EditorBinary(EditorSnapshot Input,byte[]? Image,string Output,double Milliseconds);

internal static class EditorCompiler
{
    internal static EditorSnapshot Inspect(SourceUnit unit,CancellationToken cancel)
    {
        var sources=new SortedDictionary<string,byte[]>(StringComparer.Ordinal);
        int budget=8*1024*1024, directories=0;
        void Scan(string directory,int level)
        {
            cancel.ThrowIfCancellationRequested();
            if (++directories>512 || level>16) throw new InvalidDataException("Too many editor script folders.");
            if ((File.GetAttributes(directory)&FileAttributes.ReparsePoint)!=0)
                throw new IOException("Editor source must be local. "+directory);
            foreach (var file in Directory.EnumerateFileSystemEntries(directory))
            {
                cancel.ThrowIfCancellationRequested();
                var a=File.GetAttributes(file);
                if ((a&FileAttributes.ReparsePoint)!=0) throw new IOException("Linked editor inputs are disabled. "+file);
                if ((a&FileAttributes.Directory)!=0)
                {
                    if (Path.GetFileName(file) is not ("obj" or "bin" or ".git")) Scan(file,level+1);
                    continue;
                }
                if (!file.EndsWith(".cs",StringComparison.OrdinalIgnoreCase)) continue;
                if (sources.Count>=512) throw new InvalidDataException("Too many editor scripts.");
                using var input=new FileStream(file,FileMode.Open,FileAccess.Read,FileShare.Read|FileShare.Delete);
                if (input.Length>budget) throw new InvalidDataException("Editor scripts exceed 8 MiB.");
                var bytes=new byte[input.Length];
                input.ReadExactly(bytes);
                budget-=bytes.Length;
                sources.Add(Path.GetRelativePath(unit.Root,file).Replace('\\','/'),bytes);
            }
        }
        if (Directory.Exists(unit.Root)) Scan(unit.Root,1);
        return Snapshot(unit,sources);
    }

    internal static SourceUnit Package(PackageStore store,PackageSet set,Locked release,PackageTree content)
    {
        string directory=release.Origin.Kind==SourceKind.Embedded ? store.Embedded(release.Id) : store.Address(release.Hash);
        var source=new SourceUnit(store.Scope+"/"+release.Id,Path.Combine(directory,"Editor"),content.Spec.Avalonia!=null,
            ForkNamespace:release.Base!=null && release.Id!=release.Base.Id ? release.Id : null,
            Authority:PackageStore.Authority(set,release));
        var sources=new SortedDictionary<string,byte[]>(StringComparer.Ordinal);
        foreach (var path in content.Paths.Where(x=>x.StartsWith("Editor/",StringComparison.Ordinal) && x.EndsWith(".cs",StringComparison.OrdinalIgnoreCase)))
            sources.Add(path[7..],content.FileBytes(path));
        return source with {Approved=Snapshot(source,sources).Digest};
    }

    internal static PackageTree Promote(string game,string id,string title,bool advanced,string parent,CancellationToken cancel)
    {
        Data.Id(id);
        if (Data.Reserved(id)) throw new InvalidDataException("Choose your own package namespace.");
        var editor=Path.Combine(game,"Editor");
        string target=Path.GetFullPath(Path.Combine(parent,id));
        if (target.StartsWith(Path.TrimEndingDirectorySeparator(editor)+Path.DirectorySeparatorChar,StringComparison.OrdinalIgnoreCase))
            throw new InvalidOperationException("Keep the new package outside the local Editor directory.");
        var snap=Inspect(new("local",editor,advanced),cancel);
        if (snap.Sources.Count==0) throw new InvalidOperationException("There are no local editor scripts to package.");
        var tree=PackageTree.Create(new(1,id,"0.1.0",title,"UNLICENSED",new(),Avalonia:advanced ? "12.2.2" : null),
            snap.Sources.Select(x=>KeyValuePair.Create("Editor/"+x.Key,x.Value)));
        tree.Materialize(target,cancel);
        return tree;
    }

    private static EditorSnapshot Snapshot(SourceUnit unit,SortedDictionary<string,byte[]> sources)
    {
        using var hash=IncrementalHash.CreateHash(HashAlgorithmName.SHA256);
        void Add(ReadOnlySpan<byte> bytes)
        {
            Span<byte> length=stackalloc byte[4];
            BinaryPrimitives.WriteInt32LittleEndian(length,bytes.Length);
            hash.AppendData(length);hash.AppendData(bytes);
        }
        Add(Encoding.UTF8.GetBytes(unit.Id));
        Add([unit.Advanced ? (byte)1 : (byte)0]);
        // A helper's bytes, granted version or origin can change without
        // changing any of the consuming editor's own source files.
        if (unit.Authority!=null) Add(Encoding.UTF8.GetBytes(unit.Authority));
        foreach (var (name,bytes) in sources) {Add(Encoding.UTF8.GetBytes(name));Add(bytes);}
        var digest=Convert.ToHexString(hash.GetHashAndReset());
        if (unit.Approved!=null && unit.Approved!=digest)
            throw new InvalidDataException("Changed editor sources need review. "+unit.Id);
        return new(unit,digest,sources);
    }

    private static string Current(string parent)
    {
        var entry=Directory.EnumerateDirectories(parent)
            .Select(d=>(Dir:d,Version:Version.TryParse(Path.GetFileName(d),out var v) ? v : null))
            .Where(item=>item.Version?.Major==10).OrderByDescending(item=>item.Version).FirstOrDefault();
        return entry.Dir ?? throw new FileNotFoundException("Install the .NET 10 SDK to compile Studio tools.");
    }

    // Invoke the trusted SDK compiler directly. Only the SDK, host API and
    // host-compiled images of approved direct dependencies can be referenced.
    // No extension project, MSBuild targets, response files or analyzers run.
    internal static async Task<EditorBinary> Compile(EditorSnapshot input,IReadOnlyDictionary<string,byte[]> images,CancellationToken cancel)
    {
        var start=Stopwatch.GetTimestamp();
        if (input.Sources.Count==0) return new(input,null,"",0);
        string runtime=new DirectoryInfo(RuntimeEnvironment.GetRuntimeDirectory()).Parent!.Parent!.Parent!.FullName;
        var sdk=Current(Path.Combine(runtime,"sdk"));
        var pack=Current(Path.Combine(runtime,"packs","Microsoft.NETCore.App.Ref"));
        var root=Directory.CreateTempSubdirectory("Cosmic-Editor-").FullName;
        try
        {
            var info=new ProcessStartInfo(Path.Combine(runtime,"dotnet.exe"))
            {
                UseShellExecute=false,CreateNoWindow=true,WorkingDirectory=root,RedirectStandardInput=true,
                RedirectStandardOutput=true,RedirectStandardError=true,StandardOutputEncoding=Encoding.UTF8,
                StandardErrorEncoding=Encoding.UTF8
            };
            var args=info.ArgumentList;
            args.Add(Path.Combine(sdk,"Roslyn","bincore","csc.dll"));
            string assembly="Tool_"+input.Digest[..20]+".dll";
            foreach (var argument in new[]{"/noconfig","/nostdlib+","/nologo","/utf8output","/langversion:14",
                "/nullable:enable","/target:library","/deterministic+","/optimize+","/out:"+assembly}) args.Add(argument);
            foreach (var dll in Directory.EnumerateFiles(Path.Combine(pack,"ref","net10.0"),"*.dll"))
                args.Add("/reference:"+dll);
            foreach (var lib in new[]{typeof(IView).Assembly,typeof(Cosmic.UI.Component).Assembly,typeof(Behaviour).Assembly})
                args.Add("/reference:"+lib.Location);
            if (input.Unit.Advanced)
            {
                args.Add("/reference:"+typeof(IAvaloniaPanel).Assembly.Location);
                foreach (var lib in new[]{typeof(Control).Assembly,typeof(AvaloniaObject).Assembly,typeof(Avalonia.Media.Brush).Assembly}.Distinct())
                    args.Add("/reference:"+lib.Location);
            }
            int dependency=0;
            foreach (var id in input.Unit.References ?? [])
            {
                if (!images.TryGetValue(id,out var bytes)) throw new InvalidDataException("Missing approved editor reference "+id+".");
                string path=$"Reference{dependency++:D4}.dll";
                await File.WriteAllBytesAsync(Path.Combine(root,path),bytes,cancel).ConfigureAwait(false);
                args.Add("/reference:"+path);
            }
            int i=0;
            Dictionary<string,string> files=[];
            foreach (var (relative,bytes) in input.Sources)
            {
                string name=$"Input{i++:D4}.cs";
                files.Add(name,relative);
                await File.WriteAllBytesAsync(Path.Combine(root,name),bytes,cancel).ConfigureAwait(false);
                args.Add(name);
            }
            var report=await ProjectCompiler.Execute(info,"editor compilation",TimeSpan.FromSeconds(90),cancel).ConfigureAwait(false);
            string output=report.Output;
            foreach (var (temporary,actual) in files) output=output.Replace(temporary,actual,StringComparison.Ordinal);
            if (report.ExitCode!=0) throw new InvalidDataException(input.Unit.Id+" · "+output);
            var image=await File.ReadAllBytesAsync(Path.Combine(root,assembly),cancel).ConfigureAwait(false);
            return new(input,image,output,Stopwatch.GetElapsedTime(start).TotalMilliseconds);
        }
        finally
        {
            // The folder is allocated by the OS exclusively for this build.
            try {Directory.Delete(root,true);} catch (IOException e){Console.Error.WriteLine(e.Message);}
        }
    }
}

internal sealed record Registration(string Id,string Title,object Provider,string Origin)
{
    internal string Key=>Origin+"/"+Id;
}

internal sealed class ToolModule : AssemblyLoadContext,IDisposable
{
    internal readonly List<Registration> Tools=[];
    internal readonly string Digest;
    internal readonly byte[]? Image;
    private readonly Dictionary<string,Assembly> references=new(StringComparer.OrdinalIgnoreCase);
    private Assembly? library;
    private readonly CancellationTokenSource lifetime=new();
    internal CancellationToken Lifetime=>lifetime.Token;
    private bool disposed;

    internal ToolModule(EditorBinary binary,IReadOnlyDictionary<string,ToolModule> dependencies) : base(binary.Input.Unit.Id,isCollectible:true)
    {
        Digest=binary.Input.Digest;
        Image=binary.Image;
        try
        {
            if (Image==null) return;
            foreach (var id in binary.Input.Unit.References ?? [])
            {
                if (!dependencies.TryGetValue(id,out var module) || module.library is not { } shared)
                    throw new InvalidDataException("Editor dependency is inactive · "+id);
                references.Add(shared.GetName().Name!,shared);
            }
            library=LoadFromStream(new MemoryStream(Image,false));
            foreach (var type in library.ExportedTypes.OrderBy(t=>t.FullName,StringComparer.Ordinal))
            {
                if (type.GetCustomAttribute<ToolAttribute>() is not { } tag) continue;
                if (Tools.Count>=128 || type.IsAbstract || type.ContainsGenericParameters)
                    throw new InvalidOperationException("Invalid extension type "+type.Name+".");
                Validate(tag);
                var tool=Activator.CreateInstance(type) ?? throw new InvalidOperationException("Cannot create "+type.Name);
                var prefix=binary.Input.Unit.ForkNamespace;
                string registration=prefix==null ? tag.Id : prefix+"."+tag.Id;
                Tools.Add(new(registration,tag.Title+(prefix==null ? "" : " · "+prefix),tool,binary.Input.Unit.Id));
                if (tool is IAvaloniaPanel && !binary.Input.Unit.Advanced)
                    throw new InvalidOperationException("Advanced panel access has not been granted.");
                if (tool is not (IEditorWindow or IEditorCommand or ICustomInspector or IInspectorPanel or IPropertyDrawer or IRepositoryProvider or IAvaloniaPanel))
                    throw new InvalidOperationException("Unknown editor contract "+type.FullName);
                if (tool is ICustomInspector {Script:0} or IPropertyDrawer {Script:0})
                    throw new InvalidOperationException("Script zero is reserved.");
            }
        }
        catch {Dispose();throw;}
    }
    private static void Validate(ToolAttribute tag)
    {
        string id=tag.Id;
        if (string.IsNullOrEmpty(id) || id.Length>128 || id.Split('.').Length<2 ||
            id.Split('.').Any(part=>part.Length==0 || !char.IsAsciiLetter(part[0]) ||
                !part.All(c=>char.IsAsciiLetterOrDigit(c) || c is '-' or '_')) ||
            id.StartsWith("core.",StringComparison.OrdinalIgnoreCase) || id.StartsWith("studio.",StringComparison.OrdinalIgnoreCase) ||
            string.IsNullOrWhiteSpace(tag.Title) || tag.Title.Length>96 || tag.Title.Any(char.IsControl))
            throw new InvalidDataException("Invalid or reserved extension registration "+id+".");
    }
    protected override Assembly? Load(AssemblyName requested)
    {
        if (requested.Name is { } name && references.TryGetValue(name,out var helper)) return helper;
        if (requested.Name?.StartsWith("Tool_",StringComparison.OrdinalIgnoreCase)==true)
            throw new FileNotFoundException("Undeclared editor assembly "+requested.Name+".");
        var shared=Default.Assemblies.FirstOrDefault(a=>AssemblyName.ReferenceMatchesDefinition(requested,a.GetName()));
        if (shared!=null && requested.Name?.StartsWith("Avalonia",StringComparison.Ordinal)==true &&
            requested.Version!=shared.GetName().Version) throw new InvalidDataException("Incompatible Avalonia version.");
        return shared;
    }
    public void Dispose()
    {
        if (disposed) return;
        disposed=true;
        try {lifetime.Cancel();} catch (Exception e){Console.Error.WriteLine(e.Message);}
        foreach (var entry in Tools)
            try {(entry.Provider as IDisposable)?.Dispose();} catch (Exception e){Console.Error.WriteLine(e.Message);}
        Tools.Clear();
        references.Clear();
        library=null;
        lifetime.Dispose();
        Unload();
    }
}
