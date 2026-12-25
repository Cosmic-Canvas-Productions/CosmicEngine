namespace Cosmic.Tools;

internal sealed record Compatibility(string Status,string Operation,string Reason,string NextAction,
    bool CanOpen,bool MayUpgrade,string[] Missing,string[] OptionalMissing)
{
    internal static Compatibility Development(ProjectInspection project,string operation)
    {
        ValidateOperation(operation);
        var profile=ReleaseProfile.Current;
        var pin=project.Version;
        var optional=pin?.Requirements.Optional.Except(profile.Capabilities).ToArray() ?? [];
        Compatibility Result(string status,string reason,string next,bool open=false,string[]? missing=null)=>
            new(status,operation,reason,next,open,false,missing ?? [],optional);
        if (pin!=null && pin.Policy!="development")
            return Result("review-required","This project selects an installed engine",
                "Open with the selected installation or review a separate development copy");
        if (!profile.ProjectFormats.Contains(project.ProjectFormat) || !profile.SceneFormats.Contains(project.SceneFormat) ||
            pin!=null && !profile.SceneFormats.Contains(pin.Requirements.SceneFormat))
            return Result("unsupported","Unsupported data format","Choose an engine with the required reader");
        var absent=project.Required.Concat(operation=="edit" ? [] : new[]{operation}).Except(profile.Capabilities).ToArray();
        if (absent.Length!=0)
            return Result("unsupported","Missing development capabilities","Choose a suitable build",missing:absent);
        if (pin!=null && project.ApiHash!=pin.Requirements.ApiHash)
            return Result("review-required","Project API differs from the recorded API","Check the development association");
        if (project.ApiHash!=Metadata.HashFile(typeof(Behaviour).Assembly.Location))
            return Result("rebuild-required","Development API differs from the project","Validate a separate copy");
        return Result("compatible","Metadata matches the explicitly selected checkout",
            "Build the required hosts and confirm trust before opening",true);
    }

    private static void ValidateOperation(string operation)
    {
        if (operation is not ("edit" or "play" or "export" or "record" or "mcp"))
            throw new ArgumentException("Choose edit, play, export, record or mcp");
    }

    internal static Compatibility Check(ProjectInspection project,EngineInstallation selected,string operation)
    {
        ValidateOperation(operation);
        var pin=project.Version;
        var optional=pin?.Requirements.Optional.Where(s=>!selected.Supports(s)).ToArray() ?? [];
        bool migration=selected.Engine is {} profile && selected.Supports("copy-upgrade") &&
            profile.HubProtocol==1 && profile.ScriptAbi==ReleaseProfile.Current.ScriptAbi;
        Compatibility Result(string status,string why,string action,bool open=false,bool upgrade=false,string[]? missing=null)=>
            new(status,operation,why,action,open,upgrade && migration,missing ?? [],optional);

        if (!selected.Known)
            return Result("unknown","The installation has no recognized compatibility profile","Locate a verified kit");
        if (!selected.ProjectFormats.Contains(project.ProjectFormat) || !selected.SceneFormats.Contains(project.SceneFormat) ||
            pin!=null && !selected.SceneFormats.Contains(pin.Requirements.SceneFormat))
            return Result("unsupported","A required data format is unavailable","Locate an engine with the required reader");
        var absent=project.Required.Where(s=>!selected.Supports(s)).ToArray();
        if (absent.Length!=0)
            return Result("unsupported","Required project capabilities are unavailable","Locate a kit with the listed capabilities",missing:absent);
        if (operation!="edit" && !selected.Supports(operation))
            return Result("unsupported","The requested operation is unavailable","Choose an installation supporting this operation",missing:[operation]);
        if (pin!=null)
        {
            if (pin.Requirements.ApiHash!=project.ApiHash)
                return Result("review-required","The project's API differs from its recorded identity","Review or restore the project API");
            if (pin.PreferredEngine.ContentId==selected.ContentId && !pin.Matches(selected))
                return Result("review-required","The version contradicts the selected fingerprint","Check the project pin");
            if (pin.Policy=="development" && !pin.Matches(selected))
                return Result("review-required","A development association requires an explicit local selection",
                    "Check the associated checkout or plan an upgrade copy",upgrade:true);
            if (!pin.Matches(selected) && !pin.AllowsBuild(selected) && !pin.AllowsPatch(selected))
                return Result("migration-required","The exact preferred installation is different",
                    "Locate the pinned engine or plan an upgrade copy",upgrade:true);
        }
        if (project.ApiHash!=selected.ApiHash)
            return Result("rebuild-required","The script API fingerprint differs",
                "Compile and validate a separate upgrade copy",upgrade:true);
        if (project.UiHash!=null && project.UiHash!=selected.UiHash && selected.Engine!=null)
            return Result("rebuild-required","The project UI assembly differs from this kit",
                "Review a copy replacing both project APIs",upgrade:true);
        if (pin==null)
            return Result("compatible","Legacy project, matching API and supported metadata",
                "Confirm trust before loading code. A reviewed copy can pin this kit",open:true,upgrade:true);
        if (pin.Matches(selected))
            return Result("exact","The pin, API and declared requirements match","Confirm trust before opening",open:true);
        if (pin.AllowsBuild(selected))
            return Result("compatible","The engine matches. The installation differs in template art or packaging metadata",
                "Confirm trust before opening",open:true,upgrade:true);
        return Result("compatible","Explicitly allowed validated patch","Review a copy before changing the association",
            open:true,upgrade:true);
    }
}
