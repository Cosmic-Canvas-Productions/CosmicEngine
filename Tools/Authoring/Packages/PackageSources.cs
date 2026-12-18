using System.Diagnostics;
using System.Text;
using System.Text.RegularExpressions;

namespace Cosmic.Tools.Packages;

internal static class PackageCatalog
{
    internal const string Index="catalog.json";
    internal static Catalog Read(string directory)
    {
        Data.Regular(directory,true);
        var registry=Data.Decode<Catalog>(Data.Read(Path.Combine(directory,Index)));
        if (registry.Format!=1 || registry.Releases.Length>4096) throw new InvalidDataException("Invalid package catalog version or count.");
        var ids=new HashSet<(string,string)>();
        foreach (var release in registry.Releases)
        {
            if (release==null || !PackageTree.SafeName(release.Archive) || !Data.IsHash(release.Hash))
                throw new InvalidDataException("Invalid registry archive.");
            Data.Check(release.Package);
            if (!ids.Add((release.Package.Id,release.Package.Version)))
                throw new InvalidDataException("Duplicate registry version "+release.Package.Id+" "+release.Package.Version+".");
        }
        return registry;
    }

    internal static PackageTree Extract(string directory,Release release,CancellationToken cancel)
    {
        var tree=PackageTree.Unpack(Path.Combine(directory,release.Archive),cancel);
        if (tree.Digest!=release.Hash || Data.Fingerprint(tree.Spec)!=Data.Fingerprint(release.Package))
            throw new InvalidDataException("Registry metadata or content differs for "+release.Package.Id+".");
        return tree;
    }

    internal static Catalog Validate(string directory,CancellationToken cancel)
    {
        var catalog=Read(directory);
        foreach (var release in catalog.Releases) _=Extract(directory,release,cancel);
        return catalog;
    }

    internal static Catalog Generate(string directory,string[] packages,CancellationToken cancel)
    {
        if (packages.Length==0 || packages.Length>4096) throw new ArgumentException("Supply at least one source package.");
        directory=Path.GetFullPath(directory);
        if (Path.Exists(directory)) throw new IOException("Generate a catalog in a new directory.");
        var temp=directory+".stage-"+Guid.NewGuid().ToString("N");
        Directory.CreateDirectory(temp);
        try
        {
            var releases=new List<Release>();
            foreach (var path in packages)
            {
                cancel.ThrowIfCancellationRequested();
                var tree=Directory.Exists(path) ? PackageTree.Folder(path,cancel) : PackageTree.Unpack(path,cancel);
                var file=tree.Spec.Id+"-"+tree.Spec.Version+".cosmicpkg";
                tree.Archive(Path.Combine(temp,file),cancel);
                releases.Add(new(tree.Spec,tree.Digest,file));
            }
            var catalog=new Catalog(1,releases.OrderBy(r=>r.Package.Id,StringComparer.Ordinal)
                .ThenByDescending(r=>Semver.Parse(r.Package.Version)).ToArray());
            File.WriteAllBytes(Path.Combine(temp,Index),Data.Encode(catalog));
            PackageTree.PublishDirectory(temp,directory,cancel,()=>
            {
                if (Data.Fingerprint(Validate(temp,cancel))!=Data.Fingerprint(catalog))
                    throw new IOException("Registry changed during staging.");
            });
            return catalog;
        }
        finally { if (Directory.Exists(temp)) Directory.Delete(temp,true); }
    }

    internal static void Create(string folder,string id,string title,bool runtime)
    {
        Data.Id(id);
        if (Data.Reserved(id)) throw new InvalidDataException("The com.cosmic namespace belongs to the selected kit.");
        Dictionary<string,byte[]> files=[];
        files.Add("README.md",Encoding.UTF8.GetBytes("# "+title+"\n"));
        files.Add("Documentation/Guide.md",Encoding.UTF8.GetBytes("Install "+id+" through the Package Manager.\n"));
        string ns="Tools_"+id.Replace('.','_').Replace('-','_');
        if (runtime)
            files.Add("Runtime/Range.cs",Encoding.UTF8.GetBytes($$"""
                namespace {{ns}};

                /// <summary>A bounded progress value for gameplay and UI.</summary>
                public static class Range
                {
                    public static float Fraction(float amount,float maximum) =>
                        maximum>0 ? System.Math.Clamp(amount/maximum,0,1) : 0;
                }
                """));
        else
            files.Add("Editor/Selection.cs",Encoding.UTF8.GetBytes($$"""
                using Cosmic.Editor.UI;
                namespace {{ns}};

                [Tool("{{id}}.selection","Selection details")]
                public sealed class SelectionDetails : IEditorWindow
                {
                    public void Draw(IEditorContext context,IView view)
                    {
                        view.Label("Selection",true);
                        view.Button("Inspect selection",()=>
                        {
                            var snapshot=context.Capture();
                            context.Report(snapshot.Objects.Count==0 ? "Select an object." :
                                snapshot.Objects[^1].Name+"  "+snapshot.Objects[^1].Position);
                        });
                    }
                }
                """));
        PackageTree.Create(new(1,id,"0.1.0",title,"UNLICENSED",new()),files).Materialize(folder);
    }
}

internal static partial class GitPackage
{
    [GeneratedRegex(@"^(?:[0-9a-f]{40}|[0-9a-f]{64})$",RegexOptions.CultureInvariant)]
    internal static partial Regex Commit();
    internal static void Check(Source source)
    {
        string? revision=source.Ref;
        if (revision is not {Length:>0 and <=160} || revision[0]=='-' || revision.Contains("..") ||
            !revision.All(c=>char.IsAsciiLetterOrDigit(c) || c is '/' or '.' or '-' or '_'))
            throw new ArgumentException("Choose a Git branch, tag or exact commit.");
        if (source.Subfolder!=null) PackageTree.PathName(source.Subfolder);
        if (source.Location.StartsWith("https://",StringComparison.OrdinalIgnoreCase))
        {
            var uri=new Uri(source.Location,UriKind.Absolute);
            if (uri.UserInfo!="" || uri.Query!="" || uri.Fragment!="" || uri.Host=="")
                throw new ArgumentException("Use an HTTPS Git origin without embedded credentials or query parameters.");
        }
        else if (!Path.IsPathFullyQualified(source.Location) || source.Location.StartsWith(@"\\",StringComparison.Ordinal))
            throw new ArgumentException("Use a local absolute Git path or an explicit HTTPS URL.");
    }
    internal static async Task<(PackageTree Content,string Revision)> Fetch(Source source,string? locked,
        bool online,CancellationToken cancel)
    {
        Check(source);
        if (locked!=null && !Commit().IsMatch(locked)) throw new InvalidDataException("Invalid locked Git revision.");
        if (!online && source.Location.StartsWith("https://",StringComparison.OrdinalIgnoreCase))
            throw new InvalidOperationException("Git network access requires an explicit online operation.");
        string work=Directory.CreateTempSubdirectory("Cosmic-Resolve-").FullName;
        try
        {
            var config=Path.Combine(work,"empty.gitconfig");
            File.WriteAllText(config,"");
            async Task<string> Run(params string[] args)
            {
                var info=new ProcessStartInfo("git")
                {
                    UseShellExecute=false,CreateNoWindow=true,WorkingDirectory=work,
                    RedirectStandardInput=true,RedirectStandardError=true,RedirectStandardOutput=true
                };
                foreach (var key in info.Environment.Keys.Where(k=>k.StartsWith("GIT_",StringComparison.OrdinalIgnoreCase)).ToArray())
                    info.Environment.Remove(key);
                info.Environment["GIT_CONFIG_NOSYSTEM"]="1";
                info.Environment["GIT_CONFIG_GLOBAL"]=config;
                info.Environment["GIT_TERMINAL_PROMPT"]="0";
                info.Environment["GIT_ALLOW_PROTOCOL"]=source.Location.StartsWith("https://",StringComparison.OrdinalIgnoreCase) ? "https" : "file";
                foreach (var arg in new[]{"-c","credential.helper=","-c","http.followRedirects=false","-c","core.hooksPath=" + Path.Combine(work,"hooks-disabled")}.Concat(args))
                    info.ArgumentList.Add(arg);
                var report=await ProjectCompiler.Execute(info,"Git package fetch",TimeSpan.FromMinutes(2),cancel).ConfigureAwait(false);
                if (report.ExitCode!=0) throw new IOException(report.Output);
                return report.Output.Trim();
            }
            // No checkout, filters, submodules, code execution or package-supplied hooks.
            await Run("init","--quiet","--bare","--template=","repo");
            await Run("--git-dir=repo","fetch","--quiet","--no-tags","--no-recurse-submodules","--depth=1",
                "--",source.Location,locked ?? source.Ref!);
            var commit=await Run("--git-dir=repo","rev-parse","--verify","FETCH_HEAD^{commit}");
            if (!Commit().IsMatch(commit) || locked!=null && commit!=locked)
                throw new IOException("Git did not resolve the required commit.");
            string tree=commit+(source.Subfolder==null ? "" : ":"+source.Subfolder);
            await Run("--git-dir=repo","archive","--format=zip","--output=package.zip",tree);
            return (PackageTree.Unpack(Path.Combine(work,"package.zip"),cancel),commit);
        }
        finally
        {
            try
            {
                foreach (var file in Directory.EnumerateFiles(work,"*",SearchOption.AllDirectories))
                    if (File.GetAttributes(file).HasFlag(FileAttributes.ReadOnly)) File.SetAttributes(file,FileAttributes.Normal);
                Directory.Delete(work,true);
            }
            catch (Exception e) when (e is IOException or UnauthorizedAccessException) {Console.Error.WriteLine(e.Message);}
        }
    }
}
