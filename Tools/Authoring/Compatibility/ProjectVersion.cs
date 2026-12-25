using System.Text.Json;
using static Cosmic.Tools.Metadata;

namespace Cosmic.Tools;

internal sealed record EnginePin(string Version,string ContentId,string? EngineId=null)
{
    internal static EnginePin From(EngineInstallation kit)=>new(kit.Engine!.Version,kit.ContentId,kit.EngineId);
    internal bool Valid=>IsVersion(Version) && IsDigest(ContentId) && (EngineId==null || IsDigest(EngineId));
}

internal sealed record ProjectRequirements(int ProjectFormat,int SceneFormat,string Content,
    string ApiHash,string[] Required,string[] Optional);

internal sealed record ProjectVersion(int CosmicVersion,Guid ProjectId,EnginePin? CreatedWith,
    EnginePin PreferredEngine,string Policy,ProjectRequirements Requirements)
{
    internal const string FileName="Game.cosmicversion";
    internal static EngineInstallation? ActiveKit=>Installed.Value;
    private static readonly Lazy<EngineInstallation?> Installed=new(()=>
    {
        string root=GameWorkspace.RuntimeRoot;
        if (!Exists(Path.Combine(root,EngineInstallation.DescriptorName)) &&
            !Exists(Path.Combine(root,EngineInstallation.MetadataPath))) return null;
        var kit=EngineInstallation.ReadKit(root);
        Require(kit.Engine!=null && kit.Supports("project-version"),"Installation lacks project version support");
        Require(Digest(kit.Engine! with { Provenance=null,Templates=null })==Digest(ReleaseProfile.Current),
            "Installed engine metadata disagrees with the running build");
        Require(kit.ApiHash==HashFile(typeof(Behaviour).Assembly.Location),"Loaded API differs from this installation");
        return kit;
    });

    internal static ProjectVersion? ReadFor(GameWorkspace game)
    {
        string file=Path.Combine(game.Root,FileName);
        if (!Exists(file)) return null;
        ProjectVersion pin;
        try { pin=Decode<ProjectVersion>(Bytes(file,16*1024)); }
        catch (JsonException ex) { throw new InvalidDataException("Malformed "+FileName+". "+ex.Message,ex); }
        Require(pin.CosmicVersion==1,"Review unsupported "+FileName+" version");
        Require(pin.ProjectId==game.Id,"Project ID differs from "+FileName);
        Require(pin.Policy is "pinned" or "compatible-patches" or "development" ||
            pin.Policy=="same-engine" && pin.PreferredEngine.EngineId!=null,"Unknown or incomplete engine selection policy");
        Require(pin.PreferredEngine.Valid && pin.CreatedWith is null or {Valid:true},"Invalid engine pin");
        var req=pin.Requirements;
        Require(req.ProjectFormat==1 && req.SceneFormat>0 && req.Content==ProjectInspection.Kind(game) &&
            IsDigest(req.ApiHash),"Conflicting project requirements");
        var ids=new HashSet<string>(StringComparer.Ordinal);
        Require(req.Required.Length+req.Optional.Length<=128 &&
            req.Required.Concat(req.Optional).All(id=>IsKey(id) && ids.Add(id)) &&
            req.Required.Contains(req.Content),"Invalid project capabilities");
        return pin;
    }

    internal static ProjectVersion Pin(ProjectInspection project,EngineInstallation kit,bool created=false)
    {
        Require(kit.Engine!=null && kit.Supports("project-version"),"This installation cannot pin projects");
        var pin=EnginePin.From(kit);
        var policy=project.Version?.Policy=="pinned" ? "pinned" : "same-engine";
        return new(1,project.Id,created ? pin : project.Version?.CreatedWith,pin,policy,
            new(1,Math.Max(project.SceneFormat,project.Version?.Requirements.SceneFormat ?? 1),project.Content,
                kit.ApiHash,project.Required,project.Version?.Requirements.Optional.Except(project.Required).ToArray() ?? []));
    }

    internal static void PinNew(GameWorkspace game)
    {
        // A loose source build has no portable installation identity.
        if (Installed.Value is not {} kit) return;
        var project=ProjectInspection.Inspect(game.Manifest);
        WriteNew(Path.Combine(game.Root,FileName),Pin(project,kit,created:true));
    }

    internal void CheckOpen(GameWorkspace game)
    {
        var kit=Installed.Value;
        if (kit==null)
        {
            var result=Compatibility.Development(ProjectInspection.Inspect(game.Manifest),"edit");
            Require(result.CanOpen,result.Reason+". "+result.NextAction);
        }
        else
        {
            Require(Matches(kit) || AllowsBuild(kit) || AllowsPatch(kit),"Open the pinned installation or review an upgrade copy");
            Require(Requirements.Required.All(kit.Supports) && kit.SceneFormats.Contains(Requirements.SceneFormat) &&
                (game.Animation==null || kit.Supports("character")),
                "This installation lacks required project capabilities");
            Require(kit.ApiHash==Requirements.ApiHash,"The selected API requires a reviewed upgrade");
            var ui=Path.Combine(game.Root,"API","Cosmic.UI.dll");
            Require(!Exists(ui) || kit.UiHash==HashFile(ui),"The selected UI API requires a reviewed upgrade");
        }
        Require(HashFile(game.Api)==Requirements.ApiHash,"Project API changed. Review a new copy before building");
    }

    internal bool Matches(EngineInstallation kit)=>kit.ContentId==PreferredEngine.ContentId &&
        kit.Engine?.Version==PreferredEngine.Version &&
        (PreferredEngine.EngineId==null || PreferredEngine.EngineId==kit.EngineId);

    internal bool AllowsBuild(EngineInstallation kit)=>Policy=="same-engine" &&
        kit.EngineId!=null && PreferredEngine.EngineId==kit.EngineId && PreferredEngine.Version==kit.Engine?.Version;

    internal bool AllowsPatch(EngineInstallation kit)
    {
        if (Policy!="compatible-patches" || kit.Engine is not {Channel:"stable"} engine ||
            !engine.ValidatedPatchBases.Contains(PreferredEngine.ContentId)) return false;
        // The metadata reader already validated both SemVer strings.
        // Build metadata has no precedence. Prereleases and 0.x still
        // require explicit review. Numeric parts have no leading zeroes.
        string current=PreferredEngine.Version.Split('+',2)[0],next=engine.Version.Split('+',2)[0];
        if (current.Contains('-') || next.Contains('-') || Requirements.ApiHash!=kit.ApiHash) return false;
        var oldParts=current.Split('.');
        var newParts=next.Split('.');
        if (oldParts[0]=="0" || oldParts[0]!=newParts[0] || oldParts[1]!=newParts[1]) return false;
        return newParts[2].Length!=oldParts[2].Length
            ? newParts[2].Length>oldParts[2].Length : string.CompareOrdinal(newParts[2],oldParts[2])>0;
    }
}
