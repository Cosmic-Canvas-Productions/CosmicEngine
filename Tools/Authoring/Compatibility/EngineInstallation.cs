using System.Security.Cryptography;
using System.Text.Json.Serialization;
using static Cosmic.Tools.Metadata;

namespace Cosmic.Tools;

internal sealed record KitTemplate(string Id,string Name,string Description,bool RequiresPhysics,string Content,bool Available,
    bool EditableLibrary=false,string? UnavailableReason=null);
internal sealed record BuildProvenance(string Revision,string Tree,string Configuration,string Dotnet,string Cmake,
    string Compiler,string SlangSha256);
internal sealed record ReleaseProfile(int CosmicEngine,string Version,string Channel,int Build,string Platform,
    int DotnetMajor,int ScriptAbi,int PhysicsAbi,int PlayerSettingsBytes,int HubProtocol,int McpSchema,
    int[] ProjectFormats,int[] SceneFormats,int[] ExportFormats,string[] Capabilities,string[] ValidatedPatchBases,
    BuildProvenance? Provenance=null,KitTemplate[]? Templates=null)
{
    internal static ReleaseProfile Current { get; }=Load();
    private static ReleaseProfile Load()
    {
        using var stream=typeof(ReleaseProfile).Assembly.GetManifestResourceStream("Cosmic.Engine.Version.json")!;
        using var data=new MemoryStream();
        stream.CopyTo(data);
        var result=Decode<ReleaseProfile>(data.ToArray());
        result.Validate(false);
        return result;
    }

    internal void Validate(bool installed)
    {
        Require(CosmicEngine==1 && Platform=="win-x64" && DotnetMajor==10,"Unsupported engine metadata or platform");
        Require(IsVersion(Version) && Build>0 && Channel is "development" or "preview" or "beta" or "rc" or "stable",
            "Invalid engine version, build number or channel");
        Require(Channel!="stable" || !Version.Split('+')[0].Contains('-'),"Stable installations cannot have prerelease versions");
        Require(ScriptAbi>0 && PhysicsAbi>0 && PlayerSettingsBytes>0 && HubProtocol>0 && McpSchema>0,
            "Incomplete engine interface versions");
        foreach (var list in new[]{ProjectFormats,SceneFormats,ExportFormats})
            Require(list is {Length:>0 and <=32} && list.All(i=>i>0) && list.Distinct().Count()==list.Length,
                "Invalid format list");
        Require(Capabilities.Length is >0 and <=128 && Capabilities.All(IsKey) &&
            Capabilities.Distinct().Count()==Capabilities.Length,"Invalid capability list");
        Require(ValidatedPatchBases.Length<=128 && ValidatedPatchBases.All(IsDigest) &&
            ValidatedPatchBases.Distinct(StringComparer.OrdinalIgnoreCase).Count()==ValidatedPatchBases.Length,
            "Invalid patch validation list");
        if (!installed) return;
        Require(Provenance is {Configuration:"Release",Tree:"clean" or "modified" or "archive"} p &&
            (p.Revision=="archive" || p.Revision.Length==40 && p.Revision.All(char.IsAsciiHexDigit)) &&
            IsDigest(p.SlangSha256) && new[]{p.Cmake,p.Dotnet,p.Compiler}.All(s=>s.Length is >0 and <=128 && !s.Any(char.IsControl)),
            "Invalid installation provenance");
        Require(Templates is {Length:>0},"Missing installed template list");
    }
}

internal sealed record EngineInstallation(string Status,string Label,string ContentId,string? DescriptorHash,
    string ApiHash,int Files,long Bytes,string[] Capabilities,int[] ProjectFormats,int[] SceneFormats,
    KitTemplate[] Templates,ReleaseProfile? Engine,string? EngineId=null,string? UiHash=null)
{
    private sealed record PayloadFile(string Path,long Bytes,string Sha256);
    private sealed record Descriptor(int CosmicStudio,string Platform,int DotnetMajor,int[] ProjectFormats,
        string ContentId,bool SupportsModelImport,KitTemplate[] Templates,PayloadFile[] Files,
        bool SupportsAuthoredCapture=false);

    // Pre-versioning builds keep their original names. Do not assign retrospective
    // release versions or infer support from the presence of a similarly named DLL.
    private const string Kit171="AD8BDCA43CDAE3A3DB188A022B30781A952B32CF8300B5A315CC84A2DFFA12D1";
    private const string Kit224="5C0C96E0CC45561C564DFACB053BC2B785B655FDAC3CA56A30AF0E73A12543F0";
    private const string Kit284="194AD1739B008AC9E1EBCB189C4CB01EA5850DB19B5D1EC69B7764FBD6CEAAE6";
    private const string Phase1B="D2EB348E0C71A897D5DAEC86BDFDA6258F69EA716E1D6D2CF76142EB159332CA";
    internal const string DescriptorName="CosmicStudio.json", MetadataPath="bin/Cosmic.Engine.json";
    internal const string ToolsPath="bin/Cosmic.Tools/release/";
    internal const string ApiPath=ToolsPath+"Cosmic.dll";
    internal const string UiPath="bin/Cosmic.Studio/release/Cosmic.UI.dll";
    private const int FileLimit=2048;
    private const long PayloadLimit=4L<<30;

    [JsonIgnore] internal bool Known=>Status is "verified" or "archived";
    internal bool Supports(string capability)=>Capabilities.Contains(capability,StringComparer.Ordinal);

    // Installation integrity always covers every byte. For project association,
    // omit only creation-time artwork, provenance and template descriptions.
    // Unknown files and every executable, script, package and shader still count.
    private static string ProjectEngineId(ReleaseProfile profile,PayloadFile[] ordered)
    {
        using var digest=IncrementalHash.CreateHash(HashAlgorithmName.SHA256);
        AppendLine(digest,"engine-v1",Digest(profile with { Provenance=null,Templates=null }));
        foreach (var file in ordered)
        {
            if (file.Path==MetadataPath) continue;
            if (file.Path.StartsWith("licenses/",StringComparison.Ordinal)) continue;
            if (file.Path.StartsWith(ToolsPath+"Previews/",StringComparison.Ordinal) &&
                Path.GetExtension(file.Path)==".png") continue;
            if (file.Path.StartsWith(ToolsPath+"Templates/",StringComparison.Ordinal) &&
                Path.GetExtension(file.Path) is ".png" or ".jpg" or ".jpeg" or ".bin" or ".gltf" or ".glb") continue;
            AppendLine(digest,file.Path,file.Sha256);
        }
        return Convert.ToHexString(digest.GetHashAndReset());
    }

    private static Dictionary<string,PayloadFile> Payload(string root,bool distribution)
    {
        var result=new Dictionary<string,PayloadFile>(StringComparer.OrdinalIgnoreCase);
        int budget=FileLimit;
        long remaining=PayloadLimit;
        void Add(string name)
        {
            Require(--budget>=0 && name.Length<=256 && name.All(c=>char.IsAsciiLetterOrDigit(c) || c is '/' or '.' or '-' or '_'),
                "Invalid or excessive installation entries");
            using var input=Read(Path.Combine(root,name),remaining);
            long length=input.Length;
            remaining-=length;
            string sha=Convert.ToHexString(SHA256.HashData(input));
            Require(result.TryAdd(name,new(name,length,sha)),"Ambiguous installation path");
        }
        void Visit(string name,int depth)
        {
            Require(depth<=12 && --budget>=0,"Installation directory limit reached");
            string folder=Path.Combine(root,name);
            Regular(folder,true);
            foreach (var item in new DirectoryInfo(folder).EnumerateFileSystemInfos())
            {
                Require((item.Attributes&FileAttributes.ReparsePoint)==0,"Installation links are unsupported");
                string child=name+"/"+item.Name;
                if (item is DirectoryInfo) Visit(child,depth+1);
                else Add(child);
            }
        }
        foreach (string script in new[]{"OpenStudio.cmd","Project.ps1","NewGame.ps1","ExportGame.ps1"}) Add(script);
        Visit("bin",1);
        if (distribution)
        {
            Add("ImportAudio.ps1");
            Visit("licenses",1);
        }
        return result;
    }

    internal static EngineInstallation ReadKit(string input)
    {
        var root=DirectoryPath(input);
        string file=Path.Combine(root,DescriptorName);
        var bytes=Exists(file) ? Metadata.Bytes(file,64*1024) : null;
        var descriptor=bytes==null ? null : Decode<Descriptor>(bytes);
        if (descriptor!=null)
        {
            Require(descriptor.CosmicStudio==1 && descriptor.Platform=="win-x64" && descriptor.DotnetMajor==10 &&
                descriptor.ProjectFormats is [1] && IsDigest(descriptor.ContentId) && descriptor.Files.Length is >0 and <=FileLimit,
                "Unsupported or incomplete Studio descriptor");
            var ids=new HashSet<string>(StringComparer.OrdinalIgnoreCase);
            Require(descriptor.Templates.Length is >0 and <=64 && descriptor.Templates.All(t=>t!=null &&
                IsKey(t.Id) && ids.Add(t.Id) && t.Content is "catalog" or "library" && t.Available &&
                t.Name.Length is >0 and <=128 && t.Description.Length is >0 and <=1024 &&
                !t.Name.Any(char.IsControl) && !t.Description.Any(char.IsControl)),"Invalid Studio templates");
        }

        bool distribution=descriptor?.Files.Any(item=>item.Path.StartsWith("licenses/",StringComparison.Ordinal))==true;
        var payload=Payload(root,distribution);
        var ordered=payload.Values.OrderBy(e=>e.Path,StringComparer.Ordinal).ToArray();
        using var catalog=IncrementalHash.CreateHash(HashAlgorithmName.SHA256);
        foreach (var entry in ordered) AppendLine(catalog,entry.Path,entry.Sha256);
        var id=Convert.ToHexString(catalog.GetHashAndReset());
        if (descriptor==null)
            Require(id==Kit171,"Missing CosmicStudio.json. Only the exact archived 171 layout is recognized without it");
        else
        {
            Require(ordered.SequenceEqual(descriptor.Files),"Installation entries, sizes or file hashes differ");
            Require(id==descriptor.ContentId,"Studio payload fingerprint differs");
        }
        PayloadFile Required(string path)=>payload.TryGetValue(path,out var data) && data.Path==path && data.Bytes>0
            ? data : throw new InvalidDataException("Missing required installation file "+path);
        string api=Required(ApiPath).Sha256;
        const string studio="bin/Cosmic.Studio/release/", player="bin/Cosmic.Player/release/";
        Require(Required(studio+"Cosmic.dll").Sha256==api && Required(player+"Cosmic.dll").Sha256==api,
            "Mixed scripting APIs in installation");
        foreach (string path in new[]{studio+"Cosmic.Studio.exe",studio+"CosmicNative.dll",
                 player+"Cosmic.Player.exe",player+"CosmicNative.dll",ToolsPath+"Cosmic.Tools.dll",ToolsPath+"CosmicNative.dll"})
            Required(path);
        string? descriptorHash=bytes==null ? null : Hash(bytes);
        var templates=descriptor?.Templates ?? [];
        long total=ordered.Sum(e=>e.Bytes);
        if (payload.ContainsKey(MetadataPath))
        {
            var profileBytes=Metadata.Bytes(Path.Combine(root,MetadataPath),64*1024);
            Require(Hash(profileBytes)==Required(MetadataPath).Sha256,"Engine metadata changed during inspection");
            var profile=Decode<ReleaseProfile>(profileBytes);
            profile.Validate(true);
            Require(profile.Capabilities.Contains("checked-distribution")==distribution,
                "The installation does not match the declared distribution format");
            if (distribution)
            {
                foreach (string path in BuiltGame.Runtime(profile.Capabilities.Contains("physics")))
                    if (path.StartsWith("licenses/",StringComparison.Ordinal)) Required(path);
                Required("licenses/ufbx.txt");
                Required("licenses/Managed.txt");
                Required(ToolsPath+"Cosmic.UI.dll");
            }
            Require(profile.Templates!.SequenceEqual(templates) && profile.ProjectFormats.SequenceEqual(descriptor!.ProjectFormats) &&
                profile.Capabilities.Contains("import-model")==descriptor.SupportsModelImport &&
                profile.Capabilities.Contains("authored-capture")==descriptor.SupportsAuthoredCapture,
                "Studio and engine metadata disagree");
            foreach (string shared in new[]{"Cosmic.Authoring.dll","Cosmic.Transport.dll"})
                Require(Required(studio+shared).Sha256==Required(ToolsPath+shared).Sha256,"Inconsistent "+shared);
            const string orbit="bin/Cosmic.Orbit/release/";
            if (profile.Capabilities.Contains("studio-avalonia"))
            {
                Require(!ordered.Any(item=>item.Path.StartsWith("bin/Cosmic.Orbit/",StringComparison.OrdinalIgnoreCase) ||
                    item.Path.EndsWith("/ICSharpCode.AvalonEdit.dll",StringComparison.OrdinalIgnoreCase)) &&
                    ordered.Count(item=>item.Path.EndsWith("/Cosmic.Studio.exe",StringComparison.OrdinalIgnoreCase))==1 &&
                    ordered.Count(item=>item.Path.EndsWith("/Cosmic.Studio.dll",StringComparison.OrdinalIgnoreCase))==1,
                    "Expected one Studio editor");
                foreach (string host in new[]{"Cosmic.Studio.dll","Cosmic.Studio.deps.json","Cosmic.Studio.runtimeconfig.json",
                    "Cosmic.UI.dll","Cosmic.Editor.UI.dll","Cosmic.Editor.Avalonia.dll","Avalonia.Win32.dll","Avalonia.Skia.dll",
                    "Avalonia.Controls.dll","Avalonia.HarfBuzz.dll","AvaloniaEdit.dll","CosmicGuard.dll","CosmicGuardCheck.exe",
                    "runtimes/win-x64/native/libSkiaSharp.dll","runtimes/win-x64/native/libHarfBuzzSharp.dll",
                    "runtimes/win-x64/native/av_libglesv2.dll","Assets/Display.clut","Notices.txt",
                    "Packages/Kit/com.cosmic.bitmap/package.json","Packages/Kit/com.cosmic.bitmap/Worker/CosmicBitmap.exe",
                    "Packages/Kit/com.cosmic.git/package.json","Packages/Kit/com.cosmic.git/Editor/GitProvider.cs",
                    "Packages/Kit/com.cosmic.selection/package.json","Packages/Kit/com.cosmic.selection/Editor/Selection.cs",
                    "Packages/Kit/com.cosmic.tuning/package.json","Packages/Kit/com.cosmic.tuning/Runtime/PlayTuning.cs"})
                    Required(studio+host);
                if (profile.Capabilities.Contains("studio-model-decoders"))
                {
                    Required(studio+"Packages/Kit/com.cosmic.stl/package.json");
                    Required(studio+"Packages/Kit/com.cosmic.stl/Worker/CosmicStl.exe");
                }
            }
            // Previously distributed kits have an immutable fingerprint and
            // may contain a second host. Verify both before a copy upgrade.
            else if (ordered.Any(item=>item.Path.StartsWith(orbit,StringComparison.OrdinalIgnoreCase)))
            {
                foreach (string shared in new[]{"Cosmic.dll","Cosmic.Authoring.dll","Cosmic.Transport.dll","CosmicNative.dll",
                    "CosmicPhysics.dll","Assets/Display.clut"})
                    Require(Required(orbit+shared).Sha256==Required(studio+shared).Sha256,"Inconsistent Orbit "+shared);
                foreach (string host in new[]{"Cosmic.Studio.exe","Cosmic.Studio.dll","Cosmic.UI.dll","Cosmic.Editor.UI.dll",
                    "Cosmic.Editor.Avalonia.dll","Avalonia.Win32.dll","Avalonia.Skia.dll","CosmicGuard.dll","CosmicGuardCheck.exe",
                    "runtimes/win-x64/native/libSkiaSharp.dll","runtimes/win-x64/native/libHarfBuzzSharp.dll",
                    "Packages/Kit/com.cosmic.bitmap/Worker/CosmicBitmap.exe","Notices.txt"}) Required(orbit+host);
            }
            if (profile.Capabilities.Contains("physics"))
                Require(Required(studio+"CosmicPhysics.dll").Sha256==Required(player+"CosmicPhysics.dll").Sha256 &&
                    Required(studio+"CosmicPhysics.dll").Sha256==Required(ToolsPath+"CosmicPhysics.dll").Sha256,
                    "Inconsistent physics modules");
            if (profile.Capabilities.Contains("import-model")) Required(ToolsPath+"CosmicImport.exe");
            if (profile.Capabilities.Contains("mcp-stdio"))
                foreach (string ext in new[]{"exe","dll","deps.json","runtimeconfig.json"}) Required(ToolsPath+"Cosmic.MCP."+ext);
            string? ui=profile.Capabilities.Contains("game-ui") ? Required(UiPath).Sha256 : null;
            if (payload.TryGetValue(ToolsPath+"Cosmic.UI.dll",out var toolsUi) && ui!=null)
                Require(toolsUi.Sha256==ui,"Inconsistent UI APIs");
            return new("verified",profile.Version,id,descriptorHash,api,ordered.Length,total,profile.Capabilities,
                profile.ProjectFormats,profile.SceneFormats,templates,profile,ProjectEngineId(profile,ordered),ui);
        }
        var (label,pinnedDescriptor)=id switch
        {
            Kit171=>("171",null),
            Kit224=>("224","E1C3B56DA7D7D89D1D63FCC3A8C4B3236187F61C0C601E79E22FFD3B81987B42"),
            Kit284=>("284","EAD35EE36BD221655C2EE9F1F8A6E8AC60DAC2D33AA9B0FF18B22178D92ABF98"),
            Phase1B=>("Phase 1B","991CB6AA8416E5CE13581849910D9E41C358EAF1C4CEC541993A903745738842"),
            _=>("Unrecognized installation",null)
        };
        if (id is not (Kit171 or Kit224 or Kit284 or Phase1B))
            return new("unknown",label,id,descriptorHash,api,ordered.Length,total,[],[1],[],templates,null);
        Require(descriptorHash==pinnedDescriptor,"Archived installation descriptor changed");
        List<string> capabilities=["catalog","library","physics","play","export","mcp","checkpoints"];
        if (id!=Kit171) capabilities.Add("import-model");
        if (id is Kit284 or Phase1B) capabilities.AddRange(["character","audio","prefabs","levels","authored-capture"]);
        if (id==Phase1B) capabilities.AddRange(["game-ui","record"]);
        return new("archived",label,id,descriptorHash,api,ordered.Length,total,[..capabilities],[1],[1,2,3,4],templates,null);
    }
}
