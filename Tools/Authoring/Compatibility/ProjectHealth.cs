using Cosmic.Tools.Packages;
using System.Text.Json;
using System.Text.Json.Serialization;
using static Cosmic.Tools.Metadata;

namespace Cosmic.Tools;

[JsonConverter(typeof(JsonStringEnumConverter<FileRole>))]
internal enum FileRole { Shared, Generated, Private, Retained, Review }
internal sealed record OwnedFile(string Path,long Bytes,FileRole Role,bool Directory=false);
internal sealed record HealthIssue(string Severity,string Subject,string Consumer,string Detail);
internal sealed record ObjectSummary(string Scene,string Id,string Parent,string Name,string[] Components);
internal sealed record ResourceSummary(string Group,string Id,string Name,string Source);
internal sealed record PackageSummary(string Id,string Version,string Kind,string Digest,string State);
internal sealed record HealthReport(string Root,string Name,string? Project,string? Pin,string? Installation,string? Api,
    int? Format,string? Content,string[] Requirements,Compatibility[] Operations,OwnedFile[] Files,
    ObjectSummary[] Objects,ResourceSummary[] Resources,PackageSummary[] Packages,HealthIssue[] Findings,bool Truncated)
{
    public bool Ready=>Operations.Any(x=>x.Operation=="edit" && x.CanOpen) && !Findings.Any(x=>x.Severity=="Error");
    public bool CanUpgrade=>Operations.Any(x=>x.Operation=="edit" && x.MayUpgrade);
}

// The same plain-data inspector backs the start screen, CLI, project panel
// and permission-filtered MCP pages. No MSBuild evaluation, processes,
// repository commands, package restore, recovery, imports or reflection.
internal sealed partial class ProjectHealth
{
    private readonly string root;
    private readonly CancellationToken cancel;
    private readonly string? profile;
    private readonly List<OwnedFile> files=[];
    private readonly List<HealthIssue> issues=[];
    private readonly List<ObjectSummary> objects=[];
    private readonly List<ResourceSummary> resources=[];
    private readonly List<PackageSummary> packages=[];
    private readonly HashSet<string> names=new(StringComparer.OrdinalIgnoreCase);
    private readonly HashSet<string> assets=new(StringComparer.Ordinal);
    private int remaining=100000;
    private bool truncated;
    private readonly HashSet<string> documents=new(Paths);
    private long metadataBudget=256L<<20;
    private ProjectHealth(string root,string? profile,CancellationToken cancel)
        =>(this.root,this.profile,this.cancel)=(root,profile,cancel);

    internal static FileRole Classify(string file)
    {
        var name=file.Replace('\\','/').ToLowerInvariant();
        string first=name.Split('/',2)[0];
        if (first is ".git" or ".vs" or ".idea" or "userdata" or ".vscode" || name.StartsWith("scenes/.cosmic-recovery") ||
            name.EndsWith(".bak") || name.EndsWith(".cosmic-lock") || name.EndsWith("/.packages.lease") ||
            name.StartsWith("packages/.pending") || name.Contains(".cosmic-recovery/")) return FileRole.Private;
        if (first is "library" or "bin" or "obj") return FileRole.Generated;
        if (first is "builds" or "recordings" || name.EndsWith(".creplay")) return FileRole.Retained;
        if (first is "assets" or "scripts" or "api" or "scenes" or "prefabs" or "editor" or "packages" or "incoming" or
            "settings" or "projectsettings" or "tests" or "documentation" or "game.cosmicproject" or "game.cosmicversion" or
            "game.csproj" or ".gitignore" or ".gitattributes" or "readme.md" or "global.json" or "nuget.config" or
            ".editorconfig" || !name.Contains('/') && (name.EndsWith(".cs") || name.EndsWith(".props") || name.EndsWith(".targets")))
            return FileRole.Shared;
        return FileRole.Review;
    }

    private void Issue(string subject,string consumer,string detail,string severity="Error")
    {
        if (issues.Count>=512) {truncated=true;return;}
        string Short(string value,int length)=>value.Length<=length ? value : value[..length]+"…";
        issues.Add(new(severity,Short(subject,320),Short(consumer,320),Short(detail.Replace(root,".",StringComparison.OrdinalIgnoreCase),800)));
    }
    private static bool Recoverable(Exception e)=>e is IOException or InvalidOperationException or UnauthorizedAccessException or
        InvalidDataException or UnsupportedProject or ArgumentException or JsonException or FormatException or OverflowException or
        KeyNotFoundException or NotSupportedException;
    private void Visit(string directory,string parent,int depth)
    {
        Require(depth<=48,"Directory depth exceeds the 48-level inspection limit.");
        Regular(directory,true);
        foreach (var item in new DirectoryInfo(directory).EnumerateFileSystemInfos())
        {
            cancel.ThrowIfCancellationRequested();
            Require(--remaining>=0,"Inspection reached the 100,000-entry limit.");
            string name=parent+item.Name;
            if (name.Length>1024 || !LocalName(item.Name) || !names.Add(name))
            {
                Issue(name,parent,"Ambiguous or unsupported file name.");
                continue;
            }
            if ((item.Attributes&FileAttributes.ReparsePoint)!=0)
            {
                Issue(name,parent,"Linked content skipped. Use ordinary local inputs for a portable game.");
                continue;
            }
            var role=Classify(name);
            if (item is DirectoryInfo)
            {
                if (role is FileRole.Generated or FileRole.Private or FileRole.Retained)
                    files.Add(new(name,0,role,true));
                else Visit(item.FullName,name+"/",depth+1);
            }
            else
            {
                files.Add(new(name,((FileInfo)item).Length,role));
                if (role==FileRole.Review && !name.StartsWith("Incoming/",StringComparison.OrdinalIgnoreCase))
                    Issue(name,"File inventory","Review ownership before sharing or excluding this file.","Review");
            }
        }
    }

    internal static OwnedFile[] Inputs(string directory,CancellationToken cancel)
    {
        string path=Path.GetFullPath(directory);
        var review=new ProjectHealth(path,null,cancel);
        review.Visit(path,"",0);
        if (review.issues.Any(i=>i.Severity=="Error"))
            throw new InvalidDataException("Open Project health to review linked or ambiguous paths.");
        return review.files.Where(f=>f.Role==FileRole.Shared && !f.Directory && !f.Path.EndsWith("/.gitkeep"))
            .OrderBy(f=>f.Path,StringComparer.OrdinalIgnoreCase).ToArray();
    }

    private static string Text(JsonElement obj,string name,string fallback="")
    {
        if (obj.ValueKind!=JsonValueKind.Object || !obj.TryGetProperty(name,out var field)) return fallback;
        var text=field.ValueKind==JsonValueKind.String ? field.GetString()! :
            field.ValueKind==JsonValueKind.Number ? field.GetRawText() : fallback;
        return text.Length<=1024 ? text : throw new InvalidDataException("Invalid "+name+" length.");
    }
    private JsonDocument Document(string relative,int max=8<<20)
    {
        cancel.ThrowIfCancellationRequested();
        string path=ProjectInspection.Source(root,relative);
        var bytes=Bytes(path,max);
        Require((metadataBudget-=bytes.Length)>=0,"Inspection reached its metadata budget.");
        return JsonDocument.Parse(bytes,new JsonDocumentOptions{MaxDepth=48,AllowDuplicateProperties=false});
    }
    private void InspectPackages()
    {
        if (!names.Contains("Packages")) return;
        try
        {
            DirectoryPath(Path.Combine(root,"Packages"));
            var store=new PackageStore(root,profile);
            var pair=store.Read();
            long available=512L<<20;
            foreach (var item in pair.Resolved.Packages)
            {
                cancel.ThrowIfCancellationRequested();
                string state="Verified";
                var kind=item.Origin.Kind;
                string path=kind switch
                {
                    SourceKind.Kit=>Path.Combine(store.Kit,item.Id),
                    SourceKind.Embedded=>store.Embedded(item.Id),
                    _=>store.Address(item.Hash)
                };
                if (kind is SourceKind.Archive or SourceKind.Folder or SourceKind.Registry ||
                    kind==SourceKind.Git && Path.IsPathFullyQualified(item.Origin.Location))
                    Issue(item.Id,"Packages/manifest.json","Machine-specific origin. Verify its availability on the target computer.","Review");
                try
                {
                    Require(available>0,"Package inspection budget exceeded.");
                    DirectoryPath(path);
                    var tree=PackageTree.Folder(path,cancel);
                    available-=tree.Paths.Sum(p=>new FileInfo(Path.Combine(path,p)).Length);
                    Require(item.Id==tree.Spec.Id && item.Version==tree.Spec.Version && item.Hash==tree.Digest &&
                        Data.Fingerprint(item.Dependencies)==Data.Fingerprint(tree.Spec.Dependencies),
                        "Files or dependencies differ from the lock.");
                    Require(Semver.Accepts(tree.Spec.Engine,Semver.Parse(ReleaseProfile.Current.Version),true),"Incompatible engine version.");
                    if (tree.Hooks || tree.Native) Issue(item.Id,"Editor","Build hooks or native code require separate authorization.","Review");
                }
                catch (Exception ex) when (Recoverable(ex))
                {
                    state=ex is DirectoryNotFoundException or FileNotFoundException ? "Missing" : "Unverified";
                    Issue(item.Id,"Packages/packages-lock.json",state=="Missing" ?
                        "Missing locked package. Restore its exact content before relying on it." : ex.Message);
                }
                packages.Add(new(item.Id,item.Version,kind.ToString(),item.Hash,state));
            }
        }
        catch (Exception e) when (Recoverable(e)) {Issue("Packages","Project dependencies",e.Message);}
    }

    internal static HealthReport Read(string path,string? profile=null,CancellationToken cancel=default)
    {
        ArgumentException.ThrowIfNullOrWhiteSpace(path);
        string resolved=Path.GetFullPath(path);
        if (!Directory.Exists(resolved))
        {
            Require(Paths.Equals(Path.GetFileName(resolved),GameWorkspace.FileName),"Choose a game folder or Game.cosmicproject.");
            resolved=Path.GetDirectoryName(resolved)!;
        }
        return new ProjectHealth(DirectoryPath(resolved),profile,cancel).Inspect();
    }

    private HealthReport Inspect()
    {
        string name=Path.GetFileName(root);
        string? identity=null,pin=null,content=null;
        int? format=null;
        string? blocker=null;
        ProjectInspection? project=null;
        EngineInstallation? kit=null;
        try {Visit(root,"",0);}
        catch(Exception e) when (Recoverable(e)) {truncated=true;Issue(".","Inventory",e.Message);}
        files.Sort((a,b)=>string.CompareOrdinal(a.Path,b.Path));
        try
        {
            using var manifest=Document(GameWorkspace.FileName,16*1024);
            var obj=manifest.RootElement;
            if (obj.TryGetProperty("cosmicProject",out var version) && version.TryGetInt32(out int number)) format=number;
            if (format==1)
            {
                if (Guid.TryParse(Text(obj,"id"),out var id)) identity=id.ToString();
                string title=Text(obj,"name");
                if (title.Length is >0 and <=80 && !title.Any(char.IsControl)) name=title;
                content=Text(obj,"content");
            }
            if (names.Contains(ProjectVersion.FileName))
            {
                using var sidecar=Document(ProjectVersion.FileName,16*1024);
                var value=sidecar.RootElement;
                if (Text(value,"cosmicVersion") is {Length:>0} revision && revision!="1")
                    blocker="This version of Studio cannot read Game.cosmicversion format "+revision;
                if (Text(value,"cosmicVersion")=="1" && value.TryGetProperty("preferredEngine",out var engine) &&
                    Text(engine,"contentId") is {} hash && IsDigest(hash)) pin=hash;
            }
        }
        catch (Exception e) when (Recoverable(e)) {Issue("Manifest","Project",e.Message);}
        try
        {
            cancel.ThrowIfCancellationRequested();
            kit=ProjectVersion.ActiveKit;
            project=ProjectInspection.Inspect(root);
        }
        catch (Exception e) when (Recoverable(e))
        {
            blocker??=e.Message.Replace(root,".",StringComparison.OrdinalIgnoreCase);
            Issue("Compatibility","Project",blocker);
        }
        if (format==1)
        {
            InspectContent(project==null);
            InspectPackages();
            InspectProjectInputs();
        }
        var operations=new[]{"edit","play","export","record","mcp"}.Select(operation=>
            project==null ? new Compatibility("unavailable",operation,blocker ?? "Unrecognized metadata.",
                "Restore the required inputs or choose an engine with the matching reader.",false,false,[],[]) :
            kit==null ? Compatibility.Development(project,operation) : Compatibility.Check(project,kit,operation)).ToArray();
        if (format==1 && names.Contains(GameWorkspace.WindowsFile))
        {
            try
            {
                var settings=GameWorkspace.ReadProfiles(root).Settings;
                foreach (var build in settings.Profiles)
                    resources.Add(new("Build profile",build.Name,build.Name+(settings.Default==build.Name ? " (default)" : ""),
                        (build.Streaming==null ? "Standard" : "Indexed")+" · "+(build.RequireSaved ? "Saved scenes" : "Live edits allowed")+
                        (build.RequireAudio ? " · Audio required" : "")+" · "+build.MinimumLevels+" additional levels"+
                        (build.MaximumMiB>0 ? " · "+build.MaximumMiB+" MiB limit" : "")));
            }
            catch(Exception e) when (Recoverable(e))
            {
                Issue(GameWorkspace.WindowsFile,"Windows export",e.Message,"Review");
                int export=Array.FindIndex(operations,x=>x.Operation=="export");
                if (export>=0 && operations[export].CanOpen) operations[export]=operations[export] with
                {Status="blocked",CanOpen=false,Reason="Invalid build profiles.",NextAction="Repair "+GameWorkspace.WindowsFile+"."};
            }
        }
        return new(root,name,identity,pin,kit?.ContentId,project?.ApiHash,format,content,project?.Required ?? [],
            operations,files.ToArray(),objects.ToArray(),resources.ToArray(),packages.ToArray(),
            issues.OrderByDescending(x=>x.Severity=="Error").ToArray(),truncated);
    }
}
